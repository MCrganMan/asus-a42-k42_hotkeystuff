/*
 * asus_fn_listener.c
 *
 * Self-contained background Windows tray utility + native Windows flyouts +
 * Wireless LED sync + Airplane Mode toggle for ASUS laptops using the ATK0100
 * ACPI interface (verified against ASUS A42F ATKPackage 1.0.0003:
 * ATK64AMD.sys, atkacpi.sys, and HControl.exe).
 *
 * Features:
 *   - Runs silently in the background with a System Tray icon (no console window).
 *   - Embeds the official ASUS-signed ATK0100 driver package (INF + CAT + SYS
 *     for both 64-bit and 32-bit Windows) inside PE RCDATA resources and
 *     auto-installs it via UAC + Windows PnP on first run if missing.
 *     NO unsigned drivers required.
 *   - Wireless LED sync: communicates with ASUS ATK0100 ACPI WLED / WLLC
 *     methods to keep the physical Wireless LED synchronized with Windows
 *     Airplane Mode (both when pressing Fn+F2 and when toggled in Windows UI).
 *   - Fn+F2 Airplane Mode: toggles Windows Airplane Mode via the built-in
 *     Windows Radio Management COM API (CLSID_RadioManagementAPI / IRadioManager),
 *     updates the Wireless LED, and triggers the Windows Airplane Mode flyout.
 *   - Brightness + Native Windows Flyout: updates the active Windows Power
 *     Scheme brightness (powrprof.dll PowerWriteAC/DCValueIndex +
 *     PowerApplySettingChanges + \\.\LCD fallback) and triggers the native
 *     Windows 10/11 Brightness Flyout via ImmersiveShell IFlyoutDisplay /
 *     WM_SHELLHOOK (falling back to our Fluent OSD pill on older Windows).
 *   - Volume (Fn+F10/F11/F12), Media (Fn+Arrows), and Project (Fn+F8) trigger
 *     Windows' native flyouts via SendInput.
 *   - Windows 11/10 Fluent-style bottom-center OSD flyout for ASUS-specific
 *     Fn keys (Touchpad, LCD Backlight, Power4Gear, Splendid, Camera, etc.).
 *
 * Build (MinGW-w64):
 *   x86_64-w64-mingw32-windres atk_driver.rc -O coff -o atk_driver_x64.o
 *   x86_64-w64-mingw32-gcc -std=c11 -O2 -Wall -Wextra -Werror -s -mwindows -static-libgcc \
 *       asus_fn_listener.c atk_driver_x64.o -o asus_fn_listener_x64.exe \
 *       -luser32 -lgdi32 -ladvapi32 -lshell32 -lole32
 *
 *   i686-w64-mingw32-windres atk_driver.rc -O coff -o atk_driver_x86.o
 *   i686-w64-mingw32-gcc -std=c11 -O2 -Wall -Wextra -Werror -s -mwindows -static-libgcc \
 *       asus_fn_listener.c atk_driver_x86.o -o asus_fn_listener_x86.exe \
 *       -luser32 -lgdi32 -ladvapi32 -lshell32 -lole32
 */

#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "resource.h"

/* ---- ATK0100 driver constants (from ATK64AMD.sys / atkacpi.sys / HControl.exe) ---- */

#define ATK_DEVICE_PATH          "\\\\.\\ATKACPI"
#define ATK_DEVICE_PATH_ALT      "\\\\.\\ATKACPI\\HCONTROL"
#define ATK_HW_ID                "ACPI\\ATK0100"
#define ATK_HCONTROL_MUTEX       "ATK0100 ACPI UTILITY Mutex"
#define ATK_HCONTROL_WND_CLASS   "THotkeyForm"
#define ATK_HCONTROL_WND_TITLE   "HotkeyForm"
#define ATK_BROADCAST_MSG_NAME   "ACPI Notification through ATKHotkey from BIOS"

#define APP_MUTEX_NAME           L"Local\\AsusFnListenerBgSingleInstance"
#define APP_RUN_REG_SUBKEY       L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define APP_RUN_REG_VALUE        L"AsusFnListener"

#define IOCTL_ATK_REGISTER_EVENT 0x00222400u
#define IOCTL_ATK_EVAL_ACPI      0x00222404u
#define IOCTL_ATK_GET_EVENT_CODE 0x00222408u

#define IOCTL_VIDEO_QUERY_SUPPORTED_BRIGHTNESS 0x00230494u
#define IOCTL_VIDEO_SET_DISPLAY_BRIGHTNESS     0x0023049Cu

#define ACPI_EVAL_OUT_SIGNATURE  0x426F6541u /* 'AeoB' */

#ifndef MSGFLT_ALLOW
#define MSGFLT_ALLOW 1
#endif
#ifndef MSGFLT_ADD
#define MSGFLT_ADD 1
#endif
#ifndef INSTALLFLAG_FORCE
#define INSTALLFLAG_FORCE 0x00000001u
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif

/* Internal window messages */
#define WM_APP_ATK_EVENT         (WM_APP + 1)
#define WM_APP_TRAYICON          (WM_APP + 2)

/* Tray menu command IDs */
#define IDM_STATUS               1001
#define IDM_LAST_EVENT           1002
#define IDM_TOGGLE_OSD           1003
#define IDM_TOGGLE_ACTIONS       1004
#define IDM_TOGGLE_WLED_SYNC     1005
#define IDM_TOGGLE_AIRPLANE      1006
#define IDM_TOGGLE_AUTOSTART     1007
#define IDM_INSTALL_DRIVER       1008
#define IDM_DIAG_WLED            1009
#define IDM_EXIT                 1010

/* Timers */
#define IDT_OSD_ANIM             2001
#define IDT_WLED_SYNC            2002

/* ---- Windows GUIDs for Power Brightness, Shell Flyout, and Radio Manager ---- */

static const GUID kGuidVideoSubgroup =
    { 0x7516B95Fu, 0xF776u, 0x4464u, { 0x8C, 0x53, 0x06, 0x16, 0x7F, 0x40, 0xCC, 0x99 } };

static const GUID kGuidVideoBrightness =
    { 0xADED5E82u, 0xB909u, 0x4619u, { 0x99, 0x49, 0xF5, 0xD7, 0x1D, 0xAC, 0x0B, 0xCB } };

static const GUID kClsidImmersiveShell =
    { 0xC2F03A33u, 0x21F5u, 0x47FAu, { 0xB4, 0xBB, 0x15, 0x63, 0x62, 0xA2, 0xF2, 0x39 } };

static const GUID kIidServiceProvider =
    { 0x6D5140C1u, 0x7436u, 0x11CEu, { 0x80, 0x34, 0x00, 0xAA, 0x00, 0x60, 0x09, 0xFA } };

static const GUID kSidFlyoutDisplay =
    { 0x41F9D2FBu, 0x7834u, 0x4AB6u, { 0x8B, 0x1B, 0x73, 0xE7, 0x40, 0x64, 0xB4, 0x65 } };

static const GUID kClsidRadioManagementAPI =
    { 0x581333F6u, 0x28DBu, 0x41BEu, { 0xBC, 0x7A, 0xFF, 0x20, 0x1F, 0x12, 0xF3, 0xF6 } };

static const GUID kIidRadioManager =
    { 0xDB3AFBFBu, 0x08E6u, 0x46C6u, { 0xAA, 0x70, 0xBF, 0x9A, 0x34, 0xC3, 0x0A, 0xB7 } };

/* ---- Minimal C COM vtables (no C++ or Windows SDK private headers needed) ---- */

typedef struct IServiceProviderRaw IServiceProviderRaw;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IServiceProviderRaw *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(IServiceProviderRaw *);
    ULONG   (STDMETHODCALLTYPE *Release)(IServiceProviderRaw *);
    HRESULT (STDMETHODCALLTYPE *QueryService)(IServiceProviderRaw *, REFGUID, REFIID, void **);
} IServiceProviderRawVtbl;
struct IServiceProviderRaw {
    IServiceProviderRawVtbl *lpVtbl;
};

typedef struct IFlyoutDisplayRaw IFlyoutDisplayRaw;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IFlyoutDisplayRaw *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(IFlyoutDisplayRaw *);
    ULONG   (STDMETHODCALLTYPE *Release)(IFlyoutDisplayRaw *);
    HRESULT (STDMETHODCALLTYPE *ShowFlyout)(IFlyoutDisplayRaw *, int type, UINT flags);
} IFlyoutDisplayRawVtbl;
struct IFlyoutDisplayRaw {
    IFlyoutDisplayRawVtbl *lpVtbl;
};

typedef struct IRadioManagerRaw IRadioManagerRaw;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IRadioManagerRaw *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(IRadioManagerRaw *);
    ULONG   (STDMETHODCALLTYPE *Release)(IRadioManagerRaw *);
    HRESULT (STDMETHODCALLTYPE *IsRMSupported)(IRadioManagerRaw *, DWORD *pdwState);
    HRESULT (STDMETHODCALLTYPE *GetUIRadioInstances)(IRadioManagerRaw *, void **ppInstances);
    HRESULT (STDMETHODCALLTYPE *GetSystemRadioState)(IRadioManagerRaw *, BOOL *pbEnabled, BOOL *pbParam2, DWORD *pReason);
    HRESULT (STDMETHODCALLTYPE *SetSystemRadioState)(IRadioManagerRaw *, BOOL bEnabled);
    HRESULT (STDMETHODCALLTYPE *Refresh)(IRadioManagerRaw *);
    HRESULT (STDMETHODCALLTYPE *OnHardwareSliderChange)(IRadioManagerRaw *, LONG p1, LONG p2);
} IRadioManagerRawVtbl;
struct IRadioManagerRaw {
    IRadioManagerRawVtbl *lpVtbl;
};

/* ---- ATK0100 Driver ABI Structs ---- */

#pragma pack(push, 1)

typedef struct {
    DWORD type;       /* 1 */
    char  method[4];  /* e.g. {'G','A','N','Q'} */
    DWORD argCount;   /* 0 */
    DWORD argSize;    /* 0 */
    DWORD reserved;   /* 0 */
} ATK_EVAL_NOARG;

typedef struct {
    DWORD type;       /* 2 */
    char  method[4];  /* e.g. {'I','N','I','T'} */
    DWORD argCount;   /* 1 */
    DWORD argSize;    /* 8 */
    WORD  argType;    /* 0 = ACPI_METHOD_ARGUMENT_INTEGER */
    WORD  argLen;     /* 4 */
    DWORD argVal;
} ATK_EVAL_INT_64;

typedef struct {
    WORD  argType;
    WORD  argLen;
    DWORD argVal;
} ATK_ACPI_ARG_INT;

typedef struct {
    DWORD type;       /* 2 */
    char  method[4];
    DWORD argCount;   /* 1 */
    DWORD argSize;    /* 8 */
    DWORD argPtr;     /* 32-bit pointer to ATK_ACPI_ARG_INT */
} ATK_EVAL_INT_32;

typedef struct {
    DWORD signature;  /* 'AeoB' */
    DWORD length;
    DWORD count;
    WORD  argType;
    WORD  argLen;
    DWORD argVal;
} ATK_ACPI_OUT_HDR;

typedef struct {
    UCHAR ucDisplayPolicy; /* 3 = AC & DC */
    UCHAR ucACBrightness;  /* 0..100 */
    UCHAR ucDCBrightness;  /* 0..100 */
} VIDEO_DISPLAY_BRIGHTNESS;

#pragma pack(pop)

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(ATK_EVAL_NOARG)   == 0x14, "ATK_EVAL_NOARG must be 20 bytes");
_Static_assert(sizeof(ATK_EVAL_INT_64)  == 0x18, "ATK_EVAL_INT_64 must be 24 bytes");
_Static_assert(sizeof(ATK_EVAL_INT_32)  == 0x14, "ATK_EVAL_INT_32 must be 20 bytes");
_Static_assert(sizeof(ATK_ACPI_OUT_HDR) == 0x14, "ATK_ACPI_OUT_HDR must be 20 bytes");
#endif

typedef enum {
    MODE_AUTO = 0,
    MODE_BROADCAST,
    MODE_DIRECT,
    MODE_RAW
} ListenMode;

typedef enum {
    ICON_GENERIC = 0,
    ICON_BRIGHTNESS,
    ICON_VOLUME,
    ICON_MUTE,
    ICON_MEDIA,
    ICON_WIFI,
    ICON_AIRPLANE,
    ICON_TOUCHPAD,
    ICON_DISPLAY,
    ICON_SLEEP,
    ICON_POWER,
    ICON_CAMERA,
    ICON_SPLENDID,
    ICON_CALC,
    ICON_MAIL,
    ICON_WEB
} OsdIconKind;

typedef enum {
    OSD_HIDDEN = 0,
    OSD_FADE_IN,
    OSD_HOLD,
    OSD_FADE_OUT
} OsdPhase;

typedef enum {
    WLED_MODE_UNKNOWN = 0,
    WLED_MODE_WLLC,   /* HControl: WLLC(2)==1 -> control LED via WLLC(0/1) */
    WLED_MODE_WLED    /* Fallback/legacy: control LED via WLED(0/1) */
} WledMode;

/* ---- Global state ---- */

static volatile LONG g_running        = 1;
static BOOL          g_console        = FALSE;
static BOOL          g_json           = FALSE;
static BOOL          g_with_raw       = FALSE;
static BOOL          g_all_keys       = FALSE;
static BOOL          g_show_osd       = TRUE;
static BOOL          g_enable_actions = TRUE;  /* Auto-disabled in HControl broadcast mode */
static BOOL          g_wled_sync      = TRUE;  /* Keep ASUS Wireless LED synced with Airplane Mode */
static BOOL          g_always_osd     = FALSE; /* Also show custom OSD when native flyout shown */
static BOOL          g_use_direct     = FALSE;
static BOOL          g_use_broadcast  = FALSE;
static BOOL          g_is_64_os       = FALSE;
static DWORD         g_win_major      = 0;
static DWORD         g_win_minor      = 0;
static DWORD         g_win_build      = 0;

