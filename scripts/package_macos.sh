#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

echo "=== Building & Packaging VMP for macOS ==="
mkdir -p "$ROOT_DIR/build"
cmake -B "$ROOT_DIR/build" -S "$ROOT_DIR" -DCMAKE_BUILD_TYPE=Release
cmake --build "$ROOT_DIR/build" -j$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)

mkdir -p "$ROOT_DIR/dist"

VERSION="v0.1.2-beta"
PKG_VERSION="0.1.2"
ARCH="$(uname -m)"

APP_ICON_ICNS="$ROOT_DIR/dist/.AppIcon.icns"
rm -f "$APP_ICON_ICNS"
ICON_PNG="$ROOT_DIR/desktop/assets/icons/vmp_app_icon.png"
if [ -f "$ICON_PNG" ] && command -v sips &> /dev/null && command -v iconutil &> /dev/null; then
    ICONSET="$ROOT_DIR/dist/.AppIcon.iconset"
    rm -rf "$ICONSET"
    mkdir -p "$ICONSET"
    sips -z 16 16     "$ICON_PNG" --out "$ICONSET/icon_16x16.png"      >/dev/null
    sips -z 32 32     "$ICON_PNG" --out "$ICONSET/icon_16x16@2x.png"   >/dev/null
    sips -z 32 32     "$ICON_PNG" --out "$ICONSET/icon_32x32.png"      >/dev/null
    sips -z 64 64     "$ICON_PNG" --out "$ICONSET/icon_32x32@2x.png"   >/dev/null
    sips -z 128 128   "$ICON_PNG" --out "$ICONSET/icon_128x128.png"    >/dev/null
    sips -z 256 256   "$ICON_PNG" --out "$ICONSET/icon_128x128@2x.png" >/dev/null
    sips -z 256 256   "$ICON_PNG" --out "$ICONSET/icon_256x256.png"    >/dev/null
    sips -z 512 512   "$ICON_PNG" --out "$ICONSET/icon_256x256@2x.png" >/dev/null
    sips -z 512 512   "$ICON_PNG" --out "$ICONSET/icon_512x512.png"    >/dev/null
    sips -z 1024 1024 "$ICON_PNG" --out "$ICONSET/icon_512x512@2x.png" >/dev/null
    iconutil -c icns "$ICONSET" -o "$APP_ICON_ICNS"
    rm -rf "$ICONSET"
fi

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

    if [ -f "$APP_ICON_ICNS" ]; then
        cp -f "$APP_ICON_ICNS" "$target_app/Contents/Resources/AppIcon.icns"
    fi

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
    <string>0.1.2</string>
    <key>CFBundleVersion</key>
    <string>0.1.2</string>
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

    if command -v codesign &> /dev/null; then
        codesign --force --deep --sign - "$target_app"
    fi
}

# ==============================================================================
# Package 1: Portable macOS Release (.dmg containing portable VMP.app)
# ==============================================================================
PKG_PORTABLE="VMP-${VERSION}-macOS-Portable"
PKG_SETUP="VMP-${VERSION}-macOS-Setup"

cd "$ROOT_DIR/dist"
rm -rf "${PKG_PORTABLE}" "VMP-${VERSION}-macOS-${ARCH}" "$ROOT_DIR/dist/.pkg-staging"
rm -f "VMP-${VERSION}-macOS-${ARCH}.tar.gz" \
      "VMP-${VERSION}-macOS-${ARCH}.dmg" \
      "${PKG_PORTABLE}.tar.gz" \
      "${PKG_PORTABLE}.zip" \
      "${PKG_PORTABLE}.dmg" \
      "${PKG_SETUP}.pkg"

# Generate portable drag-and-drop .dmg on macOS
if command -v hdiutil &> /dev/null; then
    DMG_DIR="$ROOT_DIR/dist/dmg_staging"
    rm -rf "$DMG_DIR"
    mkdir -p "$DMG_DIR"
    create_app_bundle "$DMG_DIR/VMP.app" "true"
    ln -s /Applications "$DMG_DIR/Applications"
    hdiutil create -volname "VMP" -srcfolder "$DMG_DIR" -ov -format UDZO "${PKG_PORTABLE}.dmg"
    rm -rf "$DMG_DIR"
    echo "=== Successfully created dist/${PKG_PORTABLE}.dmg ==="
else
    echo "ERROR: hdiutil not found; .dmg can only be generated on macOS." >&2
    exit 1
fi

# ==============================================================================
# Package 2: Setup macOS Installer (.pkg installing VMP.app to /Applications)
# ==============================================================================
if command -v pkgbuild &> /dev/null; then
    PKG_STAGE="$ROOT_DIR/dist/.pkg-staging"
    PKG_ROOT="$PKG_STAGE/root"
    rm -rf "$PKG_STAGE"
    mkdir -p "$PKG_ROOT"

    create_app_bundle "$PKG_ROOT/VMP.app" "false"

    # Disable bundle relocation so VMP.app always installs to /Applications
    cat << 'PLIST' > "$PKG_STAGE/component.plist"
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<array>
    <dict>
        <key>BundleHasStrictIdentifier</key>
        <true/>
        <key>BundleIsRelocatable</key>
        <false/>
        <key>BundleIsVersionChecked</key>
        <true/>
        <key>BundleOverwriteAction</key>
        <string>upgrade</string>
        <key>RootRelativeBundlePath</key>
        <string>VMP.app</string>
    </dict>
</array>
</plist>
PLIST

    pkgbuild \
        --root "$PKG_ROOT" \
        --component-plist "$PKG_STAGE/component.plist" \
        --identifier "com.hamzabellouch.vmp" \
        --version "${PKG_VERSION}" \
        --install-location "/Applications" \
        "$ROOT_DIR/dist/${PKG_SETUP}.pkg"

    rm -rf "$PKG_STAGE" "$APP_ICON_ICNS"
    echo "=== Successfully created dist/${PKG_SETUP}.pkg ==="
else
    rm -f "$APP_ICON_ICNS"
    echo "ERROR: pkgbuild not found; .pkg can only be generated on macOS." >&2
    exit 1
fi
