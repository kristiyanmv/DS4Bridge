<p align="center">
  <img src="assets/logo.png" alt="DS4Bridge Logo" width="140" />
</p>

<h1 align="center">DS4Bridge</h1>

<p align="center">
  A lightweight, native C/C++ Windows system-tray utility that bridges <strong>Bluetooth-connected Sony DualShock 4 controllers</strong> (<code>PID 0x09CC</code> v2 / <code>PID 0x05C4</code> v1) into full-featured <strong>wired DualShock 4 controllers</strong> (<code>VID 0x054C</code>).
</p>

When connected wirelessly over Bluetooth, Windows's native HID driver leaves the DualShock 4 severely limited — exposing only basic sticks and buttons while omitting the multi-touch touchpad, 6-axis gyroscope/accelerometer, dual-motor rumble, RGB lightbar, battery telemetry, and controller audio. Because the Bluetooth report layout differs from USB, a dedicated middle layer is required to unlock Sony's extended wireless protocol and translate every feature cleanly so Windows and games see the complete controller just as if it were plugged in over USB.

No `.NET` runtime, no macro bloat, and no profile configuration required — works cleanly with **UEFI Secure Boot enabled**.

---

## Features

- **Native DualShock 4 Identity:** Exposes `VID 0x054C` / `PID 0x09CC` (v2) or `0x05C4` (v1) via Microsoft-signed `ViGEmBus` so games recognize a DualShock 4 controller and display PlayStation button prompts (`✕ ○ □ △`).
- **Full Feature Passthrough (1:1):**
  - Analog sticks, D-pad, digital buttons, and 8-bit analog triggers (`L2`/`R2`)
  - **2-finger Touchpad** (`1920×943` coordinates + touchpad click)
  - **6-axis Motion** (gyroscope + accelerometer)
  - **Dual-Motor Vibration** (left heavy + right light rumble motors)
  - **RGB Lightbar & Flash** (defaults to Sony blue on connect; forwards game lightbar & flash updates)
  - **Battery & Charging Status** (live percentage + charging state from Bluetooth report byte `30`)
  - **Windows Audio Passthrough (`usbip-win2` UAC 1.0):** Exposes each connected controller as a selectable dual-rate (`48 kHz` / `32 kHz`) Windows Sound Output device (`Speakers (DS4Bridge DS4 (<id>))`), downsamples cleanly via linear-phase Kaiser polyphase FIR, encodes real-time `32 kHz` SBC audio over Bluetooth, auto-switches between internal speaker (`0x02`) and 3.5 mm headphone jack (`0x24`), and automatically disarms audio during silence to save battery
- **Multi-Controller Hotplug:** Automatically detects and bridges newly connected Bluetooth DS4 controllers on arrival (`WM_DEVICECHANGE`).
- **Automatic HidHide Cloaking:** Automatically checks and hides newly connected Bluetooth DS4 instances via `HidHideCLI.exe` during discovery/scan so games never suffer double-input.
- **System Tray Controls** (right-click or double-left-click tray icon):
  - **Live Status & Battery %** in tooltip and menu (`#1: DS4 v2 (<serial>) - 87%`)
  - **BT Jitter (System Info):** Live per-controller Bluetooth packet arrival jitter (`ms`)
  - **Per-Controller Submenus (Ping, Audio Output, Audio EQ, Inspect & Disconnect):** Each controller opens a submenu with **Ping (Flash, Rumble & Chime)**, **Audio Output** (`Auto` with 3.5 mm jack detection, `Controller Speaker`, `3.5mm Headphone Jack`, `Audio Off`), **Audio EQ** (`Raw (Flat)`, `Increased Highs`), **Inspect Inputs...**, and **Disconnect Bluetooth (Power Off)**, plus **Ping All Controllers** and **Disconnect All Controllers** (uses `IOCTL_BTH_DISCONNECT_DEVICE` directly, falling back to an explained UAC prompt only if the Bluetooth driver restricts it)
  - **Input Debugger:** Lightweight 60 Hz GDI live inspection window (**Input Debugger...** / **Inspect Inputs...**) showing sticks + `L3`/`R3`, analog `L2`/`R2` triggers, D-pad & face/system buttons, 2-finger touchpad (`1920×943`), 6-axis gyro & accelerometer bars, active rumble/lightbar state, and raw translated `0x01` hex bytes with clipboard snapshot export
  - **Release All Controllers / Reconnect & Scan Controllers:** Cleanly unplugs virtual controllers and closes raw HID handles on demand
  - **Start with Windows:** Toggle autostart directly from the tray right-click menu
  - **Check / Install Required Drivers:** Built-in detection and installation for `ViGEmBus`, `HidHide`, and `usbip-win2` (bundled offline in the MSI and auto-cleaned after installation)
  - **Open Log / `--console` mode:** Live shared logging to `%LocalAppData%\DS4Bridge\ds4bridge.log`
  - **About:** Displays the running build version (read-only) and copies the GitHub repository URL cleanly to the clipboard on click