static UINT          g_atk_msg        = 0;
static UINT          g_shellhook_msg  = 0;
static HWND          g_hwnd           = NULL;
static HWND          g_osd_hwnd       = NULL;
static HICON         g_tray_icon      = NULL;
static BOOL          g_tray_added     = FALSE;
static HANDLE        g_stop_evt       = NULL;
static HANDLE        g_atk_dev        = INVALID_HANDLE_VALUE;
static HANDLE        g_atk_evt        = NULL;
static HANDLE        g_direct_thread  = NULL;
static CRITICAL_SECTION g_atk_cs;
static BOOL          g_atk_cs_init    = FALSE;

static int           g_last_wled_state      = -1; /* -1=unknown, 0=OFF, 1=ON */
static DWORD         g_last_fn_f2_tick      = 0;  /* debounce duplicate Fn+F2 BIOS codes */
static WledMode      g_wled_mode            = WLED_MODE_UNKNOWN;
static BOOL          g_wled_inited          = FALSE;
static BOOL          g_wllc_probe_ok        = FALSE;
static DWORD         g_wllc_probe_val       = 0;
static DWORD         g_wllc_probe_err       = 0;
static BOOL          g_cwap_ok              = FALSE;
static DWORD         g_cwap_err             = 0;
static BOOL          g_osvr_ok              = FALSE;
static DWORD         g_osvr_err             = 0;
static BOOL          g_sfun_ok              = FALSE;
static DWORD         g_sfun_val             = 0;

static WCHAR         g_mode_label[96]  = L"Initializing...";
static WCHAR         g_last_event[128] = L"None yet";

/* OSD Flyout state */
static OsdPhase      g_osd_phase      = OSD_HIDDEN;
static BYTE          g_osd_alpha      = 0;
static DWORD         g_osd_hold_start = 0;
static WCHAR         g_osd_title[96]  = L"";
static WCHAR         g_osd_sub[64]    = L"";
static int           g_osd_percent    = -1;
static OsdIconKind   g_osd_icon       = ICON_GENERIC;
static BOOL          g_has_fluent_fnt = FALSE;
static BOOL          g_has_mdl2_fnt   = FALSE;

/* ---- Forward declarations ---- */
static void osd_show(OsdIconKind icon, const WCHAR *title, const WCHAR *sub, int percent);
static void tray_update_tooltip(void);
static BOOL start_direct_atk(HANDLE *outThread);
static BOOL ensure_atk_driver_installed(void);
static BOOL install_embedded_atk_driver_elevated(void);
static BOOL atk_eval_noarg_ex(HANDLE hDev, const char method[4], DWORD *outVal, DWORD *outErr);
static BOOL atk_eval_noarg(HANDLE hDev, const char method[4], DWORD *outVal);
static BOOL atk_eval_int_ex(HANDLE hDev, const char method[4], DWORD arg, DWORD *outVal, DWORD *outErr);
static BOOL atk_eval_int(HANDLE hDev, const char method[4], DWORD arg, DWORD *outVal);
static void atk_init_wireless_led(HANDLE hDev, BOOL forceReinit);
static BOOL atk_set_wireless_led(BOOL ledOn);
static BOOL toggle_airplane_mode(BOOL *outAirplaneOn);
static void sync_wireless_led_with_windows(BOOL forceWrite);
static BOOL show_native_windows_airplane_flyout(BOOL expectedAirplaneOn);
static void show_wled_diagnostics(HWND hwnd);

/* ---- OS Version & DPI Awareness ---- */

static void detect_windows_version(void) {
    HMODULE hNt = GetModuleHandleA("ntdll.dll");
    if (hNt) {
        typedef LONG (WINAPI *PFN_RtlGetVersion)(OSVERSIONINFOW *);
        PFN_RtlGetVersion pfn =
            (PFN_RtlGetVersion)(void *)GetProcAddress(hNt, "RtlGetVersion");
        if (pfn) {
            OSVERSIONINFOW vi;
            memset(&vi, 0, sizeof(vi));
            vi.dwOSVersionInfoSize = sizeof(vi);
            if (pfn(&vi) == 0) {
                g_win_major = vi.dwMajorVersion;
                g_win_minor = vi.dwMinorVersion;
                g_win_build = vi.dwBuildNumber;
                return;
            }
        }
    }
    g_win_major = 10;
    g_win_minor = 0;
    g_win_build = 19041;
}

static BOOL is_windows_11(void) {
    return (g_win_major > 10) || (g_win_major == 10 && g_win_build >= 22000);
}

static BOOL is_windows_8_or_newer(void) {
    return (g_win_major > 6) || (g_win_major == 6 && g_win_minor >= 2);
}

static void enable_dpi_awareness(void) {
    HMODULE hUser = GetModuleHandleW(L"user32.dll");
    if (!hUser) return;

    typedef BOOL (WINAPI *PFN_SetProcessDpiAwarenessContext)(HANDLE);
    PFN_SetProcessDpiAwarenessContext pfnV2 =
        (PFN_SetProcessDpiAwarenessContext)(void *)GetProcAddress(hUser, "SetProcessDpiAwarenessContext");
    if (pfnV2 && pfnV2((HANDLE)(intptr_t)-4)) return;

    typedef BOOL (WINAPI *PFN_SetProcessDPIAware)(void);
    PFN_SetProcessDPIAware pfnOld =
        (PFN_SetProcessDPIAware)(void *)GetProcAddress(hUser, "SetProcessDPIAware");
    if (pfnOld) pfnOld();
}

static int get_system_dpi(void) {
    HMODULE hUser = GetModuleHandleW(L"user32.dll");
    if (hUser) {
        typedef UINT (WINAPI *PFN_GetDpiForSystem)(void);
        PFN_GetDpiForSystem pfn =
            (PFN_GetDpiForSystem)(void *)GetProcAddress(hUser, "GetDpiForSystem");
        if (pfn) {
            UINT dpi = pfn();
            if (dpi >= 72 && dpi <= 480) return (int)dpi;
        }
    }
    HDC hdc = GetDC(NULL);
    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
    if (hdc) ReleaseDC(NULL, hdc);
    return dpi > 0 ? dpi : 96;
}

static int dpi_scale(int px) {
    return MulDiv(px, get_system_dpi(), 96);
}

/* ---- OS / Privilege / Device helpers ---- */

static BOOL is_64bit_windows(void) {
#if defined(_WIN64)
    return TRUE;
#else
    typedef BOOL (WINAPI *PFN_IsWow64Process)(HANDLE, PBOOL);
    HMODULE hKernel = GetModuleHandleA("kernel32.dll");
    if (hKernel) {
        PFN_IsWow64Process pfn =
            (PFN_IsWow64Process)(void *)GetProcAddress(hKernel, "IsWow64Process");
        BOOL wow64 = FALSE;
        if (pfn && pfn(GetCurrentProcess(), &wow64)) {
            return wow64;
        }
    }
    return FALSE;
#endif
}

static BOOL is_process_elevated(void) {
    HANDLE hToken = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) return FALSE;
    TOKEN_ELEVATION elev;
    DWORD cb = sizeof(elev);
    BOOL elevated = FALSE;
    if (GetTokenInformation(hToken, TokenElevation, &elev, sizeof(elev), &cb)) {
        elevated = (elev.TokenIsElevated != 0);
    }
    CloseHandle(hToken);
    return elevated;
}

static HANDLE open_atk_device(void) {
    HANDLE h = CreateFileA(ATK_DEVICE_PATH,
                           GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        h = CreateFileA(ATK_DEVICE_PATH_ALT,
                        GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        NULL, OPEN_EXISTING, 0, NULL);
    }
    return h;
}

static BOOL is_atk_device_present(void) {
    HANDLE h = open_atk_device();
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        return TRUE;
    }
    return FALSE;
}

static BOOL wait_for_atk_device(DWORD maxMs) {
    DWORD waited = 0;
    while (waited <= maxMs) {
        if (is_atk_device_present()) return TRUE;
        Sleep(150);
        waited += 150;
    }
    return FALSE;
}

static BOOL is_hcontrol_running(void) {
    if (FindWindowA(ATK_HCONTROL_WND_CLASS, ATK_HCONTROL_WND_TITLE) != NULL) return TRUE;
    HANDLE hMtx = OpenMutexA(SYNCHRONIZE, FALSE, ATK_HCONTROL_MUTEX);
    if (hMtx != NULL) {
        CloseHandle(hMtx);
        return TRUE;
    }
    return (GetLastError() == ERROR_ACCESS_DENIED);
}

/* ---- Windows Theme & Accent Color detection ---- */

static BOOL is_windows_light_theme(void) {
    HKEY hKey = NULL;
    DWORD val = 0;
    DWORD cb = sizeof(val);
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        RegQueryValueExW(hKey, L"SystemUsesLightTheme", NULL, NULL, (LPBYTE)&val, &cb);
        RegCloseKey(hKey);
    }
    return (val != 0);
}

static COLORREF get_windows_accent_color(BOOL lightTheme) {
    HKEY hKey = NULL;
    DWORD abgr = 0;
    DWORD cb = sizeof(abgr);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM",
                      0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        if (RegQueryValueExW(hKey, L"AccentColor", NULL, NULL, (LPBYTE)&abgr, &cb) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            BYTE r = (BYTE)(abgr & 0xFF);
            BYTE g = (BYTE)((abgr >> 8) & 0xFF);
            BYTE b = (BYTE)((abgr >> 16) & 0xFF);
            if (r || g || b) return RGB(r, g, b);
        } else {
            RegCloseKey(hKey);
        }
    }
    return lightTheme ? RGB(0, 103, 192) : RGB(96, 205, 255);
}

/* ---- Autostart ("Start with Windows") Registry toggle (HKCU + HKLM) ---- */

static BOOL is_autostart_in_hive(HKEY root) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(root, APP_RUN_REG_SUBKEY, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return FALSE;
    }
    WCHAR val[MAX_PATH * 2];
    DWORD cb = sizeof(val);
    BOOL ok = (RegQueryValueExW(hKey, APP_RUN_REG_VALUE, NULL, NULL, (LPBYTE)val, &cb) == ERROR_SUCCESS);
    RegCloseKey(hKey);
    return ok;
}

static BOOL remove_hklm_autostart_elevated(void) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, APP_RUN_REG_SUBKEY, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return FALSE;
    }
    LONG rc = RegDeleteValueW(hKey, APP_RUN_REG_VALUE);
    RegCloseKey(hKey);
    return (rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND);
}

static BOOL is_autostart_enabled(void) {
    return is_autostart_in_hive(HKEY_CURRENT_USER) || is_autostart_in_hive(HKEY_LOCAL_MACHINE);
}

static void set_autostart_enabled(BOOL enable) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_RUN_REG_SUBKEY, 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        if (enable) {
            if (!is_autostart_in_hive(HKEY_LOCAL_MACHINE)) {
                WCHAR exePath[MAX_PATH];
                if (GetModuleFileNameW(NULL, exePath, MAX_PATH) > 0) {
                    WCHAR quoted[MAX_PATH + 4];
                    swprintf(quoted, MAX_PATH + 4, L"\"%ls\"", exePath);
                    RegSetValueExW(hKey, APP_RUN_REG_VALUE, 0, REG_SZ,
                                   (const BYTE *)quoted, (DWORD)((wcslen(quoted) + 1) * sizeof(WCHAR)));
                }
            }
        } else {
            RegDeleteValueW(hKey, APP_RUN_REG_VALUE);
        }
        RegCloseKey(hKey);
    }

    if (!enable && is_autostart_in_hive(HKEY_LOCAL_MACHINE)) {
        if (is_process_elevated()) {
            remove_hklm_autostart_elevated();
        } else {
            WCHAR selfPath[MAX_PATH];
            if (GetModuleFileNameW(NULL, selfPath, MAX_PATH) > 0) {
                SHELLEXECUTEINFOW sei;
                memset(&sei, 0, sizeof(sei));
                sei.cbSize       = sizeof(sei);
                sei.fMask        = SEE_MASK_NOCLOSEPROCESS;
                sei.lpVerb       = L"runas";
                sei.lpFile       = selfPath;
                sei.lpParameters = L"--disable-hklm-autostart";
                sei.nShow        = SW_HIDE;
                if (ShellExecuteExW(&sei) && sei.hProcess) {
                    WaitForSingleObject(sei.hProcess, 15000);
                    CloseHandle(sei.hProcess);
                }
            }
        }
    }
}

/* ---- Embedded Signed ATK0100 Driver Auto-Installer ---- */

