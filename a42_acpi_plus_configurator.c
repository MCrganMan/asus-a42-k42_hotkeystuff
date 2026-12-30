/*
 * a42_acpi_plus_configurator.c — A42 ACPI+ Configurator (v1.5)
 *
 * Intentionally blank starter shell for future A42 ACPI+ settings.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include "resource.h"

#define CFG_WND_CLASS   L"A42AcpiPlusConfiguratorWnd"
#define CFG_WND_TITLE   L"A42 ACPI+ Configurator"
#define CFG_MUTEX_NAME  L"Local\\A42AcpiPlusConfiguratorSingleInstance"

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

static HBRUSH g_bg_brush = NULL;

static void apply_dark_titlebar(HWND hwnd) {
    HMODULE dwm = LoadLibraryA("dwmapi.dll");
    if (!dwm) return;
    typedef HRESULT (WINAPI *PFN_DwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
    PFN_DwmSetWindowAttribute pDwm =
        (PFN_DwmSetWindowAttribute)(void *)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (pDwm) {
        BOOL dark = TRUE;
        pDwm(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    }
    FreeLibrary(dwm);
}

static int get_system_dpi(void) {
    HDC hdc = GetDC(NULL);
    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
    if (hdc) ReleaseDC(NULL, hdc);
    return dpi > 0 ? dpi : 96;
}

static LRESULT CALLBACK cfg_wndproc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND: {
            HDC hdc = (HDC)wParam;
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, g_bg_brush);
            return 1;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, g_bg_brush);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmdLine, int nCmdShow) {
    (void)hPrev;
    (void)lpCmdLine;

    HANDLE hMtx = CreateMutexW(NULL, TRUE, CFG_MUTEX_NAME);
    if (hMtx && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(CFG_WND_CLASS, NULL);
        if (existing) {
            if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        CloseHandle(hMtx);
        return 0;
    }

    g_bg_brush = CreateSolidBrush(RGB(11, 15, 23));

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = cfg_wndproc;
    wc.hInstance     = hInst;
    wc.hIcon         = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hIconSm       = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON),
                                         IMAGE_ICON,
                                         GetSystemMetrics(SM_CXSMICON),
                                         GetSystemMetrics(SM_CYSMICON),
                                         LR_DEFAULTCOLOR);
    wc.hCursor       = LoadCursorA(NULL, IDC_ARROW);
    wc.hbrBackground = g_bg_brush;
    wc.lpszClassName = CFG_WND_CLASS;
    RegisterClassExW(&wc);

    int dpi = get_system_dpi();
    int w = MulDiv(760, dpi, 96);
    int h = MulDiv(480, dpi, 96);
    int sx = GetSystemMetrics(SM_CXSCREEN);
    int sy = GetSystemMetrics(SM_CYSCREEN);
    int x = (sx > w) ? (sx - w) / 2 : CW_USEDEFAULT;
    int y = (sy > h) ? (sy - h) / 2 : CW_USEDEFAULT;

    HWND hwnd = CreateWindowExW(
        0, CFG_WND_CLASS, CFG_WND_TITLE,
        WS_OVERLAPPEDWINDOW,
        x, y, w, h,
        NULL, NULL, hInst, NULL);
    if (!hwnd) {
        if (g_bg_brush) DeleteObject(g_bg_brush);
        if (hMtx) CloseHandle(hMtx);
        return 1;
    }

    apply_dark_titlebar(hwnd);
    ShowWindow(hwnd, nCmdShow ? nCmdShow : SW_SHOWNORMAL);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_bg_brush) DeleteObject(g_bg_brush);
    if (hMtx) CloseHandle(hMtx);
    return 0;
}
