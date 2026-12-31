#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

VERSION="v0.0.5-beta"
DEB_VERSION="0.0.5~beta"
ARCH="x86_64"
DEB_ARCH="amd64"

echo "=== Building & Packaging VMP (${VERSION}) for Linux ==="
mkdir -p "$ROOT_DIR/build"
cmake -B "$ROOT_DIR/build" -S "$ROOT_DIR" -DCMAKE_BUILD_TYPE=Release
cmake --build "$ROOT_DIR/build" -j$(nproc)

mkdir -p "$ROOT_DIR/dist"

# Clean previous Linux release outputs to avoid stale artifacts
rm -f "$ROOT_DIR/dist/VMP-${VERSION}-Linux-x86_64.tar.gz" \
      "$ROOT_DIR/dist/VMP-${VERSION}-Linux-Portable.tar.gz" \
      "$ROOT_DIR/dist/VMP-${VERSION}-Linux-x86_64.deb" \
      "$ROOT_DIR/dist/VMP-${VERSION}-Linux-x86_64.AppImage"

# ==============================================================================
# Package 1: Universal Linux Archive (.tar.gz — Fedora, Arch, openSUSE & all)
# ==============================================================================
PKG_STD="VMP-${VERSION}-Linux-${ARCH}"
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
# Package 2: Debian/Ubuntu/Kali/Mint Installer (.deb)
# ==============================================================================
DEB_OUT="$ROOT_DIR/dist/VMP-${VERSION}-Linux-${ARCH}.deb"
DEB_ROOT="$ROOT_DIR/dist/.deb-staging"
rm -rf "$DEB_ROOT"
mkdir -p "$DEB_ROOT/DEBIAN" \
         "$DEB_ROOT/usr/bin" \
         "$DEB_ROOT/usr/share/vmp" \
         "$DEB_ROOT/usr/share/applications" \
         "$DEB_ROOT/usr/share/metainfo" \
         "$DEB_ROOT/usr/share/icons/hicolor/scalable/apps" \
         "$DEB_ROOT/usr/share/icons/hicolor/512x512/apps" \
         "$DEB_ROOT/usr/share/doc/vmp"

cp -f "$ROOT_DIR/build/desktop/VMP" "$DEB_ROOT/usr/bin/VMP"
cp -f "$ROOT_DIR/build/cli/vmp-cli" "$DEB_ROOT/usr/bin/vmp-cli"
chmod 0755 "$DEB_ROOT/usr/bin/VMP" "$DEB_ROOT/usr/bin/vmp-cli"
ln -sf VMP "$DEB_ROOT/usr/bin/vmp"
ln -sf vmp-cli "$DEB_ROOT/usr/bin/vmp_cli"

if [ -f "$ROOT_DIR/desktop/scripts/vmp_yt_resolve.py" ]; then
    cp -f "$ROOT_DIR/desktop/scripts/vmp_yt_resolve.py" "$DEB_ROOT/usr/share/vmp/vmp_yt_resolve.py"
    chmod 0755 "$DEB_ROOT/usr/share/vmp/vmp_yt_resolve.py"
fi

if [ -f "$ROOT_DIR/desktop/vmp.desktop" ]; then
    sed 's|Exec=VMP|Exec=/usr/bin/VMP|g' "$ROOT_DIR/desktop/vmp.desktop" > "$DEB_ROOT/usr/share/applications/vmp.desktop"
    chmod 0644 "$DEB_ROOT/usr/share/applications/vmp.desktop"
fi

if [ -f "$ROOT_DIR/desktop/com.hamzabellouch.vmp.metainfo.xml" ]; then
    cp -f "$ROOT_DIR/desktop/com.hamzabellouch.vmp.metainfo.xml" "$DEB_ROOT/usr/share/metainfo/com.hamzabellouch.vmp.metainfo.xml"
    chmod 0644 "$DEB_ROOT/usr/share/metainfo/com.hamzabellouch.vmp.metainfo.xml"
fi

if [ -f "$ROOT_DIR/desktop/assets/icons/vmp_app_icon.svg" ]; then
    cp -f "$ROOT_DIR/desktop/assets/icons/vmp_app_icon.svg" "$DEB_ROOT/usr/share/icons/hicolor/scalable/apps/vmp.svg"
    chmod 0644 "$DEB_ROOT/usr/share/icons/hicolor/scalable/apps/vmp.svg"
fi

if [ -f "$ROOT_DIR/desktop/assets/icons/vmp_app_icon.png" ]; then
    cp -f "$ROOT_DIR/desktop/assets/icons/vmp_app_icon.png" "$DEB_ROOT/usr/share/icons/hicolor/512x512/apps/vmp.png"
    chmod 0644 "$DEB_ROOT/usr/share/icons/hicolor/512x512/apps/vmp.png"
fi

cp -f "$ROOT_DIR/README.md" "$DEB_ROOT/usr/share/doc/vmp/README.md"
cp -f "$ROOT_DIR/LICENSE" "$DEB_ROOT/usr/share/doc/vmp/LICENSE"
chmod 0644 "$DEB_ROOT/usr/share/doc/vmp/README.md" "$DEB_ROOT/usr/share/doc/vmp/LICENSE"

# Compute exact runtime shared-library dependencies automatically via dpkg-shlibdeps
DEB_DEPS="libc6"
if command -v dpkg-shlibdeps &> /dev/null; then
    SHLIB_DIR="$ROOT_DIR/dist/.deb-shlibs"
    rm -rf "$SHLIB_DIR"
    mkdir -p "$SHLIB_DIR/debian"
    cat << 'SHLIBCTRL' > "$SHLIB_DIR/debian/control"
Source: vmp