static BOOL extract_resource_to_file(UINT resId, const char *destPath) {
    HRSRC hRes = FindResourceA(NULL, MAKEINTRESOURCEA(resId), RT_RCDATA);
    if (!hRes) return FALSE;
    DWORD resSize = SizeofResource(NULL, hRes);
    if (resSize == 0) return FALSE;
    HGLOBAL hMem = LoadResource(NULL, hRes);
    if (!hMem) return FALSE;
    const void *pData = LockResource(hMem);
    if (!pData) return FALSE;

    HANDLE hFile = CreateFileA(destPath, GENERIC_WRITE, 0, NULL,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return FALSE;

    DWORD written = 0;
    BOOL ok = WriteFile(hFile, pData, resSize, &written, NULL) && (written == resSize);
    CloseHandle(hFile);
    return ok;
}

static BOOL run_pnputil_install(const char *infPath, DWORD *outExitCode) {
    char winDir[MAX_PATH];
    if (GetWindowsDirectoryA(winDir, sizeof(winDir)) == 0) return FALSE;

    char pnputilPath[MAX_PATH];
#if !defined(_WIN64)
    if (g_is_64_os) {
        snprintf(pnputilPath, sizeof(pnputilPath), "%s\\Sysnative\\pnputil.exe", winDir);
        if (GetFileAttributesA(pnputilPath) == INVALID_FILE_ATTRIBUTES) {
            snprintf(pnputilPath, sizeof(pnputilPath), "%s\\System32\\pnputil.exe", winDir);
        }
    } else
#endif
    {
        snprintf(pnputilPath, sizeof(pnputilPath), "%s\\System32\\pnputil.exe", winDir);
    }

    char cmdLine[MAX_PATH * 2 + 32];
    snprintf(cmdLine, sizeof(cmdLine), "\"%s\" -i -a \"%s\"", pnputilPath, infPath);

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    if (!CreateProcessA(NULL, cmdLine, NULL, NULL, FALSE,
                        CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        return FALSE;
    }

    WaitForSingleObject(pi.hProcess, 60000);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (outExitCode) *outExitCode = exitCode;
    return (exitCode == 0 || exitCode == 3010);
}

static BOOL install_embedded_atk_driver_elevated(void) {
    char tempBase[MAX_PATH];
    if (GetTempPathA(sizeof(tempBase), tempBase) == 0) return FALSE;

    char tempDir[MAX_PATH];
    snprintf(tempDir, sizeof(tempDir), "%sasus_atk0100_drv_%lu",
             tempBase, (unsigned long)GetCurrentProcessId());
    if (!CreateDirectoryA(tempDir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        return FALSE;
    }

    UINT infId = g_is_64_os ? IDR_ATK64_INF : IDR_ATK32_INF;
    UINT catId = g_is_64_os ? IDR_ATK64_CAT : IDR_ATK32_CAT;
    UINT sysId = g_is_64_os ? IDR_ATK64_SYS : IDR_ATK32_SYS;
    const char *sysName = g_is_64_os ? "ATK64AMD.sys" : "ATKACPI.sys";

    char infPath[MAX_PATH], catPath[MAX_PATH], sysPath[MAX_PATH];
    snprintf(infPath, sizeof(infPath), "%s\\ATK0100.INF", tempDir);
    snprintf(catPath, sizeof(catPath), "%s\\ATK0100.cat", tempDir);
    snprintf(sysPath, sizeof(sysPath), "%s\\%s", tempDir, sysName);

    BOOL extracted =
        extract_resource_to_file(infId, infPath) &&
        extract_resource_to_file(catId, catPath) &&
        extract_resource_to_file(sysId, sysPath);

    if (!extracted) {
        DeleteFileA(infPath);
        DeleteFileA(catPath);
        DeleteFileA(sysPath);
        RemoveDirectoryA(tempDir);
        return FALSE;
    }

    DWORD pnpCode = 1;
    run_pnputil_install(infPath, &pnpCode);
    BOOL ready = wait_for_atk_device(1200);

    if (!ready) {
#if defined(_WIN64)
        const BOOL nativeArch = TRUE;
#else
        const BOOL nativeArch = !g_is_64_os;
#endif
        if (nativeArch) {
            typedef BOOL (WINAPI *PFN_UpdateDriver)(HWND, LPCSTR, LPCSTR, DWORD, PBOOL);
            HMODULE hNewDev = LoadLibraryA("newdev.dll");
            if (hNewDev) {
                PFN_UpdateDriver pfnUpd =
                    (PFN_UpdateDriver)(void *)GetProcAddress(hNewDev, "UpdateDriverForPlugAndPlayDevicesA");
                BOOL rebootReq = FALSE;
                if (pfnUpd && pfnUpd(NULL, ATK_HW_ID, infPath, INSTALLFLAG_FORCE, &rebootReq)) {
                    ready = wait_for_atk_device(2000);
                }
                FreeLibrary(hNewDev);
            }
        }
    }

    DeleteFileA(infPath);
    DeleteFileA(catPath);
    DeleteFileA(sysPath);
    RemoveDirectoryA(tempDir);
    return ready;
}

static BOOL ensure_atk_driver_installed(void) {
    if (is_atk_device_present()) return TRUE;
    if (is_process_elevated()) return install_embedded_atk_driver_elevated();

    WCHAR selfPath[MAX_PATH];
    if (GetModuleFileNameW(NULL, selfPath, MAX_PATH) == 0) return FALSE;

    SHELLEXECUTEINFOW sei;
    memset(&sei, 0, sizeof(sei));
    sei.cbSize       = sizeof(sei);
    sei.fMask        = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb       = L"runas";
    sei.lpFile       = selfPath;
    sei.lpParameters = L"--install-driver-only";
    sei.nShow        = SW_HIDE;

    if (!ShellExecuteExW(&sei)) return FALSE;
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 60000);
        CloseHandle(sei.hProcess);
    }
    return wait_for_atk_device(2500);
}

/* ---- Allow registered broadcast message across UIPI ---- */

static void allow_uipi_message(HWND hwnd, UINT msg) {
    typedef BOOL (WINAPI *PFN_ChangeWindowMessageFilterEx)(HWND, UINT, DWORD, void *);
    typedef BOOL (WINAPI *PFN_ChangeWindowMessageFilter)(UINT, DWORD);

    HMODULE hUser32 = GetModuleHandleA("user32.dll");
    if (!hUser32 || msg == 0) return;

    PFN_ChangeWindowMessageFilterEx pfnEx =
        (PFN_ChangeWindowMessageFilterEx)(void *)GetProcAddress(hUser32, "ChangeWindowMessageFilterEx");
    if (pfnEx) {
        pfnEx(hwnd, msg, MSGFLT_ALLOW, NULL);
        return;
    }
    PFN_ChangeWindowMessageFilter pfnOld =
        (PFN_ChangeWindowMessageFilter)(void *)GetProcAddress(hUser32, "ChangeWindowMessageFilter");
    if (pfnOld) pfnOld(msg, MSGFLT_ADD);
}

/* ---- ASUS Wireless LED Communication (OSVR + WLLC(2) + CWAP(1) + WLLC/WLED) ---- */

static BOOL atk_ioctl_executed(BOOL ok, DWORD err) {
    /*
     * Verified from ATK64AMD.sys @ 0x11627..0x1166c:
     * If an ACPI method succeeds on the hardware/EC but returns void (count < 1),
     * ATK64AMD.sys completes the IRP with STATUS_DATA_ERROR (Win32 ERROR_CRC = 23).
     * Treat ERROR_CRC as "method exists and was executed", unlike ERROR_FILE_NOT_FOUND (2).
     */
    return ok || (err == ERROR_CRC);
}

static void atk_init_wireless_led(HANDLE hDev, BOOL forceReinit) {
    if (hDev == INVALID_HANDLE_VALUE) return;
    if (g_wled_inited && !forceReinit) return;

    DWORD val = 0, err = 0;

    /* 1. HControl.exe @ 0x402b8c & 0x403b00: OSVR(0x80) tells BIOS we are Win7+ */
    g_osvr_ok = atk_eval_int_ex(hDev, "OSVR", 0x80, &val, &err);
    g_osvr_err = err;

    /* 2. HControl.exe @ 0x409a30 / 0x40ba8d: probe WLLC(2) == 1 (pure Wireless LED control) */
    g_wllc_probe_val = 0;
    g_wllc_probe_err = 0;
    g_wllc_probe_ok  = atk_eval_int_ex(hDev, "WLLC", 2, &g_wllc_probe_val, &g_wllc_probe_err);

    /* 3. HControl.exe @ 0x409a60 / 0x40ba9f & 0x40badf: CWAP(1) unlocks software Wireless/LED control */
    g_cwap_ok = atk_eval_int_ex(hDev, "CWAP", 1, &val, &err);
    g_cwap_err = err;

    if (g_wllc_probe_ok && g_wllc_probe_val == 1) {
        g_wled_mode = WLED_MODE_WLLC;
    } else {
        g_wled_mode = WLED_MODE_WLED;
    }
    g_wled_inited = TRUE;

    if (g_console) {
        printf("[WLED-INIT] OSVR(0x80)=%d(err=%lu) WLLC(2)=%d(val=%lu,err=%lu) CWAP(1)=%d(err=%lu) -> mode=%s\n",
               g_osvr_ok ? 1 : 0, (unsigned long)g_osvr_err,
               g_wllc_probe_ok ? 1 : 0, (unsigned long)g_wllc_probe_val, (unsigned long)g_wllc_probe_err,
               g_cwap_ok ? 1 : 0, (unsigned long)g_cwap_err,
               (g_wled_mode == WLED_MODE_WLLC) ? "WLLC" : "WLED");
        fflush(stdout);
    }
}

static BOOL atk_set_wireless_led(BOOL ledOn) {
    HANDLE hDev = g_atk_dev;
    BOOL openedTemp = FALSE;

    if (hDev == INVALID_HANDLE_VALUE) {
        /*
         * Safe even when HControl.exe is running: IOCTL 0x222404 only evaluates
         * an ACPI method and does not modify the event slot (IOCTL 0x222400).
         */
        hDev = open_atk_device();
        if (hDev == INVALID_HANDLE_VALUE) return FALSE;
        openedTemp = TRUE;
    }

    if (!g_wled_inited) {
        atk_init_wireless_led(hDev, FALSE);
    }

    DWORD res = 0, err = 0;
    DWORD arg = ledOn ? 1u : 0u;
    BOOL executed = FALSE;
    const char *usedMethod = "NONE";

    if (g_wled_mode == WLED_MODE_WLLC) {
        /* HControl.exe @ 0x409db0 -> 0x409c20: WLLC(1=ON, 0=OFF) */
        BOOL ok = atk_eval_int_ex(hDev, "WLLC", arg, &res, &err);
        if (atk_ioctl_executed(ok, err)) {
            executed = TRUE;
            usedMethod = "WLLC";
        } else {
            ok = atk_eval_int_ex(hDev, "WLED", arg, &res, &err);
            if (atk_ioctl_executed(ok, err)) {
                executed = TRUE;
                usedMethod = "WLED(fallback)";
            }
        }
    } else {
        /* HControl.exe @ 0x409d70 -> 0x409bf0: WLED(1=ON, 0=OFF), fallback to WLLC */
        BOOL ok = atk_eval_int_ex(hDev, "WLED", arg, &res, &err);
        if (atk_ioctl_executed(ok, err)) {
            executed = TRUE;
            usedMethod = "WLED";
        } else {
            ok = atk_eval_int_ex(hDev, "WLLC", arg, &res, &err);
            if (atk_ioctl_executed(ok, err)) {
                executed = TRUE;
                usedMethod = "WLLC(fallback)";
            }
        }
    }

    if (openedTemp) CloseHandle(hDev);

    if (g_console) {
        printf("[WLED] set(%u) via %s -> exec=%d res=%lu err=%lu\n",
               (unsigned)arg, usedMethod, executed ? 1 : 0,
               (unsigned long)res, (unsigned long)err);
        fflush(stdout);
    }

    if (executed) {
        g_last_wled_state = ledOn ? 1 : 0;
    }
    return executed;
}

static void show_wled_diagnostics(HWND hwnd) {
    HANDLE hDev = g_atk_dev;
    BOOL openedTemp = FALSE;
    if (hDev == INVALID_HANDLE_VALUE) {
        hDev = open_atk_device();
        if (hDev != INVALID_HANDLE_VALUE) openedTemp = TRUE;
    }

    if (hDev == INVALID_HANDLE_VALUE) {
        MessageBoxW(hwnd,
                    L"Could not open \\\\.\\ATKACPI.\nMake sure the signed ATK0100 driver is installed.",
                    L"ASUS Wireless LED Diagnostics", MB_OK | MB_ICONWARNING);
        return;
    }

    atk_init_wireless_led(hDev, TRUE);

    DWORD rstsVal = 0, rstsErr = 0;
    BOOL rstsOk = atk_eval_noarg_ex(hDev, "RSTS", &rstsVal, &rstsErr);

    DWORD hwrsVal = 0, hwrsErr = 0;
    BOOL hwrsOk = atk_eval_noarg_ex(hDev, "HWRS", &hwrsVal, &hwrsErr);

    BOOL airplaneOn = FALSE;
    BOOL airOk = FALSE;
    {
        /* Query current Windows Airplane Mode state */
        IRadioManagerRaw *pRM = NULL;
        HRESULT hr = CoCreateInstance(&kClsidRadioManagementAPI, NULL,
                                      CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER,
                                      &kIidRadioManager, (void **)&pRM);
        if (SUCCEEDED(hr) && pRM) {
            BOOL radiosOn = TRUE, p2 = FALSE;
            DWORD reason = 0;
            if (SUCCEEDED(pRM->lpVtbl->GetSystemRadioState(pRM, &radiosOn, &p2, &reason))) {
                airplaneOn = !radiosOn;
                airOk = TRUE;
            }
            pRM->lpVtbl->Release(pRM);
        }
    }

    /* Blink test: write OFF, wait 350ms, write ON, wait 350ms, then restore current state */
    DWORD resOff = 0, errOff = 0, resOn = 0, errOn = 0;
    const char *method = (g_wled_mode == WLED_MODE_WLLC) ? "WLLC" : "WLED";
    BOOL okOff = atk_eval_int_ex(hDev, method, 0, &resOff, &errOff);
    Sleep(350);
    BOOL okOn  = atk_eval_int_ex(hDev, method, 1, &resOn, &errOn);
    Sleep(350);
    DWORD desired = (airOk && airplaneOn) ? 0u : 1u;
    atk_eval_int_ex(hDev, method, desired, &resOn, &errOn);
    g_last_wled_state = (int)desired;

    if (openedTemp) CloseHandle(hDev);

    WCHAR msg[1024];
    swprintf(msg, 1024,
             L"Windows: %lu.%lu (Build %lu)\n"
             L"Selected LED Method: %hs\n\n"
             L"OSVR(0x80): ok=%d (err=%lu)\n"
             L"SFUN():     ok=%d (val=0x%08lX)\n"
             L"WLLC(2):    ok=%d (val=%lu, err=%lu)\n"
             L"CWAP(1):    ok=%d (err=%lu)\n"
             L"RSTS():     ok=%d (val=0x%lX, err=%lu)\n"
             L"HWRS():     ok=%d (val=0x%lX, err=%lu)\n\n"
             L"Blink test (%hs 0 -> 1 -> %lu):\n"
             L"  OFF: ok=%d (err=%lu)\n"
             L"  ON:  ok=%d (err=%lu)\n"
             L"Airplane Mode: %ls",
             (unsigned long)g_win_major, (unsigned long)g_win_minor, (unsigned long)g_win_build,
             method,
             g_osvr_ok ? 1 : 0, (unsigned long)g_osvr_err,
             g_sfun_ok ? 1 : 0, (unsigned long)g_sfun_val,
             g_wllc_probe_ok ? 1 : 0, (unsigned long)g_wllc_probe_val, (unsigned long)g_wllc_probe_err,
             g_cwap_ok ? 1 : 0, (unsigned long)g_cwap_err,
             rstsOk ? 1 : 0, (unsigned long)rstsVal, (unsigned long)rstsErr,
             hwrsOk ? 1 : 0, (unsigned long)hwrsVal, (unsigned long)hwrsErr,
             method, (unsigned long)desired,
             okOff ? 1 : 0, (unsigned long)errOff,
             okOn ? 1 : 0, (unsigned long)errOn,
             airOk ? (airplaneOn ? L"ON" : L"OFF") : L"Unknown");

    MessageBoxW(hwnd, msg, L"ASUS Wireless LED Diagnostics", MB_OK | MB_ICONINFORMATION);
}

/* ---- Windows Airplane Mode Control (COM IRadioManager + Registry fallback) ---- */

/* Returns TRUE if state was read; *outAirplaneOn = TRUE when Airplane Mode is ON (radios OFF) */
static BOOL query_airplane_mode(BOOL *outAirplaneOn) {
    if (!outAirplaneOn) return FALSE;

    IRadioManagerRaw *pRM = NULL;
    HRESULT hr = CoCreateInstance(&kClsidRadioManagementAPI, NULL,
                                  CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER,
                                  &kIidRadioManager, (void **)&pRM);
    if (SUCCEEDED(hr) && pRM) {
        BOOL radiosEnabled = TRUE;
        BOOL param2 = FALSE;
        DWORD reason = 0;
        hr = pRM->lpVtbl->GetSystemRadioState(pRM, &radiosEnabled, &param2, &reason);
        pRM->lpVtbl->Release(pRM);
        if (SUCCEEDED(hr)) {
            *outAirplaneOn = !radiosEnabled;
            return TRUE;
        }
    }

    /* Fallback: Windows RadioManagement registry state (0 = radios ON, 1 = Airplane Mode ON) */
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SYSTEM\\CurrentControlSet\\Control\\RadioManagement\\SystemRadioState",
                      0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD val = 0, cb = sizeof(val);
        LONG st = RegQueryValueExW(hKey, L"", NULL, NULL, (LPBYTE)&val, &cb);
        RegCloseKey(hKey);
        if (st == ERROR_SUCCESS) {
            *outAirplaneOn = (val != 0);
            return TRUE;
        }
    }
    return FALSE;
}

