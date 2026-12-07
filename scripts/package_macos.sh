#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

echo "=== Building & Packaging VMP for macOS ==="
mkdir -p "$ROOT_DIR/build"
cmake -B "$ROOT_DIR/build" -S "$ROOT_DIR" -DCMAKE_BUILD_TYPE=Release
cmake --build "$ROOT_DIR/build" -j$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)

mkdir -p "$ROOT_DIR/dist"

VERSION="v0.0.5-beta"
ARCH="$(uname -m)"

# ==============================================================================
# Helper: Construct macOS .app Bundle Structure
# ==============================================================================
create_app_bundle() {
    local target_app="$1"
    local is_portable="$2"

    rm -rf "$target_app"
    mkdir -p "$target_app/Contents/MacOS"
    mkdir -p "$target_app/Contents/Resources"
    mkdir -p "$target_app/Contents/scripts"

    cp -f "$ROOT_DIR/build/desktop/VMP" "$target_app/Contents/MacOS/VMP"
    chmod +x "$target_app/Contents/MacOS/VMP"

    if [ -f "$ROOT_DIR/desktop/scripts/vmp_yt_resolve.py" ]; then
        cp -f "$ROOT_DIR/desktop/scripts/vmp_yt_resolve.py" "$target_app/Contents/scripts/"
        chmod +x "$target_app/Contents/scripts/vmp_yt_resolve.py"
    fi

    # Create Info.plist
    cat << 'PLIST' > "$target_app/Contents/Info.plist"
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleExecutable</key>
    <string>VMP</string>
    <key>CFBundleIdentifier</key>
    <string>com.hamzabellouch.vmp</string>
    <key>CFBundleName</key>
    <string>VMP</string>
    <key>CFBundleDisplayName</key>
    <string>VMP (Video Max Player)</string>
    <key>CFBundleIconFile</key>
    <string>AppIcon</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>0.0.5</string>
    <key>CFBundleVersion</key>
    <string>0.0.5</string>
    <key>LSMinimumSystemVersion</key>
    <string>11.0</string>
    <key>NSHighResolutionCapable</key>
    <true/>
    <key>NSSupportsAutomaticGraphicsSwitching</key>
    <true/>
    <key>CFBundleDocumentTypes</key>
    <array>
        <dict>
            <key>CFBundleTypeName</key>
            <string>Video File</string>
            <key>CFBundleTypeRole</key>
            <string>Viewer</string>
            <key>LSHandlerRank</key>
            <string>Alternate</string>
            <key>LSItemContentTypes</key>
            <array>
                <string>public.movie</string>
                <string>public.video</string>
                <string>public.avi</string>
                <string>com.apple.quicktime-movie</string>
                <string>public.mpeg-4</string>
            </array>
        </dict>
    </array>
</dict>
</plist>
PLIST

    if [ "$is_portable" = "true" ]; then
        cat << 'CFG' > "$target_app/Contents/MacOS/config.ini"
[General]
portable_mode = true
CFG
    fi
}

# ==============================================================================
# Package 1: Standard macOS Release (.dmg & .tar.gz containing VMP.app)
# ==============================================================================
PKG_STD="VMP-${VERSION}-macOS-${ARCH}"
DIR_STD="$ROOT_DIR/dist/${PKG_STD}"
rm -rf "$DIR_STD"
mkdir -p "$DIR_STD"

create_app_bundle "$DIR_STD/VMP.app" "false"
mkdir -p "$DIR_STD/bin"
cp -f "$ROOT_DIR/build/cli/vmp-cli" "$DIR_STD/bin/vmp-cli"
chmod +x "$DIR_STD/bin/vmp-cli"
cp -f "$ROOT_DIR/README.md" "$DIR_STD/"
cp -f "$ROOT_DIR/LICENSE" "$DIR_STD/"

cd "$ROOT_DIR/dist"
tar -czvf "${PKG_STD}.tar.gz" "${PKG_STD}"

# If hdiutil is available (on native macOS), generate standard drag-and-drop .dmg
if command -v hdiutil &> /dev/null; then
    DMG_DIR="$ROOT_DIR/dist/dmg_staging"
    rm -rf "$DMG_DIR"
    mkdir -p "$DMG_DIR"
    cp -R "$DIR_STD/VMP.app" "$DMG_DIR/"
    ln -s /Applications "$DMG_DIR/Applications"
    hdiutil create -volname "VMP" -srcfolder "$DMG_DIR" -ov -format UDZO "${PKG_STD}.dmg"
    rm -rf "$DMG_DIR"
    echo "=== Successfully created dist/${PKG_STD}.dmg ==="
fi
echo "=== Successfully created dist/${PKG_STD}.tar.gz ==="

# ==============================================================================
# Package 2: Portable macOS Release (Standalone direct-run .zip)
# ==============================================================================
PKG_PORTABLE="VMP-${VERSION}-macOS-Portable"
DIR_PORTABLE="$ROOT_DIR/dist/${PKG_PORTABLE}"
rm -rf "$DIR_PORTABLE"
mkdir -p "$DIR_PORTABLE"

create_app_bundle "$DIR_PORTABLE/VMP.app" "true"
mkdir -p "$DIR_PORTABLE/bin"
cp -f "$ROOT_DIR/build/cli/vmp-cli" "$DIR_PORTABLE/bin/vmp-cli"
chmod +x "$DIR_PORTABLE/bin/vmp-cli"
cp -f "$ROOT_DIR/README.md" "$DIR_PORTABLE/"
cp -f "$ROOT_DIR/LICENSE" "$DIR_PORTABLE/"

cd "$ROOT_DIR/dist"
if command -v zip &> /dev/null; then
    zip -r "${PKG_PORTABLE}.zip" "${PKG_PORTABLE}"
    echo "=== Successfully created dist/${PKG_PORTABLE}.zip ==="
else
    tar -czvf "${PKG_PORTABLE}.tar.gz" "${PKG_PORTABLE}"
    echo "=== Successfully created dist/${PKG_PORTABLE}.tar.gz ==="
fi

# ==============================================================================
# Package 3: Standalone macOS CLI Release
# ==============================================================================
PKG_CLI="vmp-cli-${VERSION}-macOS-${ARCH}"
DIR_CLI="$ROOT_DIR/dist/${PKG_CLI}"
rm -rf "$DIR_CLI"
mkdir -p "$DIR_CLI/bin"

cp -f "$ROOT_DIR/build/cli/vmp-cli" "$DIR_CLI/bin/vmp-cli"
chmod +x "$DIR_CLI/bin/vmp-cli"
if [ -f "$ROOT_DIR/cli/README.md" ]; then
    cp -f "$ROOT_DIR/cli/README.md" "$DIR_CLI/"
fi
cp -f "$ROOT_DIR/LICENSE" "$DIR_CLI/"

cd "$ROOT_DIR/dist"
tar -czvf "${PKG_CLI}.tar.gz" "${PKG_CLI}"
echo "=== Successfully created dist/${PKG_CLI}.tar.gz ==="
