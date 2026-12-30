// Linux starts directly in the API workspace. Blood owns the native
// Wayland/XCB shell. The GTK adapter supplies native API editors.
#define _GNU_SOURCE
#include <fcntl.h>
#include <limits.h>
#include <openssl/rand.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

extern uint64_t blood_ui_clipboard_read(uint64_t, uint8_t *, uint64_t);
extern uint64_t blood_ui_clipboard_write(uint64_t, const uint8_t *, uint64_t);
extern uint64_t blood_ui_panel_has_key_focus(uint64_t);
extern uint64_t ct_library_lock(const uint8_t *, uint64_t);
extern void ct_library_unlock(uint64_t);

static uint64_t window, instance;
uint32_t ct_is_linux(void) { return 1; }
uint32_t ct_is_macos(void) { return 0; }
uint32_t ct_has_arg(const uint8_t *arg, uint64_t len) {
    FILE *f = fopen("/proc/self/cmdline", "re");
    if (!f) return 0;
    char *word = NULL;
    size_t cap = 0;
    ssize_t n;
    bool found = false;
    while ((n = getdelim(&word, &cap, 0, f)) > 0) {
        if ((uint64_t)n == len + 1 && !memcmp(word, arg, len)) { found = true; break; }
    }
    free(word);
    fclose(f);
    return found;
}

uint64_t ct_app_path(uint8_t *out, uint64_t cap) {
    if (!out || !cap) return 0;
    ssize_t n = readlink("/proc/self/exe", (char *)out, cap);
    return n > 0 && (uint64_t)n < cap ? (uint64_t)n : 0;
}

uint32_t ct_single_instance(const uint8_t *path, uint64_t len) {
    if (!path || !len || len >= PATH_MAX || memchr(path, 0, len)) return 0;
    char file[PATH_MAX];
    int n = snprintf(file, sizeof file, "%.*s/http-window.lock", (int)len, path);
    if (n < 0 || n >= PATH_MAX) return 0;
    instance = ct_library_lock((const uint8_t *)file, n);
    if (!instance) fputs("cliptools: API workspace already open or data directory unavailable\n", stderr);
    return instance != 0;
}

extern void linux_editor_attach(uint64_t host);
extern void linux_editor_close(void);
void ct_workspace_close(void) { linux_editor_close(); ct_library_unlock(instance); instance = 0; }
void ct_panel_attach(uint64_t host) { window = host; linux_editor_attach(host); }
uint64_t ct_panel_size(void) { return ((uint64_t)1220 << 32) | 820; }
float ct_panel_scale(void) { return 1.f; }
uint32_t ct_foreground_is_ours(void) { return window && blood_ui_panel_has_key_focus(window); }
uint32_t ct_focus_own_window(uint32_t, uint32_t) { return ct_foreground_is_ours(); }
uint32_t ct_system_dark(void) {
    const char *theme = getenv("GTK_THEME");
    return theme && strcasestr(theme, "dark");
}
uint32_t ct_hotkey_code(const uint8_t *, uint64_t, uint32_t fallback) { return fallback; }
uint64_t ct_clip_read_text(uint8_t *out, uint64_t cap) { return blood_ui_clipboard_read(window, out, cap); }
uint32_t ct_clip_write_text(const uint8_t *data, uint64_t len) { return blood_ui_clipboard_write(window, data, len) != 0; }

