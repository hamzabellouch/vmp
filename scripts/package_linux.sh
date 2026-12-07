#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

echo "=== Building & Packaging VMP for Linux ==="
mkdir -p "$ROOT_DIR/build"
cmake -B "$ROOT_DIR/build" -S "$ROOT_DIR" -DCMAKE_BUILD_TYPE=Release
cmake --build "$ROOT_DIR/build" -j$(nproc)

mkdir -p "$ROOT_DIR/dist"

# ==============================================================================
# Package 1: Standard Linux Release (with installer & desktop integration)
# ==============================================================================
PKG_STD="VMP-v0.0.5-beta-Linux-x86_64"
DIR_STD="$ROOT_DIR/dist/$PKG_STD"
rm -rf "$DIR_STD"
mkdir -p "$DIR_STD/bin" "$DIR_STD/scripts" "$DIR_STD/assets/icons"

cp -f "$ROOT_DIR/build/desktop/VMP" "$DIR_STD/bin/VMP"
cp -f "$ROOT_DIR/build/cli/vmp-cli" "$DIR_STD/bin/vmp-cli"
chmod +x "$DIR_STD/bin/VMP" "$DIR_STD/bin/vmp-cli"

if [ -f "$ROOT_DIR/desktop/scripts/vmp_yt_resolve.py" ]; then
    cp -f "$ROOT_DIR/desktop/scripts/vmp_yt_resolve.py" "$DIR_STD/scripts/"
    chmod +x "$DIR_STD/scripts/vmp_yt_resolve.py"
fi

if [ -f "$ROOT_DIR/desktop/vmp.desktop" ]; then
    cp -f "$ROOT_DIR/desktop/vmp.desktop" "$DIR_STD/"
fi

if [ -d "$ROOT_DIR/desktop/assets/icons" ]; then
    cp -rf "$ROOT_DIR/desktop/assets/icons/"* "$DIR_STD/assets/icons/" 2>/dev/null || true
fi

# Copy install.sh
if [ -f "$ROOT_DIR/desktop/install.sh" ]; then
    cp -f "$ROOT_DIR/desktop/install.sh" "$DIR_STD/"
    chmod +x "$DIR_STD/install.sh"
fi

cp -f "$ROOT_DIR/README.md" "$DIR_STD/"
cp -f "$ROOT_DIR/LICENSE" "$DIR_STD/"

cd "$ROOT_DIR/dist"
tar -czvf "${PKG_STD}.tar.gz" "$PKG_STD"
echo "=== Successfully created dist/${PKG_STD}.tar.gz ==="

# ==============================================================================
# Package 2: Portable Linux Release (Zero-style direct run from folder)
# ==============================================================================
PKG_PORTABLE="VMP-v0.0.5-beta-Linux-Portable"
DIR_PORTABLE="$ROOT_DIR/dist/$PKG_PORTABLE"
rm -rf "$DIR_PORTABLE"
mkdir -p "$DIR_PORTABLE/bin" "$DIR_PORTABLE/scripts"

cp -f "$ROOT_DIR/build/desktop/VMP" "$DIR_PORTABLE/bin/VMP"
cp -f "$ROOT_DIR/build/cli/vmp-cli" "$DIR_PORTABLE/bin/vmp-cli"
chmod +x "$DIR_PORTABLE/bin/VMP" "$DIR_PORTABLE/bin/vmp-cli"

# Create pre-configured local portable config
cat << 'CFG' > "$DIR_PORTABLE/bin/config.ini"
[General]
portable_mode = true
CFG

if [ -f "$ROOT_DIR/desktop/scripts/vmp_yt_resolve.py" ]; then
    cp -f "$ROOT_DIR/desktop/scripts/vmp_yt_resolve.py" "$DIR_PORTABLE/scripts/"
    chmod +x "$DIR_PORTABLE/scripts/vmp_yt_resolve.py"
fi

cp -f "$ROOT_DIR/README.md" "$DIR_PORTABLE/"
cp -f "$ROOT_DIR/LICENSE" "$DIR_PORTABLE/"

cd "$ROOT_DIR/dist"
tar -czvf "${PKG_PORTABLE}.tar.gz" "$PKG_PORTABLE"
echo "=== Successfully created dist/${PKG_PORTABLE}.tar.gz ==="

# ==============================================================================
# Package 3: Standalone Linux CLI Release (Headless terminal & server tool)
# ==============================================================================
PKG_CLI="vmp-cli-v0.0.5-beta-Linux-x86_64"
DIR_CLI="$ROOT_DIR/dist/$PKG_CLI"
rm -rf "$DIR_CLI"
mkdir -p "$DIR_CLI/bin"

cp -f "$ROOT_DIR/build/cli/vmp-cli" "$DIR_CLI/bin/vmp-cli"
chmod +x "$DIR_CLI/bin/vmp-cli"
if [ -f "$ROOT_DIR/cli/README.md" ]; then
    cp -f "$ROOT_DIR/cli/README.md" "$DIR_CLI/"
fi
cp -f "$ROOT_DIR/LICENSE" "$DIR_CLI/"

cd "$ROOT_DIR/dist"
tar -czvf "${PKG_CLI}.tar.gz" "$PKG_CLI"
echo "=== Successfully created dist/${PKG_CLI}.tar.gz ==="
