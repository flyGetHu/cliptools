// Resizable floating panel: keeps the transient centered-on-cursor behavior while
// letting the user size it once and remember the size in window.json (points).
#include "win_panel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define DEFAULT_W 840
#define DEFAULT_H 680
#define MIN_W 560
#define MIN_H 480
#define MAX_W 3840
#define MAX_H 2160
#define MAX_DIR 512
#define WORKSPACE_W 1220
#define WORKSPACE_H 820
#define MAX_WORKSPACE_PT 16384

static wchar_t g_dir[MAX_DIR];
static int g_w = DEFAULT_W;
static int g_h = DEFAULT_H;
static int g_custom;
static volatile LONG g_resized;
static POINT g_origin;
static BOOL g_maximized;

extern HWND ct_panel_window(void);

static void path_of(const wchar_t *name, wchar_t *out, int cap) {
    swprintf_s(out, cap, L"%ls\\%ls", g_dir, name);
}

static void load_size(void) {
    g_w = ct_is_workspace() ? WORKSPACE_W : DEFAULT_W;
    g_h = ct_is_workspace() ? WORKSPACE_H : DEFAULT_H;
    g_custom = 0;
    if (!g_dir[0]) return;
    wchar_t path[MAX_DIR];
    path_of(ct_is_workspace() ? L"http-window.json" : L"window.json", path, MAX_DIR);
    FILE *f;
    if (_wfopen_s(&f, path, L"rb")) return;
    char buf[256];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    if (ct_is_workspace()) {
        int width, height, maximized;
        POINT pt;
        if (sscanf_s(buf, "{\"w\":%d,\"h\":%d,\"x\":%ld,\"y\":%ld,\"max\":%d}",
                     &width, &height, &pt.x, &pt.y, &maximized) == 5 &&
            width >= MIN_W && width <= MAX_WORKSPACE_PT &&
            height >= MIN_H && height <= MAX_WORKSPACE_PT &&
            pt.x <= LONG_MAX - width && pt.y <= LONG_MAX - height) {
            g_origin = pt;
            g_w = width;
            g_h = height;
            g_custom = 1;
            g_maximized = maximized == 1;
        }
        return;
    }
    const char *w = strstr(buf, "\"w\":");
    const char *h = strstr(buf, "\"h\":");
    if (w) {
        long v = strtol(w + 4, NULL, 10);
        if (v >= MIN_W && v <= MAX_W) { g_w = (int)v; g_custom = 1; }
    }
    if (h) {
        long v = strtol(h + 4, NULL, 10);
        if (v >= MIN_H && v <= MAX_H) { g_h = (int)v; g_custom = 1; }
    }
}

// Logical points for the monitor under the cursor, with transient-panel proportions.
static void work_area_pt(int *aw, int *ah) {
    POINT cursor;
    HMONITOR mon = GetCursorPos(&cursor)
        ? MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST)
        : MonitorFromWindow(ct_panel_window(), MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info = { .cbSize = sizeof(info) };
    if (!GetMonitorInfoW(mon, &info)) {
        *aw = 1280;
        *ah = 720;
        return;
    }
    HWND panel = ct_panel_window();
    UINT dpi = panel ? GetDpiForWindow(panel) : 0;
    if (!dpi) {
        typedef HRESULT (WINAPI *DpiForMonitorFn)(HMONITOR, int, UINT *, UINT *);
        HMODULE shcore = GetModuleHandleW(L"shcore.dll");
        DpiForMonitorFn get_dpi = shcore
            ? (DpiForMonitorFn)GetProcAddress(shcore, "GetDpiForMonitor")
            : NULL;
        if (get_dpi) get_dpi(mon, 0, &dpi, NULL);
    }
    if (!dpi) dpi = USER_DEFAULT_SCREEN_DPI;
    *aw = MulDiv(info.rcWork.right - info.rcWork.left, 96, (int)dpi);
    *ah = MulDiv(info.rcWork.bottom - info.rcWork.top, 96, (int)dpi);
}

static void effective_size(int *w, int *h) {
    if (ct_is_workspace()) {
        *w = g_w;
        *h = g_h;
        return;
    }
    int aw = 0, ah = 0;
    work_area_pt(&aw, &ah);
    int cap_w = (aw * 9) / 10;
    int cap_h = (ah * 9) / 10;
    if (g_custom) {
        *w = g_w;
        *h = g_h;
    } else {
        *w = DEFAULT_W;
        *h = DEFAULT_H;
        if (*w > (aw * 70) / 100) *w = (aw * 70) / 100;
        if (*h > (ah * 75) / 100) *h = (ah * 75) / 100;
    }
    if (*w < MIN_W) *w = MIN_W;
    if (*h < MIN_H) *h = MIN_H;
    if (*w > cap_w) *w = cap_w;
    if (*h > cap_h) *h = cap_h;
}

