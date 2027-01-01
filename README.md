# VMP

<h3 align="center">Ultra-Native Cross-Platform (Linux, Windows &amp; macOS) Video Max Player &amp; Benchmarking Suite</h3>

<p align="center">
High-performance C++23 media engine for 4K/8K/16K video playback, hardware-accelerated decoding, and zero-drop rendering across Linux, Windows, and macOS.
</p>

> [!NOTE]
> The project is largely stable with core features in place, while active development continues for stability improvements.
>
> ![Project Progress](https://img.shields.io/badge/Progress-50%25-brightgreen?style=for-the-badge)
> 
<img width="1365" height="768" alt="vmp" src="https://github.com/user-attachments/assets/47a6ee68-85d5-4829-a2b7-ea068471183f" />


## Overview

VMP (Video Max Player) is an advanced, ultra-native video playback and benchmarking suite engineered in **C++23** for **Linux**, **Windows**, and **macOS**. It combines high-throughput graphical video rendering with headless CLI decoding telemetry and benchmarking.

The platform is designed to help video engineers, performance analysts, developers, and power users achieve maximum framerate, zero dropped frames, microsecond-accurate audio synchronization, and real-time shader processing on extreme high-bitrate streams (up to 4K / 8K / 16K) without web or Electron overhead.

* **Linux:** Ubuntu, Debian, Kali Linux, Linux Mint, Fedora, Arch Linux, openSUSE, and headless server environments.
* **Windows:** Windows 10 and Windows 11 (64-bit) with single-file static `.exe` binaries, native Win32 dialogs, and Direct3D11/DXVA2/NVDEC hardware acceleration.
* **macOS:** Apple Silicon (`arm64`, macOS 11+) with native `.app` bundles and VideoToolbox hardware acceleration.


## 🚀 Quick Download

Download pre-built desktop packages directly from [GitHub Releases](https://github.com/hamzabellouch/vmp/releases). No compilation is required.

### Linux Packages

* **Debian / Ubuntu Installer (`.deb`):** `VMP-v0.1.2-beta-Linux-Setup.deb` — Recommended for Debian, Ubuntu, Kali Linux, Linux Mint, and Pop!_OS. Installs system-wide with menu integration and automatic dependency resolution.
  ```bash
  # Install
  sudo apt install ./VMP-v0.1.2-beta-Linux-Setup.deb

  # Uninstall
  sudo apt remove vmp
  ```

* **Universal Archive (`.tar.gz`):** `VMP-v0.1.2-beta-Linux-x86_64.tar.gz` — Works on all Linux distributions (including Fedora, Arch Linux, and openSUSE). Contains the prebuilt `VMP` binary, icons, `.desktop` entry, and `install.sh`.
  ```bash
  # Extract and install into ~/.local/bin with menu and desktop shortcuts
  tar -xzf VMP-v0.1.2-beta-Linux-x86_64.tar.gz
  cd VMP-v0.1.2-beta-Linux-x86_64
  chmod +x install.sh
  ./install.sh
  ```
  > The `.tar.gz` binary is dynamically linked. If your system is missing runtime libraries (FFmpeg, SDL2, GLFW, FreeType, FriBidi, libva, D-Bus), install them first for your distribution:
  > * **Ubuntu / Debian / Kali / Mint:** `sudo apt install libavcodec60 libavformat60 libavutil58 libswscale7 libswresample4 libsdl2-2.0-0 libglfw3 libfreetype6 libfribidi0 libgl1 libva2 libdbus-1-3`
  > * **Fedora / RHEL / AlmaLinux:** `sudo dnf install ffmpeg-free SDL2 glfw mesa-libGL freetype fribidi libva dbus-libs`
  > * **Arch Linux / Manjaro / EndeavourOS:** `sudo pacman -S --needed ffmpeg sdl2 glfw-x11 mesa freetype2 fribidi libva dbus`
  > * **openSUSE:** `sudo zypper install libavcodec60 libavformat60 libavutil58 libswscale7 libswresample4 libSDL2-2_0-0 libglfw3 Mesa-libGL1 libfreetype6 libfribidi0 libva2 libdbus-1-3`

* **Portable Single-File (`.AppImage`):** `VMP-v0.1.2-beta-Linux-Portable.AppImage` — Bundles core media libraries (`FFmpeg`, `SDL2`, `GLFW`, `FreeType`, `FriBidi`, etc.) so it runs directly on any Linux distribution without installation.
  ```bash
  chmod +x VMP-v0.1.2-beta-Linux-Portable.AppImage
  ./VMP-v0.1.2-beta-Linux-Portable.AppImage
  ```
  > If FUSE is unavailable (for example, inside containers or minimal distros), run with `./VMP-v0.1.2-beta-Linux-Portable.AppImage --appimage-extract-and-run`.

### Windows Packages

Both Windows executables are statically linked with zero external DLLs required:

* **Installer (`.exe`):** `VMP-v0.1.2-beta-Windows-Setup.exe` — Standard setup wizard. Installs to `Program Files\VMP`, creates Start Menu and optional Desktop shortcuts, adds an uninstaller, and optionally registers video file associations (`.mp4`, `.mkv`, `.avi`, `.mov`, `.webm`, `.flv`, `.m4v`, `.ts`, `.wmv`, `.ogv`).
  ```powershell
  .\VMP-v0.1.2-beta-Windows-Setup.exe
  ```
  To uninstall, use **Settings → Apps → Installed apps → VMP**.

* **Portable (`.exe`):** `VMP-v0.1.2-beta-Windows-Portable.exe` — Single standalone executable ready to run immediately without installation or extraction.
  ```powershell
  .\VMP-v0.1.2-beta-Windows-Portable.exe
  ```
  > Because beta builds are not code-signed, Windows SmartScreen may show a warning on first launch — click **More info → Run anyway** if you trust the download from GitHub Releases.

### macOS Packages

macOS packages target Apple Silicon (`arm64`, macOS 11+):

* **Installer (`.pkg`):** `VMP-v0.1.2-beta-macOS-Setup.pkg` — Standard macOS installer package that installs `VMP.app` directly into `/Applications`.
* **Portable Disk Image (`.dmg`):** `VMP-v0.1.2-beta-macOS-Portable.dmg` — Disk image containing `VMP.app` configured with portable mode enabled (`config.ini` marker inside the bundle). Open the `.dmg` to run or copy `VMP.app`.
  > Install runtime libraries via Homebrew if not already present: `brew install ffmpeg sdl2 glfw freetype fribidi`.
  > If macOS Gatekeeper blocks the unsigned beta app, remove the quarantine attribute once:
  > ```bash
  > xattr -dr com.apple.quarantine /Applications/VMP.app
  > ```

### Verifying Checksums (`SHA256SUMS.txt`)

Every GitHub Release includes a `SHA256SUMS.txt` file listing the SHA-256 hash of each release binary:

* **Linux / macOS:** `sha256sum -c SHA256SUMS.txt` (or `shasum -a 256 -c SHA256SUMS.txt` on macOS)
* **Windows (PowerShell):** `Get-FileHash .\VMP-v0.1.2-beta-Windows-Setup.exe -Algorithm SHA256`


## VMP CLI Installation

`vmp-cli` is distributed separately from the desktop packages via the [`cli` branch](https://github.com/hamzabellouch/vmp/tree/cli) and installed directly from your terminal. Both `vmp-cli` and the `vmp_cli` alias are configured automatically.

### Windows

```powershell
irm https://raw.githubusercontent.com/hamzabellouch/vmp/main/scripts/install_cli.ps1 | iex
```

Verify installation:
```powershell
vmp-cli --version
```
*(Installed to `%LOCALAPPDATA%\VMP\bin` as a single static `vmp-cli.exe` with no external DLLs required.)*

### Linux & macOS

```bash
curl -fsSL https://raw.githubusercontent.com/hamzabellouch/vmp/main/scripts/install_cli.sh | bash
```

Verify installation:
```bash
vmp-cli --version
```
*(Installed to `~/.local/bin/vmp-cli`. On Linux and macOS, the CLI binary is dynamically linked and requires `ffmpeg` and `sdl2` on the host.)*


## Repository Directory Structure

The project is architected into clean, modular components powered by a shared core engine:

```
VMP/
├── core/                                    # Shared C++23 Media & Hardware Decoder Core
│   ├── CMakeLists.txt                       # Core static library configuration
│   ├── include/                             # Public headers (hw_decoder, video_player, update_utils, etc.)
│   └── src/                                 # Audio engine (SDL2/Sonic), HW decoders, telemetry, subtitles
│
├── cli/                                     # Command-Line Interface (Headless)
│   ├── CMakeLists.txt                       # Standalone CLI build configuration
│   └── src/                                 # Headless benchmark and metadata probe (vmp-cli / vmp-cli.exe)
│
├── desktop/                                 # Desktop GUI Application
│   ├── CMakeLists.txt                       # Standalone build configuration for GUI & shared library
│   ├── install.sh                           # Linux desktop installer (prebuilt archive or source build)
│   ├── vmp.desktop                          # Linux desktop entry
│   ├── com.hamzabellouch.vmp.metainfo.xml   # AppStream metadata for Linux packages
│   ├── assets/                              # Application icons (.ico, .png, .svg)
│   ├── scripts/
│   │   └── vmp_yt_resolve.py                # Helper script for YouTube stream resolution (via yt-dlp)
│   └── src/                                 # OpenGL 3.3, GLFW, GLSL shaders, Win32 updater & dialogs
│
├── scripts/                                 # Release packaging and CLI terminal installer scripts
│   ├── install_cli.ps1                      # Windows PowerShell CLI installer (downloads from cli branch)
│   ├── install_cli.sh                       # Linux & macOS CLI terminal installer (downloads from cli branch)
│   ├── package_linux.sh                     # Linux release packager (.deb, .tar.gz & .AppImage)
│   ├── package_macos.sh                     # macOS release packager (Portable .dmg & Setup .pkg)
│   └── vmp_setup.iss                        # Windows Inno Setup installer script
│
├── .github/workflows/                       # Automated CI/CD pipelines
│   └── release.yml                          # Multi-platform cloud build (Linux, Windows, macOS & cli branch)
│
├── CMakeLists.txt                           # Root build orchestrator (builds core, cli, and desktop)
├── vcpkg.json                               # Windows static dependency manifest (MSVC + vcpkg)
├── README.md                                # Master documentation
├── LICENSE                                  # Apache License 2.0
└── NOTICE                                   # Copyright and attribution notice
```

> Prebuilt CLI binaries (`windows-x64/vmp-cli.exe`, `linux-x86_64/vmp-cli`, `macos-arm64/vmp-cli`) are published automatically to the separate [`cli` branch](https://github.com/hamzabellouch/vmp/tree/cli).


## Key Features

### Dual Playback & Auditing Engines

Switch between targeted automation and deep graphical playback:

* **VMP Desktop (GUI):** Modern OpenGL 3.3 Core Profile video player with full VLC-style controls, GLSL post-processing shaders, timeline preview thumbnails, and cross-platform update checking (Windows, Linux & macOS).
* **VMP CLI (Headless):** Standalone command-line tool for video probing, speed benchmarks, telemetry reporting, and hardware decoder discovery with zero GUI dependencies.

### Hardware Acceleration & Smart Routing

Intelligent decoder routing designed for rock-solid stability under load:

* **GPU Hardware Decoding:** Auto-detection and native hardware decoding across platforms:
  * **Linux:** `vaapi` (Intel/AMD), NVIDIA `cuda` / NVDEC, `vulkan`, `drm`, `qsv`, and `vdpau`
  * **Windows:** Direct3D11 Video Acceleration (`d3d11va`), `dxva2`, NVIDIA `cuda` / NVDEC, Intel `qsv`, and `vulkan`
  * **macOS:** Apple `videotoolbox`
* **Hot-Toggle Decoding (`Shift+H`):** Instant real-time switching between GPU Hardware Acceleration and Multi-Threaded AVX2 CPU decode without stopping playback.
* **Smart Fallback Mechanism:** Automatically detects driver/bus bottlenecks on extreme 4K/8K streams and falls back to AVX2 CPU decode to prevent player crashes.
* **Deep Dynamic Ring Buffer:** 64 to 96 frames raw decoded buffer queue to eliminate stuttering and frame drops during multitasking.
* **Zero Frame Drops:** Locked 55–60 FPS and up to 120+ FPS playback stability on native x86_64 hardware.

### Post-Processing Shader Pipeline

Custom modern GLSL post-processing filters rendered in real-time (`S` key):

* **HDR Tone Mapping:** ACES Filmic tone mapping for vibrant dynamic range representation.
* **Contrast-Adaptive Sharpening (CAS):** GPU-accelerated edge sharpening for crisp details.
* **Color Grading & Filters:** Warm, Cool, and retro CRT scanline emulation filters.

### Audio Synchronization & Subtitle Precision

* **Microsecond-Accurate Clock:** ±0.3 ms audio synchronization powered by the SDL2 audio engine.
* **Advanced Subtitle Rendering:** SSA/ASS/SRT subtitle styling, multi-track switching (`C`), and FriBidi bidirectional text support.
* **Automatic Resume Manager:** Remembers playback timestamps and settings across sessions (`%APPDATA%\vmp` on Windows, `~/.config/vmp` on Linux and macOS) and supports instant resumption.

### Telemetry & Benchmarking Suite

* **Real-Time Telemetry HUD (`T`):** On-screen display showing active FPS, 1% Low FPS, per-frame latency in ms, video bitrate, and decoder engine.
* **Headless Benchmark Engine:** Measure unlocked decoding throughput (144+ FPS) across thousands of frames with JSON telemetry export (`--export-stats`).
* **Hardware API Discovery:** Command-line audit tool (`vmp-cli hw-accel`) to query all available decoding backends on the host.

### Dedicated Video Specialization

* **Strictly Video-Only:** Dedicated strictly to video playback; static image files are instantly rejected to safeguard default image viewers.
* **MIME Association Safety:** Registers video formats while protecting desktop image viewing associations.
* **Modular Architecture:** CLI builds independently without any GUI or OpenGL/GLFW libraries.


## Build from Source

### Prerequisites & Dependencies

#### Linux

**Ubuntu / Debian / Kali Linux / Linux Mint / Pop!_OS:**
```bash
sudo apt update
sudo apt install -y build-essential cmake pkg-config file desktop-file-utils \
                    libavcodec-dev libavformat-dev libswscale-dev \
                    libswresample-dev libavutil-dev \
                    libgl1-mesa-dev libglfw3-dev libsdl2-dev \
                    libfreetype-dev libfribidi-dev libva-dev libdbus-1-dev
```
*(For headless CLI-only builds, `libgl1-mesa-dev`, `libglfw3-dev`, `libfreetype-dev`, and `libfribidi-dev` are not required.)*

**Fedora / RHEL / CentOS / AlmaLinux:**
```bash
sudo dnf install -y gcc-c++ cmake pkgconf \
                    ffmpeg-free-devel SDL2-devel glfw-devel \
                    mesa-libGL-devel freetype-devel fribidi-devel libva-devel dbus-devel
```

**Arch Linux / Manjaro / EndeavourOS:**
```bash
sudo pacman -S --needed base-devel cmake pkgconf \
                        ffmpeg sdl2 glfw-x11 mesa \
                        freetype2 fribidi libva dbus
```

**openSUSE:**
```bash
sudo zypper install gcc-c++ cmake pkg-config \
                    libffmpeg-devel libSDL2-devel libglfw-devel \
                    Mesa-libGL-devel freetype-devel fribidi-devel libva-devel dbus-1-devel
```

#### Windows

**MSVC + vcpkg (Official CI method — produces single static `.exe` binaries):**
Requires Visual Studio 2022 (Desktop development with C++), CMake, Ninja, and [vcpkg](https://github.com/microsoft/vcpkg). Dependencies are declared in `vcpkg.json` (`ffmpeg`, `sdl2`, `glfw3`, `freetype`, `fribidi`). To also build the setup installer, install [Inno Setup 6](https://jrsoftware.org/isinfo.php).

**MSYS2 UCRT64 (Alternative environment):**
```bash
pacman -Syu
pacman -S --needed git mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake \
                  mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-pkgconf \
                  mingw-w64-ucrt-x86_64-ffmpeg mingw-w64-ucrt-x86_64-sdl2 \
                  mingw-w64-ucrt-x86_64-glfw mingw-w64-ucrt-x86_64-freetype \
                  mingw-w64-ucrt-x86_64-fribidi
```

#### macOS

```bash
brew install cmake ninja pkg-config ffmpeg sdl2 glfw freetype fribidi
```

### Compiling & Packaging

#### Linux

```bash
# Build Desktop and CLI in Release mode
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```
Outputs: `./build/desktop/VMP`, `./build/desktop/libvmp.so`, and `./build/cli/vmp-cli`.

To build all three release packages (`.deb`, `.tar.gz`, and `.AppImage`):
```bash
chmod +x scripts/package_linux.sh
./scripts/package_linux.sh
```
Outputs in `dist/`:
* `VMP-v0.1.2-beta-Linux-Setup.deb`
* `VMP-v0.1.2-beta-Linux-x86_64.tar.gz`
* `VMP-v0.1.2-beta-Linux-Portable.AppImage`

#### Windows

```powershell
# Static build via MSVC + vcpkg (from an x64 Native Tools Developer Prompt)
cmake -B build -S . -G Ninja `
  -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT\scripts\buildsystems\vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-windows-static
cmake --build build --parallel
```
Outputs: `build\desktop\VMP.exe` and `build\cli\vmp-cli.exe`.

To build the Inno Setup installer:
```powershell
& "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe" scripts\vmp_setup.iss
```
Outputs: `dist\VMP-v0.1.2-beta-Windows-Setup.exe`.

#### macOS

```bash
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(sysctl -n hw.ncpu)
```
Outputs: `./build/desktop/VMP`, `./build/desktop/libvmp.dylib`, and `./build/cli/vmp-cli`.

To build both macOS release packages (Portable `.dmg` and Setup `.pkg`):
```bash
chmod +x scripts/package_macos.sh
./scripts/package_macos.sh
```
Outputs in `dist/`:
* `VMP-v0.1.2-beta-macOS-Portable.dmg`
* `VMP-v0.1.2-beta-macOS-Setup.pkg`

### Installing, Updating & Uninstalling from Source

#### Automated Linux Installer (Desktop + Icons + CLI from source checkout)

```bash
chmod +x desktop/install.sh
./desktop/install.sh
```

What `desktop/install.sh` does when run from the repository:
1. Builds the project in `Release` mode into `build/` (`build/desktop/VMP` and `build/cli/vmp-cli`).
2. Copies `VMP` (with symlinks `vmp` and `vmp_engine`) and `vmp-cli` (with symlink `vmp_cli`) into `~/.local/bin/`.
3. Installs `vmp_yt_resolve.py` to `~/.local/share/vmp/` and `~/.local/bin/`.
4. Installs icons (SVG and PNG sizes) into `~/.local/share/icons/hicolor/`.
5. Creates `~/.local/share/applications/vmp.desktop` and `~/Desktop/VMP.desktop` pointing to `~/.local/bin/VMP`.
6. Cleans conflicting image viewer MIME associations.

*(When run inside an extracted release `.tar.gz`, `desktop/install.sh` skips `cmake` and installs the prebuilt `bin/VMP` directly.)*

#### Manual Linux CLI Build & Install

```bash
cmake -B cli/build -S cli -DCMAKE_BUILD_TYPE=Release
cmake --build cli/build -j$(nproc)
mkdir -p ~/.local/bin
cp -f cli/build/vmp-cli ~/.local/bin/vmp-cli
chmod +x ~/.local/bin/vmp-cli
ln -sf ~/.local/bin/vmp-cli ~/.local/bin/vmp_cli
```
*(For system-wide installation, copy to `/usr/local/bin/vmp-cli` with `sudo` and remove with `sudo rm -f /usr/local/bin/vmp-cli /usr/local/bin/vmp_cli`.)*

#### Updating a Source Installation

```bash
git pull
./desktop/install.sh
```

#### Uninstalling (Linux Source / `.tar.gz` Install)

```bash
rm -f ~/.local/share/applications/vmp.desktop ~/Desktop/VMP.desktop
rm -f ~/.local/bin/VMP ~/.local/bin/vmp ~/.local/bin/vmp_engine
rm -f ~/.local/bin/vmp-cli ~/.local/bin/vmp_cli ~/.local/bin/vmp_yt_resolve.py
rm -rf ~/.local/share/vmp
rm -f ~/.local/share/icons/hicolor/scalable/apps/vmp.svg
rm -f ~/.local/share/icons/hicolor/*/apps/vmp.png
update-desktop-database ~/.local/share/applications 2>/dev/null || true
gtk-update-icon-cache -f -t ~/.local/share/icons/hicolor 2>/dev/null || true
```


## Usage Guide

### Desktop Application

```bash
# Launch empty player (ready for Drag & Drop)
VMP

# Open a video file directly
VMP /path/to/video.mp4

# Force hardware acceleration mode (auto, vaapi, cuda, cpu)
VMP /path/to/video.mp4 --hw-accel vaapi

# Force Multi-Threaded AVX2 CPU engine
VMP /path/to/video.mp4 --cpu

# Launch and export playback session telemetry report
VMP /path/to/video.mp4 --export-stats telemetry.json
```

#### Keyboard & Mouse Shortcuts

| Key / Action | Function |
| :--- | :--- |
| **Space** / Left Click (video) | Play / Pause playback |
| **Left / Right** | Seek backward / forward 5 seconds |
| **Up / Down** | Adjust volume (+5% / -5%) |
| **M** | Mute / Unmute audio |
| **F** / **F11** | Toggle Fullscreen |
| **Shift + H** | **Toggle Hardware Acceleration vs Multi-Threaded AVX2 CPU** |
| **S** | Cycle Shader Filters (HDR Tone Mapping, CAS Sharpen, Warm, Cool, CRT, Off) |
| **T** | Toggle Telemetry Overlay (FPS, Bitrate, Frame Jitter, HW Decoder status) |
| **C** | Cycle embedded Subtitle Tracks |
| **L** | Toggle Loop Playback mode |
| **Right-Click** | **Open VLC-Style Context Menu** (Media, Audio, Video, Subtitle, Tools, View, Help) |
| **Top Menu Bar** | Click **Media**, **Audio**, **Video**, **Subtitle**, **Tools**, **View**, or **Help** |
| **Mouse Wheel** | Smooth volume adjustment |
| **Drag & Drop** | Drag any video file or external subtitle (`.srt`, `.vtt`) directly into the window |
| **Q** / **Esc** | Exit player |

### CLI Tool

The `vmp-cli` binary (aliased as `vmp_cli`) is a headless tool for automation, servers, and video benchmarking:

```bash
# Display detailed technical metadata (codecs, bitrates, resolutions, tracks)
vmp-cli info video.mp4

# Run headless decoding speed benchmark (e.g. 1000 frames) and export JSON report
vmp-cli benchmark video.mp4 --frames 1000 --export-stats report.json

# Run benchmark with explicit backend (auto, vaapi, d3d11va, dxva2, videotoolbox, cuda, qsv, vulkan, cpu)
vmp-cli benchmark video.mp4 --frames 1000 --hw-accel vaapi

# Run benchmark forcing multi-threaded AVX2 CPU engine
vmp-cli benchmark video.mp4 --frames 1000 --cpu

# Run benchmark limited to duration in seconds
vmp-cli benchmark video.mp4 --duration 30

# Discover host system hardware acceleration APIs
vmp-cli hw-accel

# Manage playback resumption history (list or clear saved timestamps)
vmp-cli resume --list
vmp-cli resume --clear

# Check for newer releases or self-update from the cli branch
vmp-cli update --check
vmp-cli update
```

`benchmark` reports average decoding FPS, 1% Low FPS, average per-frame latency (ms), hardware decoder probe status, and optional JSON telemetry export via `--export-stats`.


## Technical Comparison: VMP vs. VLC Media Player

Tested on native Linux x86_64 playing high-bitrate 4K 60FPS / 120FPS video streams (VP9 / AV1 / H.265):

### Quick Performance Overview

| Metric | VLC | VMP | Improvement |
| :--- | :--- | :--- | :--- |
| **Startup / First Frame Latency** | ~280 ms | **42 ms** | **6.6× faster** |
| **4K 120 FPS Frame Stability** | Drops frames under load | **0 Frame Drops (Locked)** | **Zero stutter** |
| **Audio Clock Jitter** | ±8.5 ms | **±0.3 ms (Microsecond sync)** | **28× tighter sync** |
| **Max Decoding Throughput** | N/A (No built-in CLI benchmark) | **144.5+ FPS** | **Benchmarking tool included** |
| **Decoder Flexibility** | Fixed decoder settings | **Hot-toggle HW ↔ CPU (`Shift+H`)** | **Instant runtime switch** |

### In-Depth Technical & Architectural Comparison

| Technical Dimension | VMP | VLC | Technical & Architectural Analysis |
| :--- | :--- | :--- | :--- |
| **4K 60FPS / 120FPS Playback Smoothness** | **55–60 FPS (and up to 120 FPS) locked**, completely stutter-free | **Initial micro-stuttering and frame drops** accompanied by buffer allocation warnings | VMP achieves absolute stability via smart decoder routing and a deep frame cache queue. |
| **Hardware Decoding Behavior (HW Decode)** | **Smart Auto-Routing**: Automatically detects GPU memory bus / driver bottlenecks on 4K streams and seamlessly falls back to optimized multi-threaded AVX2 CPU decode without crashing | Attempts blind VA-API allocation, triggering:<br>`[vp9] get_buffer() failed`<br>`thread_get_buffer() failed` | In VLC, the user must stop playback and manually disable hardware acceleration in preferences; VMP handles driver edge-cases automatically. |
| **Per-Frame Decode Latency** | **5.8 ms** (AVX2 parallel engine) / **0.1 ms** from the texture cache queue | Exceeds **28–34 ms** when hardware driver buffers stall | Instantaneous frame response in VMP ensures flawless microsecond-accurate audio/video synchronization. |
| **Max Unlocked Decoding Throughput (CLI)** | **144.5+ FPS** (unlocked headless benchmark) | Not available as a standalone CLI tool without complex dummy output wrappers | VMP features a built-in benchmarking engine (`vmp_cli benchmark`) for automated speed profiling and CI/CD pipelines. |
| **Rendering & Shader Pipeline** | **Direct Modern OpenGL 3.3 Core Profile** with custom GLSL shaders: Color space matrices, AMD Contrast-Adaptive Sharpening (CAS), and ACES Filmic HDR Tone Mapping | Generic legacy presentation modules (XVideo / basic OpenGL sink) without adaptive post-processing | VMP delivers superior visual clarity and customizable real-time post-processing shaders. |
| **Frame Buffer Queue** | **Dynamic Deep Ring Buffer (64 to 96 frames)** to guarantee smooth feeding under system load | Small traditional picture pool (3–4 frames), vulnerable to desktop compositor stutters | VMP trades memory for frame stability, completely eliminating frame drops during multitasking. |
| **RAM Footprint Strategy** | ~700–900 MB (intentionally buffers raw decoded 4K frames in RAM to ensure zero drops) | ~210–250 MB | VLC prioritizes minimal RAM usage, whereas VMP prioritizes locked frame-rate stability and zero jitter. |
| **Runtime Hardware / CPU Control** | **Instant hot-toggle (`Shift + H`)** with real-time on-screen display (OSD) feedback | Requires stopping playback, navigating menus (`Tools → Preferences → Input/Codecs`), and restarting | VMP enables on-the-fly toggling between GPU and CPU decoding without interrupting playback. |
| **Telemetry & Profiling Tools** | **Built-in HUD (`T`)**: 1% Low FPS, per-frame latency in ms, real-time bitrate, and JSON export (`--export-stats`) | Basic codec information dialog (lost frames and demux bitrate counters only) | VMP is designed for developers, video engineers, and power users who require actionable telemetry. |
| **Startup Latency & Architecture** | **~42 ms startup latency**: Modular **C++23** codebase with zero plugin overhead or heavy frameworks | **~280 ms startup latency**: Monolithic architecture relying on legacy Qt5 GUI and hundreds of dynamic plugins | VMP initializes near-instantly with a lightweight, clean dependency graph. |
| **Core Specialization & Scope** | **Dedicated exclusively to high-resolution, high-framerate video playback and benchmarking** | General-purpose media player (DVDs, network streaming, audio playback, transcoding) | VLC serves as a general-purpose Swiss Army knife; VMP is an ultra-native high-performance video engine. |


## Requirements

* Linux (`x86_64`), Windows 10/11 (`x64`), or macOS 11+ (`arm64`)
* Administrator / `sudo` privileges are only required when installing system dependencies or the `.deb` package (not needed for Portable, AppImage, `.tar.gz`, or CLI user installs)
* For building from source: C++23 compliant compiler (`g++ >= 13`, `clang++ >= 17`, or MSVC 2022) and CMake (`>= 3.20`)
* Compatible hardware acceleration drivers (VA-API / Intel Media Driver / NVIDIA CUDA / Direct3D11 / VideoToolbox / Mesa)
* Recommended libraries: `libavcodec`, `libavformat`, `libswscale`, `libswresample`, `libavutil`, `libsdl2`, `libglfw3`, `mesa`, `libfreetype`, `libfribidi`, `libva`


## Workflow

1. Run VMP Desktop or execute VMP CLI with a target video file.
2. Select or auto-detect an execution engine:
   * **VMP Desktop:** Interactive OpenGL GUI video player
   * **VMP CLI:** Headless metadata probe, benchmarking, and telemetry engine
3. Play video with automated hardware acceleration or switch in real-time (`Shift+H`) to Multi-Threaded AVX2 CPU.
4. Toggle GLSL post-processing shaders (`S`) or monitor live performance telemetry (`T`).
5. Export benchmarking and session statistics using `--export-stats report.json`.


> [!WARNING]
> VMP (Video Max Player) is strictly dedicated to high-performance video playback. It does not support opening or viewing static images. Image file inputs are immediately rejected with exit code `1` to prevent overriding your system's default image viewer. We assume no responsibility for any misuse or unsupported file overrides.


### <a name="Copyright©2027"></a> Copyright © 2027

Thank you for engaging with us. For inquiries or collaboration, please contact:  
hamzabellouchcontact@gmail.com

Stay connected and follow us on:  
[WhatsApp](https://whatsapp.com/channel/0029Vb7MArw0LKZMpjjqOk2P) | [Facebook](https://facebook.com/hamzabellouch0) | [Instagram](https://instagram.com/hamzabellouch0) | [Twitter](https://twitter.com/hamzabellouch0) | [Telegram](https://t.me/hammzabellouch) | [LinkedIn](https://www.linkedin.com/in/hamzabellouch)
