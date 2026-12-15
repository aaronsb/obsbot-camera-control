# OBSBOT Control for Linux

[![Build](https://github.com/aaronsb/obsbot-camera-control/actions/workflows/build.yml/badge.svg)](https://github.com/aaronsb/obsbot-camera-control/actions/workflows/build.yml)
![GitHub stars](https://img.shields.io/github/stars/aaronsb/obsbot-camera-control?style=social)
![GitHub forks](https://img.shields.io/github/forks/aaronsb/obsbot-camera-control?style=social)
![AUR version](https://img.shields.io/aur/version/obsbot-camera-control?label=AUR)
![Latest Release](https://img.shields.io/github/v/tag/aaronsb/obsbot-camera-control?label=version)
![License](https://img.shields.io/github/license/aaronsb/obsbot-camera-control)

A native Qt6 application for controlling OBSBOT cameras on Linux. Provides full camera control with an intuitive GUI while allowing simultaneous use with streaming/conferencing software.

**Primary targets**: OBSBOT Tiny 2, OBSBOT Meet 2
**Community-tested**: Tiny 2 Lite, Tiny 4K, Meet SE (see [Compatibility](#compatibility))

## Screenshots

<p align="center">
  <img src="docs/media/Screenshot_20251016_084333.png" alt="Main Application Interface" width="300"/>
  <img src="docs/media/Screenshot_20251016_084456.png" alt="Camera Preview with Face Tracking" width="600"/>
</p>

*Left: Main control interface with PTZ controls, auto-framing, and advanced settings. Right: Live preview showing face tracking in action.*

## Features

### Camera Control
- **Pan/Tilt/Zoom (PTZ)** - Precise camera positioning with center reset
- **Auto-Framing** - AI-powered face tracking with single/upper body modes
- **Image Settings** - Brightness, contrast, saturation with auto/manual modes
- **Field of View** - Wide (86°), Medium (78°), Narrow (65°)
- **HDR** - High Dynamic Range for better exposure
- **Face AE/Focus** - Face-based auto exposure and auto focus
- **White Balance** - Multiple presets (auto, daylight, fluorescent, etc.)

### Live Preview
- **Camera Preview** - Real-time video preview with automatic aspect ratio detection
- **Usage Detection** - Warns when camera is in use by other applications (Chrome, OBS, Zoom)
- **Resource Management** - Automatically releases camera when not needed
- **Intelligent Layout** - Window expands only when preview successfully opens
- **GPU Filters** - Apply GLSL-driven color filters with adjustable intensity for both preview and virtual camera output

### System Integration
- **System Tray** - Minimize to tray, click to restore
- **Start Minimized** - Optional startup directly to system tray
- **Auto-Reconnect** - Reconnects to camera when window is restored
- **State Preservation** - Remembers preview state across hide/show cycles

### Configuration
- **Persistent Settings** - All camera settings saved to XDG-compliant config file
- **Startup Restore** - Camera returns to saved state on connection
- **Manual Control** - Config file is human-readable and editable
- **Validation** - Helpful error messages for invalid configuration

## Why This Matters

OBSBOT cameras have excellent Linux UVC support, but lack native control software. This application:

1. **Simultaneous Use** - Control camera settings while OBS/Chrome streams video
2. **Resource Friendly** - Releases camera when minimized/hidden
3. **Native Performance** - Qt6 application, not Electron
4. **Standard Compliance** - Uses XDG config directories, system tray

## Compatibility

| Camera | Status | Notes |
|--------|--------|-------|
| **OBSBOT Tiny 2** | Full | Primary development target. All features supported. |
| **OBSBOT Meet 2** | Full | All features supported. |
| **OBSBOT Tiny 2 Lite** | Partial | Detection works. Preview device path needs SDK fix. ([#8](https://github.com/aaronsb/obsbot-camera-control/issues/8)) |
| **OBSBOT Tiny 4K** | Partial | PTZ, HDR, manual image controls work. Auto-framing and face AE/focus don't. ([#13](https://github.com/aaronsb/obsbot-camera-control/issues/13), [#7](https://github.com/aaronsb/obsbot-camera-control/issues/7)) |
| **OBSBOT Meet SE** | Partial | Basic compatibility confirmed. ([#9](https://github.com/aaronsb/obsbot-camera-control/issues/9)) |
| **OBSBOT Meet SE 2** | Partial | V4L2 controls, landscape and portrait auto-framing, HDR through 60 fps, and direct USB preview at 1080p/100 fps and 720p/120 or 150 fps. |
| **OBSBOT Meet Flip** | Partial | Connects and controls work on firmware 4.5.3.3. Needs SDK v2.1.0_8; older SDKs never get a reply to the first handshake. |

The SDK also lists: Tiny (original), Tiny SE, Meet (original), Meet 4K, Me, Tail Air, Tail 2, Tail 2S, HDMI Box, NDI Box. These are untested — if you have one, [open a compatibility report](https://github.com/aaronsb/obsbot-camera-control/issues/new?template=device_compatibility.md).

## Requirements

### System
- Linux (tested on Arch Linux with KDE Plasma)
- OBSBOT camera (USB connection - see [Compatibility](#compatibility))
- System tray support (KDE, GNOME, etc.)

### Build Dependencies
- Qt6 (Core, Widgets, Multimedia)
- CMake 3.16+
- C++17 compiler (GCC/Clang)
- OBSBOT SDK (included in `sdk/` directory)

### Runtime Dependencies
- Qt6 libraries
- V4L2 (Video4Linux2) support
- `lsof` for camera usage detection (optional but recommended)

## Quick Start

### One-Line Install

For the adventurous, a single command that clones the repo to `~/src/obsbot-camera-control` and builds/installs:

```bash
curl -fsSL https://raw.githubusercontent.com/aaronsb/obsbot-camera-control/main/local-install.sh | bash
```

⚠️ **What this does:**
- Clones repository to `~/src/obsbot-camera-control`
- Checks dependencies (shows what to install if missing)
- Builds and installs the application
- Adds desktop launcher to your app menu

### Standard Install

If you prefer to review the code first (recommended):

```bash
# Clone and build
git clone https://github.com/aaronsb/obsbot-camera-control.git
cd obsbot-camera-control
./build.sh install --confirm
```

The build script automatically:
- ✅ Checks dependencies (shows install commands for your distro)
- ✅ Builds the application
- ✅ Installs to `~/.local/bin`
- ✅ Adds desktop launcher to your app menu
- ✅ Offers to update your PATH if needed

**Common Commands:**
```bash
./build.sh build --confirm    # Build only
./build.sh install --confirm  # Build and install
./build.sh help              # Show all options
./uninstall.sh --confirm     # Remove installation
```

📖 **[Detailed Build Instructions →](docs/BUILD.md)** - Dependencies, manual build, troubleshooting

## Usage

### First Run
1. Connect your OBSBOT camera via USB
2. Launch application
3. Camera connects automatically
4. Adjust settings as desired
5. Settings auto-save to `~/.config/obsbot-control/settings.conf`

### Camera Preview
- Click **"Show Camera Preview"** to enable live preview
- If another app is using the camera, you'll see a warning with the process name
- Close the blocking application and try again
- Preview automatically disabled when window is hidden/minimized
- Use **Creative FX** to adjust color, brightness, blur and other effects on the host. The changes appear in the app preview, snapshots and virtual camera output. The direct OBS USB source receives the camera image before these effects.

For the **OBSBOT Meet SE 2**, select **1920 × 1080 @ 100 fps (USB)** or **1280 × 720 @ 120 or 150 fps (USB)** in **Preview Quality**. These modes take exclusive access to the webcam’s USB streaming interface while preview is running. Stop preview or select a standard format to release it.

The USB negotiation, Extension Unit observations, and remaining Linux feature gaps are documented in the [Meet SE 2 protocol and porting notes](docs/MEET-SE-2-PROTOCOL.md).

For HDR on the Meet SE 2, use **Camera Image → HDR (High Dynamic Range)** with a mode at 60 fps or below. The camera retains its HDR setting during high-frame-rate USB preview.

In **Camera Image → Advanced Camera Settings**, turn **High-Resolution Mode** off to use the direct USB modes above 60 fps. Changing this setting restarts the webcam. **Camera Auto Orientation** controls the camera's upside-down correction. The preview's **Lock rotation** controls host rotation separately.

In **Face Tracking**, use **Enable Auto-Framing** and choose **Group**, **Upper Body**, or **Single Close-Up**. When the camera is rotated to portrait, **Single Close-Up** becomes **Single Body**. The app remembers the selection and defaults to **Upper Body**. Select a standard preview format to change framing and allow a few seconds for the camera to settle.

The app rotates Meet SE 2 preview and snapshot images upright when the camera is turned to either portrait side. Use **Lock rotation** next to the preview status to keep the current image orientation, including in a popped-out preview.

In **Camera Image → Image Controls**, switch **Exposure** to **Manual** to adjust **Shutter** in milliseconds. Use **Anti-flicker** to match the lighting’s power frequency. The app shows the modes and frequencies the Linux driver advertises.

In **Camera Image → Sleep**, use **Sleep Camera** or **Wake Camera** to switch between live video and the camera's sleep image. Set **Auto Sleep** in hours, minutes and seconds, up to **18 h 12 min 15 s** with the 32-bit timer. You can edit the duration while Auto Sleep is off. The camera can sleep sooner when a video stream closes. **Keep microphone active during sleep** controls whether the built-in microphone supplies audio in sleep mode while USB audio is enabled.

The Arch package installs a camera-specific udev rule for the active desktop user. For a local build, install the rule if the app reports that it needs USB access, then reconnect the camera.

```bash
sudo install -Dm644 resources/udev/70-obsbot-meet-se-2.rules /etc/udev/rules.d/70-obsbot-meet-se-2.rules
sudo udevadm control --reload-rules
```

### Direct Meet SE 2 source for OBS Studio

The optional **OBSBOT Meet SE 2 (USB)** video source opens the webcam directly at 1080p100, 720p120 or 720p150. It requires a native Linux OBS Studio installation with the matching libobs development files and the same USB access as the GUI preview. To build and install it for the current user:

```bash
cmake -S . -B build -DOBSBOT_BUILD_OBS_SOURCE=ON
cmake --build build --target obsbot-meet-se2
install -Dm755 build/obsbot-meet-se2.so "${XDG_CONFIG_HOME:-$HOME/.config}/obs-studio/plugins/obsbot-meet-se2/bin/64bit/obsbot-meet-se2.so"
```

In OBS, add **OBSBOT Meet SE 2 (USB)**, select the capture mode, and set the OBS project frame rate to match for high-rate output. **Auto Rotate** is on by default and follows both portrait directions. Turn it off in the source properties to use the camera's raw orientation. Add the webcam microphone separately as an audio input.

If the camera is busy or disconnects while the source is visible, OBS retries on the same USB port and resumes the selected mode once the camera is available. Close the app’s preview to release the camera if it is busy. Hiding the source in all views releases the stream and stops retries. [OBS plugin installation guide](https://obsproject.com/kb/plugins-guide)

### Virtual Camera
- Packages ship the systemd unit and modprobe configuration needed for a virtual camera, but they are **not** enabled automatically.
- When you want the feature, either enable the service or load the module manually:
  ```bash
  sudo systemctl enable --now obsbot-virtual-camera.service
  # or
  sudo modprobe v4l2loopback video_nr=42 card_label="OBSBOT Virtual Camera" exclusive_caps=1
  ```
- The app shows whether the virtual camera device exists and gives setup guidance directly in the UI.
- Once the module is active, toggle **Virtual Camera → Enable virtual camera output** inside the app to feed OBS/Zoom/Meet.

### Model-Specific Extras
- OBSBOT Tiny 2 family cameras expose additional controls (voice command toggles, LED brightness, microphone pickup distance) through the SDK.
- The desktop app keeps these switches hidden so other models don’t surface unusable options. Advanced users can experiment via the CLI/SDK if needed.

### System Tray
- Click **X** button to minimize to tray (doesn't quit)
- Click tray icon to show/hide window
- Right-click tray icon for menu
- Enable **"Start minimized to tray"** checkbox for startup behavior

### Workflow Example
Perfect for streaming/conferencing:

1. Start app (optionally minimized to tray)
2. Open OBS and select your OBSBOT camera as video source
3. Click tray icon to show control window
4. Adjust zoom, framing, brightness during stream
5. Hide window to tray when not needed
6. Camera remains available to OBS the entire time

## Configuration

Settings are stored in: `~/.config/obsbot-control/settings.conf`

### Configuration Format
```ini
# Camera Settings
face_tracking=enabled
hdr=disabled
fov=wide
face_ae=enabled
face_focus=enabled
zoom=1.0
pan=0.0
tilt=0.0

# Image Controls
brightness_auto=enabled
brightness=128
contrast_auto=enabled
contrast=128
saturation_auto=enabled
saturation=128
white_balance=auto

# Application Settings
start_minimized=disabled
```

### Manual Editing
- Boolean values: `enabled`/`disabled`, `true`/`false`, `yes`/`no`, `1`/`0`
- FOV values: `wide`/`medium`/`narrow` or `0`/`1`/`2`
- Zoom: `1.0` to `2.0`
- Pan/Tilt: `-1.0` to `1.0` (0 is center)
- Brightness/Contrast/Saturation: `0` to `255`

## Technical Details

### Architecture
- **Control Interface (SDK)** - USB control endpoint for camera settings
  - Can be used simultaneously by multiple applications
  - Always available when camera is connected

- **Video Stream (V4L2)** - `/dev/video*` device for preview
  - Exclusive access (one app at a time)
  - Preview optional - controls work without it

### Camera Detection
- Automatically finds OBSBOT camera in video device list
- Uses `lsof` to detect which process has video device open
- Filters out own process (control and preview can coexist)

### Resource Management
When window is hidden/minimized:
1. Preview state is saved
2. Preview is disabled if enabled
3. Camera SDK handle is released
4. Other applications can now access camera

When window is shown/restored:
1. Reconnects to camera control interface
2. Waits 1 second for stability
3. Attempts to restore preview if it was enabled
4. Shows warning if preview fails (camera in use)

## Troubleshooting

### Camera not detected
- Check whether Linux sees the camera with `v4l2-ctl --list-devices`.
- For a Meet SE 2, run `obsbot-gui` (or `./bin/obsbot-gui` from a source build) and wait for the V4L2 connection. The CLI also supports this model through V4L2.
- Verify udev permissions: User should be in `video` group
- Check kernel messages: `dmesg | grep -i video`

### Preview shows wrong camera
- Application auto-detects OBSBOT by name
- If multiple cameras, OBSBOT is selected by description match
- Fallback uses Qt6 Multimedia default camera

### Can't enable preview
- Orange warning shows which process is using camera
- Close blocking application (Chrome, OBS, Zoom, etc.)
- Click "Show Camera Preview" again
- Note: Controls work without preview!

### Settings not saving
- Check config directory exists: `~/.config/obsbot-control/`
- Verify write permissions
- Look for validation errors in config dialog

### System tray icon not showing
- Verify system tray support (KDE, GNOME extension, etc.)
- Check Qt6 platform plugin: `export QT_QPA_PLATFORMTHEME=qt6ct`
- Some minimal window managers lack system tray

## Command Line Interface

A CLI tool is also included for automation/scripting:

```bash
./obsbot-cli
```

On the Meet SE 2, the default command applies the saved camera settings through V4L2. Use `obsbot-cli -i` for interactive framing, zoom, pan/tilt, HDR, focus and status.

## Project Structure

```
obsbot-camera-control/
├── src/
│   ├── gui/           # Qt6 GUI application
│   ├── cli/           # Command-line interface
│   └── common/        # Shared configuration code
├── sdk/               # OBSBOT SDK (closed-source library + headers)
├── resources/         # Icons and resources
└── CMakeLists.txt     # Build configuration
```

## Contributing

Contributions welcome. See [CONTRIBUTING.md](CONTRIBUTING.md) for build instructions, code style, and project structure.

## Credits

- OBSBOT for creating excellent Linux-compatible cameras and providing the SDK
- Qt Project for the excellent framework
- Linux community for V4L2 support

## License

MIT License — see [LICENSE](LICENSE) for details.

The OBSBOT SDK (`sdk/`) is distributed by OBSBOT without a license. This is an unofficial third-party application, not affiliated with or endorsed by OBSBOT.