static void save_size(int w, int h) {
    if (!g_dir[0]) return;
    wchar_t path[MAX_DIR], tmp[MAX_DIR];
    char buf[128];
    int n;
    if (ct_is_workspace()) {
        path_of(L"http-window.json", path, MAX_DIR);
        path_of(L"http-window.json.tmp", tmp, MAX_DIR);
        n = snprintf(buf, sizeof(buf), "{\"w\":%d,\"h\":%d,\"x\":%ld,\"y\":%ld,\"max\":%d}\n",
                     w, h, g_origin.x, g_origin.y, g_maximized);
    } else {
        if (w < MIN_W) w = MIN_W;
        if (h < MIN_H) h = MIN_H;
        if (w > MAX_W) w = MAX_W;
        if (h > MAX_H) h = MAX_H;
        path_of(L"window.json", path, MAX_DIR);
        path_of(L"window.json.tmp", tmp, MAX_DIR);
        n = snprintf(buf, sizeof(buf), "{\"w\":%d,\"h\":%d}\n", w, h);
    }
    FILE *f;
    if (_wfopen_s(&f, tmp, L"wb")) return;
    BOOL ok = n > 0 && (size_t)n < sizeof(buf) && fwrite(buf, 1, (size_t)n, f) == (size_t)n;
    if (fclose(f) == 0 && ok && MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING)) {
        g_w = w;
        g_h = h;
        g_custom = 1;
    } else {
        DeleteFileW(tmp);
    }
}

// Store the client dimensions in logical points and the screen origin in pixels.
// The shell owns the non-client frame and applies the monitor's DPI on a move.
static void remember_workspace(HWND panel) {
    RECT window, client;
    if (IsIconic(panel)) return;
    g_maximized = IsZoomed(panel) != FALSE;
    if (g_maximized || !GetWindowRect(panel, &window) || !GetClientRect(panel, &client)) return;
    UINT dpi = GetDpiForWindow(panel);
    if (!dpi || !client.right || !client.bottom) return;
    g_w = MulDiv(client.right, USER_DEFAULT_SCREEN_DPI, dpi);
    g_h = MulDiv(client.bottom, USER_DEFAULT_SCREEN_DPI, dpi);
    g_origin = (POINT){window.left, window.top};
}

static int clamp_origin(int value, int low, int high) {
    return value < low ? low : value > high ? high : value;
}

static void position_workspace(HWND panel) {
    POINT pt = g_origin;
    if (!g_custom) GetCursorPos(&pt);
    // A snapped window's invisible border may sit just inside the next screen.
    RECT previous = { g_origin.x, g_origin.y, g_origin.x + g_w, g_origin.y + g_h };
    HMONITOR mon = g_custom ? MonitorFromRect(&previous, MONITOR_DEFAULTTONEAREST)
                            : MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = { .cbSize = sizeof(info) };
    if (!GetMonitorInfoW(mon, &info)) return;
    RECT area = info.rcWork;
    int aw = area.right - area.left;
    int ah = area.bottom - area.top;
    UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
    if (MonitorFromWindow(panel, MONITOR_DEFAULTTONULL) != mon) {
        // Let WM_DPICHANGED update the shell before fitting the actual frame.
        SetWindowPos(panel, NULL, area.left, area.top, aw / 2, ah / 2, flags);
    }
    UINT dpi = GetDpiForWindow(panel);
    if (!dpi) dpi = USER_DEFAULT_SCREEN_DPI;
    RECT frame = { 0, 0, MulDiv(g_w, dpi, USER_DEFAULT_SCREEN_DPI),
                         MulDiv(g_h, dpi, USER_DEFAULT_SCREEN_DPI) };
    AdjustWindowRectExForDpi(&frame, (DWORD)GetWindowLongPtrW(panel, GWL_STYLE), FALSE,
                             (DWORD)GetWindowLongPtrW(panel, GWL_EXSTYLE), dpi);
    int w = frame.right - frame.left;
    int h = frame.bottom - frame.top;
    if (w > aw) w = aw;
    if (h > ah) h = ah;
    int x = g_custom ? clamp_origin(pt.x, area.left, area.right - w) : area.left + (aw - w) / 2;
    int y = g_custom ? clamp_origin(pt.y, area.top, area.bottom - h) : area.top + (ah - h) / 2;
    SetWindowPos(panel, NULL, x, y, w, h, flags);
    BOOL maximize = g_maximized;
    remember_workspace(panel);
    g_maximized = maximize;
}

