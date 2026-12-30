<p align="center">
  <img src="a42_acpi_plus_logo.png" alt="A42 ACPI+ Logo" width="160">
</p>

# A42 ACPI+ (v1.5)

A lightweight background Windows tray utility and custom setup package for **ASUS A42F** (`ATK0100` ACPI) with **no console window**, **native Windows flyouts**, **physical Wireless LED sync**, **`Fn+F2` Airplane Mode**, **zero manual setup**, and **no unsigned drivers**.

The official ASUS-signed `ATK0100` ACPI driver packages from `ATKPackage_WIN7_32_64_100003.zip` (`ATK0100.INF`, `ATK0100.cat`, `ATK64AMD.sys` for x64 and `ATKACPI.sys` for x86) are embedded verbatim inside the executable.

> [!NOTE]
> **Compatibility:** Tested on **ASUS A42F**. Other ASUS A42 models (and other `ATK0100` laptops) are **untested** — they may work if they share the same `ATK0100` ACPI interface, but behavior is not guaranteed.

## What's New in v1.5

- **Renamed to `A42 ACPI+`** with custom **ASUS A42 ACPI+** branding and logo across the executables, System Tray icon, Configurator, and setup utility.
- **Redesigned Custom Installer (`A42AcpiPlusSetup.exe`):** Replaced the classic Microsoft-style NSIS wizard with a bespoke dark obsidian & electric-cyan single-screen Win32 setup utility.
- **Removed Start Menu shortcuts:** Keeps your Start Menu clean (and automatically cleans up legacy `ASUS Fn Listener` Start Menu shortcuts when upgrading).
- **Added `A42 ACPI+ Configurator`:** Installed alongside `A42AcpiPlus.exe` and accessible directly from the System Tray menu (currently a clean blank starter window ready for future configuration features).

## Option 1: Run the Installer (Recommended)

Run **[`A42AcpiPlusSetup.exe`](A42AcpiPlusSetup.exe)** (universal 64-bit + 32-bit Windows installer):

- Automatically detects 64-bit vs 32-bit Windows and installs `A42AcpiPlus.exe` and `A42AcpiPlusConfigurator.exe` to `C:\Program Files\A42 ACPI+`
- Installs/verifies the embedded official ASUS-signed `ATK0100` driver during setup (no second UAC prompt)
- Configures **automatic startup with Windows** (`HKLM\Software\Microsoft\Windows\CurrentVersion\Run\A42AcpiPlus`, synced with the tray menu's **Start with Windows** toggle)
- Registers a matching dark-themed uninstaller in **Windows Apps & Features / Add or Remove Programs** (`Uninstall.exe`)
- No Start Menu shortcuts created
- Launches silently into the System Tray once installation finishes
- Supports unattended silent install via `A42AcpiPlusSetup.exe /S` (and silent uninstall via `Uninstall.exe /S --uninstall`)

## Option 2: Portable Executables

- **64-bit Windows:** [`a42_acpi_plus_x64.exe`](a42_acpi_plus_x64.exe) + [`a42_acpi_plus_configurator_x64.exe`](a42_acpi_plus_configurator_x64.exe)
- **32-bit Windows:** [`a42_acpi_plus_x86.exe`](a42_acpi_plus_x86.exe) + [`a42_acpi_plus_configurator_x86.exe`](a42_acpi_plus_configurator_x86.exe)

### Core Features

1. **Silent background tray utility** (Windows GUI subsystem — no console window, single-instance guarded) using the **A42 ACPI+** System Tray icon.
2. **Zero unsigned drivers:**
   - If ASUS `HControl.exe` is running -> listens passively to `HWND_BROADCAST` (`"ACPI Notification through ATKHotkey from BIOS"`).
   - If `\\.\ATKACPI` is active -> connects directly to the signed `ATK0100` driver.
   - If neither is installed -> prompts UAC once, extracts & installs the embedded official signed `ATK0100` package via Windows PnP (`pnputil -i -a` / `newdev.dll`), removes temp files, and connects immediately.
3. **Native Windows Flyouts & Controls:**
   - **`Fn+F5` / `Fn+F6` (Brightness):** updates active Windows Power Scheme brightness (`powrprof.dll` + `\\.\LCD` fallback) and triggers **Windows' native Brightness Flyout** (`IFlyoutDisplay::ShowFlyout(3, 0)` + `WM_SHELLHOOK`).
   - **`Fn+F2` (Airplane Mode):** toggles **Windows Airplane Mode** via Windows' Radio Management COM API (`CLSID_RadioManagementAPI` / `IRadioManager`), syncs the physical ASUS Wireless LED, and triggers **Windows' native Airplane Mode Flyout** (`IFlyoutDisplay::ShowFlyout(1, 0)` on Windows 10 & 11).
   - **Physical Wireless LED Sync:** executes ASUS A42F's `OSVR(0x80)` -> `WLLC(2)` -> `CWAP(1)` -> `WLLC`/`WLED` sequence on startup, `Fn+F2`, wake from sleep/hibernate, and every 1 second for Quick Settings sync.
   - **`Fn+F7` (LCD Off/On):** lets BIOS/EC toggle the backlight cleanly with zero wake-flash.
   - **`Fn+F10`–`F12` (Volume), `Fn+Arrows` (Media), `Fn+F8` (Project):** triggers Windows' native flyouts.
   - **Other ASUS Fn keys** (`Fn+F9`, `Fn+Space`, `Fn+C`, `Fn+V`, `Fn+Enter`, etc.): displays the clean bottom-center OSD fallback pill.

## System Tray Menu (Right-Click the `A42 ACPI+` Icon)

- **Open A42 ACPI+ Configurator** (also launched by double-clicking the tray icon)
- Shows active mode and last Fn key pressed
- **Show Fallback Fluent Flyout OSD** (toggle)
- **Trigger Native Windows Flyouts & Actions** (toggle)
- **Sync ASUS Wireless LED with Airplane Mode** (toggle)
- **Start with Windows** (synced with HKLM/HKCU Run keys)
- **Toggle Airplane Mode (Fn+F2)**
- **Test / Diagnose Wireless LED...**
- **Install/Repair Signed ATK0100 Driver**
- **Exit**

## Optional CLI Flags (`A42AcpiPlus.exe`)

| Flag | Description |
|------|-------------|
| `--mode auto\|broadcast\|direct\|raw` | Select listening backend (default: `auto`) |
| `--console` | Attach/open a console window to log events live |
| `--json` | Output one JSON object per line (implies `--console`) |
| `--always-osd` | Also show the custom OSD pill even when a native Windows flyout is triggered |
| `--no-osd` | Start with the fallback OSD flyout disabled |
| `--no-wled` | Disable automatic ASUS Wireless LED synchronization |
| `--actions` / `--no-actions` | Force native Windows actions & flyouts on or off |
| `--with-raw` | Also monitor Windows Raw Input / HID alongside ATK |
| `--install-driver` | Force install/repair the embedded official signed `ATK0100` driver |
| `--no-install` | Do not auto-install the embedded driver if missing |
| `--quit` | Gracefully close any running `A42 ACPI+` instance |

## Building from Source

With MinGW-w64 installed (`x86_64-w64-mingw32-gcc` and `i686-w64-mingw32-gcc`):

```sh
make
```
