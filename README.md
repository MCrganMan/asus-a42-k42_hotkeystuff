# ASUS A42F / ATK0100 Fn Key Listener (Background + Native Windows Flyouts + Wireless LED + Airplane Mode)

A single-file background Windows tray utility for **ASUS A42F** (and other ASUS `ATK0100` laptops) with **no console window**, **native Windows flyouts**, **physical Wireless LED sync**, **`Fn+F2` Airplane Mode**, **zero manual setup**, and **no unsigned drivers**.

The official ASUS-signed `ATK0100` ACPI driver packages from `ATKPackage_WIN7_32_64_100003.zip` (`ATK0100.INF`, `ATK0100.cat`, `ATK64AMD.sys` for x64 and `ATKACPI.sys` for x86) are embedded verbatim inside the `.exe`.

> [!NOTE]
> **Compatibility:** Tested on **ASUS A42F**. Other ASUS A42 models (and other `ATK0100` laptops) are **untested** — they may work if they share the same `ATK0100` ACPI interface, but behavior is not guaranteed.

## Option 1: Run the Installer (Recommended)

Run **[`AsusFnListenerSetup.exe`](AsusFnListenerSetup.exe)** (universal 64-bit + 32-bit Windows installer):

- Automatically detects 64-bit vs 32-bit Windows and installs to `C:\Program Files\ASUS Fn Listener\AsusFnListener.exe`
- Installs the embedded official ASUS-signed `ATK0100` driver during setup (no second UAC prompt)
- Configures **automatic startup with Windows** (`HKLM\Software\Microsoft\Windows\CurrentVersion\Run\AsusFnListener`, synced with the tray menu's **Start with Windows** toggle)
- Adds Start Menu shortcuts and a full **Apps & Features / Add or Remove Programs** uninstaller (`Uninstall.exe`)
- Launches silently into the System Tray as soon as installation finishes
- Supports unattended silent install via `AsusFnListenerSetup.exe /S`

## Option 2: Portable (Just Double-Click One `.exe`)

- **64-bit Windows:** `asus_fn_listener_x64.exe`
- **32-bit Windows:** `asus_fn_listener_x86.exe`

What happens automatically:

1. **Runs silently in the background** (Windows GUI subsystem — no console window, single-instance guarded) with a blue **`Fn`** icon in the System Tray.
2. **Auto-connects with no unsigned drivers:**
   - If ASUS `HControl.exe` is running -> listens passively to `HWND_BROADCAST` (`"ACPI Notification through ATKHotkey from BIOS"`).
   - If `\\.\ATKACPI` is active -> connects directly to the signed `ATK0100` driver.
   - If neither is installed -> prompts UAC once, extracts & installs the embedded official signed `ATK0100` package via Windows PnP (`pnputil -i -a` / `newdev.dll`), removes temp files, and connects immediately.
3. **Native Windows Flyouts & Controls:**
   - **`Fn+F5` / `Fn+F6` (Brightness):** updates the active Windows Power Scheme brightness (`powrprof.dll` `PowerWriteAC/DCValueIndex` + `PowerApplySettingChanges`, with `\\.\LCD` fallback) AND triggers **Windows' native Brightness Flyout** (`ImmersiveShell` `IFlyoutDisplay::ShowFlyout(3, 0)` + `WM_SHELLHOOK` `0x38` on Windows 11, `0x37` on Windows 10; falls back to our Fluent Brightness pill on Windows 7/8).
   - **`Fn+F2` (Airplane Mode):** toggles **Windows Airplane Mode** via Windows' Radio Management COM API (`CLSID_RadioManagementAPI` / `IRadioManager::SetSystemRadioState`), waits briefly for `RmSvc` to commit the new state, syncs the physical ASUS Wireless LED, and triggers **Windows' native Airplane Mode Flyout** via `IFlyoutDisplay::ShowFlyout(1, 0)` on both Windows 10 and Windows 11 (falling back to our Fluent pill only if the OS flyout API is unavailable).
   - **Wireless LED Sync (`OSVR` + `WLLC(2)` + `CWAP(1)` + `WLLC`/`WLED`):** follows the exact initialization sequence from ASUS A42F `HControl.exe` — calls `OSVR(0x80)`, probes `WLLC(2) == 1`, unlocks software LED control via `CWAP(1)`, and drives the physical LED via `WLLC` (when `WLLC(2) == 1`) or `WLED` (with fallback). Syncs on startup, on `Fn+F2`, after waking from sleep/hibernate, and every 1 second so Windows Quick Settings changes also update the physical LED.
   - **`Fn+F10` / `Fn+F11` / `Fn+F12` (Volume):** triggers Windows' native **Volume Flyout** & volume control.
   - **`Fn+Arrows` (Media):** triggers Windows' native **Media Flyout** & playback control.
   - **`Fn+F8` (Display Switch):** triggers Windows' native **Project Flyout** (`Win+P`).
   - **Other ASUS Fn keys** (`Fn+F9` Touchpad, `Fn+F7` LCD Off/On, `Fn+Space` Power4Gear, `Fn+C` Splendid, `Fn+V` Camera, `Fn+Enter` Calculator, etc.): displays the Windows 11/10 Fluent-style bottom-center OSD flyout (auto Dark/Light theme, never steals focus).

## System Tray Menu (Right-Click the `Fn` Icon)

- Shows active mode and last Fn key pressed
- **Show Fallback Fluent Flyout OSD** (toggle)
- **Trigger Native Windows Flyouts & Actions** (toggle)
- **Sync ASUS Wireless LED with Airplane Mode** (toggle)
- **Start with Windows** (adds/removes `HKCU\...\Run\AsusFnListener`)
- **Toggle Airplane Mode (Fn+F2)**
- **Test / Diagnose Wireless LED...** (blinks the LED and displays exact `OSVR`/`SFUN`/`WLLC(2)`/`CWAP(1)`/`RSTS`/`HWRS` BIOS responses)
- **Install/Repair Signed ATK0100 Driver**
- **Exit**

## Optional CLI Flags

| Flag | Description |
|------|-------------|
| `--mode auto\|broadcast\|direct\|raw` | Select listening backend (default: `auto`) |
| `--console` | Attach/open a console window to log events live |
| `--json` | Output one JSON object per line (implies `--console`) |
| `--always-osd` | Also show the custom Fluent pill even when a native Windows flyout is triggered |
| `--no-osd` | Start with the fallback Fluent OSD flyout disabled |
| `--no-wled` | Disable automatic ASUS Wireless LED synchronization |
| `--actions` / `--no-actions` | Force native Windows actions & flyouts on or off |
| `--with-raw` | Also monitor Windows Raw Input / HID alongside ATK |
| `--install-driver` | Force install/repair the embedded official signed `ATK0100` driver |
| `--no-install` | Do not auto-install the embedded driver if missing |

## Building from Source

With MinGW-w64 and NSIS installed:

```sh
make
```

Or manually:

```sh
x86_64-w64-mingw32-windres atk_driver.rc -O coff -o atk_driver_x64.o
x86_64-w64-mingw32-gcc -std=c11 -O2 -Wall -Wextra -Werror -s -mwindows -static-libgcc \
    asus_fn_listener.c atk_driver_x64.o -o asus_fn_listener_x64.exe \
    -luser32 -lgdi32 -ladvapi32 -lshell32 -lole32

i686-w64-mingw32-windres atk_driver.rc -O coff -o atk_driver_x86.o
i686-w64-mingw32-gcc -std=c11 -O2 -Wall -Wextra -Werror -s -mwindows -static-libgcc \
    asus_fn_listener.c atk_driver_x86.o -o asus_fn_listener_x86.exe \
    -luser32 -lgdi32 -ladvapi32 -lshell32 -lole32

makensis -WX installer.nsi
```