void ct_workspace_reveal(HWND panel) {
    if (IsIconic(panel)) ShowWindow(panel, SW_RESTORE);
    else if (!IsWindowVisible(panel)) ShowWindow(panel, g_maximized ? SW_SHOWMAXIMIZED : SW_SHOW);
}

void ct_panel_size_init(const uint8_t *dir, uint64_t len) {
    if (!dir || !len || len >= (MAX_DIR - 64) * 4) return;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                (const char *)dir, (int)len, g_dir, MAX_DIR - 64);
    if (!n) {
        g_dir[0] = 0;
        return;
    }
    g_dir[n] = 0;
    load_size();
}

uint64_t ct_panel_size(void) {
    int w = 0, h = 0;
    effective_size(&w, &h);
    return ((uint64_t)(uint32_t)w << 32) | (uint32_t)h;
}

void ct_panel_reset_size(void) {
    if (ct_is_workspace()) return;
    g_w = DEFAULT_W;
    g_h = DEFAULT_H;
    g_custom = 0;
    if (g_dir[0]) {
        wchar_t path[MAX_DIR];
        path_of(L"window.json", path, MAX_DIR);
        DeleteFileW(path);
    }
    HWND panel = ct_panel_window();
    if (!panel) return;
    UINT dpi = GetDpiForWindow(panel);
    if (!dpi) dpi = 96;
    HMONITOR mon = MonitorFromWindow(panel, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = { .cbSize = sizeof(info) };
    if (!GetMonitorInfoW(mon, &info)) return;
    int w = 0, h = 0;
    effective_size(&w, &h);
    w = MulDiv(w, (int)dpi, 96);
    h = MulDiv(h, (int)dpi, 96);
    int aw = info.rcWork.right - info.rcWork.left;
    int ah = info.rcWork.bottom - info.rcWork.top;
    if (w > aw) w = aw;
    if (h > ah) h = ah;
    SetWindowPos(panel, NULL,
                 info.rcWork.left + (aw - w) / 2, info.rcWork.top + (ah - h) / 2,
                 w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

void ct_panel_enable_resize(HWND panel) {
    if (!panel) return;
    ct_workspace_bind(panel);
    if (ct_is_workspace()) {
        position_workspace(panel);
        return;
    }
    LONG_PTR style = GetWindowLongPtrW(panel, GWL_STYLE);
    if (style & WS_THICKFRAME) return;
    SetWindowLongPtrW(panel, GWL_STYLE, style | WS_THICKFRAME);
    SetWindowPos(panel, NULL, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

uint32_t ct_panel_take_resized(void) {
    return (uint32_t)InterlockedExchange(&g_resized, 0);
}

void ct_panel_resize_msg(HWND panel, UINT msg, WPARAM wp, LPARAM lp) {
    if (ct_is_workspace()) {
        if (msg == WM_SIZE && wp != SIZE_MINIMIZED) {
            if (IsWindowVisible(panel)) remember_workspace(panel);
            InterlockedExchange(&g_resized, 1);
        } else if (msg == WM_EXITSIZEMOVE || msg == WM_CLOSE) {
            remember_workspace(panel);
            save_size(g_w, g_h);
        }
        return;
    }
    if (msg == WM_GETMINMAXINFO) {
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        HMONITOR mon = MonitorFromWindow(panel, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info = { .cbSize = sizeof(info) };
        if (GetMonitorInfoW(mon, &info)) {
            int aw = info.rcWork.right - info.rcWork.left;
            int ah = info.rcWork.bottom - info.rcWork.top;
            mm->ptMaxTrackSize.x = (aw * 9) / 10;
            mm->ptMaxTrackSize.y = (ah * 9) / 10;
        }
    } else if (msg == WM_SIZE) {
        InterlockedExchange(&g_resized, 1);
    } else if (msg == WM_EXITSIZEMOVE) {
        RECT r;
        if (GetWindowRect(panel, &r)) {
            UINT dpi = GetDpiForWindow(panel);
            if (!dpi) dpi = 96;
            save_size(MulDiv(r.right - r.left, 96, (int)dpi),
                      MulDiv(r.bottom - r.top, 96, (int)dpi));
        }
    }
}
