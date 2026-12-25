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

static wchar_t g_dir[MAX_DIR];
static int g_w = DEFAULT_W;
static int g_h = DEFAULT_H;
static int g_custom;
static volatile LONG g_resized;

extern HWND ct_panel_window(void);

static void path_of(const wchar_t *name, wchar_t *out, int cap) {
    swprintf_s(out, cap, L"%ls\\%ls", g_dir, name);
}

static void load_size(void) {
    g_w = DEFAULT_W;
    g_h = DEFAULT_H;
    g_custom = 0;
    if (!g_dir[0]) return;
    wchar_t path[MAX_DIR];
    path_of(L"window.json", path, MAX_DIR);
    FILE *f = _wfopen(path, L"rb");
    if (!f) return;
    char buf[256];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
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
    if (w < MIN_W) w = MIN_W;
    if (h < MIN_H) h = MIN_H;
    if (w > MAX_W) w = MAX_W;
    if (h > MAX_H) h = MAX_H;
    wchar_t path[MAX_DIR], tmp[MAX_DIR];
    path_of(L"window.json", path, MAX_DIR);
    path_of(L"window.json.tmp", tmp, MAX_DIR);
    FILE *f = _wfopen(tmp, L"wb");
    if (!f) return;
    char buf[96];
    int n = snprintf(buf, sizeof(buf), "{\"w\":%d,\"h\":%d}\n", w, h);
    BOOL ok = n > 0 && fwrite(buf, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    if (ok) {
        MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING);
        g_w = w;
        g_h = h;
        g_custom = 1;
    } else {
        DeleteFileW(tmp);
    }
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
    (void)wp;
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
