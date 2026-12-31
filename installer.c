/*
 * installer.c — A42 ACPI+ v1.5 Custom Universal Installer & Uninstaller
 *
 * Bespoke dark obsidian + electric-cyan Win32 setup utility (no Microsoft
 * wizard chrome, no Start Menu shortcuts). Universal 32-bit setup binary
 * that detects 64-bit vs 32-bit Windows natively and installs A42 ACPI+,
 * A42 ACPI+ Configurator, the official signed ATK0100 driver, autostart,
 * and a matching Apps & Features uninstaller.
 *
 * CLI flags:
 *   /S            Silent unattended install (or uninstall with --uninstall)
 *   --uninstall   Run in Uninstaller mode
 */

#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "installer_res.h"

#define APP_NAME                 L"A42 ACPI+"
#define APP_VERSION              L"1.5"
#define APP_PUBLISHER            L"MCrganMan"
#define APP_REPO_URL             L"https://github.com/MCrganMan/asus-a42-k42_hotkeystuff"
#define APP_EXE_NAME             L"A42ACPIPlus.exe"
#define CFG_EXE_NAME             L"A42ACPIPlus_Configurator.exe"
#define UNINST_EXE_NAME          L"Uninstall.exe"

#define APP_WND_CLASS_CORE       L"A42AcpiPlusTopWnd"
#define APP_WND_CLASS_CFG        L"A42AcpiPlusConfiguratorWnd"
#define APP_WND_CLASS_LEGACY     L"AsusFnListenerTopWnd"

#define REG_RUN_KEY              L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define REG_RUN_VAL              L"A42AcpiPlus"
#define REG_RUN_VAL_LEGACY       L"AsusFnListener"
#define REG_UNINST_KEY           L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\A42AcpiPlus"
#define REG_UNINST_KEY_LEGACY    L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AsusFnListener"

/* Windows Control Panel Canonical Executable Item registration (Hardware and Sound + Icons view) */
#define CPL_CFG_GUID             L"{A42AC015-42F0-4A42-8A42-000000A42150}"
#define CPL_CFG_CLSID_KEY        L"SOFTWARE\\Classes\\CLSID\\" CPL_CFG_GUID
#define CPL_CFG_ICON_KEY         CPL_CFG_CLSID_KEY L"\\DefaultIcon"
#define CPL_CFG_SHELL_KEY        CPL_CFG_CLSID_KEY L"\\Shell"
#define CPL_CFG_OPEN_KEY         CPL_CFG_CLSID_KEY L"\\Shell\\Open"
#define CPL_CFG_CMD_KEY          CPL_CFG_CLSID_KEY L"\\Shell\\Open\\Command"
#define CPL_CFG_NAMESPACE_KEY    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\ControlPanel\\NameSpace\\" CPL_CFG_GUID
#define CPL_CFG_APP_NAME         L"MCrganMan.A42ACPIPlus.Configurator"

#define SETUP_WND_CLASS          L"A42AcpiPlusCustomSetupWnd"

#define WM_APP_PROGRESS          (WM_APP + 10)
#define WM_APP_DONE              (WM_APP + 11)
#define IDT_ANIM_PULSE           101

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif
#ifndef BIF_NEWDIALOGSTYLE
#define BIF_NEWDIALOGSTYLE 0x0040
#endif
#ifndef KEY_WOW64_64KEY
#define KEY_WOW64_64KEY 0x0100
#endif
#ifndef KEY_WOW64_32KEY
#define KEY_WOW64_32KEY 0x0200
#endif

/* Logical layout dimensions (scaled by g_dpi / 96) */
#define WIN_W       760
#define WIN_H       460
#define HERO_W      280

typedef enum {
    PAGE_SETUP = 0,
    PAGE_INSTALLING,
    PAGE_DONE,
    PAGE_ERROR,
    PAGE_UNINST_CONFIRM,
    PAGE_UNINSTALLING,
    PAGE_UNINST_DONE
} SetupPage;

typedef enum {
    HIT_NONE = 0,
    HIT_MINIMIZE,
    HIT_CLOSE,
    HIT_BROWSE,
    HIT_OPT_DRIVER,
    HIT_OPT_AUTOSTART,
    HIT_PRIMARY_BTN,
    HIT_SECONDARY_BTN,
    HIT_OPT_LAUNCH,
    HIT_GITHUB_LINK
} HitZone;

/* Global state */
static HINSTANCE g_hInst          = NULL;
static HWND      g_hwnd           = NULL;
static HBITMAP   g_hero_bmp       = NULL;
static int       g_dpi            = 96;
static BOOL      g_is_64_os       = FALSE;
static BOOL      g_uninstall_mode = FALSE;
static BOOL      g_silent_mode    = FALSE;
static BOOL      g_is_upgrade     = FALSE;

static SetupPage g_page           = PAGE_SETUP;
static HitZone   g_hover          = HIT_NONE;
static HitZone   g_pressed        = HIT_NONE;
static BOOL      g_tracking_mouse = FALSE;
static DWORD     g_pulse_tick     = 0;

static WCHAR     g_install_dir[MAX_PATH] = L"";
static BOOL      g_opt_driver     = TRUE;
static BOOL      g_opt_autostart  = TRUE;
static BOOL      g_opt_launch     = TRUE;

static int       g_progress       = 0;   /* 0..100 */
static int       g_step_states[4] = { 0, 0, 0, 0 }; /* 0=pending, 1=active, 2=done, 3=skipped */
static WCHAR     g_status_text[160] = L"Preparing...";
static WCHAR     g_error_text[256]  = L"";
static BOOL      g_driver_ok      = TRUE;
static BOOL      g_self_delete_on_exit = FALSE;

static int S(int v) {
    return MulDiv(v, g_dpi, 96);
}

static BOOL detect_64bit_os(void) {
#if defined(_WIN64)
    return TRUE;
#else
    typedef BOOL (WINAPI *PFN_IsWow64Process)(HANDLE, PBOOL);
    HMODULE hK32 = GetModuleHandleA("kernel32.dll");
    if (!hK32) return FALSE;
    PFN_IsWow64Process fn = (PFN_IsWow64Process)(void *)GetProcAddress(hK32, "IsWow64Process");
    BOOL wow64 = FALSE;
    if (fn && fn(GetCurrentProcess(), &wow64)) {
        return wow64;
    }
    return FALSE;
#endif
}

static REGSAM reg_native_view(void) {
    return g_is_64_os ? KEY_WOW64_64KEY : 0;
}

static void get_default_install_dir(WCHAR *out, size_t outCap) {
    WCHAR progFiles[MAX_PATH] = L"";
    if (g_is_64_os) {
        if (GetEnvironmentVariableW(L"ProgramW6432", progFiles, MAX_PATH) == 0) {
            GetEnvironmentVariableW(L"ProgramFiles", progFiles, MAX_PATH);
        }
    } else {
        GetEnvironmentVariableW(L"ProgramFiles", progFiles, MAX_PATH);
    }
    if (progFiles[0] == L'\0') {
        wcscpy(progFiles, L"C:\\Program Files");
    }
    swprintf(out, outCap, L"%ls\\%ls", progFiles, APP_NAME);
}

static BOOL read_existing_install_dir(WCHAR *out, size_t outCap) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, REG_UNINST_KEY, 0,
                      KEY_READ | reg_native_view(), &hKey) != ERROR_SUCCESS) {
        return FALSE;
    }
    WCHAR buf[MAX_PATH];
    DWORD cb = sizeof(buf);
    DWORD type = 0;
    BOOL ok = (RegQueryValueExW(hKey, L"InstallLocation", NULL, &type, (LPBYTE)buf, &cb) == ERROR_SUCCESS &&
               (type == REG_SZ || type == REG_EXPAND_SZ) && buf[0] != L'\0');
    RegCloseKey(hKey);
    if (ok) {
        wcsncpy(out, buf, outCap - 1);
        out[outCap - 1] = L'\0';
    }
    return ok;
}

static void ensure_dir_recursive(const WCHAR *path) {
    WCHAR tmp[MAX_PATH];
    wcsncpy(tmp, path, MAX_PATH - 1);
    tmp[MAX_PATH - 1] = L'\0';
    size_t len = wcslen(tmp);
    while (len > 3 && (tmp[len - 1] == L'\\' || tmp[len - 1] == L'/')) {
        tmp[--len] = L'\0';
    }
    for (WCHAR *p = tmp + 3; *p; p++) {
        if (*p == L'\\' || *p == L'/') {
            WCHAR ch = *p;
            *p = L'\0';
            CreateDirectoryW(tmp, NULL);
            *p = ch;
        }
    }
    CreateDirectoryW(tmp, NULL);
}