/* Toggles Windows Airplane Mode via IRadioManager::SetSystemRadioState */
static BOOL toggle_airplane_mode(BOOL *outAirplaneOn) {
    IRadioManagerRaw *pRM = NULL;
    HRESULT hr = CoCreateInstance(&kClsidRadioManagementAPI, NULL,
                                  CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER,
                                  &kIidRadioManager, (void **)&pRM);
    if (FAILED(hr) || !pRM) {
        return FALSE;
    }

    BOOL radiosEnabled = TRUE;
    BOOL param2 = FALSE;
    DWORD reason = 0;
    hr = pRM->lpVtbl->GetSystemRadioState(pRM, &radiosEnabled, &param2, &reason);
    if (FAILED(hr)) {
        pRM->lpVtbl->Release(pRM);
        return FALSE;
    }

    BOOL newRadiosEnabled = !radiosEnabled;
    hr = pRM->lpVtbl->SetSystemRadioState(pRM, newRadiosEnabled);
    pRM->lpVtbl->Release(pRM);

    if (FAILED(hr)) return FALSE;

    BOOL airplaneOn = !newRadiosEnabled;
    if (outAirplaneOn) *outAirplaneOn = airplaneOn;

    /* Sync the physical ASUS Wireless LED immediately (ON when radios ON, OFF in Airplane Mode) */
    if (g_wled_sync) {
        atk_set_wireless_led(newRadiosEnabled);
    }
    return TRUE;
}

/* Periodic sync so toggling Airplane Mode in Windows Quick Settings updates the ASUS LED too */
static void sync_wireless_led_with_windows(BOOL forceWrite) {
    if (!g_wled_sync) return;

    BOOL airplaneOn = FALSE;
    if (!query_airplane_mode(&airplaneOn)) return;

    int desiredLed = airplaneOn ? 0 : 1;
    if (forceWrite || desiredLed != g_last_wled_state) {
        atk_set_wireless_led(desiredLed != 0);
    }
}

/* ---- Native Windows 10 / 11 Shell Flyout Trigger (Brightness & Airplane Mode) ---- */

static BOOL invoke_immersive_flyout(int flyoutType) {
    IServiceProviderRaw *pShell = NULL;
    HRESULT hr = CoCreateInstance(&kClsidImmersiveShell, NULL,
                                  CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER,
                                  &kIidServiceProvider, (void **)&pShell);
    if (FAILED(hr) || !pShell) {
        if (g_console) {
            printf("[FLYOUT] CoCreateInstance(ImmersiveShell) failed: 0x%08lX\n", (unsigned long)hr);
            fflush(stdout);
        }
        return FALSE;
    }

    IFlyoutDisplayRaw *pFlyout = NULL;
    hr = pShell->lpVtbl->QueryService(pShell, &kSidFlyoutDisplay, &kSidFlyoutDisplay, (void **)&pFlyout);
    pShell->lpVtbl->Release(pShell);
    if (FAILED(hr) || !pFlyout) {
        if (g_console) {
            printf("[FLYOUT] QueryService(IFlyoutDisplay) failed: 0x%08lX\n", (unsigned long)hr);
            fflush(stdout);
        }
        return FALSE;
    }

    hr = pFlyout->lpVtbl->ShowFlyout(pFlyout, flyoutType, 0);
    pFlyout->lpVtbl->Release(pFlyout);
    if (g_console) {
        printf("[FLYOUT] ShowFlyout(type=%d, 0) -> hr=0x%08lX\n", flyoutType, (unsigned long)hr);
        fflush(stdout);
    }
    return SUCCEEDED(hr);
}

static BOOL show_native_windows_brightness_flyout(void) {
    if (!is_windows_8_or_newer()) return FALSE;

    if (g_shellhook_msg == 0) {
        g_shellhook_msg = RegisterWindowMessageW(L"SHELLHOOK");
    }

    if (is_windows_11()) {
        /*
         * Windows 11 (22000+):
         * IFlyoutDisplay::ShowFlyout(3, 0) displays the native Display Brightness flyout;
         * if NativeHWNDHost also exists, WM_SHELLHOOK with wParam=0x38 refreshes it.
         */
        BOOL ok = invoke_immersive_flyout(3);
        HWND osdHwnd = FindWindowW(L"NativeHWNDHost", L"");
        if (osdHwnd && g_shellhook_msg) {
            PostMessageW(osdHwnd, g_shellhook_msg, 0x38, 0);
            ok = TRUE;
        }
        return ok;
    }

    /* Windows 8 / 8.1 / 10: realize NativeHWNDHost if needed, then send WM_SHELLHOOK(0x37) */
    HWND osdHwnd = FindWindowW(L"NativeHWNDHost", L"");
    if (!osdHwnd) {
        invoke_immersive_flyout(0);
        osdHwnd = FindWindowW(L"NativeHWNDHost", L"");
    }
    if (osdHwnd && g_shellhook_msg) {
        PostMessageW(osdHwnd, g_shellhook_msg, 0x37, 0);
        return TRUE;
    }
    return FALSE;
}

static BOOL show_native_windows_airplane_flyout(BOOL expectedAirplaneOn) {
    if (!is_windows_8_or_newer()) return FALSE;

    /*
     * IRadioManager::SetSystemRadioState() updates RmSvc asynchronously.
     * Wait briefly (up to ~180 ms) for RmSvc to commit the new state so
     * Explorer's native Airplane Mode flyout reads the updated On/Off state,
     * and re-assert the physical Wireless LED once radios finish switching.
     */
    for (int i = 0; i < 6; i++) {
        BOOL cur = !expectedAirplaneOn;
        if (query_airplane_mode(&cur) && cur == expectedAirplaneOn) break;
        Sleep(30);
    }

    if (g_wled_sync) {
        atk_set_wireless_led(!expectedAirplaneOn);
    }

    /*
     * IFlyoutDisplay::ShowFlyout(1, 0):
     *   0 = Volume, 1 = Airplane Mode, 3 = Display Brightness (Win11)
     * Works on both Windows 10 (top-left native OSD) and Windows 11
     * (bottom-center HardwareConfirmator pill).
     */
    return invoke_immersive_flyout(1);
}

/* ---- Sync Brightness with Windows Power Scheme + \\.\LCD + Native Flyout ---- */

static BOOL set_power_scheme_brightness(DWORD pct) {
    if (pct > 100) pct = 100;

    HMODULE hPowr = LoadLibraryA("powrprof.dll");
    if (!hPowr) return FALSE;

    typedef DWORD (WINAPI *PFN_PowerGetActiveScheme)(HKEY, GUID **);
    typedef DWORD (WINAPI *PFN_PowerWriteValueIndex)(HKEY, const GUID *, const GUID *, const GUID *, DWORD);
    typedef DWORD (WINAPI *PFN_PowerApplySettingChanges)(const GUID *, const GUID *);
    typedef DWORD (WINAPI *PFN_PowerSetActiveScheme)(HKEY, const GUID *);

    PFN_PowerGetActiveScheme pGetActive =
        (PFN_PowerGetActiveScheme)(void *)GetProcAddress(hPowr, "PowerGetActiveScheme");
    PFN_PowerWriteValueIndex pWriteAC =
        (PFN_PowerWriteValueIndex)(void *)GetProcAddress(hPowr, "PowerWriteACValueIndex");
    PFN_PowerWriteValueIndex pWriteDC =
        (PFN_PowerWriteValueIndex)(void *)GetProcAddress(hPowr, "PowerWriteDCValueIndex");
    PFN_PowerApplySettingChanges pApply =
        (PFN_PowerApplySettingChanges)(void *)GetProcAddress(hPowr, "PowerApplySettingChanges");
    PFN_PowerSetActiveScheme pSetActive =
        (PFN_PowerSetActiveScheme)(void *)GetProcAddress(hPowr, "PowerSetActiveScheme");

    BOOL ok = FALSE;
    GUID *pScheme = NULL;
    if (pGetActive && pWriteAC && pWriteDC && pGetActive(NULL, &pScheme) == ERROR_SUCCESS && pScheme) {
        SYSTEM_POWER_STATUS sps;
        BOOL onAc = TRUE;
        if (GetSystemPowerStatus(&sps)) {
            onAc = (sps.ACLineStatus == 1);
        }

        DWORD rc = onAc
                       ? pWriteAC(NULL, pScheme, &kGuidVideoSubgroup, &kGuidVideoBrightness, pct)
                       : pWriteDC(NULL, pScheme, &kGuidVideoSubgroup, &kGuidVideoBrightness, pct);
        if (rc == ERROR_SUCCESS) {
            if (!pApply || pApply(&kGuidVideoSubgroup, &kGuidVideoBrightness) != ERROR_SUCCESS) {
                if (pSetActive) pSetActive(NULL, pScheme);
            }
            ok = TRUE;
        }
        LocalFree(pScheme);
    }

    FreeLibrary(hPowr);
    return ok;
}

static void sync_lcd_ioctl_brightness(int level0to15) {
    HANDLE hLcd = CreateFileA("\\\\.\\LCD", GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE,
                              NULL, OPEN_EXISTING, 0, NULL);
    if (hLcd == INVALID_HANDLE_VALUE) return;

    UCHAR levels[256];
    DWORD bytesRet = 0;
    UCHAR targetPct = (UCHAR)((level0to15 * 100 + 7) / 15);

    if (DeviceIoControl(hLcd, IOCTL_VIDEO_QUERY_SUPPORTED_BRIGHTNESS,
                        NULL, 0, levels, sizeof(levels), &bytesRet, NULL) &&
        bytesRet >= 2 && bytesRet <= sizeof(levels)) {
        DWORD idx = ((DWORD)level0to15 * (bytesRet - 1) + 7) / 15;
        if (idx >= bytesRet) idx = bytesRet - 1;
        targetPct = levels[idx];
    }

    VIDEO_DISPLAY_BRIGHTNESS db;
    db.ucDisplayPolicy = 3;
    db.ucACBrightness  = targetPct;
    db.ucDCBrightness  = targetPct;

    DeviceIoControl(hLcd, IOCTL_VIDEO_SET_DISPLAY_BRIGHTNESS,
                    &db, sizeof(db), NULL, 0, &bytesRet, NULL);
    CloseHandle(hLcd);
}

/* Returns TRUE if Windows' native Brightness Flyout was triggered */
static BOOL sync_windows_brightness_and_flyout(int level0to15) {
    if (level0to15 < 0) level0to15 = 0;
    if (level0to15 > 15) level0to15 = 15;

    DWORD pct = (DWORD)((level0to15 * 100 + 7) / 15);
    if (!set_power_scheme_brightness(pct)) {
        sync_lcd_ioctl_brightness(level0to15);
    }
    return show_native_windows_brightness_flyout();
}

/* ---- Native Keyboard Input Helpers ---- */

static void send_vk_tap(WORD vk) {
    INPUT in[2];
    memset(in, 0, sizeof(in));
    in[0].type   = INPUT_KEYBOARD;
    in[0].ki.wVk = vk;
    in[1].type       = INPUT_KEYBOARD;
    in[1].ki.wVk     = vk;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

static void send_win_chord(WORD vk) {
    INPUT in[4];
    memset(in, 0, sizeof(in));
    in[0].type   = INPUT_KEYBOARD; in[0].ki.wVk = VK_LWIN;
    in[1].type   = INPUT_KEYBOARD; in[1].ki.wVk = vk;
    in[2].type   = INPUT_KEYBOARD; in[2].ki.wVk = vk;      in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].type   = INPUT_KEYBOARD; in[3].ki.wVk = VK_LWIN; in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, in, sizeof(INPUT));
}

/* ---- Font Availability Check for Windows Fluent / MDL2 Icons ---- */

static int CALLBACK enum_font_cb(const LOGFONTW *lf, const TEXTMETRICW *tm, DWORD type, LPARAM lp) {
    (void)lf; (void)tm; (void)type;
    *(BOOL *)lp = TRUE;
    return 0;
}