---

## Screenshots

### System Tray Controls & Audio Submenus
![DS4Bridge Tray Menu](assets/screenshot-tray.png)

### Windows Sound Output Selection
![Windows Sound Output](assets/screenshot-audio.png)

### Live 60 Hz Input Debugger
![DS4Bridge Input Debugger](assets/screenshot-debugger.png)

---

## Why Bluetooth DualShock 4 Needs a Bridge on Windows

1. **Over USB:** The DS4 immediately exposes its 467-byte USB HID descriptor and streams full 64-byte Input Report `0x01` packets (buttons, sticks, triggers, touchpad, IMU, battery).
2. **Over Bluetooth:** Windows (`HidBth.sys`) initially receives stripped-down 10-byte `0x01` reports without touchpad, gyro, rumble, or lightbar until software unlocks extended Bluetooth Input Report `0x11` mode (78 bytes with `0xA1`/`0xA2`/`0xA3`-seeded IEEE 802.3 CRC-32 checksums), and the Bluetooth HID report layout differs from USB.

`DS4Bridge` unlocks `0x11` mode and translates Bluetooth `0x11` / `0x05` reports into USB `0x01` / `0x05` reports in real time.

---

## How It Works

```mermaid
flowchart LR
    BT["Physical DualShock 4 (Bluetooth)"] --> HidBth["HidBth.sys + HidHide (Raw BT HID hidden from games)"]
    HidBth -->|"Reads 0x11 / Writes 0x11 + CRC32"| App["DS4BridgeApp.exe (Native C++ Tray App)"]
    App -->|"DS4_REPORT_EX (USB 0x01, 63B)"| ViGEm["ViGEmBus (Virtual Wired DS4)"]
    ViGEm -->|"DS4_OUTPUT_BUFFER (USB 0x05, 64B)"| App
    ViGEm --> Games["Games / Steam / SDL2 (Native PS4 Controller)"]
```

---

## Quick Start