Package: vmp
Architecture: amd64
Description: VMP (Video Max Player)
SHLIBCTRL
    SHLIB_OUT="$(cd "$SHLIB_DIR" && dpkg-shlibdeps -O --ignore-missing-info -e"$DEB_ROOT/usr/bin/VMP" -e"$DEB_ROOT/usr/bin/vmp-cli" 2>/dev/null || true)"
    COMPUTED_DEPS="$(echo "$SHLIB_OUT" | sed -n 's/^shlibs:Depends=//p')"
    if [ -n "$COMPUTED_DEPS" ]; then
        DEB_DEPS="$COMPUTED_DEPS"
    fi
    rm -rf "$SHLIB_DIR"
fi

INSTALLED_SIZE="$(du -sk "$DEB_ROOT/usr" | awk '{print $1}')"

cat << CONTROL > "$DEB_ROOT/DEBIAN/control"
Package: vmp
Version: ${DEB_VERSION}
Section: video
Priority: optional
Architecture: ${DEB_ARCH}
Installed-Size: ${INSTALLED_SIZE}
Depends: ${DEB_DEPS}
Maintainer: Hamza Bellouch <https://github.com/hamzabellouch/vmp>
Homepage: https://github.com/hamzabellouch/vmp
Description: Ultra-native cross-platform video player and benchmarking suite
 High-performance C++23 media engine for 4K/8K/16K video playback,
 hardware-accelerated decoding, OpenGL HDR tone mapping, and CLI telemetry.
CONTROL

cat << 'POSTINST' > "$DEB_ROOT/DEBIAN/postinst"
#!/bin/sh
set -e
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor || true
fi
exit 0
POSTINST

cat << 'POSTRM' > "$DEB_ROOT/DEBIAN/postrm"
#!/bin/sh
set -e
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor || true
fi
exit 0
POSTRM

chmod 0755 "$DEB_ROOT/DEBIAN/postinst" "$DEB_ROOT/DEBIAN/postrm"

dpkg-deb --build --root-owner-group "$DEB_ROOT" "$DEB_OUT"
rm -rf "$DEB_ROOT"
echo "=== Verifying .deb metadata ==="
dpkg-deb --info "$DEB_OUT"
echo "=== Successfully created dist/VMP-${VERSION}-Linux-${ARCH}.deb ==="

# ==============================================================================
# Package 3: Portable Single-File Linux AppImage (.AppImage — all distros)
# ==============================================================================
APPIMAGE_OUT="$ROOT_DIR/dist/VMP-${VERSION}-Linux-${ARCH}.AppImage"
APPDIR="$ROOT_DIR/dist/AppDir"
APPSTAGE="$ROOT_DIR/dist/.appimage-stage"
rm -rf "$APPDIR" "$APPSTAGE"
mkdir -p "$APPDIR/usr/bin/scripts" \
         "$APPDIR/usr/share/metainfo" \
         "$APPDIR/usr/share/icons/hicolor/scalable/apps" \
         "$APPSTAGE"

cp -f "$ROOT_DIR/build/cli/vmp-cli" "$APPDIR/usr/bin/vmp-cli"
chmod 0755 "$APPDIR/usr/bin/vmp-cli"

if [ -f "$ROOT_DIR/desktop/scripts/vmp_yt_resolve.py" ]; then
    cp -f "$ROOT_DIR/desktop/scripts/vmp_yt_resolve.py" "$APPDIR/usr/bin/scripts/vmp_yt_resolve.py"
    chmod 0755 "$APPDIR/usr/bin/scripts/vmp_yt_resolve.py"
fi

if [ -f "$ROOT_DIR/desktop/assets/icons/vmp_app_icon.svg" ]; then
    cp -f "$ROOT_DIR/desktop/assets/icons/vmp_app_icon.svg" "$APPDIR/usr/share/icons/hicolor/scalable/apps/vmp.svg"
fi

if [ -f "$ROOT_DIR/desktop/com.hamzabellouch.vmp.metainfo.xml" ]; then
    cp -f "$ROOT_DIR/desktop/com.hamzabellouch.vmp.metainfo.xml" "$APPDIR/usr/share/metainfo/com.hamzabellouch.vmp.metainfo.xml"
fi

# Rename icon to match Icon=vmp in vmp.desktop for linuxdeploy
cp -f "$ROOT_DIR/desktop/assets/icons/vmp_app_icon.png" "$APPSTAGE/vmp.png"
cp -f "$ROOT_DIR/desktop/vmp.desktop" "$APPSTAGE/vmp.desktop"

LINUXDEPLOY="$ROOT_DIR/dist/.linuxdeploy-x86_64.AppImage"
if [ ! -f "$LINUXDEPLOY" ]; then
    echo "=== Downloading linuxdeploy (1-alpha-20251107-1) ==="
    curl -fsSL "https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage" -o "$LINUXDEPLOY"
    chmod +x "$LINUXDEPLOY"
fi

echo "=== Building AppImage via linuxdeploy ==="
export ARCH=x86_64
export APPIMAGE_EXTRACT_AND_RUN=1
export NO_STRIP=1
export LDAI_OUTPUT="$APPIMAGE_OUT"

"$LINUXDEPLOY" \
    --appdir "$APPDIR" \
    --executable "$ROOT_DIR/build/desktop/VMP" \
    --desktop-file "$APPSTAGE/vmp.desktop" \
    --icon-file "$APPSTAGE/vmp.png" \
    --output appimage

chmod +x "$APPIMAGE_OUT"
rm -rf "$APPDIR" "$APPSTAGE" "$LINUXDEPLOY"

echo "=== Smoke-testing AppImage (--version) ==="
APPIMAGE_EXTRACT_AND_RUN=1 "$APPIMAGE_OUT" --version
echo "=== Successfully created dist/VMP-${VERSION}-Linux-${ARCH}.AppImage ==="
