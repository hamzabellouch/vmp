#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

echo "=== Installing VMP (Video Max Player) for Linux Desktop ==="

# 1. Locate prebuilt binaries (release archive) or build from source checkout
CLI_BIN=""
if [ -f "$SCRIPT_DIR/bin/VMP" ]; then
    echo "Detected prebuilt release package — skipping source build."
    ENGINE_BIN="$SCRIPT_DIR/bin/VMP"
elif [ -f "$ROOT_DIR/CMakeLists.txt" ]; then
    mkdir -p "$ROOT_DIR/build"
    cmake -B "$ROOT_DIR/build" -S "$ROOT_DIR" -DCMAKE_BUILD_TYPE=Release
    cmake --build "$ROOT_DIR/build" -j$(nproc)
    ENGINE_BIN="$ROOT_DIR/build/desktop/VMP"
    if [ ! -f "$ENGINE_BIN" ]; then
        ENGINE_BIN="$ROOT_DIR/build/desktop/vmp"
    fi
    CLI_BIN="$ROOT_DIR/build/cli/vmp-cli"
    if [ ! -f "$CLI_BIN" ]; then
        CLI_BIN="$ROOT_DIR/build/cli/vmp_cli"
    fi
else
    echo "ERROR: Could not find prebuilt bin/VMP or source CMakeLists.txt." >&2
    exit 1
fi

if [ ! -f "$ENGINE_BIN" ]; then
    echo "ERROR: VMP executable not found at $ENGINE_BIN" >&2
    exit 1
fi

# 2. Create required standard directories
mkdir -p "$HOME/.local/share/applications"
mkdir -p "$HOME/.local/share/icons/hicolor/scalable/apps"
mkdir -p "$HOME/.local/share/icons/hicolor/128x128/apps"
mkdir -p "$HOME/.local/share/icons/hicolor/256x256/apps"
mkdir -p "$HOME/Desktop"

# 3. Copy application icon
ICON_SVG="$SCRIPT_DIR/assets/icons/vmp_app_icon.svg"
ICON_PNG="$SCRIPT_DIR/assets/icons/vmp_app_icon.png"

if [ -f "$ICON_SVG" ]; then
    cp -f "$ICON_SVG" "$HOME/.local/share/icons/hicolor/scalable/apps/vmp.svg"
fi
for sz in 16 24 32 48 64 128 256 512; do
    mkdir -p "$HOME/.local/share/icons/hicolor/${sz}x${sz}/apps"
    if [ -f "$ICON_SVG" ] && command -v magick &> /dev/null; then
        magick -background none "$ICON_SVG" -resize "${sz}x${sz}" "$HOME/.local/share/icons/hicolor/${sz}x${sz}/apps/vmp.png"
    elif [ -f "$ICON_PNG" ]; then
        cp -f "$ICON_PNG" "$HOME/.local/share/icons/hicolor/${sz}x${sz}/apps/vmp.png"
    fi
done

# 4. Install Desktop app & CLI tool to ~/.local/bin
mkdir -p "$HOME/.local/bin"
INSTALLED_ENGINE="$HOME/.local/bin/VMP"
rm -f "$HOME/.local/bin/VMP" "$HOME/.local/bin/vmp" "$HOME/.local/bin/vmp_engine"
cp -f "$ENGINE_BIN" "$INSTALLED_ENGINE"
chmod +x "$INSTALLED_ENGINE"
ln -sf "$INSTALLED_ENGINE" "$HOME/.local/bin/vmp"
ln -sf "$INSTALLED_ENGINE" "$HOME/.local/bin/vmp_engine"

if [ -n "$CLI_BIN" ] && [ -f "$CLI_BIN" ]; then
    rm -f "$HOME/.local/bin/vmp-cli" "$HOME/.local/bin/vmp_cli"
    cp -f "$CLI_BIN" "$HOME/.local/bin/vmp-cli"
    chmod +x "$HOME/.local/bin/vmp-cli"
    ln -sf "$HOME/.local/bin/vmp-cli" "$HOME/.local/bin/vmp_cli"
fi

# 4.1 Install helper scripts (e.g. YouTube resolver)
mkdir -p "$HOME/.local/share/vmp"
if [ -f "$SCRIPT_DIR/scripts/vmp_yt_resolve.py" ]; then
    cp -f "$SCRIPT_DIR/scripts/vmp_yt_resolve.py" "$HOME/.local/share/vmp/vmp_yt_resolve.py"
    cp -f "$SCRIPT_DIR/scripts/vmp_yt_resolve.py" "$HOME/.local/bin/vmp_yt_resolve.py"
    chmod +x "$HOME/.local/share/vmp/vmp_yt_resolve.py"
    chmod +x "$HOME/.local/bin/vmp_yt_resolve.py"
fi