static BOOL extract_rcdata_to_file(UINT resId, const WCHAR *destPath, DWORD *outSize) {
    HRSRC hRes = FindResourceW(g_hInst, MAKEINTRESOURCEW(resId), MAKEINTRESOURCEW(10)); /* RT_RCDATA */
    if (!hRes) return FALSE;
    DWORD sz = SizeofResource(g_hInst, hRes);
    if (sz == 0) return FALSE;
    HGLOBAL hMem = LoadResource(g_hInst, hRes);
    if (!hMem) return FALSE;
    const void *pData = LockResource(hMem);
    if (!pData) return FALSE;

    HANDLE hFile = CreateFileW(destPath, GENERIC_WRITE, 0, NULL,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return FALSE;

    DWORD written = 0;
    BOOL ok = WriteFile(hFile, pData, sz, &written, NULL) && (written == sz);
    CloseHandle(hFile);
    if (outSize && ok) *outSize = sz;
    return ok;
}

static DWORD run_hidden_process(const WCHAR *cmdLine, DWORD timeoutMs) {
    WCHAR mutableCmd[MAX_PATH * 3];
    wcsncpy(mutableCmd, cmdLine, (MAX_PATH * 3) - 1);
    mutableCmd[(MAX_PATH * 3) - 1] = L'\0';

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    if (!CreateProcessW(NULL, mutableCmd, NULL, NULL, FALSE,
                        CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        return (DWORD)-1;
    }
    WaitForSingleObject(pi.hProcess, timeoutMs);
    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return exitCode;
}

static void stop_running_instances(void) {
    const WCHAR *classes[] = {
        APP_WND_CLASS_CORE,
        APP_WND_CLASS_CFG,
        APP_WND_CLASS_LEGACY
    };
    for (size_t i = 0; i < sizeof(classes) / sizeof(classes[0]); i++) {
        HWND w = FindWindowW(classes[i], NULL);
        if (w) {
            PostMessageW(w, WM_CLOSE, 0, 0);
        }
    }
    Sleep(450);

    const WCHAR *procs[] = {
        APP_EXE_NAME,
        CFG_EXE_NAME,
        L"A42AcpiPlus.exe",
        L"A42AcpiPlusConfigurator.exe",
        L"AsusFnListener.exe"
    };
    for (size_t i = 0; i < sizeof(procs) / sizeof(procs[0]); i++) {
        WCHAR cmd[256];
        swprintf(cmd, 256, L"taskkill.exe /F /IM \"%ls\"", procs[i]);
        run_hidden_process(cmd, 5000);
    }
    Sleep(200);
}

static void remove_legacy_start_menu_shortcuts(void) {
    WCHAR progData[MAX_PATH] = L"";
    if (GetEnvironmentVariableW(L"ProgramData", progData, MAX_PATH) == 0) return;

    const WCHAR *legacyFolders[] = { L"ASUS Fn Listener", L"A42 ACPI+" };
    for (size_t i = 0; i < sizeof(legacyFolders) / sizeof(legacyFolders[0]); i++) {
        WCHAR dir[MAX_PATH * 2];
        swprintf(dir, MAX_PATH * 2, L"%ls\\Microsoft\\Windows\\Start Menu\\Programs\\%ls",
                 progData, legacyFolders[i]);
        WCHAR pat[MAX_PATH * 2];
        swprintf(pat, MAX_PATH * 2, L"%ls\\*", dir);
        WIN32_FIND_DATAW fd;
        HANDLE hFind = FindFirstFileW(pat, &fd);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                WCHAR fpath[MAX_PATH * 2];
                swprintf(fpath, MAX_PATH * 2, L"%ls\\%ls", dir, fd.cFileName);
                DeleteFileW(fpath);
            } while (FindNextFileW(hFind, &fd));
            FindClose(hFind);
        }
        RemoveDirectoryW(dir);
    }
}

static void delete_run_entries_all(void) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_RUN_KEY, 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        RegDeleteValueW(hKey, REG_RUN_VAL);
        RegDeleteValueW(hKey, REG_RUN_VAL_LEGACY);
        RegCloseKey(hKey);
    }
    REGSAM views[2] = { reg_native_view(), g_is_64_os ? KEY_WOW64_32KEY : 0 };
    for (int i = 0; i < (g_is_64_os ? 2 : 1); i++) {
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, REG_RUN_KEY, 0, KEY_SET_VALUE | views[i], &hKey) == ERROR_SUCCESS) {
            RegDeleteValueW(hKey, REG_RUN_VAL);
            RegDeleteValueW(hKey, REG_RUN_VAL_LEGACY);
            RegCloseKey(hKey);
        }
    }
}

static void reg_write_sz(HKEY hKey, const WCHAR *name, const WCHAR *val) {
    RegSetValueExW(hKey, name, 0, REG_SZ,
                   (const BYTE *)val, (DWORD)((wcslen(val) + 1) * sizeof(WCHAR)));
}

static void reg_write_dword(HKEY hKey, const WCHAR *name, DWORD val) {
    RegSetValueExW(hKey, name, 0, REG_DWORD, (const BYTE *)&val, sizeof(val));
}

static void register_control_panel_configurator(const WCHAR *cfgPath) {
    REGSAM view = reg_native_view();
    HKEY hKey = NULL;

    /* 1. CLSID root: Display name, InfoTip, Canonical ApplicationName, Category 2 (Hardware & Sound) */
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, CPL_CFG_CLSID_KEY, 0, NULL, 0,
                        KEY_SET_VALUE | view, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        reg_write_sz(hKey, NULL, L"A42 ACPI+ Configurator");
        reg_write_sz(hKey, L"InfoTip",
                     L"Configure A42 ACPI+ hotkeys, native flyouts, and ASUS ATK0100 settings");
        reg_write_sz(hKey, L"System.ApplicationName", CPL_CFG_APP_NAME);
        reg_write_sz(hKey, L"System.ControlPanel.Category", L"2");
        RegCloseKey(hKey);
    }

    /* 2. DefaultIcon: A42 ACPI+ emblem */
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, CPL_CFG_ICON_KEY, 0, NULL, 0,
                        KEY_SET_VALUE | view, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        WCHAR iconVal[MAX_PATH * 2 + 8];
        swprintf(iconVal, MAX_PATH * 2 + 8, L"%ls,0", cfgPath);
        reg_write_sz(hKey, NULL, iconVal);
        RegCloseKey(hKey);
    }

    /* 3. Shell\Open\Command: launch A42ACPIPlus_Configurator.exe */
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, CPL_CFG_CMD_KEY, 0, NULL, 0,
                        KEY_SET_VALUE | view, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        WCHAR cmdVal[MAX_PATH * 2 + 8];
        swprintf(cmdVal, MAX_PATH * 2 + 8, L"\"%ls\"", cfgPath);
        reg_write_sz(hKey, NULL, cmdVal);
        RegCloseKey(hKey);
    }

    /* 4. Control Panel NameSpace registration */
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, CPL_CFG_NAMESPACE_KEY, 0, NULL, 0,
                        KEY_SET_VALUE | view, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        reg_write_sz(hKey, NULL, L"A42 ACPI+ Configurator");
        RegCloseKey(hKey);
    }

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
}