static void detect_icon_fonts(void) {
    HDC hdc = GetDC(NULL);
    if (!hdc) return;

    LOGFONTW lf;
    memset(&lf, 0, sizeof(lf));
    lf.lfCharSet = DEFAULT_CHARSET;

    wcscpy(lf.lfFaceName, L"Segoe Fluent Icons");
    EnumFontFamiliesExW(hdc, &lf, enum_font_cb, (LPARAM)&g_has_fluent_fnt, 0);

    wcscpy(lf.lfFaceName, L"Segoe MDL2 Assets");
    EnumFontFamiliesExW(hdc, &lf, enum_font_cb, (LPARAM)&g_has_mdl2_fnt, 0);

    ReleaseDC(NULL, hdc);
}

/* ---- Windows 11 / 10 Fluent-Style Bottom-Center Flyout OSD ---- */

static WCHAR osd_glyph_for_icon(OsdIconKind kind) {
    switch (kind) {
        case ICON_BRIGHTNESS: return 0xE706; /* Brightness sun */
        case ICON_VOLUME:     return 0xE767; /* Volume */
        case ICON_MUTE:       return 0xE74F; /* Mute */
        case ICON_MEDIA:      return 0xE768; /* Play */
        case ICON_WIFI:       return 0xE701; /* Wi-Fi */
        case ICON_AIRPLANE:   return 0xE709; /* Airplane */
        case ICON_TOUCHPAD:   return 0xEFA5; /* Touchpad */
        case ICON_DISPLAY:    return 0xE7F4; /* Display / Monitor */
        case ICON_SLEEP:      return 0xE708; /* Moon */
        case ICON_POWER:      return 0xE945; /* Lightning */
        case ICON_CAMERA:     return 0xE722; /* Camera */
        case ICON_SPLENDID:   return 0xE790; /* Color / Palette */
        case ICON_CALC:       return 0xE8EF; /* Calculator */
        case ICON_MAIL:       return 0xE715; /* Mail */
        case ICON_WEB:        return 0xE774; /* Globe */
        default:              return 0xE765; /* Keyboard */
    }
}

static void draw_fallback_vector_icon(HDC hdc, RECT rc, OsdIconKind kind, COLORREF fg) {
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;
    int r  = dpi_scale(8);
    HPEN pen = CreatePen(PS_SOLID, dpi_scale(2), fg);
    HBRUSH br = CreateSolidBrush(fg);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    HGDIOBJ oldBr  = SelectObject(hdc, GetStockObject(NULL_BRUSH));

    switch (kind) {
        case ICON_BRIGHTNESS: {
            int cr = dpi_scale(4);
            Ellipse(hdc, cx - cr, cy - cr, cx + cr, cy + cr);
            int d1 = dpi_scale(7), d2 = dpi_scale(10);
            MoveToEx(hdc, cx, cy - d2, NULL); LineTo(hdc, cx, cy - d1);
            MoveToEx(hdc, cx, cy + d1, NULL); LineTo(hdc, cx, cy + d2);
            MoveToEx(hdc, cx - d2, cy, NULL); LineTo(hdc, cx - d1, cy);
            MoveToEx(hdc, cx + d1, cy, NULL); LineTo(hdc, cx + d2, cy);
            break;
        }
        case ICON_AIRPLANE:
            MoveToEx(hdc, cx - r, cy, NULL); LineTo(hdc, cx + r, cy);
            MoveToEx(hdc, cx + dpi_scale(2), cy - r, NULL); LineTo(hdc, cx - dpi_scale(2), cy);
            MoveToEx(hdc, cx + dpi_scale(2), cy + r, NULL); LineTo(hdc, cx - dpi_scale(2), cy);
            MoveToEx(hdc, cx - r, cy - dpi_scale(3), NULL); LineTo(hdc, cx - r, cy + dpi_scale(3));
            break;
        case ICON_DISPLAY:
            RoundRect(hdc, cx - r, cy - dpi_scale(6), cx + r, cy + dpi_scale(4), dpi_scale(2), dpi_scale(2));
            MoveToEx(hdc, cx - dpi_scale(4), cy + dpi_scale(7), NULL);
            LineTo(hdc, cx + dpi_scale(4), cy + dpi_scale(7));
            break;
        case ICON_TOUCHPAD:
            RoundRect(hdc, cx - r, cy - dpi_scale(6), cx + r, cy + dpi_scale(6), dpi_scale(3), dpi_scale(3));
            MoveToEx(hdc, cx - r, cy + dpi_scale(2), NULL); LineTo(hdc, cx + r, cy + dpi_scale(2));
            MoveToEx(hdc, cx, cy + dpi_scale(2), NULL);     LineTo(hdc, cx, cy + dpi_scale(6));
            break;
        case ICON_WIFI:
            Arc(hdc, cx - r, cy - r, cx + r, cy + r, cx + r, cy, cx - r, cy);
            Arc(hdc, cx - dpi_scale(5), cy - dpi_scale(5), cx + dpi_scale(5), cy + dpi_scale(5),
                cx + dpi_scale(5), cy, cx - dpi_scale(5), cy);
            SelectObject(hdc, br);
            Ellipse(hdc, cx - dpi_scale(2), cy + dpi_scale(2), cx + dpi_scale(2), cy + dpi_scale(6));
            break;
        default:
            RoundRect(hdc, cx - r, cy - dpi_scale(6), cx + r, cy + dpi_scale(6), dpi_scale(4), dpi_scale(4));
            break;
    }

    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(br);
    DeleteObject(pen);
}