### Prerequisites (for building from source)
- Windows 10 / 11 (x64)
- [Visual Studio 2022 Build Tools](https://visualstudio.microsoft.com/) with **Desktop development with C++** (`Microsoft.VisualStudio.Workload.VCTools`) and Windows 10/11 SDK (or `Microsoft.Windows.SDK.CPP.x64` via NuGet)
- Runtime drivers (installed automatically by `DS4Bridge.msi`, the tray app, or `setup_app.ps1`):
  - [ViGEmBus](https://github.com/nefarius/ViGEmBus) (`1.22.0`)
  - [HidHide](https://github.com/nefarius/HidHide) (`1.5.230`)
  - [usbip-win2](https://github.com/vadimgrn/usbip-win2) (`0.9.8.1`, Microsoft-signed USB/IP UDE driver for selectable Windows Sound devices)

### 1. Build App, MSI Installer & Run Protocol Unit Tests
```powershell
# Build DS4BridgeApp.exe + run unit tests
.\scripts\build_app.ps1 -Configuration Release

# Build self-contained DS4Bridge.msi (downloads portable WiX 3.14.1 + driver installers)
.\scripts\build_msi.ps1 -Configuration Release
```

### 2. Install via MSI (Recommended) or PowerShell
- **Option 1 (MSI Installer):** Double-click `dist\DS4Bridge.msi`. It checks whether `ViGEmBus`, `HidHide`, and `usbip-win2` are already installed, installs any missing drivers if the **Install Required Drivers** feature is checked (and deletes the temporary installers afterward), and includes **Start with Windows** and **Launch DS4Bridge now**.
- **Option 2 (Admin PowerShell):**
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\setup_app.ps1
```

> **Note:** If `HidHide` is installed for the very first time, reboot once if games still detect the raw Bluetooth controller.

### 3. Manual Launch / Debug Mode
```powershell
# Normal background tray mode
.\dist\DS4BridgeApp.exe

# Console debug mode (prints live logs to stdout)
.\dist\DS4BridgeApp.exe --console
```

### 4. Uninstall
- If installed via `DS4Bridge.msi`, click **Start Menu → DS4Bridge → Uninstall DS4Bridge**, or uninstall **DS4Bridge** from **Windows Settings → Apps → Installed apps**.
- If configured via `setup_app.ps1`, run in an **Administrator PowerShell** prompt:
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\uninstall_app.ps1
```

---

## Repository Structure

```text
DS4Bridge/
├── app/
│   └── main.cpp               # Win32 tray app, multi-controller manager, HidHide auto-cloaking, ViGEmClient bridge
├── src/
│   ├── AudioDsp.h / .c        # 48 kHz -> 32 kHz Kaiser polyphase FIR resampler & Audio EQ (Raw / Highs)
│   ├── Crc32.h / Crc32.c      # IEEE 802.3 CRC-32 with BT 0xA1 / 0xA2 / 0xA3 transaction seeds
│   ├── Ds4Descriptors.h       # DualShock 4 report constants & USB HID descriptor
│   ├── Ds4Protocol.h / .c     # BT 0x11/0x05/0x01 <-> USB 0x01/0x02/0x05 & BT 0x17 audio report formatting
│   ├── InputDebugger.h / .cpp # Lightweight 60 Hz GDI Input Debugger window (sticks, touchpad, IMU, hex)
│   ├── SbcMini.h / .c         # Minimal Bluetooth A2DP SBC encoder (32 kHz, 8 subbands, 16 blocks, Joint Stereo)
│   ├── Uac1Device.h / .c      # USB Audio Class 1.0 (48/32 kHz dual-rate PCM) descriptors & ring buffer
│   └── UsbipAudioServer.h/.cpp# Localhost USB/IP v1.1.1 server exposing per-controller Windows playback endpoints
├── installer/
│   ├── DS4Bridge.wxs          # WiX v3 MSI definition (app, driver check/install, autostart features)
│   └── License.rtf            # Setup license notice
├── tests/
│   └── test_protocol.c        # Unit tests for CRC-32 seeds and BT <-> USB report translations
├── scripts/
│   ├── build_app.ps1          # Builds DS4BridgeApp.exe and runs unit tests
│   ├── build_msi.ps1          # Builds self-contained DS4Bridge.msi using portable WiX 3.14.1
│   ├── setup_app.ps1          # Installs ViGEmBus + HidHide, configures cloaking & login task
│   └── uninstall_app.ps1      # Stops app, removes startup entries & disables HidHide cloak
└── reference/                 # Protocol & SDK references (DS4Windows, ViGEmClient)
```

---

## Acknowledgments

Protocol details and client libraries in `reference/` are derived from:
- [ViGEmBus](https://github.com/nefarius/ViGEmBus) & [ViGEmClient](https://github.com/nefarius/ViGEmClient) by Nefarius Software Solutions e.U. (BSD 3-Clause / MIT)
- [HidHide](https://github.com/nefarius/HidHide) by Nefarius Software Solutions e.U.
- [DS4Windows](https://github.com/schmaldeo/DS4Windows) (`DS4Device.cs`, `Crc32.cs`, `DS4Sixaxis.cs`)
- [usbip-win2](https://github.com/vadimgrn/usbip-win2) by Vadym Hrynchyshyn (Microsoft WHLK/attestation-signed Windows USB/IP UDE driver)