static void unregister_control_panel_configurator(void) {
    REGSAM views[2] = { reg_native_view(), g_is_64_os ? KEY_WOW64_32KEY : 0 };
    for (int i = 0; i < (g_is_64_os ? 2 : 1); i++) {
        REGSAM v = views[i];
        RegDeleteKeyExW(HKEY_LOCAL_MACHINE, CPL_CFG_NAMESPACE_KEY, v, 0);
        RegDeleteKeyExW(HKEY_LOCAL_MACHINE, CPL_CFG_CMD_KEY,       v, 0);
        RegDeleteKeyExW(HKEY_LOCAL_MACHINE, CPL_CFG_OPEN_KEY,      v, 0);
        RegDeleteKeyExW(HKEY_LOCAL_MACHINE, CPL_CFG_SHELL_KEY,     v, 0);
        RegDeleteKeyExW(HKEY_LOCAL_MACHINE, CPL_CFG_ICON_KEY,      v, 0);
        RegDeleteKeyExW(HKEY_LOCAL_MACHINE, CPL_CFG_CLSID_KEY,     v, 0);
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
}

static void launch_unelevated(const WCHAR *exePath) {
    WCHAR winDir[MAX_PATH] = L"C:\\Windows";
    GetWindowsDirectoryW(winDir, MAX_PATH);
    WCHAR explorerPath[MAX_PATH * 2];
    swprintf(explorerPath, MAX_PATH * 2, L"%ls\\explorer.exe", winDir);
    WCHAR params[MAX_PATH * 2];
    swprintf(params, MAX_PATH * 2, L"\"%ls\"", exePath);
    ShellExecuteW(NULL, L"open", explorerPath, params, NULL, SW_SHOWNORMAL);
}

static void notify_progress(int pct, int stepIdx, int stepState, const WCHAR *status) {
    g_progress = pct;
    if (stepIdx >= 0 && stepIdx < 4) {
        g_step_states[stepIdx] = stepState;
    }
    if (status) {
        wcsncpy(g_status_text, status, 159);
        g_status_text[159] = L'\0';
    }
    if (g_hwnd) {
        PostMessageW(g_hwnd, WM_APP_PROGRESS, 0, 0);
    }
}

static BOOL perform_install_work(void) {
    g_driver_ok = TRUE;
    g_error_text[0] = L'\0';
    for (int i = 0; i < 4; i++) g_step_states[i] = 0;

    /* Step 0: Stop running instances */
    notify_progress(12, 0, 1, L"Stopping any running A42 ACPI+ / legacy instances...");
    stop_running_instances();
    remove_legacy_start_menu_shortcuts();
    notify_progress(24, 0, 2, L"Old instances stopped.");

    /* Step 1: Extract binaries & uninstaller */
    notify_progress(32, 1, 1, g_is_64_os
                    ? L"Extracting 64-bit A42 ACPI+ & Configurator..."
                    : L"Extracting 32-bit A42 ACPI+ & Configurator...");
    ensure_dir_recursive(g_install_dir);

    /* Remove any old-named binaries from earlier test builds in the same folder */
    {
        WCHAR oldPath[MAX_PATH * 2];
        swprintf(oldPath, MAX_PATH * 2, L"%ls\\A42AcpiPlus.exe", g_install_dir);
        DeleteFileW(oldPath);
        swprintf(oldPath, MAX_PATH * 2, L"%ls\\A42AcpiPlusConfigurator.exe", g_install_dir);
        DeleteFileW(oldPath);
    }

    WCHAR appPath[MAX_PATH * 2];
    WCHAR cfgPath[MAX_PATH * 2];
    WCHAR readmePath[MAX_PATH * 2];
    WCHAR uninstPath[MAX_PATH * 2];
    swprintf(appPath,    MAX_PATH * 2, L"%ls\\%ls", g_install_dir, APP_EXE_NAME);
    swprintf(cfgPath,    MAX_PATH * 2, L"%ls\\%ls", g_install_dir, CFG_EXE_NAME);
    swprintf(readmePath, MAX_PATH * 2, L"%ls\\README.md", g_install_dir);
    swprintf(uninstPath, MAX_PATH * 2, L"%ls\\%ls", g_install_dir, UNINST_EXE_NAME);

    DWORD szApp = 0, szCfg = 0, szReadme = 0;
    if (!extract_rcdata_to_file(g_is_64_os ? IDR_APP_X64 : IDR_APP_X86, appPath, &szApp)) {
        wcsncpy(g_error_text, L"Failed to write A42ACPIPlus.exe. Check folder permissions or antivirus.", 255);
        return FALSE;
    }
    notify_progress(45, 1, 1, L"Extracting A42ACPIPlus_Configurator.exe...");
    if (!extract_rcdata_to_file(g_is_64_os ? IDR_CFG_X64 : IDR_CFG_X86, cfgPath, &szCfg)) {
        wcsncpy(g_error_text, L"Failed to write A42ACPIPlus_Configurator.exe.", 255);
        return FALSE;
    }
    extract_rcdata_to_file(IDR_README, readmePath, &szReadme);

    /* Copy self as Uninstall.exe (unless already executing from Uninstall.exe) */
    WCHAR selfPath[MAX_PATH];
    DWORD szUninst = 0;
    if (GetModuleFileNameW(NULL, selfPath, MAX_PATH) > 0) {
        if (_wcsicmp(selfPath, uninstPath) != 0) {
            CopyFileW(selfPath, uninstPath, FALSE);
        }
        WIN32_FILE_ATTRIBUTE_DATA fad;
        if (GetFileAttributesExW(uninstPath, GetFileExInfoStandard, &fad)) {
            szUninst = fad.nFileSizeLow;
        }
    }
    notify_progress(58, 1, 2, L"Core files extracted.");

    /* Step 2: Signed ATK0100 driver */
    if (g_opt_driver) {
        notify_progress(66, 2, 1, L"Installing / verifying official signed ASUS ATK0100 driver...");
        WCHAR drvCmd[MAX_PATH * 2 + 64];
        swprintf(drvCmd, MAX_PATH * 2 + 64, L"\"%ls\" --install-driver-only", appPath);
        DWORD rc = run_hidden_process(drvCmd, 45000);
        g_driver_ok = (rc == 0);
        notify_progress(84, 2, 2, g_driver_ok
                        ? L"Signed ASUS ATK0100 driver ready."
                        : L"ATK0100 driver check finished (already installed or reboot needed).");
    } else {
        notify_progress(84, 2, 3, L"Driver installation skipped.");
    }

    /* Step 3: Registry (Control Panel + Autostart + Apps & Features Uninstaller + Legacy cleanup) */
    notify_progress(90, 3, 1, L"Registering Control Panel item, startup & uninstaller...");
    register_control_panel_configurator(cfgPath);

    delete_run_entries_all();
    if (g_opt_autostart) {
        HKEY hRun = NULL;
        if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, REG_RUN_KEY, 0, NULL, 0,
                            KEY_SET_VALUE | reg_native_view(), NULL, &hRun, NULL) == ERROR_SUCCESS) {
            WCHAR quotedApp[MAX_PATH * 2 + 8];
            swprintf(quotedApp, MAX_PATH * 2 + 8, L"\"%ls\"", appPath);
            reg_write_sz(hRun, REG_RUN_VAL, quotedApp);
            RegCloseKey(hRun);
        }
    }

    /* Clean legacy Uninstall entry from v1.2 if upgrading */
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, REG_UNINST_KEY_LEGACY, reg_native_view(), 0);
    if (g_is_64_os) {
        RegDeleteKeyExW(HKEY_LOCAL_MACHINE, REG_UNINST_KEY_LEGACY, KEY_WOW64_32KEY, 0);
    }

    HKEY hUn = NULL;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, REG_UNINST_KEY, 0, NULL, 0,
                        KEY_SET_VALUE | reg_native_view(), NULL, &hUn, NULL) == ERROR_SUCCESS) {
        WCHAR iconVal[MAX_PATH * 2 + 8];
        WCHAR unCmd[MAX_PATH * 2 + 32];
        WCHAR quietUnCmd[MAX_PATH * 2 + 40];
        swprintf(iconVal,    MAX_PATH * 2 + 8,  L"%ls,0", appPath);
        swprintf(unCmd,      MAX_PATH * 2 + 32, L"\"%ls\" --uninstall", uninstPath);
        swprintf(quietUnCmd, MAX_PATH * 2 + 40, L"\"%ls\" /S --uninstall", uninstPath);

        DWORD estKb = (szApp + szCfg + szReadme + szUninst + 1023u) / 1024u;
        reg_write_sz(hUn, L"DisplayName",          APP_NAME);
        reg_write_sz(hUn, L"DisplayVersion",       APP_VERSION);
        reg_write_sz(hUn, L"Publisher",            APP_PUBLISHER);
        reg_write_sz(hUn, L"URLInfoAbout",         APP_REPO_URL);
        reg_write_sz(hUn, L"DisplayIcon",          iconVal);
        reg_write_sz(hUn, L"InstallLocation",      g_install_dir);
        reg_write_sz(hUn, L"UninstallString",      unCmd);
        reg_write_sz(hUn, L"QuietUninstallString", quietUnCmd);
        reg_write_dword(hUn, L"NoModify",          1);
        reg_write_dword(hUn, L"NoRepair",          1);
        reg_write_dword(hUn, L"EstimatedSize",     estKb);
        RegCloseKey(hUn);
    }

    notify_progress(100, 3, 2, L"Installation complete!");
    Sleep(250);
    return TRUE;
}

static BOOL perform_uninstall_work(void) {
    for (int i = 0; i < 4; i++) g_step_states[i] = 0;

    notify_progress(20, 0, 1, L"Stopping A42 ACPI+ and Configurator...");
    stop_running_instances();
    notify_progress(40, 0, 2, L"Processes stopped.");

    notify_progress(55, 1, 1, L"Removing Control Panel item, autostart & registry entries...");
    unregister_control_panel_configurator();
    delete_run_entries_all();
    remove_legacy_start_menu_shortcuts();
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, REG_UNINST_KEY, reg_native_view(), 0);
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, REG_UNINST_KEY_LEGACY, reg_native_view(), 0);
    if (g_is_64_os) {
        RegDeleteKeyExW(HKEY_LOCAL_MACHINE, REG_UNINST_KEY, KEY_WOW64_32KEY, 0);
        RegDeleteKeyExW(HKEY_LOCAL_MACHINE, REG_UNINST_KEY_LEGACY, KEY_WOW64_32KEY, 0);
    }
    notify_progress(75, 1, 2, L"Registry & Control Panel entries removed.");

    notify_progress(85, 2, 1, L"Deleting installed binaries...");
    WCHAR fpath[MAX_PATH * 2];
    const WCHAR *files[] = {
        APP_EXE_NAME,
        CFG_EXE_NAME,
        L"A42AcpiPlus.exe",
        L"A42AcpiPlusConfigurator.exe",
        L"README.md"
    };
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        swprintf(fpath, MAX_PATH * 2, L"%ls\\%ls", g_install_dir, files[i]);
        DeleteFileW(fpath);
    }

    WCHAR selfPath[MAX_PATH];
    WCHAR uninstPath[MAX_PATH * 2];
    swprintf(uninstPath, MAX_PATH * 2, L"%ls\\%ls", g_install_dir, UNINST_EXE_NAME);
    if (GetModuleFileNameW(NULL, selfPath, MAX_PATH) > 0 && _wcsicmp(selfPath, uninstPath) == 0) {
        g_self_delete_on_exit = TRUE;
    } else {
        DeleteFileW(uninstPath);
        RemoveDirectoryW(g_install_dir);
    }

    notify_progress(100, 2, 2, L"A42 ACPI+ has been removed.");
    Sleep(200);
    return TRUE;
}

static DWORD WINAPI install_thread_proc(LPVOID param) {
    (void)param;
    BOOL ok = perform_install_work();
    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_DONE, ok ? 1 : 0, 0);
    return 0;
}

static DWORD WINAPI uninstall_thread_proc(LPVOID param) {
    (void)param;
    BOOL ok = perform_uninstall_work();
    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_DONE, ok ? 1 : 0, 0);
    return 0;
}