static void apply_osd_window_style(HWND hwnd) {
    HMODULE hDwm = LoadLibraryA("dwmapi.dll");
    if (hDwm) {
        typedef HRESULT (WINAPI *PFN_DwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
        PFN_DwmSetWindowAttribute pfn =
            (PFN_DwmSetWindowAttribute)(void *)GetProcAddress(hDwm, "DwmSetWindowAttribute");
        if (pfn) {
            DWORD corner = DWMWCP_ROUND;
            pfn(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
            BOOL dark = !is_windows_light_theme();
            pfn(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        }
        FreeLibrary(hDwm);
    }
}

static void position_osd_window(HWND hwnd) {
    int w = dpi_scale(g_osd_percent >= 0 ? 276 : 256);
    int h = dpi_scale(g_osd_percent >= 0 ? 58 : 54);

    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int x = work.left + ((work.right - work.left) - w) / 2;
    int y = work.bottom - h - dpi_scale(48);

    SetWindowPos(hwnd, HWND_TOPMOST, x, y, w, h,
                 SWP_NOACTIVATE | SWP_NOOWNERZORDER);

    int rad = dpi_scale(14);
    HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, rad, rad);
    SetWindowRgn(hwnd, rgn, TRUE);
}

static void paint_osd_window(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HGDIOBJ oldBmp = SelectObject(memDC, bmp);

    BOOL light     = is_windows_light_theme();
    COLORREF bg    = light ? RGB(243, 243, 243) : RGB(32, 32, 32);
    COLORREF bord  = light ? RGB(214, 214, 214) : RGB(62, 62, 62);
    COLORREF fg    = light ? RGB(24, 24, 24)    : RGB(250, 250, 250);
    COLORREF subFg = light ? RGB(96, 96, 96)    : RGB(178, 178, 178);
    COLORREF track = light ? RGB(210, 210, 210) : RGB(78, 78, 78);
    COLORREF acc   = get_windows_accent_color(light);

    HBRUSH bgBr = CreateSolidBrush(bg);
    FillRect(memDC, &rc, bgBr);
    DeleteObject(bgBr);

    HPEN bordPen = CreatePen(PS_SOLID, 1, bord);
    HGDIOBJ oldPen = SelectObject(memDC, bordPen);
    HGDIOBJ oldBr  = SelectObject(memDC, GetStockObject(NULL_BRUSH));
    int rad = dpi_scale(14);
    RoundRect(memDC, 0, 0, rc.right - 1, rc.bottom - 1, rad, rad);
    SelectObject(memDC, oldBr);
    SelectObject(memDC, oldPen);
    DeleteObject(bordPen);

    SetBkMode(memDC, TRANSPARENT);

    int padX = dpi_scale(16);
    int iconSize = dpi_scale(24);
    RECT iconRc = { padX, (rc.bottom - iconSize) / 2, padX + iconSize, (rc.bottom + iconSize) / 2 };

    if (g_has_fluent_fnt || g_has_mdl2_fnt) {
        HFONT iconFont = CreateFontW(
            -dpi_scale(18), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
            g_has_fluent_fnt ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets");
        HGDIOBJ oldFnt = SelectObject(memDC, iconFont);
        SetTextColor(memDC, fg);
        WCHAR glyph[2] = { osd_glyph_for_icon(g_osd_icon), 0 };
        DrawTextW(memDC, glyph, 1, &iconRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(memDC, oldFnt);
        DeleteObject(iconFont);
    } else {
        draw_fallback_vector_icon(memDC, iconRc, g_osd_icon, fg);
    }

    int contentLeft = iconRc.right + dpi_scale(12);
    int contentRight = rc.right - padX;

    if (g_osd_percent >= 0) {
        int pctW = dpi_scale(36);
        int barLeft = contentLeft;
        int barRight = contentRight - pctW - dpi_scale(8);
        int barH = dpi_scale(4);
        int barY = (rc.bottom - barH) / 2;

        HBRUSH trkBr = CreateSolidBrush(track);
        HPEN trkPen  = CreatePen(PS_SOLID, 1, track);
        oldBr  = SelectObject(memDC, trkBr);
        oldPen = SelectObject(memDC, trkPen);
        RoundRect(memDC, barLeft, barY, barRight, barY + barH, barH, barH);
        SelectObject(memDC, oldBr);
        SelectObject(memDC, oldPen);
        DeleteObject(trkBr);
        DeleteObject(trkPen);

        int pct = g_osd_percent;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        int fillW = ((barRight - barLeft) * pct) / 100;
        if (fillW > 0) {
            if (fillW < barH) fillW = barH;
            HBRUSH accBr = CreateSolidBrush(acc);
            HPEN accPen  = CreatePen(PS_SOLID, 1, acc);
            oldBr  = SelectObject(memDC, accBr);
            oldPen = SelectObject(memDC, accPen);
            RoundRect(memDC, barLeft, barY, barLeft + fillW, barY + barH, barH, barH);
            SelectObject(memDC, oldBr);
            SelectObject(memDC, oldPen);
            DeleteObject(accBr);
            DeleteObject(accPen);
        }

        HFONT numFont = CreateFontW(
            -dpi_scale(14), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        HGDIOBJ oldFnt = SelectObject(memDC, numFont);
        SetTextColor(memDC, fg);
        RECT numRc = { barRight + dpi_scale(8), 0, contentRight, rc.bottom };
        WCHAR numBuf[16];
        swprintf(numBuf, 16, L"%d", pct);
        DrawTextW(memDC, numBuf, -1, &numRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(memDC, oldFnt);
        DeleteObject(numFont);
    } else {
        HFONT titleFont = CreateFontW(
            -dpi_scale(14), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        HGDIOBJ oldFnt = SelectObject(memDC, titleFont);
        SetTextColor(memDC, fg);

        if (g_osd_sub[0] != 0) {
            RECT tRc = { contentLeft, dpi_scale(9), contentRight, dpi_scale(29) };
            DrawTextW(memDC, g_osd_title, -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            HFONT subFont = CreateFontW(
                -dpi_scale(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            SelectObject(memDC, subFont);
            SetTextColor(memDC, subFg);
            RECT sRc = { contentLeft, dpi_scale(28), contentRight, dpi_scale(46) };
            DrawTextW(memDC, g_osd_sub, -1, &sRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            DeleteObject(subFont);
        } else {
            RECT tRc = { contentLeft, 0, contentRight, rc.bottom };
            DrawTextW(memDC, g_osd_title, -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }

        SelectObject(memDC, oldFnt);
        DeleteObject(titleFont);
    }

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDC);
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK osd_wndproc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_PAINT:
            paint_osd_window(hwnd);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_TIMER:
            if (wParam == IDT_OSD_ANIM) {
                if (g_osd_phase == OSD_FADE_IN) {
                    int next = (int)g_osd_alpha + 48;
                    if (next >= 242) {
                        g_osd_alpha = 242;
                        g_osd_phase = OSD_HOLD;
                        g_osd_hold_start = GetTickCount();
                    } else {
                        g_osd_alpha = (BYTE)next;
                    }
                    SetLayeredWindowAttributes(hwnd, 0, g_osd_alpha, LWA_ALPHA);
                } else if (g_osd_phase == OSD_HOLD) {
                    if (GetTickCount() - g_osd_hold_start >= 1650) {
                        g_osd_phase = OSD_FADE_OUT;
                    }
                } else if (g_osd_phase == OSD_FADE_OUT) {
                    int next = (int)g_osd_alpha - 24;
                    if (next <= 0) {
                        g_osd_alpha = 0;
                        g_osd_phase = OSD_HIDDEN;
                        KillTimer(hwnd, IDT_OSD_ANIM);
                        ShowWindow(hwnd, SW_HIDE);
                    } else {
                        g_osd_alpha = (BYTE)next;
                        SetLayeredWindowAttributes(hwnd, 0, g_osd_alpha, LWA_ALPHA);
                    }
                }
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void osd_create(HINSTANCE hInst) {
    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc   = osd_wndproc;
    wc.hInstance     = hInst;
    wc.lpszClassName = L"AsusFnFluentFlyoutWnd";
    RegisterClassW(&wc);

    g_osd_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED,
        wc.lpszClassName, L"",
        WS_POPUP,
        0, 0, 260, 56,
        NULL, NULL, hInst, NULL);

    if (g_osd_hwnd) {
        apply_osd_window_style(g_osd_hwnd);
        SetLayeredWindowAttributes(g_osd_hwnd, 0, 0, LWA_ALPHA);
    }
}

static void osd_show(OsdIconKind icon, const WCHAR *title, const WCHAR *sub, int percent) {
    if (!g_show_osd || !g_osd_hwnd) return;

    g_osd_icon    = icon;
    g_osd_percent = percent;
    wcsncpy(g_osd_title, title ? title : L"", 95);
    g_osd_title[95] = 0;
    wcsncpy(g_osd_sub, sub ? sub : L"", 63);
    g_osd_sub[63] = 0;

    apply_osd_window_style(g_osd_hwnd);
    position_osd_window(g_osd_hwnd);

    if (g_osd_phase == OSD_HIDDEN) {
        g_osd_alpha = 20;
        g_osd_phase = OSD_FADE_IN;
        SetLayeredWindowAttributes(g_osd_hwnd, 0, g_osd_alpha, LWA_ALPHA);
        ShowWindow(g_osd_hwnd, SW_SHOWNOACTIVATE);
        SetTimer(g_osd_hwnd, IDT_OSD_ANIM, 16, NULL);
    } else {
        g_osd_alpha = 242;
        g_osd_phase = OSD_HOLD;
        g_osd_hold_start = GetTickCount();
        SetLayeredWindowAttributes(g_osd_hwnd, 0, g_osd_alpha, LWA_ALPHA);
        ShowWindow(g_osd_hwnd, SW_SHOWNOACTIVATE);
    }

    InvalidateRect(g_osd_hwnd, NULL, FALSE);
    UpdateWindow(g_osd_hwnd);
}

/* ---- Programmatic "Fn" Keycap System Tray Icon ---- */

static HICON create_fn_tray_icon(void) {
    int sz = GetSystemMetrics(SM_CXSMICON);
    if (sz < 16) sz = 16;

    HDC screenDC = GetDC(NULL);
    HDC memDC = CreateCompatibleDC(screenDC);

    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = sz;
    bmi.bmiHeader.biHeight      = -sz;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    HBITMAP hColor = CreateDIBSection(memDC, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    HBITMAP hMask  = CreateBitmap(sz, sz, 1, 1, NULL);
    HGDIOBJ oldBmp = SelectObject(memDC, hColor);

    memset(bits, 0, (size_t)(sz * sz * 4));

    HBRUSH bgBr  = CreateSolidBrush(RGB(0, 120, 212));
    HPEN   bgPen = CreatePen(PS_SOLID, 1, RGB(120, 195, 255));
    HGDIOBJ oldBr  = SelectObject(memDC, bgBr);
    HGDIOBJ oldPen = SelectObject(memDC, bgPen);
    RoundRect(memDC, 0, 0, sz, sz, sz / 3, sz / 3);
    SelectObject(memDC, oldBr);
    SelectObject(memDC, oldPen);
    DeleteObject(bgBr);
    DeleteObject(bgPen);

    HFONT fnt = CreateFontW(-(sz * 10 / 16), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HGDIOBJ oldFnt = SelectObject(memDC, fnt);
    SetBkMode(memDC, TRANSPARENT);
    SetTextColor(memDC, RGB(255, 255, 255));
    RECT rc = { 0, 0, sz, sz };
    DrawTextW(memDC, L"Fn", 2, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(memDC, oldFnt);
    DeleteObject(fnt);

    DWORD *px = (DWORD *)bits;
    for (int y = 0; y < sz; y++) {
        for (int x = 0; x < sz; x++) {
            DWORD c = px[y * sz + x];
            if ((c & 0x00FFFFFFu) != 0) {
                px[y * sz + x] = c | 0xFF000000u;
            }
        }
    }

    SelectObject(memDC, oldBmp);
    DeleteDC(memDC);
    ReleaseDC(NULL, screenDC);

    ICONINFO ii;
    memset(&ii, 0, sizeof(ii));
    ii.fIcon    = TRUE;
    ii.hbmColor = hColor;
    ii.hbmMask  = hMask;
    HICON hIcon = CreateIconIndirect(&ii);

    DeleteObject(hColor);
    DeleteObject(hMask);
    return hIcon ? hIcon : LoadIconA(NULL, IDI_APPLICATION);
}

static void tray_add(HWND hwnd) {
    if (g_tray_added) return;
    g_tray_icon = create_fn_tray_icon();

    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize           = sizeof(nid);
    nid.hWnd             = hwnd;
    nid.uID              = 1;
    nid.uFlags           = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAYICON;
    nid.hIcon            = g_tray_icon;
    swprintf(nid.szTip, 128, L"ASUS Fn Listener - %ls", g_mode_label);

    g_tray_added = Shell_NotifyIconW(NIM_ADD, &nid);
}

static void tray_update_tooltip(void) {
    if (!g_tray_added || !g_hwnd) return;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd   = g_hwnd;
    nid.uID    = 1;
    nid.uFlags = NIF_TIP;
    swprintf(nid.szTip, 128, L"ASUS Fn Listener (%ls)\nLast: %ls", g_mode_label, g_last_event);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

static void tray_remove(void) {
    if (g_tray_added && g_hwnd) {
        NOTIFYICONDATAW nid;
        memset(&nid, 0, sizeof(nid));
        nid.cbSize = sizeof(nid);
        nid.hWnd   = g_hwnd;
        nid.uID    = 1;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        g_tray_added = FALSE;
    }
    if (g_tray_icon) {
        DestroyIcon(g_tray_icon);
        g_tray_icon = NULL;
    }
}

static void tray_show_menu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    WCHAR statusLine[160];
    swprintf(statusLine, 160, L"Mode: %ls", g_mode_label);
    AppendMenuW(menu, MF_STRING | MF_GRAYED, IDM_STATUS, statusLine);

    WCHAR lastLine[160];
    swprintf(lastLine, 160, L"Last key: %ls", g_last_event);
    AppendMenuW(menu, MF_STRING | MF_GRAYED, IDM_LAST_EVENT, lastLine);

    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | (g_show_osd ? MF_CHECKED : MF_UNCHECKED),
                IDM_TOGGLE_OSD, L"Show Fallback Fluent Flyout OSD");
    AppendMenuW(menu, MF_STRING | (g_enable_actions ? MF_CHECKED : MF_UNCHECKED),
                IDM_TOGGLE_ACTIONS, L"Trigger Native Windows Flyouts & Actions");
    AppendMenuW(menu, MF_STRING | (g_wled_sync ? MF_CHECKED : MF_UNCHECKED),
                IDM_TOGGLE_WLED_SYNC, L"Sync ASUS Wireless LED with Airplane Mode");
    AppendMenuW(menu, MF_STRING | (is_autostart_enabled() ? MF_CHECKED : MF_UNCHECKED),
                IDM_TOGGLE_AUTOSTART, L"Start with Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_TOGGLE_AIRPLANE, L"Toggle Airplane Mode (Fn+F2)");
    AppendMenuW(menu, MF_STRING, IDM_DIAG_WLED, L"Test / Diagnose Wireless LED...");
    AppendMenuW(menu, MF_STRING, IDM_INSTALL_DRIVER, L"Install/Repair Signed ATK0100 Driver");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, L"Exit");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_LEFTALIGN,
                   pt.x, pt.y, 0, hwnd, NULL);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

/* ---- Event Naming, Logging, Native Windows Flyouts & Actions ---- */

static void log_console_event(const char *source, DWORD code, const WCHAR *label) {
    if (!g_console && !g_json) return;

    char utf8[256];
    WideCharToMultiByte(CP_UTF8, 0, label, -1, utf8, sizeof(utf8), NULL, NULL);

    SYSTEMTIME st;
    GetLocalTime(&st);
    if (g_json) {
        printf("{\"time\":\"%04u-%02u-%02uT%02u:%02u:%02u.%03u\","
               "\"source\":\"%s\",\"code\":%u,\"hex\":\"0x%02X\",\"name\":\"%s\"}\n",
               st.wYear, st.wMonth, st.wDay,
               st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
               source, (unsigned)code, (unsigned)code, utf8);
    } else {
        printf("[%02u:%02u:%02u.%03u] [%-9s] code=0x%02X (%3u)  %s\n",
               st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
               source, (unsigned)code, (unsigned)code, utf8);
    }
    fflush(stdout);
}

static void dispatch_atk_event_ui(const char *source, DWORD code) {
    WCHAR title[96] = L"";
    WCHAR sub[64]   = L"";
    OsdIconKind icon = ICON_GENERIC;
    int percent = -1;
    BOOL nativeFlyoutTriggered = FALSE;

    if (code >= 0x10 && code <= 0x1F) {
        int lvl = (int)(code - 0x10);
        percent = (lvl * 100 + 7) / 15;
        icon = ICON_BRIGHTNESS;
        swprintf(title, 96, L"Brightness %d%%", percent);
        if (g_enable_actions) {
            nativeFlyoutTriggered = sync_windows_brightness_and_flyout(lvl);
        }
    } else if (code >= 0x20 && code <= 0x2F) {
        int lvl = (int)(code - 0x20);
        percent = (lvl * 100 + 7) / 15;
        icon = ICON_BRIGHTNESS;
        swprintf(title, 96, L"Brightness %d%%", percent);
        if (g_enable_actions) {
            nativeFlyoutTriggered = sync_windows_brightness_and_flyout(lvl);
        }
    } else {
        switch (code) {
            case 0x30:
                icon = ICON_VOLUME;
                wcscpy(title, L"Volume Up");
                wcscpy(sub, L"Fn+F12");
                if (g_enable_actions) { send_vk_tap(VK_VOLUME_UP); nativeFlyoutTriggered = TRUE; }
                break;
            case 0x31:
                icon = ICON_VOLUME;
                wcscpy(title, L"Volume Down");
                wcscpy(sub, L"Fn+F11");
                if (g_enable_actions) { send_vk_tap(VK_VOLUME_DOWN); nativeFlyoutTriggered = TRUE; }
                break;
            case 0x32:
                icon = ICON_MUTE;
                wcscpy(title, L"Volume Mute");
                wcscpy(sub, L"Fn+F10");
                if (g_enable_actions) { send_vk_tap(VK_VOLUME_MUTE); nativeFlyoutTriggered = TRUE; }
                break;
            /*
             * Fn+F7 LCD Backlight (verified from HControl.exe @ 0x4014b3..0x4014da
             * and ATKOSD2.exe @ 0x40253f..0x402555):
             *   0x33 = LCD_BACK_LIGHT_ACTOR_ENABLE  (Display On)
             *   0x34 = LCD_BACK_LIGHT_ACTOR_DISABLE (Display Off)
             * The ASUS BIOS/EC toggles the hardware LCD backlight directly; HControl.exe
             * never calls SC_MONITORPOWER (doing so fights the EC and causes a 1ms flash
             * when waking/toggling with Fn+F7).
             */
            case 0x33:
                icon = ICON_DISPLAY;
                wcscpy(title, L"Display On");
                wcscpy(sub, L"Fn+F7");
                break;
            case 0x34:
                icon = ICON_DISPLAY;
                wcscpy(title, L"Display Off");
                wcscpy(sub, L"Fn+F7");
                /* Suppress OSD animation while backlight turns off so nothing wakes the display */
                nativeFlyoutTriggered = TRUE;
                if (g_osd_hwnd && g_osd_phase != OSD_HIDDEN) {
                    KillTimer(g_osd_hwnd, IDT_OSD_ANIM);
                    g_osd_phase = OSD_HIDDEN;
                    g_osd_alpha = 0;
                    ShowWindow(g_osd_hwnd, SW_HIDE);
                }
                break;
            case 0x35:
                icon = ICON_DISPLAY;
                wcscpy(title, L"Display Backlight");
                wcscpy(sub, L"Fn+F7");
                break;

            case 0x40:
                icon = ICON_MEDIA;
                wcscpy(title, L"Previous Track");
                wcscpy(sub, L"Fn+Left");
                if (g_enable_actions) { send_vk_tap(VK_MEDIA_PREV_TRACK); nativeFlyoutTriggered = TRUE; }
                break;
            case 0x41:
                icon = ICON_MEDIA;
                wcscpy(title, L"Next Track");
                wcscpy(sub, L"Fn+Right");
                if (g_enable_actions) { send_vk_tap(VK_MEDIA_NEXT_TRACK); nativeFlyoutTriggered = TRUE; }
                break;
            case 0x43:
                icon = ICON_MEDIA;
                wcscpy(title, L"Media Stop");
                wcscpy(sub, L"Fn+Up");
                if (g_enable_actions) { send_vk_tap(VK_MEDIA_STOP); nativeFlyoutTriggered = TRUE; }
                break;
            case 0x45:
                icon = ICON_MEDIA;
                wcscpy(title, L"Play / Pause");
                wcscpy(sub, L"Fn+Down");
                if (g_enable_actions) { send_vk_tap(VK_MEDIA_PLAY_PAUSE); nativeFlyoutTriggered = TRUE; }
                break;

            case 0x50:
                icon = ICON_MAIL;
                wcscpy(title, L"Mail");
                wcscpy(sub, L"Fn+F3");
                if (g_enable_actions) send_vk_tap(VK_LAUNCH_MAIL);
                break;
            case 0x51:
                icon = ICON_WEB;
                wcscpy(title, L"Web Browser");
                wcscpy(sub, L"Fn+F4");
                if (g_enable_actions) send_vk_tap(VK_BROWSER_HOME);
                break;
            case 0x57:
                icon = ICON_POWER;
                wcscpy(title, L"AC Power Connected");
                break;
            case 0x58:
                icon = ICON_POWER;
                wcscpy(title, L"On Battery Power");
                break;
            case 0x5C:
                icon = ICON_POWER;
                wcscpy(title, L"Power4Gear Mode");
                wcscpy(sub, L"Fn+Space");
                break;

            /* Fn+F2: Toggle Windows Airplane Mode + sync ASUS Wireless LED */
            case 0x5D:
            case 0x5E:
            case 0x5F:
            case 0x88: {
                DWORD now = GetTickCount();
                if (now - g_last_fn_f2_tick < 250) {
                    return; /* Debounce duplicate BIOS codes for a single Fn+F2 press */
                }
                g_last_fn_f2_tick = now;

                BOOL airplaneOn = FALSE;
                if (g_enable_actions && toggle_airplane_mode(&airplaneOn)) {
                    icon = airplaneOn ? ICON_AIRPLANE : ICON_WIFI;
                    wcscpy(title, airplaneOn ? L"Airplane Mode On" : L"Airplane Mode Off");
                    wcscpy(sub, L"Fn+F2");
                    nativeFlyoutTriggered = show_native_windows_airplane_flyout(airplaneOn);
                } else {
                    /* Even if actions disabled or Win7 without IRadioManager, keep LED synced */
                    sync_wireless_led_with_windows(TRUE);
                    icon = ICON_AIRPLANE;
                    wcscpy(title, L"Airplane Mode");
                    wcscpy(sub, L"Fn+F2");
                }
                break;
            }

            case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
                icon = ICON_DISPLAY;
                wcscpy(title, L"Display Switch");
                wcscpy(sub, L"Fn+F8");
                if (g_enable_actions) { send_win_chord('P'); nativeFlyoutTriggered = TRUE; }
                break;

            case 0x6A:
            case 0x6B:
                icon = ICON_TOUCHPAD;
                wcscpy(title, L"Touchpad Toggle");
                wcscpy(sub, L"Fn+F9");
                break;
            case 0x6C:
                icon = ICON_SLEEP;
                wcscpy(title, L"Sleep");
                wcscpy(sub, L"Fn+F1");
                if (g_enable_actions) send_vk_tap(VK_SLEEP);
                break;
            case 0x7D:
            case 0x7E:
                icon = ICON_WIFI;
                wcscpy(title, L"Bluetooth / Wireless");
                break;
            case 0x82:
                icon = ICON_CAMERA;
                wcscpy(title, L"Camera");
                wcscpy(sub, L"Fn+V");
                break;
            case 0x8A:
                icon = ICON_SPLENDID;
                wcscpy(title, L"Splendid Color Mode");
                wcscpy(sub, L"Fn+C");
                break;
            case 0x8B:
            case 0xB5:
                icon = ICON_CALC;
                wcscpy(title, L"Calculator");
                wcscpy(sub, L"Fn+Enter");
                if (g_enable_actions) send_vk_tap(VK_LAUNCH_APP2);
                break;
            case 0xC4:
                icon = ICON_BRIGHTNESS;
                wcscpy(title, L"Keyboard Backlight Up");
                break;
            case 0xC5:
                icon = ICON_BRIGHTNESS;
                wcscpy(title, L"Keyboard Backlight Down");
                break;
            default:
                icon = ICON_GENERIC;
                swprintf(title, 96, L"ASUS Fn Key 0x%02X", (unsigned)code);
                break;
        }
    }

    swprintf(g_last_event, 128, L"%ls (0x%02X)", title, (unsigned)code);
    tray_update_tooltip();
    log_console_event(source, code, title);

    if (!nativeFlyoutTriggered || g_always_osd) {
        osd_show(icon, title, sub, percent);
    }
}

/* ---- Direct ATKACPI (IOCTL 0x222404 / 0x222400 / 0x222408) ---- */

static void atk_lock_if_global(HANDLE hDev) {
    if (g_atk_cs_init && hDev == g_atk_dev) {
        EnterCriticalSection(&g_atk_cs);
    }
}

static void atk_unlock_if_global(HANDLE hDev) {
    if (g_atk_cs_init && hDev == g_atk_dev) {
        LeaveCriticalSection(&g_atk_cs);
    }
}

static BOOL atk_eval_noarg_ex(HANDLE hDev, const char method[4], DWORD *outVal, DWORD *outErr) {
    ATK_EVAL_NOARG inBuf;
    BYTE outRaw[0x300];
    DWORD bytesRet = 0;

    memset(&inBuf, 0, sizeof(inBuf));
    inBuf.type = 1;
    memcpy(inBuf.method, method, 4);

    memset(outRaw, 0, sizeof(outRaw));
    atk_lock_if_global(hDev);
    BOOL ok = DeviceIoControl(hDev, IOCTL_ATK_EVAL_ACPI,
                              &inBuf, sizeof(inBuf),
                              outRaw, sizeof(outRaw),
                              &bytesRet, NULL);
    DWORD err = ok ? 0 : GetLastError();
    atk_unlock_if_global(hDev);

    if (outErr) *outErr = err;
    if (!ok) return FALSE;

    if (outVal) {
        ATK_ACPI_OUT_HDR *hdr = (ATK_ACPI_OUT_HDR *)outRaw;
        if (bytesRet >= sizeof(ATK_ACPI_OUT_HDR) &&
            hdr->signature == ACPI_EVAL_OUT_SIGNATURE &&
            hdr->count >= 1) {
            *outVal = hdr->argVal;
        } else {
            *outVal = 0;
        }
    }
    return TRUE;
}

static BOOL atk_eval_noarg(HANDLE hDev, const char method[4], DWORD *outVal) {
    return atk_eval_noarg_ex(hDev, method, outVal, NULL);
}

static BOOL atk_eval_int_ex(HANDLE hDev, const char method[4], DWORD arg, DWORD *outVal, DWORD *outErr) {
    BYTE outRaw[0x300];
    DWORD bytesRet = 0;
    BOOL ok = FALSE;
    DWORD err = 0;

    memset(outRaw, 0, sizeof(outRaw));

    if (g_is_64_os) {
        ATK_EVAL_INT_64 inBuf;
        memset(&inBuf, 0, sizeof(inBuf));
        inBuf.type     = 2;
        memcpy(inBuf.method, method, 4);
        inBuf.argCount = 1;
        inBuf.argSize  = 8;
        inBuf.argType  = 0;
        inBuf.argLen   = 4;
        inBuf.argVal   = arg;

        atk_lock_if_global(hDev);
        ok = DeviceIoControl(hDev, IOCTL_ATK_EVAL_ACPI,
                             &inBuf, sizeof(inBuf),
                             outRaw, sizeof(outRaw),
                             &bytesRet, NULL);
        err = ok ? 0 : GetLastError();
        atk_unlock_if_global(hDev);
    } else {
#if !defined(_WIN64)
        ATK_ACPI_ARG_INT argObj;
        ATK_EVAL_INT_32 inBuf;
        argObj.argType = 0;
        argObj.argLen  = 4;
        argObj.argVal  = arg;

        memset(&inBuf, 0, sizeof(inBuf));
        inBuf.type     = 2;
        memcpy(inBuf.method, method, 4);
        inBuf.argCount = 1;
        inBuf.argSize  = 8;
        inBuf.argPtr   = (DWORD)(uintptr_t)&argObj;

        atk_lock_if_global(hDev);
        ok = DeviceIoControl(hDev, IOCTL_ATK_EVAL_ACPI,
                             &inBuf, sizeof(inBuf),
                             outRaw, sizeof(outRaw),
                             &bytesRet, NULL);
        err = ok ? 0 : GetLastError();
        atk_unlock_if_global(hDev);
#endif
    }

    if (outErr) *outErr = err;
    if (!ok) return FALSE;

    if (outVal) {
        ATK_ACPI_OUT_HDR *hdr = (ATK_ACPI_OUT_HDR *)outRaw;
        if (bytesRet >= sizeof(ATK_ACPI_OUT_HDR) &&
            hdr->signature == ACPI_EVAL_OUT_SIGNATURE &&
            hdr->count >= 1) {
            *outVal = hdr->argVal;
        } else {
            *outVal = 0;
        }
    }
    return TRUE;
}

static BOOL atk_eval_int(HANDLE hDev, const char method[4], DWORD arg, DWORD *outVal) {
    return atk_eval_int_ex(hDev, method, arg, outVal, NULL);
}

static DWORD WINAPI atk_direct_thread(LPVOID param) {
    (void)param;
    HANDLE waits[2] = { g_stop_evt, g_atk_evt };

    while (InterlockedCompareExchange(&g_running, 1, 1) == 1) {
        DWORD wr = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        if (wr == WAIT_OBJECT_0 || wr != WAIT_OBJECT_0 + 1) break;

        DWORD code = 0;
        DWORD bytesRet = 0;
        atk_lock_if_global(g_atk_dev);
        BOOL gotCode = DeviceIoControl(g_atk_dev, IOCTL_ATK_GET_EVENT_CODE,
                                       NULL, 0, &code, sizeof(code), &bytesRet, NULL);
        atk_unlock_if_global(g_atk_dev);
        if (!gotCode) {
            continue;
        }

        if (code == 0xFF) {
            for (int iter = 0; iter < 64; iter++) {
                DWORD qval = 0;
                if (!atk_eval_noarg(g_atk_dev, "GANQ", &qval)) break;
                DWORD lo = qval & 0xFFFFu;
                DWORD hi = (qval >> 16) & 0xFFFFu;
                if (lo != 0xFFFFu && g_hwnd) PostMessageW(g_hwnd, WM_APP_ATK_EVENT, (WPARAM)lo, 0);
                if (hi == 0xFFFFu) break;
                if (g_hwnd) PostMessageW(g_hwnd, WM_APP_ATK_EVENT, (WPARAM)hi, 0);
            }
        } else if (code != 0 && g_hwnd) {
            PostMessageW(g_hwnd, WM_APP_ATK_EVENT, (WPARAM)code, 0);
        }
    }
    return 0;
}

static BOOL start_direct_atk(HANDLE *outThread) {
    g_atk_dev = open_atk_device();
    if (g_atk_dev == INVALID_HANDLE_VALUE) return FALSE;

    /* Match HControl.exe @ 0x402b8c..0x402bb6 + 0x40ba80..0x40badf startup sequence */
    DWORD tmp = 0;
    atk_eval_int(g_atk_dev, "OSVR", 0x80, &tmp);
    atk_eval_int(g_atk_dev, "INIT", 0, &tmp);
    atk_eval_int(g_atk_dev, "BSTS", 0, &tmp);
    g_sfun_ok = atk_eval_noarg(g_atk_dev, "SFUN", &g_sfun_val);
    atk_init_wireless_led(g_atk_dev, TRUE);

    g_atk_evt = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!g_atk_evt) {
        CloseHandle(g_atk_dev);
        g_atk_dev = INVALID_HANDLE_VALUE;
        return FALSE;
    }

    HANDLE regBuf = g_atk_evt;
    DWORD bytesRet = 0;
    if (!DeviceIoControl(g_atk_dev, IOCTL_ATK_REGISTER_EVENT,
                         &regBuf, sizeof(regBuf),
                         &regBuf, sizeof(regBuf),
                         &bytesRet, NULL)) {
        CloseHandle(g_atk_evt);
        g_atk_evt = NULL;
        CloseHandle(g_atk_dev);
        g_atk_dev = INVALID_HANDLE_VALUE;
        return FALSE;
    }

    *outThread = CreateThread(NULL, 0, atk_direct_thread, NULL, 0, NULL);
    if (!*outThread) {
        CloseHandle(g_atk_evt);
        g_atk_evt = NULL;
        CloseHandle(g_atk_dev);
        g_atk_dev = INVALID_HANDLE_VALUE;
        return FALSE;
    }
    return TRUE;
}

/* ---- Raw Input / HID Fallback ---- */

static const WCHAR *special_vk_label(USHORT vk, OsdIconKind *outIcon) {
    *outIcon = ICON_GENERIC;
    switch (vk) {
        case VK_VOLUME_MUTE:         *outIcon = ICON_MUTE;    return L"Volume Mute";
        case VK_VOLUME_DOWN:         *outIcon = ICON_VOLUME;  return L"Volume Down";
        case VK_VOLUME_UP:           *outIcon = ICON_VOLUME;  return L"Volume Up";
        case VK_MEDIA_NEXT_TRACK:    *outIcon = ICON_MEDIA;   return L"Next Track";
        case VK_MEDIA_PREV_TRACK:    *outIcon = ICON_MEDIA;   return L"Previous Track";
        case VK_MEDIA_STOP:          *outIcon = ICON_MEDIA;   return L"Media Stop";
        case VK_MEDIA_PLAY_PAUSE:    *outIcon = ICON_MEDIA;   return L"Play / Pause";
        case VK_LAUNCH_MAIL:         *outIcon = ICON_MAIL;    return L"Mail";
        case VK_LAUNCH_APP2:         *outIcon = ICON_CALC;    return L"Calculator";
        case VK_BROWSER_HOME:        *outIcon = ICON_WEB;     return L"Web Browser";
        case VK_SLEEP:               *outIcon = ICON_SLEEP;   return L"Sleep";
        case 0xFF:                   *outIcon = ICON_GENERIC; return L"Vendor Fn Key";
        default:                     return NULL;
    }
}

static void register_raw_inputs(HWND hwnd) {
    RAWINPUTDEVICE rids[3];
    rids[0].usUsagePage = 0x0C;   rids[0].usUsage = 0x01; rids[0].dwFlags = RIDEV_INPUTSINK; rids[0].hwndTarget = hwnd;
    rids[1].usUsagePage = 0xFF31; rids[1].usUsage = 0x76; rids[1].dwFlags = RIDEV_INPUTSINK; rids[1].hwndTarget = hwnd;
    rids[2].usUsagePage = 0x01;   rids[2].usUsage = 0x06; rids[2].dwFlags = RIDEV_INPUTSINK; rids[2].hwndTarget = hwnd;
    for (int i = 0; i < 3; i++) {
        RegisterRawInputDevices(&rids[i], 1, sizeof(RAWINPUTDEVICE));
    }
}

static void handle_raw_input(LPARAM lParam) {
    UINT size = 0;
    if (GetRawInputData((HRAWINPUT)lParam, RID_INPUT, NULL, &size, sizeof(RAWINPUTHEADER)) != 0 ||
        size == 0 || size > 4096) {
        return;
    }
    BYTE buf[4096];
    if (GetRawInputData((HRAWINPUT)lParam, RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) != size) {
        return;
    }

    RAWINPUT *raw = (RAWINPUT *)buf;
    if (raw->header.dwType == RIM_TYPEKEYBOARD) {
        const RAWKEYBOARD *kb = &raw->data.keyboard;
        if (kb->Flags & RI_KEY_BREAK) return;

        OsdIconKind icon = ICON_GENERIC;
        const WCHAR *vkLabel = special_vk_label(kb->VKey, &icon);
        if (vkLabel || g_all_keys) {
            WCHAR title[96];
            if (vkLabel) {
                wcsncpy(title, vkLabel, 95);
                title[95] = 0;
            } else {
                swprintf(title, 96, L"Key VK=0x%02X", (unsigned)kb->VKey);
            }
            swprintf(g_last_event, 128, L"%ls (VK 0x%02X)", title, (unsigned)kb->VKey);
            tray_update_tooltip();
            log_console_event("RAW_KBD", kb->VKey, title);
            if (g_always_osd || (icon != ICON_VOLUME && icon != ICON_MUTE && icon != ICON_MEDIA)) {
                osd_show(icon, title, L"", -1);
            }
        }
    } else if (raw->header.dwType == RIM_TYPEHID) {
        const RAWHID *hid = &raw->data.hid;
        if (hid->dwCount > 0 && hid->dwSizeHid > 0) {
            DWORD n = hid->dwSizeHid < 16 ? hid->dwSizeHid : 16;
            BOOL allZero = TRUE;
            for (DWORD i = 1; i < n; i++) {
                if (hid->bRawData[i] != 0) allZero = FALSE;
            }
            if (!allZero || n == 1) {
                DWORD code = (n >= 2) ? hid->bRawData[1] : hid->bRawData[0];
                WCHAR title[96];
                swprintf(title, 96, L"HID Key 0x%02X", (unsigned)code);
                swprintf(g_last_event, 128, L"%ls", title);
                tray_update_tooltip();
                log_console_event("RAW_HID", code, title);
                osd_show(ICON_GENERIC, title, L"HID", -1);
            }
        }
    }
}

/* ---- Hidden Top-Level Controller Window Procedure ---- */

static LRESULT CALLBACK main_wndproc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (g_atk_msg != 0 && msg == g_atk_msg) {
        dispatch_atk_event_ui("HCONTROL", (DWORD)wParam);
        return 0;
    }

    switch (msg) {
        case WM_APP_ATK_EVENT:
            dispatch_atk_event_ui("ATKACPI", (DWORD)wParam);
            return 0;

        case WM_INPUT:
            if (g_with_raw) handle_raw_input(lParam);
            return 0;

        case WM_TIMER:
            if (wParam == IDT_WLED_SYNC) {
                sync_wireless_led_with_windows(FALSE);
            }
            return 0;

        case WM_POWERBROADCAST:
            if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                /* ASUS BIOS/EC resets CWAP(1) and LED state across S3 sleep/hibernate */
                if (g_atk_dev != INVALID_HANDLE_VALUE) {
                    DWORD tmp = 0;
                    atk_eval_int(g_atk_dev, "OSVR", 0x80, &tmp);
                    atk_eval_int(g_atk_dev, "INIT", 0, &tmp);
                    atk_init_wireless_led(g_atk_dev, TRUE);
                } else {
                    g_wled_inited = FALSE;
                }
                g_last_wled_state = -1;
                sync_wireless_led_with_windows(TRUE);
            }
            return TRUE;

        case WM_APP_TRAYICON:
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                tray_show_menu(hwnd);
            } else if (lParam == WM_LBUTTONDBLCLK) {
                osd_show(ICON_GENERIC, L"ASUS Fn Listener", g_mode_label, -1);
            }
            return 0;

        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case IDM_TOGGLE_OSD:
                    g_show_osd = !g_show_osd;
                    if (g_show_osd) osd_show(ICON_GENERIC, L"Fallback Flyout OSD: On", L"", -1);
                    break;
                case IDM_TOGGLE_ACTIONS:
                    g_enable_actions = !g_enable_actions;
                    osd_show(ICON_GENERIC,
                             g_enable_actions ? L"Native Flyouts & Actions: On" : L"Native Flyouts & Actions: Off",
                             L"", -1);
                    break;
                case IDM_TOGGLE_WLED_SYNC:
                    g_wled_sync = !g_wled_sync;
                    if (g_wled_sync) sync_wireless_led_with_windows(TRUE);
                    osd_show(ICON_WIFI,
                             g_wled_sync ? L"Wireless LED Sync: On" : L"Wireless LED Sync: Off",
                             L"", -1);
                    break;
                case IDM_TOGGLE_AIRPLANE: {
                    BOOL airplaneOn = FALSE;
                    if (toggle_airplane_mode(&airplaneOn)) {
                        if (!show_native_windows_airplane_flyout(airplaneOn) || g_always_osd) {
                            osd_show(airplaneOn ? ICON_AIRPLANE : ICON_WIFI,
                                     airplaneOn ? L"Airplane Mode On" : L"Airplane Mode Off",
                                     L"Tray", -1);
                        }
                    } else {
                        osd_show(ICON_AIRPLANE, L"Airplane Mode Unavailable", L"", -1);
                    }
                    break;
                }
                case IDM_DIAG_WLED:
                    show_wled_diagnostics(hwnd);
                    break;
                case IDM_TOGGLE_AUTOSTART:
                    set_autostart_enabled(!is_autostart_enabled());
                    osd_show(ICON_GENERIC,
                             is_autostart_enabled() ? L"Start with Windows: On" : L"Start with Windows: Off",
                             L"", -1);
                    break;
                case IDM_INSTALL_DRIVER:
                    if (ensure_atk_driver_installed()) {
                        osd_show(ICON_GENERIC, L"ATK0100 Driver Ready", L"Signed driver installed", -1);
                        if (!g_use_direct && !g_use_broadcast && start_direct_atk(&g_direct_thread)) {
                            g_use_direct = TRUE;
                            wcscpy(g_mode_label, L"Direct \\\\.\\ATKACPI");
                            tray_update_tooltip();
                            sync_wireless_led_with_windows(TRUE);
                        }
                    } else {
                        osd_show(ICON_GENERIC, L"Driver Install Canceled", L"Or reboot required", -1);
                    }
                    break;
                case IDM_EXIT:
                    DestroyWindow(hwnd);
                    break;
            }
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, IDT_WLED_SYNC);
            PostQuitMessage(0);
            return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static BOOL WINAPI console_ctrl_handler(DWORD ctrlType) {
    if (ctrlType == CTRL_C_EVENT || ctrlType == CTRL_BREAK_EVENT || ctrlType == CTRL_CLOSE_EVENT) {
        InterlockedExchange(&g_running, 0);
        if (g_stop_evt) SetEvent(g_stop_evt);
        if (g_hwnd) PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
        return TRUE;
    }
    return FALSE;
}

static void attach_optional_console(void) {
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) {
        AllocConsole();
    }
    freopen("CONOUT$", "w", stdout);
    freopen("CONOUT$", "w", stderr);
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
}

/* ---- GUI Entry Point (runs silently in background with no console window) ---- */

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    (void)hPrev; (void)lpCmd; (void)nShow;

    ListenMode mode             = MODE_AUTO;
    BOOL forceInstall           = FALSE;
    BOOL installDriverOnly      = FALSE;
    BOOL disableHklmAutostart   = FALSE;
    BOOL quitRunningInstance    = FALSE;
    BOOL allowAutoInstall       = TRUE;
    BOOL actionsFlagSet         = FALSE;

    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; i++) {
            if (wcscmp(argv[i], L"--mode") == 0 && i + 1 < argc) {
                const WCHAR *m = argv[++i];
                if (wcscmp(m, L"auto") == 0)           mode = MODE_AUTO;
                else if (wcscmp(m, L"broadcast") == 0) mode = MODE_BROADCAST;
                else if (wcscmp(m, L"direct") == 0)    mode = MODE_DIRECT;
                else if (wcscmp(m, L"raw") == 0)       mode = MODE_RAW;
            } else if (wcscmp(argv[i], L"--console") == 0) {
                g_console = TRUE;
            } else if (wcscmp(argv[i], L"--json") == 0) {
                g_json = TRUE;
                g_console = TRUE;
            } else if (wcscmp(argv[i], L"--with-raw") == 0) {
                g_with_raw = TRUE;
            } else if (wcscmp(argv[i], L"--all-keys") == 0) {
                g_all_keys = TRUE;
            } else if (wcscmp(argv[i], L"--no-osd") == 0) {
                g_show_osd = FALSE;
            } else if (wcscmp(argv[i], L"--always-osd") == 0) {
                g_always_osd = TRUE;
            } else if (wcscmp(argv[i], L"--no-wled") == 0) {
                g_wled_sync = FALSE;
            } else if (wcscmp(argv[i], L"--no-actions") == 0) {
                g_enable_actions = FALSE;
                actionsFlagSet = TRUE;
            } else if (wcscmp(argv[i], L"--actions") == 0) {
                g_enable_actions = TRUE;
                actionsFlagSet = TRUE;
            } else if (wcscmp(argv[i], L"--install-driver") == 0) {
                forceInstall = TRUE;
            } else if (wcscmp(argv[i], L"--install-driver-only") == 0) {
                installDriverOnly = TRUE;
            } else if (wcscmp(argv[i], L"--disable-hklm-autostart") == 0) {
                disableHklmAutostart = TRUE;
            } else if (wcscmp(argv[i], L"--quit") == 0) {
                quitRunningInstance = TRUE;
            } else if (wcscmp(argv[i], L"--no-install") == 0) {
                allowAutoInstall = FALSE;
            }
        }
        LocalFree(argv);
    }

    g_is_64_os = is_64bit_windows();
    detect_windows_version();

    if (quitRunningInstance) {
        HWND existing = FindWindowW(L"AsusFnListenerTopWnd", NULL);
        if (existing) {
            PostMessageW(existing, WM_CLOSE, 0, 0);
            for (int i = 0; i < 30; i++) {
                Sleep(50);
                if (!FindWindowW(L"AsusFnListenerTopWnd", NULL)) break;
            }
        }
        return 0;
    }

    if (disableHklmAutostart) {
        return remove_hklm_autostart_elevated() ? 0 : 1;
    }

    if (installDriverOnly) {
        BOOL ok = is_process_elevated()
                      ? install_embedded_atk_driver_elevated()
                      : ensure_atk_driver_installed();
        return ok ? 0 : 1;
    }

    HANDLE hSingleMtx = CreateMutexW(NULL, TRUE, APP_MUTEX_NAME);
    if (hSingleMtx && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hSingleMtx);
        return 0;
    }

    HRESULT comHr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    InitializeCriticalSection(&g_atk_cs);
    g_atk_cs_init = TRUE;

    enable_dpi_awareness();
    detect_icon_fonts();

    if (g_console) {
        attach_optional_console();
        printf("[INFO] ASUS Fn Listener started on Windows %lu.%lu (Build %lu, %s)\n",
               (unsigned long)g_win_major, (unsigned long)g_win_minor,
               (unsigned long)g_win_build, g_is_64_os ? "64-bit" : "32-bit");
        fflush(stdout);
    }

    if (forceInstall) {
        if (is_process_elevated()) install_embedded_atk_driver_elevated();
        else ensure_atk_driver_installed();
    }

    g_stop_evt = CreateEventA(NULL, TRUE, FALSE, NULL);

    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc   = main_wndproc;
    wc.hInstance     = hInst;
    wc.hIcon         = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.lpszClassName = L"AsusFnListenerTopWnd";
    RegisterClassW(&wc);

    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"ASUS Fn Listener",
                             WS_OVERLAPPED, 0, 0, 0, 0,
                             NULL, NULL, hInst, NULL);
    if (!g_hwnd) {
        if (g_atk_cs_init) { DeleteCriticalSection(&g_atk_cs); g_atk_cs_init = FALSE; }
        if (SUCCEEDED(comHr)) CoUninitialize();
        if (hSingleMtx) CloseHandle(hSingleMtx);
        return 1;
    }

    osd_create(hInst);

    if (mode == MODE_AUTO) {
        if (is_hcontrol_running()) {
            g_use_broadcast = TRUE;
            if (!actionsFlagSet) g_enable_actions = FALSE;
            wcscpy(g_mode_label, L"HControl Broadcast");
        } else {
            if (!is_atk_device_present() && allowAutoInstall) {
                ensure_atk_driver_installed();
            }
            if (start_direct_atk(&g_direct_thread)) {
                g_use_direct = TRUE;
                wcscpy(g_mode_label, L"Direct \\\\.\\ATKACPI");
            } else {
                g_with_raw = TRUE;
                wcscpy(g_mode_label, L"Raw Input / HID");
            }
        }
    } else if (mode == MODE_BROADCAST) {
        g_use_broadcast = TRUE;
        if (!actionsFlagSet) g_enable_actions = FALSE;
        wcscpy(g_mode_label, L"HControl Broadcast");
    } else if (mode == MODE_DIRECT) {
        if (!is_atk_device_present() && allowAutoInstall) {
            ensure_atk_driver_installed();
        }
        if (start_direct_atk(&g_direct_thread)) {
            g_use_direct = TRUE;
            wcscpy(g_mode_label, L"Direct \\\\.\\ATKACPI");
        } else {
            g_with_raw = TRUE;
            wcscpy(g_mode_label, L"Raw Input (ATK failed)");
        }
    } else if (mode == MODE_RAW) {
        g_with_raw = TRUE;
        wcscpy(g_mode_label, L"Raw Input / HID");
    }

    if (g_use_broadcast) {
        g_atk_msg = RegisterWindowMessageA(ATK_BROADCAST_MSG_NAME);
        allow_uipi_message(g_hwnd, g_atk_msg);
    }

    if (g_with_raw) {
        register_raw_inputs(g_hwnd);
    }

    /* Initial Wireless LED sync + 1s watcher for Windows Quick Settings Airplane Mode changes */
    sync_wireless_led_with_windows(TRUE);
    SetTimer(g_hwnd, IDT_WLED_SYNC, 1000, NULL);

    tray_add(g_hwnd);
    osd_show(ICON_GENERIC, L"ASUS Fn Listener Ready", g_mode_label, -1);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    /* Clean shutdown */
    InterlockedExchange(&g_running, 0);
    if (g_stop_evt) SetEvent(g_stop_evt);

    tray_remove();
    if (g_osd_hwnd) {
        DestroyWindow(g_osd_hwnd);
        g_osd_hwnd = NULL;
    }
    if (g_use_direct && g_direct_thread) {
        WaitForSingleObject(g_direct_thread, 2000);
        CloseHandle(g_direct_thread);
        g_direct_thread = NULL;
    }
    if (g_atk_dev != INVALID_HANDLE_VALUE) {
        CloseHandle(g_atk_dev);
        g_atk_dev = INVALID_HANDLE_VALUE;
    }
    if (g_atk_evt) {
        CloseHandle(g_atk_evt);
        g_atk_evt = NULL;
    }
    if (g_stop_evt) {
        CloseHandle(g_stop_evt);
        g_stop_evt = NULL;
    }
    if (g_atk_cs_init) {
        DeleteCriticalSection(&g_atk_cs);
        g_atk_cs_init = FALSE;
    }
    if (SUCCEEDED(comHr)) {
        CoUninitialize();
    }
    if (hSingleMtx) {
        CloseHandle(hSingleMtx);
    }
    return 0;
}
