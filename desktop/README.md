# VMP (Video Max Player) v0.0.5-beta - Desktop Application

Ultra-native, high-performance cross-platform desktop video player with hardware decoding (VA-API/NVDEC on Linux, Direct3D11/DXVA2/NVDEC on Windows, VideoToolbox on macOS), OpenGL HDR tone mapping, custom shaders, real-time telemetry, and VLC-style menu controls.

> ⚠️ **Important:** VMP is dedicated **strictly to video playback**. Opening image files is intentionally rejected to protect system image viewing associations.

---

## 🚀 Pre-compiled Binaries (Releases)

You do not need to build from source. Download pre-compiled packages from [GitHub Releases](https://github.com/hamzabellouch/vmp/releases):
- **Windows (Installer):** `VMP-v0.0.5-beta-Windows-Setup.exe`
- **Windows (Portable):** `VMP-v0.0.5-beta-Windows-Portable.exe`
- **Linux (Debian / Ubuntu / Kali / Mint Installer):** `VMP-v0.0.5-beta-Linux-x86_64.deb`
- **Linux (Universal Archive — Fedora, Arch & all):** `VMP-v0.0.5-beta-Linux-x86_64.tar.gz`
- **Linux (Portable Single-File):** `VMP-v0.0.5-beta-Linux-x86_64.AppImage`
- **macOS (Standard DMG):** `VMP-v0.0.5-beta-macOS-arm64.dmg`
- **macOS (Portable ZIP):** `VMP-v0.0.5-beta-macOS-Portable.zip`

---

## 🚀 Features

- **Cross-Platform:** Native execution on Linux and Windows 10/11 x64.
- **Video-Only Architecture:** Dedicated media pipeline engineered for high-bitrate 4K/8K video playback.
- **Hardware Acceleration:** Auto-detection of VA-API/NVDEC/Vulkan on Linux, and Direct3D11/DXVA2/NVDEC/QSV on Windows.
- **Hot-Toggle HW/CPU Engine:** Instantly switch between GPU hardware acceleration and multi-threaded AVX2 CPU decoder using `Shift+H`.
- **Custom Post-Processing Shaders:** Contrast-Adaptive Sharpening (CAS), Cinematic Warmth, Cool Night, Retro CRT, and HDR Tone Mapping (ACES Filmic).
- **Precision Audio Sync:** Microsecond-level clock synchronizer driven by SDL2.
- **Subtitles & Resumption:** Embedded subtitle selector, external `.srt`/`.vtt` drag & drop, and automatic playback position saving (`%APPDATA%\vmp` on Windows, `~/.config/vmp` on Linux).
- **Interactive UI & Menus:** VLC-style top menu bar (`Media`, `Audio`, `Video`, `Subtitle`, `Tools`, `View`, `Help`), native file/folder selection dialogs on Windows and Linux, right-click context menu, timeline hover thumbnails, volume wheel, and hotkey controls.

---

## 📦 Requirements & Dependencies

### Linux (Ubuntu / Debian / Kali / Linux Mint):
```bash
sudo apt update
sudo apt install -y build-essential cmake pkg-config \
                    libavcodec-dev libavformat-dev libswscale-dev \
                    libswresample-dev libavutil-dev \
                    libgl1-mesa-dev libglfw3-dev libsdl2-dev \
                    libfreetype-dev libfribidi-dev libva-dev libdbus-1-dev
```

### Windows (MSYS2 UCRT64):
```bash
pacman -S --needed git mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake \
                  mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-pkgconf \
                  mingw-w64-ucrt-x86_64-ffmpeg mingw-w64-ucrt-x86_64-sdl2 \
                  mingw-w64-ucrt-x86_64-glfw mingw-w64-ucrt-x86_64-freetype \
                  mingw-w64-ucrt-x86_64-fribidi
```

---

## 🛠️ Build Instructions

### On Linux:
```bash
cd desktop
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

Binaries generated:
- `build/VMP` (Desktop executable)
- `build/vmp` & `build/vmp_engine` (Aliases)
- `build/libvmp.so` (Shared library)

### On Windows (MSYS2):
```bash
cd desktop
cmake -B build -S . -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Binary generated:
- `build/VMP.exe` (Standalone Windows GUI player)
- `build/libvmp.so` (Shared library)

---

## 📥 Desktop Installation on Linux

### Method 1: Automated 1-Click Installer (Recommended)

```bash
./install.sh
```

**Actions performed automatically by `install.sh`:**
- Builds `vmp_engine` and `libvmp.so` in release mode.
- Installs the desktop launcher entry to `~/.local/share/applications/vmp.desktop`.
- Places a launcher shortcut directly onto your desktop (`~/Desktop/VMP.desktop`).
- Installs multi-resolution icons (16px to 512px and scalable SVG) into `~/.local/share/icons/hicolor/`.
- Associates video MIME types (`.mp4`, `.mkv`, `.webm`, `.avi`, `.mov`, etc.) with VMP.
- Protects default image viewers (e.g. eog, ristretto) from being overridden.
- Installs `vmp_cli` into `~/.local/bin/`.

---

### Method 2: Manual Installation

```bash
# 1. Install binary
mkdir -p ~/.local/bin
cp build/vmp_engine ~/.local/bin/vmp_engine
chmod +x ~/.local/bin/vmp_engine

# 2. Install desktop shortcut
mkdir -p ~/.local/share/applications
sed "s|Exec=vmp_engine|Exec=$HOME/.local/bin/vmp_engine|g" vmp.desktop > ~/.local/share/applications/vmp.desktop
chmod +x ~/.local/share/applications/vmp.desktop

# 3. Install icon
mkdir -p ~/.local/share/icons/hicolor/scalable/apps
cp assets/icons/vmp_app_icon.svg ~/.local/share/icons/hicolor/scalable/apps/vmp.svg

# 4. Update desktop database
update-desktop-database ~/.local/share/applications 2>/dev/null || true
gtk-update-icon-cache -f -t ~/.local/share/icons/hicolor 2>/dev/null || true
```

---

## 💻 Running the Desktop Player

```bash
# Launch empty player (ready for Drag & Drop)
./build/vmp_engine

# Open a video directly
./build/vmp_engine /path/to/video.mp4

# Launch and export playback session telemetry
./build/vmp_engine /path/to/video.mp4 --export-stats telemetry.json
```

---

## ⌨️ Keyboard & Mouse Shortcuts

| Key / Action | Function |
| :--- | :--- |
| **Space** / Left Click | Play / Pause video |
| **Left / Right** | Seek backward / forward 5 seconds |
| **Up / Down** | Volume up / down (+5% / -5%) |
| **M** | Mute / Unmute audio |
| **F** / **F11** | Toggle Fullscreen |
| **Shift + H** | **Toggle Hardware Acceleration (VA-API/NVDEC) vs Multi-Threaded AVX2 CPU** |
| **S** | Cycle Shader Filters (HDR, Sharpen, Warm, Cool, CRT, Off) |
| **T** | Toggle Telemetry Overlay (FPS, Bitrate, Jitter, HW Decoder) |
| **C** | Cycle Subtitle Tracks |
| **L** | Toggle Loop Playback |
| **Right Click** | Open VLC-Style Context Menu |
| **Top Bar** | Click Menus (Media, Audio, Video, Subtitles, Tools, View, Help) |
| **Mouse Wheel** | Adjust Volume |
| **Drag & Drop** | Drop video files or `.srt` subtitle files into window |
| **Q** / **Esc** | Quit player |

---

## 🔄 Updating VMP Desktop

When pulling updates or modifying source code, rebuild the binary so that the desktop launcher uses the latest build:

```bash
# Option 1: Re-run the automated installer
./install.sh

# Option 2: Rebuild desktop in-place
cmake --build build -j$(nproc)
```

---

## 🗑️ Uninstallation

```bash
rm -f ~/.local/share/applications/vmp.desktop
rm -f ~/Desktop/VMP.desktop
rm -f ~/.local/bin/vmp_engine
rm -f ~/.local/share/icons/hicolor/scalable/apps/vmp.svg
rm -f ~/.local/share/icons/hicolor/*/apps/vmp.png
```