static void schedule_self_delete(void) {
    WCHAR selfPath[MAX_PATH];
    if (GetModuleFileNameW(NULL, selfPath, MAX_PATH) == 0) return;
    WCHAR cmd[MAX_PATH * 3 + 128];
    swprintf(cmd, MAX_PATH * 3 + 128,
             L"cmd.exe /C ping -n 2 127.0.0.1 >NUL & del /F /Q \"%ls\" & rmdir \"%ls\"",
             selfPath, g_install_dir);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

/* ---- Custom GDI Drawing Helpers ---- */

static HFONT make_font(int pt, int weight, BOOL italic) {
    return CreateFontW(-MulDiv(pt, g_dpi, 72), 0, 0, 0, weight,
                       italic ? TRUE : FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
}

static void fill_solid_rect(HDC hdc, const RECT *rc, COLORREF col) {
    HBRUSH br = CreateSolidBrush(col);
    FillRect(hdc, rc, br);
    DeleteObject(br);
}

static void draw_round_box(HDC hdc, const RECT *rc, int r, COLORREF fill, COLORREF border, int borderW) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = borderW > 0 ? CreatePen(PS_SOLID, borderW, border) : (HPEN)GetStockObject(NULL_PEN);
    HGDIOBJ ob = SelectObject(hdc, br);
    HGDIOBJ op = SelectObject(hdc, pen);
    RoundRect(hdc, rc->left, rc->top, rc->right, rc->bottom, r * 2, r * 2);
    SelectObject(hdc, ob);
    SelectObject(hdc, op);
    DeleteObject(br);
    if (borderW > 0) DeleteObject(pen);
}

static void fill_gradient_round_rect(HDC hdc, const RECT *rc, int r,
                                     COLORREF cLeft, COLORREF cRight, COLORREF borderCol) {
    int saved = SaveDC(hdc);
    BeginPath(hdc);
    RoundRect(hdc, rc->left, rc->top, rc->right, rc->bottom, r * 2, r * 2);
    EndPath(hdc);
    SelectClipPath(hdc, RGN_AND);

    TRIVERTEX v[2];
    v[0].x     = rc->left;
    v[0].y     = rc->top;
    v[0].Red   = (COLOR16)(GetRValue(cLeft) << 8);
    v[0].Green = (COLOR16)(GetGValue(cLeft) << 8);
    v[0].Blue  = (COLOR16)(GetBValue(cLeft) << 8);
    v[0].Alpha = 0xFF00;

    v[1].x     = rc->right;
    v[1].y     = rc->bottom;
    v[1].Red   = (COLOR16)(GetRValue(cRight) << 8);
    v[1].Green = (COLOR16)(GetGValue(cRight) << 8);
    v[1].Blue  = (COLOR16)(GetBValue(cRight) << 8);
    v[1].Alpha = 0xFF00;

    GRADIENT_RECT gr = { 0, 1 };
    GradientFill(hdc, v, 2, &gr, 1, GRADIENT_FILL_RECT_H);
    RestoreDC(hdc, saved);

    HPEN pen = CreatePen(PS_SOLID, S(1), borderCol);
    HGDIOBJ ob = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    HGDIOBJ op = SelectObject(hdc, pen);
    RoundRect(hdc, rc->left, rc->top, rc->right, rc->bottom, r * 2, r * 2);
    SelectObject(hdc, ob);
    SelectObject(hdc, op);
    DeleteObject(pen);
}

static void draw_toggle_switch(HDC hdc, int x, int y, BOOL on) {
    int tw = S(42);
    int th = S(22);
    RECT track = { x, y, x + tw, y + th };
    if (on) {
        fill_gradient_round_rect(hdc, &track, th / 2,
                                 RGB(0, 118, 255), RGB(0, 212, 255), RGB(80, 225, 255));
    } else {
        draw_round_box(hdc, &track, th / 2, RGB(24, 33, 49), RGB(48, 66, 94), S(1));
    }

    int pad = S(3);
    int kd = th - pad * 2;
    int kx = on ? (x + tw - pad - kd) : (x + pad);
    int ky = y + pad;
    HBRUSH kb = CreateSolidBrush(on ? RGB(255, 255, 255) : RGB(130, 150, 178));
    HGDIOBJ ob = SelectObject(hdc, kb);
    HGDIOBJ op = SelectObject(hdc, GetStockObject(NULL_PEN));
    Ellipse(hdc, kx, ky, kx + kd, ky + kd);
    SelectObject(hdc, ob);
    SelectObject(hdc, op);
    DeleteObject(kb);
}

/* ---- Layout Geometry Helpers ---- */

static RECT rc_minimize(void) { RECT r = { S(WIN_W - 76), S(8), S(WIN_W - 42), S(34) }; return r; }
static RECT rc_close(void)    { RECT r = { S(WIN_W - 40), S(8), S(WIN_W - 8),  S(34) }; return r; }

static RECT rc_browse_btn(void) { RECT r = { S(652), S(132), S(728), S(166) }; return r; }
static RECT rc_opt_driver(void) { RECT r = { S(312), S(186), S(728), S(246) }; return r; }
static RECT rc_opt_auto(void)   { RECT r = { S(312), S(258), S(728), S(318) }; return r; }
static RECT rc_primary_setup(void) { RECT r = { S(312), S(374), S(728), S(422) }; return r; }

static RECT rc_opt_launch(void) { RECT r = { S(312), S(230), S(728), S(286) }; return r; }
static RECT rc_secondary_done(void) { RECT r = { S(312), S(356), S(512), S(402) }; return r; }
static RECT rc_primary_done(void)   { RECT r = { S(524), S(356), S(728), S(402) }; return r; }
static RECT rc_github_link(void)    { RECT r = { S(312), S(418), S(728), S(442) }; return r; }

static RECT rc_secondary_uninst(void) { RECT r = { S(312), S(368), S(480), S(416) }; return r; }
static RECT rc_primary_uninst(void)   { RECT r = { S(494), S(368), S(728), S(416) }; return r; }

static HitZone hit_test_point(POINT pt) {
    RECT r;
    r = rc_close();    if (PtInRect(&r, pt)) return HIT_CLOSE;
    r = rc_minimize(); if (PtInRect(&r, pt)) return HIT_MINIMIZE;

    if (g_page == PAGE_SETUP) {
        r = rc_browse_btn();    if (PtInRect(&r, pt)) return HIT_BROWSE;
        r = rc_opt_driver();    if (PtInRect(&r, pt)) return HIT_OPT_DRIVER;
        r = rc_opt_auto();      if (PtInRect(&r, pt)) return HIT_OPT_AUTOSTART;
        r = rc_primary_setup(); if (PtInRect(&r, pt)) return HIT_PRIMARY_BTN;
    } else if (g_page == PAGE_DONE) {
        r = rc_opt_launch();     if (PtInRect(&r, pt)) return HIT_OPT_LAUNCH;
        r = rc_secondary_done(); if (PtInRect(&r, pt)) return HIT_SECONDARY_BTN;
        r = rc_primary_done();   if (PtInRect(&r, pt)) return HIT_PRIMARY_BTN;
        r = rc_github_link();    if (PtInRect(&r, pt)) return HIT_GITHUB_LINK;
    } else if (g_page == PAGE_ERROR) {
        r = rc_primary_setup(); if (PtInRect(&r, pt)) return HIT_PRIMARY_BTN;
    } else if (g_page == PAGE_UNINST_CONFIRM) {
        r = rc_secondary_uninst(); if (PtInRect(&r, pt)) return HIT_SECONDARY_BTN;
        r = rc_primary_uninst();   if (PtInRect(&r, pt)) return HIT_PRIMARY_BTN;
    } else if (g_page == PAGE_UNINST_DONE) {
        r = rc_primary_setup(); if (PtInRect(&r, pt)) return HIT_PRIMARY_BTN;
    }
    return HIT_NONE;
}

/* ---- Main Paint Routine (Double-Buffered) ---- */

static void paint_hero_column(HDC hdc) {
    RECT heroRc = { 0, 0, S(HERO_W), S(WIN_H) };
    if (g_hero_bmp) {
        HDC bdc = CreateCompatibleDC(hdc);
        HGDIOBJ ob = SelectObject(bdc, g_hero_bmp);
        BITMAP bm;
        GetObjectW(g_hero_bmp, sizeof(bm), &bm);
        SetStretchBltMode(hdc, HALFTONE);
        SetBrushOrgEx(hdc, 0, 0, NULL);
        StretchBlt(hdc, 0, 0, S(HERO_W), S(WIN_H),
                   bdc, 0, 0, bm.bmWidth, bm.bmHeight, SRCCOPY);
        SelectObject(bdc, ob);
        DeleteDC(bdc);
    } else {
        fill_solid_rect(hdc, &heroRc, RGB(5, 8, 14));
    }

    SetBkMode(hdc, TRANSPARENT);

    /* Title + v1.5 pill below emblem */
    HFONT fTitle = make_font(16, FW_BOLD, FALSE);
    HFONT fBadge = make_font(8, FW_BOLD, FALSE);
    HFONT fItem  = make_font(9, FW_NORMAL, FALSE);
    HFONT fFoot  = make_font(8, FW_NORMAL, FALSE);

    HGDIOBJ of = SelectObject(hdc, fTitle);
    SetTextColor(hdc, RGB(244, 248, 255));
    RECT tr = { S(24), S(236), S(210), S(268) };
    DrawTextW(hdc, L"A42 ACPI+", -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SIZE titleSz = { S(120), S(24) };
    GetTextExtentPoint32W(hdc, L"A42 ACPI+", 9, &titleSz);
    int badgeX = S(24) + titleSz.cx + S(10);
    if (badgeX > S(206)) badgeX = S(206);

    /* Cyan v1.5 version badge */
    RECT br = { badgeX, S(243), badgeX + S(46), S(263) };
    draw_round_box(hdc, &br, S(9), RGB(6, 36, 62), RGB(0, 198, 255), S(1));
    SelectObject(hdc, fBadge);
    SetTextColor(hdc, RGB(88, 224, 255));
    DrawTextW(hdc, L"v1.5", -1, &br, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    /* Glowing accent bar */
    RECT bar = { S(24), S(275), S(110), S(278) };
    fill_gradient_round_rect(hdc, &bar, S(1), RGB(0, 224, 255), RGB(0, 96, 255), RGB(0, 180, 255));

    /* Feature bullets */
    const WCHAR *feats[3] = {
        L"Official Signed ATK0100 Driver",
        L"Native Flyouts & Wireless LED",
        L"Configurator in Control Panel"
    };
    SelectObject(hdc, fItem);
    for (int i = 0; i < 3; i++) {
        int y = S(296 + i * 28);
        HBRUSH dotBr = CreateSolidBrush(RGB(0, 206, 255));
        HGDIOBJ odb = SelectObject(hdc, dotBr);
        HGDIOBJ odp = SelectObject(hdc, GetStockObject(NULL_PEN));
        Ellipse(hdc, S(26), y + S(6), S(32), y + S(12));
        SelectObject(hdc, odb);
        SelectObject(hdc, odp);
        DeleteObject(dotBr);

        SetTextColor(hdc, RGB(188, 208, 232));
        RECT fr = { S(42), y, S(264), y + S(20) };
        DrawTextW(hdc, feats[i], -1, &fr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    /* Bottom hardware compatibility tag */
    SelectObject(hdc, fFoot);
    SetTextColor(hdc, RGB(105, 132, 168));
    RECT footRc = { S(24), S(418), S(260), S(442) };
    DrawTextW(hdc, g_is_64_os ? L"Tested on ASUS A42F · 64-bit OS" : L"Tested on ASUS A42F · 32-bit OS",
              -1, &footRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, of);
    DeleteObject(fTitle);
    DeleteObject(fBadge);
    DeleteObject(fItem);
    DeleteObject(fFoot);
}

static void paint_window_controls(HDC hdc) {
    /* Minimize button */
    RECT rMin = rc_minimize();
    if (g_hover == HIT_MINIMIZE) {
        draw_round_box(hdc, &rMin, S(6), RGB(25, 36, 56), RGB(40, 62, 95), S(1));
    }
    HPEN pMin = CreatePen(PS_SOLID, S(2), g_hover == HIT_MINIMIZE ? RGB(230, 242, 255) : RGB(140, 164, 195));
    HGDIOBJ op = SelectObject(hdc, pMin);
    int mx = (rMin.left + rMin.right) / 2;
    int my = (rMin.top + rMin.bottom) / 2 + S(2);
    MoveToEx(hdc, mx - S(5), my, NULL);
    LineTo(hdc, mx + S(6), my);
    SelectObject(hdc, op);
    DeleteObject(pMin);

    /* Close button */
    RECT rCls = rc_close();
    if (g_hover == HIT_CLOSE) {
        draw_round_box(hdc, &rCls, S(6), RGB(210, 38, 60), RGB(240, 72, 92), S(1));
    }
    HPEN pCls = CreatePen(PS_SOLID, S(2), g_hover == HIT_CLOSE ? RGB(255, 255, 255) : RGB(140, 164, 195));
    op = SelectObject(hdc, pCls);
    int cx = (rCls.left + rCls.right) / 2;
    int cy = (rCls.top + rCls.bottom) / 2;
    int d = S(4);
    MoveToEx(hdc, cx - d, cy - d, NULL); LineTo(hdc, cx + d + 1, cy + d + 1);
    MoveToEx(hdc, cx + d, cy - d, NULL); LineTo(hdc, cx - d - 1, cy + d + 1);
    SelectObject(hdc, op);
    DeleteObject(pCls);
}

static void paint_right_header(HDC hdc, const WCHAR *eyebrow, const WCHAR *heading) {
    HFONT fEye  = make_font(8, FW_BOLD, FALSE);
    HFONT fHead = make_font(17, FW_BOLD, FALSE);

    HGDIOBJ of = SelectObject(hdc, fEye);
    SetTextColor(hdc, RGB(0, 200, 255));
    RECT re = { S(312), S(38), S(660), S(56) };
    DrawTextW(hdc, eyebrow, -1, &re, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, fHead);
    SetTextColor(hdc, RGB(244, 248, 255));
    RECT rh = { S(312), S(56), S(728), S(90) };
    DrawTextW(hdc, heading, -1, &rh, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    RECT div = { S(312), S(98), S(728), S(99) };
    fill_solid_rect(hdc, &div, RGB(24, 36, 56));

    SelectObject(hdc, of);
    DeleteObject(fEye);
    DeleteObject(fHead);
}

static void paint_toggle_card(HDC hdc, RECT card, BOOL on, BOOL hovered,
                              const WCHAR *title, const WCHAR *sub) {
    COLORREF bg = hovered ? RGB(18, 28, 45) : RGB(14, 21, 34);
    COLORREF bd = on ? (hovered ? RGB(0, 185, 255) : RGB(16, 82, 138))
                     : (hovered ? RGB(54, 74, 104) : RGB(28, 40, 60));
    draw_round_box(hdc, &card, S(10), bg, bd, S(1));

    HFONT fT = make_font(10, FW_SEMIBOLD, FALSE);
    HFONT fS = make_font(8, FW_NORMAL, FALSE);
    HGDIOBJ of = SelectObject(hdc, fT);

    SetTextColor(hdc, RGB(236, 244, 255));
    RECT rt = { card.left + S(16), card.top + S(10), card.right - S(72), card.top + S(31) };
    DrawTextW(hdc, title, -1, &rt, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, fS);
    SetTextColor(hdc, RGB(130, 154, 186));
    RECT rs = { card.left + S(16), card.top + S(31), card.right - S(72), card.bottom - S(8) };
    DrawTextW(hdc, sub, -1, &rs, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    draw_toggle_switch(hdc, card.right - S(58), (card.top + card.bottom - S(22)) / 2, on);

    SelectObject(hdc, of);
    DeleteObject(fT);
    DeleteObject(fS);
}

static void paint_page_setup(HDC hdc) {
    paint_right_header(hdc, L"CUSTOM HARDWARE SETUP",
                       g_is_upgrade ? L"Upgrade A42 ACPI+ to v1.5" : L"Install A42 ACPI+");

    HFONT fLbl  = make_font(8, FW_BOLD, FALSE);
    HFONT fPath = make_font(9, FW_NORMAL, FALSE);
    HFONT fBtn  = make_font(9, FW_SEMIBOLD, FALSE);
    HFONT fPri  = make_font(11, FW_BOLD, FALSE);
    HFONT fNote = make_font(8, FW_NORMAL, FALSE);
    HGDIOBJ of  = SelectObject(hdc, fLbl);

    /* Install location label */
    SetTextColor(hdc, RGB(122, 148, 182));
    RECT rl = { S(312), S(112), S(640), S(128) };
    DrawTextW(hdc, L"INSTALL DIRECTORY", -1, &rl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    /* Directory box */
    RECT rBox = { S(312), S(132), S(644), S(166) };
    draw_round_box(hdc, &rBox, S(8), RGB(14, 21, 34), RGB(34, 52, 80), S(1));
    SelectObject(hdc, fPath);
    SetTextColor(hdc, RGB(222, 234, 250));
    RECT rTxt = { rBox.left + S(12), rBox.top, rBox.right - S(10), rBox.bottom };
    DrawTextW(hdc, g_install_dir, -1, &rTxt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_PATH_ELLIPSIS);

    /* Browse button */
    RECT rBrw = rc_browse_btn();
    BOOL brwHov = (g_hover == HIT_BROWSE);
    draw_round_box(hdc, &rBrw, S(8),
                   brwHov ? RGB(22, 36, 58) : RGB(15, 24, 39),
                   brwHov ? RGB(0, 196, 255) : RGB(44, 70, 108), S(1));
    SelectObject(hdc, fBtn);
    SetTextColor(hdc, brwHov ? RGB(110, 230, 255) : RGB(196, 218, 246));
    DrawTextW(hdc, L"BROWSE", -1, &rBrw, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    /* Option toggles */
    paint_toggle_card(hdc, rc_opt_driver(), g_opt_driver, g_hover == HIT_OPT_DRIVER,
                      L"Official Signed ATK0100 Driver",
                      L"Install or verify embedded ASUS-signed driver (no unsigned code)");
    paint_toggle_card(hdc, rc_opt_auto(), g_opt_autostart, g_hover == HIT_OPT_AUTOSTART,
                      L"Start Automatically with Windows",
                      L"Run silently in the System Tray every time Windows boots");

    /* Concise note */
    SelectObject(hdc, fNote);
    SetTextColor(hdc, RGB(112, 138, 172));
    RECT rNote = { S(312), S(330), S(728), S(356) };
    DrawTextW(hdc, L"Registers A42 ACPI+ Configurator in Control Panel  ·  No Start Menu shortcuts",
              -1, &rNote, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    /* Primary electric-blue install button */
    RECT rPri = rc_primary_setup();
    BOOL priHov = (g_hover == HIT_PRIMARY_BTN);
    fill_gradient_round_rect(hdc, &rPri, S(10),
                             priHov ? RGB(0, 130, 255) : RGB(0, 104, 242),
                             priHov ? RGB(20, 224, 255) : RGB(0, 196, 255),
                             priHov ? RGB(140, 242, 255) : RGB(40, 206, 255));
    SelectObject(hdc, fPri);
    SetTextColor(hdc, RGB(255, 255, 255));
    DrawTextW(hdc, g_is_upgrade ? L"UPGRADE TO A42 ACPI+ v1.5" : L"INSTALL A42 ACPI+",
              -1, &rPri, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, of);
    DeleteObject(fLbl);
    DeleteObject(fPath);
    DeleteObject(fBtn);
    DeleteObject(fPri);
    DeleteObject(fNote);
}

static void paint_progress_steps(HDC hdc, const WCHAR **steps, int count) {
    HFONT fPct  = make_font(12, FW_BOLD, FALSE);
    HFONT fStat = make_font(9, FW_NORMAL, FALSE);
    HFONT fStep = make_font(9, FW_SEMIBOLD, FALSE);
    HGDIOBJ of  = SelectObject(hdc, fStat);

    /* Status & Percentage */
    SetTextColor(hdc, RGB(92, 218, 255));
    RECT rSt = { S(312), S(124), S(668), S(148) };
    DrawTextW(hdc, g_status_text, -1, &rSt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    WCHAR pctBuf[16];
    swprintf(pctBuf, 16, L"%d%%", g_progress);
    SelectObject(hdc, fPct);
    SetTextColor(hdc, RGB(240, 248, 255));
    RECT rPct = { S(668), S(120), S(728), S(150) };
    DrawTextW(hdc, pctBuf, -1, &rPct, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    /* Progress bar track & glowing fill */
    RECT track = { S(312), S(158), S(728), S(172) };
    draw_round_box(hdc, &track, S(7), RGB(16, 25, 42), RGB(34, 54, 84), S(1));
    int fillW = (track.right - track.left) * g_progress / 100;
    if (fillW >= S(14)) {
        RECT fill = { track.left, track.top, track.left + fillW, track.bottom };
        fill_gradient_round_rect(hdc, &fill, S(7), RGB(0, 108, 255), RGB(0, 224, 255), RGB(105, 236, 255));
    }

    /* Step checklist */
    SelectObject(hdc, fStep);
    for (int i = 0; i < count; i++) {
        int y = S(204 + i * 42);
        int st = g_step_states[i];
        RECT row = { S(312), y, S(728), y + S(34) };
        COLORREF rowBg = (st == 1) ? RGB(15, 28, 48) : RGB(12, 18, 29);
        COLORREF rowBd = (st == 1) ? RGB(0, 160, 240) : RGB(24, 34, 52);
        draw_round_box(hdc, &row, S(8), rowBg, rowBd, S(1));

        /* Status indicator dot / checkmark */
        int cx = row.left + S(18);
        int cy = (row.top + row.bottom) / 2;
        if (st == 2) {
            HBRUSH cb = CreateSolidBrush(RGB(0, 198, 150));
            HGDIOBJ ob = SelectObject(hdc, cb);
            HGDIOBJ op = SelectObject(hdc, GetStockObject(NULL_PEN));
            Ellipse(hdc, cx - S(7), cy - S(7), cx + S(7), cy + S(7));
            SelectObject(hdc, ob);
            SelectObject(hdc, op);
            DeleteObject(cb);

            HPEN kp = CreatePen(PS_SOLID, S(2), RGB(6, 22, 18));
            HGDIOBJ okp = SelectObject(hdc, kp);
            MoveToEx(hdc, cx - S(3), cy, NULL);
            LineTo(hdc, cx - S(1), cy + S(3));
            LineTo(hdc, cx + S(4), cy - S(3));
            SelectObject(hdc, okp);
            DeleteObject(kp);
        } else if (st == 1) {
            int pulse = (int)((g_pulse_tick / 120) % 2);
            HBRUSH ab = CreateSolidBrush(pulse ? RGB(0, 224, 255) : RGB(0, 130, 255));
            HGDIOBJ ob = SelectObject(hdc, ab);
            HGDIOBJ op = SelectObject(hdc, GetStockObject(NULL_PEN));
            Ellipse(hdc, cx - S(5), cy - S(5), cx + S(5), cy + S(5));
            SelectObject(hdc, ob);
            SelectObject(hdc, op);
            DeleteObject(ab);
        } else {
            HBRUSH pb = CreateSolidBrush(RGB(52, 70, 98));
            HGDIOBJ ob = SelectObject(hdc, pb);
            HGDIOBJ op = SelectObject(hdc, GetStockObject(NULL_PEN));
            Ellipse(hdc, cx - S(4), cy - S(4), cx + S(4), cy + S(4));
            SelectObject(hdc, ob);
            SelectObject(hdc, op);
            DeleteObject(pb);
        }

        SetTextColor(hdc, st == 2 ? RGB(214, 240, 232)
                        : st == 1 ? RGB(242, 249, 255)
                                  : RGB(104, 126, 158));
        RECT rt = { row.left + S(36), row.top, row.right - S(14), row.bottom };
        DrawTextW(hdc, steps[i], -1, &rt, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    SelectObject(hdc, of);
    DeleteObject(fPct);
    DeleteObject(fStat);
    DeleteObject(fStep);
}

static void paint_page_installing(HDC hdc) {
    paint_right_header(hdc, L"INSTALLING", L"Setting Up A42 ACPI+ v1.5");
    const WCHAR *steps[4] = {
        L"Stop running background instances",
        L"Extract A42 ACPI+ & Configurator",
        g_opt_driver ? L"Install official signed ATK0100 driver" : L"Driver installation (skipped)",
        L"Register Control Panel, startup & uninstaller"
    };
    paint_progress_steps(hdc, steps, 4);
}

static void paint_page_done(HDC hdc) {
    paint_right_header(hdc, L"INSTALLATION COMPLETE", L"A42 ACPI+ v1.5 is Ready");

    HFONT fBody = make_font(9, FW_NORMAL, FALSE);
    HFONT fBtn  = make_font(9, FW_BOLD, FALSE);
    HFONT fLink = make_font(8, FW_NORMAL, FALSE);
    HGDIOBJ of  = SelectObject(hdc, fBody);

    /* Summary card */
    RECT card = { S(312), S(116), S(728), S(214) };
    draw_round_box(hdc, &card, S(10), RGB(13, 24, 38), RGB(0, 150, 195), S(1));

    /* Checkmark badge */
    int cx = card.left + S(30);
    int cy = (card.top + card.bottom) / 2;
    HBRUSH cb = CreateSolidBrush(RGB(0, 196, 152));
    HGDIOBJ ob = SelectObject(hdc, cb);
    HGDIOBJ op = SelectObject(hdc, GetStockObject(NULL_PEN));
    Ellipse(hdc, cx - S(15), cy - S(15), cx + S(15), cy + S(15));
    SelectObject(hdc, ob);
    SelectObject(hdc, op);
    DeleteObject(cb);

    HPEN kp = CreatePen(PS_SOLID, S(3), RGB(6, 22, 18));
    HGDIOBJ okp = SelectObject(hdc, kp);
    MoveToEx(hdc, cx - S(6), cy, NULL);
    LineTo(hdc, cx - S(1), cy + S(5));
    LineTo(hdc, cx + S(7), cy - S(5));
    SelectObject(hdc, okp);
    DeleteObject(kp);

    WCHAR summary[320];
    swprintf(summary, 320,
             L"Installed %ls A42 ACPI+ and registered A42 ACPI+ Configurator in Windows Control Panel (Hardware and Sound).\n"
             L"You can also right-click the A42 ACPI+ System Tray icon anytime.",
             g_is_64_os ? L"64-bit" : L"32-bit");
    SetTextColor(hdc, RGB(214, 232, 250));
    RECT rs = { card.left + S(58), card.top + S(14), card.right - S(16), card.bottom - S(12) };
    DrawTextW(hdc, summary, -1, &rs, DT_LEFT | DT_WORDBREAK);

    /* Launch toggle card */
    paint_toggle_card(hdc, rc_opt_launch(), g_opt_launch, g_hover == HIT_OPT_LAUNCH,
                      L"Launch A42 ACPI+ Now",
                      L"Start silently in the System Tray when closing setup");

    /* Secondary button: Open Configurator */
    RECT rSec = rc_secondary_done();
    BOOL secHov = (g_hover == HIT_SECONDARY_BTN);
    draw_round_box(hdc, &rSec, S(10),
                   secHov ? RGB(22, 36, 58) : RGB(15, 24, 39),
                   secHov ? RGB(0, 198, 255) : RGB(44, 72, 112), S(1));
    SelectObject(hdc, fBtn);
    SetTextColor(hdc, secHov ? RGB(115, 232, 255) : RGB(212, 230, 252));
    DrawTextW(hdc, L"OPEN CONFIGURATOR", -1, &rSec, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    /* Primary button: Finish */
    RECT rPri = rc_primary_done();
    BOOL priHov = (g_hover == HIT_PRIMARY_BTN);
    fill_gradient_round_rect(hdc, &rPri, S(10),
                             priHov ? RGB(0, 130, 255) : RGB(0, 104, 242),
                             priHov ? RGB(20, 224, 255) : RGB(0, 196, 255),
                             priHov ? RGB(140, 242, 255) : RGB(40, 206, 255));
    SetTextColor(hdc, RGB(255, 255, 255));
    DrawTextW(hdc, L"FINISH", -1, &rPri, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    /* GitHub link */
    SelectObject(hdc, fLink);
    SetTextColor(hdc, g_hover == HIT_GITHUB_LINK ? RGB(96, 226, 255) : RGB(96, 138, 186));
    RECT rLnk = rc_github_link();
    DrawTextW(hdc, L"github.com/MCrganMan/asus-a42-k42_hotkeystuff", -1, &rLnk,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, of);
    DeleteObject(fBody);
    DeleteObject(fBtn);
    DeleteObject(fLink);
}

static void paint_page_error(HDC hdc) {
    paint_right_header(hdc, L"SETUP ERROR", L"Installation Failed");
    HFONT fBody = make_font(10, FW_NORMAL, FALSE);
    HFONT fBtn  = make_font(10, FW_BOLD, FALSE);
    HGDIOBJ of  = SelectObject(hdc, fBody);

    RECT card = { S(312), S(124), S(728), S(246) };
    draw_round_box(hdc, &card, S(10), RGB(36, 14, 22), RGB(210, 56, 78), S(1));
    SetTextColor(hdc, RGB(255, 210, 218));
    RECT rt = { card.left + S(18), card.top + S(18), card.right - S(18), card.bottom - S(18) };
    DrawTextW(hdc, g_error_text[0] ? g_error_text : L"An unexpected error occurred.", -1, &rt,
              DT_LEFT | DT_WORDBREAK);

    RECT rPri = rc_primary_setup();
    BOOL priHov = (g_hover == HIT_PRIMARY_BTN);
    draw_round_box(hdc, &rPri, S(10),
                   priHov ? RGB(205, 44, 68) : RGB(175, 36, 58),
                   RGB(240, 88, 108), S(1));
    SelectObject(hdc, fBtn);
    SetTextColor(hdc, RGB(255, 255, 255));
    DrawTextW(hdc, L"CLOSE", -1, &rPri, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, of);
    DeleteObject(fBody);
    DeleteObject(fBtn);
}

static void paint_page_uninst_confirm(HDC hdc) {
    paint_right_header(hdc, L"UNINSTALLER", L"Remove A42 ACPI+");

    HFONT fBody = make_font(9, FW_NORMAL, FALSE);
    HFONT fBtn  = make_font(10, FW_BOLD, FALSE);
    HGDIOBJ of  = SelectObject(hdc, fBody);

    RECT card = { S(312), S(122), S(728), S(276) };
    draw_round_box(hdc, &card, S(10), RGB(15, 22, 35), RGB(44, 60, 88), S(1));

    WCHAR msg[512];
    swprintf(msg, 512,
             L"This will completely remove A42 ACPI+ and A42 ACPI+ Configurator from:\n%ls\n\n"
             L"• Stops any running A42 ACPI+ process\n"
             L"• Removes Control Panel item, Windows startup & Apps & Features entry\n"
             L"• Deletes installed application files\n\n"
             L"The official signed ASUS ATK0100 driver remains safely in Windows Driver Store.",
             g_install_dir);
    SetTextColor(hdc, RGB(206, 224, 246));
    RECT rt = { card.left + S(18), card.top + S(16), card.right - S(18), card.bottom - S(14) };
    DrawTextW(hdc, msg, -1, &rt, DT_LEFT | DT_WORDBREAK);

    RECT rSec = rc_secondary_uninst();
    BOOL secHov = (g_hover == HIT_SECONDARY_BTN);
    draw_round_box(hdc, &rSec, S(10),
                   secHov ? RGB(22, 36, 58) : RGB(15, 24, 39),
                   secHov ? RGB(0, 198, 255) : RGB(44, 72, 112), S(1));
    SelectObject(hdc, fBtn);
    SetTextColor(hdc, RGB(214, 232, 252));
    DrawTextW(hdc, L"CANCEL", -1, &rSec, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    RECT rPri = rc_primary_uninst();
    BOOL priHov = (g_hover == HIT_PRIMARY_BTN);
    fill_gradient_round_rect(hdc, &rPri, S(10),
                             priHov ? RGB(218, 42, 70) : RGB(186, 30, 56),
                             priHov ? RGB(246, 76, 98) : RGB(224, 52, 78),
                             RGB(255, 112, 130));
    SetTextColor(hdc, RGB(255, 255, 255));
    DrawTextW(hdc, L"UNINSTALL", -1, &rPri, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, of);
    DeleteObject(fBody);
    DeleteObject(fBtn);
}

static void paint_page_uninstalling(HDC hdc) {
    paint_right_header(hdc, L"UNINSTALLING", L"Removing A42 ACPI+");
    const WCHAR *steps[3] = {
        L"Stop running A42 ACPI+ processes",
        L"Remove autostart & Windows registry entries",
        L"Delete installed application files"
    };
    paint_progress_steps(hdc, steps, 3);
}

static void paint_page_uninst_done(HDC hdc) {
    paint_right_header(hdc, L"UNINSTALL COMPLETE", L"A42 ACPI+ Removed");
    HFONT fBody = make_font(10, FW_NORMAL, FALSE);
    HFONT fBtn  = make_font(10, FW_BOLD, FALSE);
    HGDIOBJ of  = SelectObject(hdc, fBody);

    RECT card = { S(312), S(124), S(728), S(218) };
    draw_round_box(hdc, &card, S(10), RGB(13, 24, 38), RGB(0, 150, 195), S(1));
    SetTextColor(hdc, RGB(214, 232, 250));
    RECT rt = { card.left + S(18), card.top + S(18), card.right - S(18), card.bottom - S(18) };
    DrawTextW(hdc, L"A42 ACPI+ and A42 ACPI+ Configurator have been uninstalled from your PC.",
              -1, &rt, DT_LEFT | DT_WORDBREAK);

    RECT rPri = rc_primary_setup();
    BOOL priHov = (g_hover == HIT_PRIMARY_BTN);
    fill_gradient_round_rect(hdc, &rPri, S(10),
                             priHov ? RGB(0, 130, 255) : RGB(0, 104, 242),
                             priHov ? RGB(20, 224, 255) : RGB(0, 196, 255),
                             RGB(70, 218, 255));
    SelectObject(hdc, fBtn);
    SetTextColor(hdc, RGB(255, 255, 255));
    DrawTextW(hdc, L"CLOSE", -1, &rPri, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, of);
    DeleteObject(fBody);
    DeleteObject(fBtn);
}

static void paint_all(HWND hwnd, HDC targetDC) {
    RECT cr;
    GetClientRect(hwnd, &cr);
    int w = cr.right - cr.left;
    int h = cr.bottom - cr.top;
    if (w <= 0 || h <= 0) return;

    HDC memDC = CreateCompatibleDC(targetDC);
    HBITMAP memBmp = CreateCompatibleBitmap(targetDC, w, h);
    HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

    /* Right panel obsidian base */
    fill_solid_rect(memDC, &cr, RGB(11, 15, 23));

    /* Left hero panel */
    paint_hero_column(memDC);

    /* Subtle top accent bar across right side */
    RECT topGlow = { S(HERO_W), 0, w, S(2) };
    fill_gradient_round_rect(memDC, &topGlow, 0, RGB(0, 200, 255), RGB(0, 90, 220), RGB(0, 180, 255));

    /* Active page content */
    switch (g_page) {
        case PAGE_SETUP:          paint_page_setup(memDC);          break;
        case PAGE_INSTALLING:     paint_page_installing(memDC);     break;
        case PAGE_DONE:           paint_page_done(memDC);           break;
        case PAGE_ERROR:          paint_page_error(memDC);          break;
        case PAGE_UNINST_CONFIRM: paint_page_uninst_confirm(memDC); break;
        case PAGE_UNINSTALLING:   paint_page_uninstalling(memDC);   break;
        case PAGE_UNINST_DONE:    paint_page_uninst_done(memDC);    break;
    }

    /* Window minimize / close buttons */
    paint_window_controls(memDC);

    /* Crisp 1px electric-blue outer window frame */
    HPEN framePen = CreatePen(PS_SOLID, S(1), RGB(0, 136, 224));
    HGDIOBJ ob = SelectObject(memDC, GetStockObject(NULL_BRUSH));
    HGDIOBJ op = SelectObject(memDC, framePen);
    Rectangle(memDC, 0, 0, w, h);
    SelectObject(memDC, ob);
    SelectObject(memDC, op);
    DeleteObject(framePen);

    BitBlt(targetDC, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
}

/* ---- Folder Picker ---- */

static void browse_install_folder(HWND hwnd) {
    BROWSEINFOW bi;
    memset(&bi, 0, sizeof(bi));
    bi.hwndOwner = hwnd;
    bi.lpszTitle = L"Choose installation folder for A42 ACPI+";
    bi.ulFlags   = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;

    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        WCHAR chosen[MAX_PATH];
        if (SHGetPathFromIDListW(pidl, chosen) && chosen[0] != L'\0') {
            size_t len = wcslen(chosen);
            while (len > 3 && (chosen[len - 1] == L'\\' || chosen[len - 1] == L'/')) {
                chosen[--len] = L'\0';
            }
            /* Append \A42 ACPI+ unless already ending with it */
            const WCHAR *tail = wcsrchr(chosen, L'\\');
            if (!tail || _wcsicmp(tail + 1, APP_NAME) != 0) {
                swprintf(g_install_dir, MAX_PATH, L"%ls\\%ls", chosen, APP_NAME);
            } else {
                wcsncpy(g_install_dir, chosen, MAX_PATH - 1);
                g_install_dir[MAX_PATH - 1] = L'\0';
            }
            InvalidateRect(hwnd, NULL, FALSE);
        }
        CoTaskMemFree(pidl);
    }
}

/* ---- Button Click Actions ---- */

static void handle_click(HWND hwnd, HitZone z) {
    if (z == HIT_MINIMIZE) {
        ShowWindow(hwnd, SW_MINIMIZE);
        return;
    }
    if (z == HIT_CLOSE) {
        if (g_page == PAGE_INSTALLING || g_page == PAGE_UNINSTALLING) return;
        DestroyWindow(hwnd);
        return;
    }

    if (g_page == PAGE_SETUP) {
        if (z == HIT_BROWSE) {
            browse_install_folder(hwnd);
        } else if (z == HIT_OPT_DRIVER) {
            g_opt_driver = !g_opt_driver;
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (z == HIT_OPT_AUTOSTART) {
            g_opt_autostart = !g_opt_autostart;
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (z == HIT_PRIMARY_BTN) {
            g_page = PAGE_INSTALLING;
            g_hover = HIT_NONE;
            SetTimer(hwnd, IDT_ANIM_PULSE, 120, NULL);
            InvalidateRect(hwnd, NULL, FALSE);
            HANDLE th = CreateThread(NULL, 0, install_thread_proc, NULL, 0, NULL);
            if (th) CloseHandle(th);
        }
    } else if (g_page == PAGE_DONE) {
        if (z == HIT_OPT_LAUNCH) {
            g_opt_launch = !g_opt_launch;
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (z == HIT_SECONDARY_BTN) {
            WCHAR cfgPath[MAX_PATH * 2];
            swprintf(cfgPath, MAX_PATH * 2, L"%ls\\%ls", g_install_dir, CFG_EXE_NAME);
            launch_unelevated(cfgPath);
        } else if (z == HIT_PRIMARY_BTN) {
            if (g_opt_launch) {
                WCHAR appPath[MAX_PATH * 2];
                swprintf(appPath, MAX_PATH * 2, L"%ls\\%ls", g_install_dir, APP_EXE_NAME);
                launch_unelevated(appPath);
            }
            DestroyWindow(hwnd);
        } else if (z == HIT_GITHUB_LINK) {
            ShellExecuteW(hwnd, L"open", APP_REPO_URL, NULL, NULL, SW_SHOWNORMAL);
        }
    } else if (g_page == PAGE_ERROR) {
        if (z == HIT_PRIMARY_BTN) DestroyWindow(hwnd);
    } else if (g_page == PAGE_UNINST_CONFIRM) {
        if (z == HIT_SECONDARY_BTN) {
            DestroyWindow(hwnd);
        } else if (z == HIT_PRIMARY_BTN) {
            g_page = PAGE_UNINSTALLING;
            g_hover = HIT_NONE;
            SetTimer(hwnd, IDT_ANIM_PULSE, 120, NULL);
            InvalidateRect(hwnd, NULL, FALSE);
            HANDLE th = CreateThread(NULL, 0, uninstall_thread_proc, NULL, 0, NULL);
            if (th) CloseHandle(th);
        }
    } else if (g_page == PAGE_UNINST_DONE) {
        if (z == HIT_PRIMARY_BTN) DestroyWindow(hwnd);
    }
}

/* ---- Window Procedure ---- */

static LRESULT CALLBACK setup_wndproc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            paint_all(hwnd, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_NCHITTEST: {
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            ScreenToClient(hwnd, &pt);
            if (hit_test_point(pt) != HIT_NONE) {
                return HTCLIENT;
            }
            /* Allow dragging the borderless window by the hero panel or top title bar */
            if (pt.x < S(HERO_W) || pt.y < S(48)) {
                return HTCAPTION;
            }
            return HTCLIENT;
        }

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                HitZone z = hit_test_point(pt);
                SetCursor(LoadCursorA(NULL, z != HIT_NONE ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_MOUSEMOVE: {
            if (!g_tracking_mouse) {
                TRACKMOUSEEVENT tme;
                memset(&tme, 0, sizeof(tme));
                tme.cbSize    = sizeof(tme);
                tme.dwFlags   = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
                g_tracking_mouse = TRUE;
            }
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            HitZone z = hit_test_point(pt);
            if (z != g_hover) {
                g_hover = z;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            g_tracking_mouse = FALSE;
            if (g_hover != HIT_NONE) {
                g_hover = HIT_NONE;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;

        case WM_LBUTTONDOWN: {
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            g_pressed = hit_test_point(pt);
            if (g_pressed != HIT_NONE) {
                SetCapture(hwnd);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (GetCapture() == hwnd) ReleaseCapture();
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            HitZone z = hit_test_point(pt);
            HitZone p = g_pressed;
            g_pressed = HIT_NONE;
            if (z != HIT_NONE && z == p) {
                handle_click(hwnd, z);
            }
            return 0;
        }

        case WM_TIMER:
            if (wParam == IDT_ANIM_PULSE) {
                g_pulse_tick = GetTickCount();
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;

        case WM_APP_PROGRESS:
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_APP_DONE:
            KillTimer(hwnd, IDT_ANIM_PULSE);
            if (g_page == PAGE_INSTALLING) {
                g_page = (wParam != 0) ? PAGE_DONE : PAGE_ERROR;
            } else if (g_page == PAGE_UNINSTALLING) {
                g_page = PAGE_UNINST_DONE;
            }
            g_hover = HIT_NONE;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE && g_page != PAGE_INSTALLING && g_page != PAGE_UNINSTALLING) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;

        case WM_DESTROY:
            KillTimer(hwnd, IDT_ANIM_PULSE);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmdLine, int nCmdShow) {
    (void)hPrev;
    (void)lpCmdLine;
    g_hInst = hInst;
    g_is_64_os = detect_64bit_os();

    /* Parse command line */
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; i++) {
            if (_wcsicmp(argv[i], L"/S") == 0 || _wcsicmp(argv[i], L"--silent") == 0) {
                g_silent_mode = TRUE;
            } else if (_wcsicmp(argv[i], L"--uninstall") == 0 || _wcsicmp(argv[i], L"/U") == 0) {
                g_uninstall_mode = TRUE;
            }
        }
        LocalFree(argv);
    }

    /* Detect install directory */
    if (read_existing_install_dir(g_install_dir, MAX_PATH)) {
        g_is_upgrade = TRUE;
    } else {
        get_default_install_dir(g_install_dir, MAX_PATH);
    }

    /* If invoked as Uninstall.exe directly without flags, enter uninstall mode automatically */
    {
        WCHAR selfPath[MAX_PATH];
        if (GetModuleFileNameW(NULL, selfPath, MAX_PATH) > 0) {
            const WCHAR *base = wcsrchr(selfPath, L'\\');
            if (base && _wcsicmp(base + 1, UNINST_EXE_NAME) == 0) {
                g_uninstall_mode = TRUE;
                WCHAR parent[MAX_PATH];
                size_t plen = (size_t)(base - selfPath);
                if (plen > 2 && plen < MAX_PATH) {
                    wcsncpy(parent, selfPath, plen);
                    parent[plen] = L'\0';
                    wcsncpy(g_install_dir, parent, MAX_PATH - 1);
                    g_install_dir[MAX_PATH - 1] = L'\0';
                }
            }
        }
    }

    /* Headless silent install / uninstall */
    if (g_silent_mode) {
        BOOL ok = g_uninstall_mode ? perform_uninstall_work() : perform_install_work();
        if (g_self_delete_on_exit) schedule_self_delete();
        return ok ? 0 : 1;
    }

    HRESULT comHr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    HDC screenDC = GetDC(NULL);
    g_dpi = screenDC ? GetDeviceCaps(screenDC, LOGPIXELSX) : 96;
    if (screenDC) ReleaseDC(NULL, screenDC);
    if (g_dpi < 96) g_dpi = 96;

    g_hero_bmp = (HBITMAP)LoadImageW(hInst, MAKEINTRESOURCEW(IDB_HERO_BMP),
                                     IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);

    g_page = g_uninstall_mode ? PAGE_UNINST_CONFIRM : PAGE_SETUP;

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = setup_wndproc;
    wc.hInstance     = hInst;
    wc.hIcon         = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hIconSm       = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                         GetSystemMetrics(SM_CXSMICON),
                                         GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    wc.hCursor       = LoadCursorA(NULL, IDC_ARROW);
    wc.lpszClassName = SETUP_WND_CLASS;
    RegisterClassExW(&wc);

    int winW = S(WIN_W);
    int winH = S(WIN_H);
    int sx = GetSystemMetrics(SM_CXSCREEN);
    int sy = GetSystemMetrics(SM_CYSCREEN);
    int x = (sx > winW) ? (sx - winW) / 2 : 0;
    int y = (sy > winH) ? (sy - winH) / 2 : 0;

    g_hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        SETUP_WND_CLASS,
        g_uninstall_mode ? L"A42 ACPI+ Uninstaller" : L"A42 ACPI+ v1.5 Setup",
        WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU,
        x, y, winW, winH,
        NULL, NULL, hInst, NULL);

    if (!g_hwnd) {
        if (g_hero_bmp) DeleteObject(g_hero_bmp);
        if (SUCCEEDED(comHr)) CoUninitialize();
        return 1;
    }

    /* Enable rounded corners + dark mode DWM frame on Windows 11 */
    {
        HMODULE dwm = LoadLibraryA("dwmapi.dll");
        if (dwm) {
            typedef HRESULT (WINAPI *PFN_DwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
            PFN_DwmSetWindowAttribute pDwm =
                (PFN_DwmSetWindowAttribute)(void *)GetProcAddress(dwm, "DwmSetWindowAttribute");
            if (pDwm) {
                DWORD corner = DWMWCP_ROUND;
                BOOL dark = TRUE;
                pDwm(g_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
                pDwm(g_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
            }
            FreeLibrary(dwm);
        }
    }

    ShowWindow(g_hwnd, nCmdShow ? nCmdShow : SW_SHOWNORMAL);
    UpdateWindow(g_hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_hero_bmp) DeleteObject(g_hero_bmp);
    if (SUCCEEDED(comHr)) CoUninitialize();
    if (g_self_delete_on_exit) schedule_self_delete();
    return 0;
}