static uint64_t millis(clockid_t id) {
    struct timespec t;
    if (clock_gettime(id, &t)) return 0;
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
uint32_t ct_tick_ms(void) { return (uint32_t)millis(CLOCK_MONOTONIC); }
uint64_t ct_epoch_ms(void) { return millis(CLOCK_REALTIME); }
uint64_t ct_format_local_time(uint64_t ms, uint8_t *out, uint64_t cap) {
    time_t t = (time_t)(ms / 1000);
    struct tm local;
    char buf[32];
    if (!localtime_r(&t, &local)) return 0;
    size_t n = strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", &local);
    if (out && cap >= n) memcpy(out, buf, n);
    return n;
}

uint32_t ct_upload_boundary(uint8_t *out, uint64_t cap) {
    uint8_t bytes[16];
    if (!out || cap < 32 || RAND_bytes(bytes, sizeof bytes) != 1) return 0;
    const char *hex = "0123456789abcdef";
    for (size_t i = 0; i < sizeof bytes; ++i) {
        out[2*i] = hex[bytes[i] >> 4];
        out[2*i+1] = hex[bytes[i] & 15];
    }
    return 32;
}

__attribute__((constructor)) static void private_files(void) { umask(0077); }
uint32_t ct_clip_capture_blocked(void) { return 1; }
void ct_log_start(const uint8_t *, uint64_t) { }
void ct_log_event(const uint8_t *, uint64_t) { }
void ct_log_stop(void) { }
uint32_t ct_fonts_prepare(const uint8_t *, uint64_t) { return 0; }
void ct_panel_size_init(const uint8_t *, uint64_t) { }
void ct_panel_reset_size(void) { }
uint32_t ct_panel_take_resized(void) { return 0; }
uint32_t ct_quick_slot(void) { return 0; }
int32_t ct_panel_wheel(float, float, float, float) { return 0; }
uint64_t ct_record_key(uint32_t, uint8_t *, uint64_t) { return 0; }
uint64_t ct_app_icon_rgba(uint32_t, uint8_t *, uint64_t) { return 0; }
// Linux only hosts the API workspace. No capture or clipboard side effects.
uint32_t ct_shot_begin(const uint8_t *, uint64_t) { return 0; }
uint32_t ct_shot_active(void) { return 0; }
uint32_t ct_clip_begin_capture(void) { return 0; }
void ct_clip_end_capture(void) { }
uint32_t ct_clip_sequence(void) { return 0; }
uint64_t ct_clip_read_format(int32_t, uint8_t *, uint64_t) { return 0; }
uint64_t ct_clip_read_files(uint8_t *, uint64_t) { return 0; }
uint64_t ct_clip_read_png(uint8_t *, uint64_t) { return 0; }
#ifdef CT_GTK
#include <gdk-pixbuf/gdk-pixbuf.h>

typedef struct { int w, h; uint64_t dimensions; } ImageSize;
static void image_size(GdkPixbufLoader *loader, int w, int h, gpointer context) {
    ImageSize *size = context;
    if (w > 0 && h > 0 && (uint64_t)w * h <= 16000000)
        size->dimensions = ((uint64_t)w << 32) | (uint32_t)h;
    gdk_pixbuf_loader_set_size(loader, size->dimensions ? size->w : 1, size->dimensions ? size->h : 1);
}

static uint64_t read_raster(const uint8_t *bytes, uint64_t length, int w, int h, uint8_t *out) {
    if (!bytes || length < 8 || length > 8 * 1024 * 1024) return 0;
    const char *type = !memcmp(bytes, "\x89PNG\r\n\x1a\n", 8) ? "png" :
        (bytes[0] == 255 && bytes[1] == 216 && bytes[2] == 255 ? "jpeg" : NULL);
    if (!type) return 0;
    GdkPixbufLoader *loader = gdk_pixbuf_loader_new_with_type(type, NULL);
    if (!loader) return 0;
    ImageSize size = {w, h, 0};
    g_signal_connect(loader, "size-prepared", G_CALLBACK(image_size), &size);
    gboolean ok = gdk_pixbuf_loader_write(loader, bytes, length, NULL);
    if (!gdk_pixbuf_loader_close(loader, NULL)) ok = FALSE;
    GdkPixbuf *pix = ok ? gdk_pixbuf_loader_get_pixbuf(loader) : NULL;
    uint64_t result = 0;
    if (pix && size.dimensions && !out) result = size.dimensions;
    else if (pix && size.dimensions && gdk_pixbuf_get_width(pix) == w && gdk_pixbuf_get_height(pix) == h) {
        int channels = gdk_pixbuf_get_n_channels(pix);
        if (channels == 3 || channels == 4) {
            for (int y = 0; y < h; y++) {
                const guchar *p = gdk_pixbuf_read_pixels(pix) + y * gdk_pixbuf_get_rowstride(pix);
                for (int x = 0; x < w; x++, p += channels) {
                    memcpy(out, p, 3);
                    out[3] = channels == 4 ? p[3] : 255;
                    out += 4;
                }
            }
            result = (uint64_t)w * h * 4;
        }
    }
    g_object_unref(loader);
    return result;
}

#else
static uint64_t read_raster(const uint8_t *, uint64_t, int, int, uint8_t *) { return 0; }
#endif
uint64_t ct_image_dimensions(const uint8_t *bytes, uint64_t length) {
    return read_raster(bytes, length, 1, 1, NULL);
}
uint64_t ct_decode_image_rgba(const uint8_t *bytes, uint64_t length, uint32_t w, uint32_t h, uint8_t *out, uint64_t cap) {
    if (!out || !w || !h || w > 4096 || h > 4096 || cap < (uint64_t)w * h * 4) return 0;
    return read_raster(bytes, length, w, h, out);
}

uint32_t ct_clip_is_concealed(void) { return 0; }
uint64_t ct_clip_source(uint8_t *, uint64_t) { return 0; }
uint32_t ct_clip_write_concealed_text(const uint8_t *, uint64_t) { return 0; }
uint32_t ct_clip_write_rich(const uint8_t *, uint64_t, const uint8_t *, uint64_t, const uint8_t *, uint64_t) { return 0; }
uint32_t ct_clip_write_files(const uint8_t *, uint64_t) { return 0; }
uint32_t ct_clip_write_png(const uint8_t *, uint64_t) { return 0; }
void ct_set_window_icon(uint64_t) { }
uint32_t ct_instance_activate_poll(void) { return 0; }
uint32_t ct_workspace_open(const uint8_t *, uint64_t) { return 0; }
uint64_t ct_workspace_curl(uint8_t *, uint64_t) { return 0; }
void ct_workspace_minimize(void) { }
// macOS privacy panes are unavailable on this platform.
uint32_t ct_permission_granted(uint32_t) { return 0; }
uint32_t ct_permission_open(uint32_t) { return 0; }

uint32_t ct_autostart_enabled(void) { return 0; }
uint32_t ct_autostart_set(uint32_t) { return 0; }
uint32_t ct_schedule_paste(void) { return 0; }
uint32_t ct_remember_foreground(void) { return 0; }
uint32_t ct_restore_foreground(void) { return 0; }
void ct_clear_foreground(void) { }
uint32_t ct_tray_start(void) { return 0; }
int32_t ct_tray_poll(void) { return 0; }
void ct_tray_stop(void) { }