# 5. Configure and install .desktop file pointing to installed binary
DESKTOP_SRC="$SCRIPT_DIR/vmp.desktop"
DESKTOP_TARGET="$HOME/.local/share/applications/vmp.desktop"
DESKTOP_SHORTCUT="$HOME/Desktop/VMP.desktop"

if [ -f "$DESKTOP_SRC" ]; then
    awk -v exe="$INSTALLED_ENGINE" '{
        idx = index($0, "Exec=VMP")
        if (idx > 0) {
            $0 = substr($0, 1, idx - 1) "Exec=\"" exe "\"" substr($0, idx + 8)
        }
        print
    }' "$DESKTOP_SRC" > "$DESKTOP_TARGET"
    chmod +x "$DESKTOP_TARGET"

    cp "$DESKTOP_TARGET" "$DESKTOP_SHORTCUT"
    chmod +x "$DESKTOP_SHORTCUT"
    # Trust desktop file in GNOME/KDE if gio is present
    if command -v gio &> /dev/null; then
        gio set "$DESKTOP_SHORTCUT" metadata::trusted true 2>/dev/null || true
    fi
fi

# 6. Update desktop database
if command -v update-desktop-database &> /dev/null; then
    update-desktop-database "$HOME/.local/share/applications" 2>/dev/null || true
fi
if command -v gtk-update-icon-cache &> /dev/null; then
    gtk-update-icon-cache -f -t "$HOME/.local/share/icons/hicolor" 2>/dev/null || true
fi

# 7. Disassociate VMP from all image formats (prevent overriding default image viewer)
for img_mime in image/png image/jpeg image/jpg image/bmp image/svg+xml image/webp image/gif image/tiff; do
    if command -v xdg-mime &> /dev/null; then
        curr_def=$(xdg-mime query default "$img_mime" 2>/dev/null || true)
        if [ "$curr_def" = "vmp.desktop" ] || [ "$curr_def" = "VMP.desktop" ]; then
            for v in org.xfce.ristretto.desktop ristretto.desktop org.gnome.eog.desktop eog.desktop gwenview.desktop; do
                if [ -f "/usr/share/applications/$v" ]; then
                    xdg-mime default "$v" "$img_mime" 2>/dev/null || true
                    break
                fi
            done
        fi
    fi
done

MIMEAPPS="$HOME/.config/mimeapps.list"
if [ -f "$MIMEAPPS" ]; then
    TMP_MIME="$(mktemp)"
    awk '
        BEGIN {
            n = split("image/png image/jpeg image/jpg image/bmp image/svg+xml image/webp image/gif image/tiff", mimes, " ")
            in_removed = 0
            saw_removed = 0
        }
        /^\[.*\]$/ {
            if (in_removed) {
                for (i = 1; i <= n; i++) {
                    if (!(mimes[i] in seen)) print mimes[i] "=vmp.desktop;"
                }
            }
            in_removed = ($0 == "[Removed Associations]")
            if (in_removed) saw_removed = 1
            print
            next
        }
        in_removed {
            for (i = 1; i <= n; i++) {
                prefix = mimes[i] "="
                if (index($0, prefix) == 1 && index($0, "vmp.desktop") > 0) {
                    seen[mimes[i]] = 1
                }
            }
        }
        { print }
        END {
            if (in_removed) {
                for (i = 1; i <= n; i++) {
                    if (!(mimes[i] in seen)) print mimes[i] "=vmp.desktop;"
                }
            } else if (!saw_removed) {
                print ""
                print "[Removed Associations]"
                for (i = 1; i <= n; i++) print mimes[i] "=vmp.desktop;"
            }
        }
    ' "$MIMEAPPS" > "$TMP_MIME" && mv -f "$TMP_MIME" "$MIMEAPPS" || rm -f "$TMP_MIME"
fi

echo "=========================================================="
echo "✔ VMP (Video Max Player) successfully installed as Desktop App!"
echo "✔ Applications Menu shortcut: ~/.local/share/applications/vmp.desktop"
echo "✔ Desktop shortcut: ~/Desktop/VMP.desktop"
if [ -n "$CLI_BIN" ] && [ -f "$CLI_BIN" ]; then
    echo "✔ CLI tool installed: ~/.local/bin/vmp-cli (run: vmp-cli)"
fi
echo "✔ Run Desktop: $INSTALLED_ENGINE (or type VMP / vmp)"
if [ -n "$CLI_BIN" ] && [ -f "$CLI_BIN" ]; then
    echo "✔ Run CLI:     ~/.local/bin/vmp-cli (or type vmp-cli)"
else
    echo "ℹ To install VMP CLI separately: curl -fsSL https://raw.githubusercontent.com/hamzabellouch/vmp/main/scripts/install_cli.sh | bash"
fi
echo "=========================================================="
