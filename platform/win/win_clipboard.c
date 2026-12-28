// Win32 clipboard (rich text, files, PNG/DIB via WIC), foreground/paste helpers, and tray icon.
#ifdef _WIN32
// Tell the Windows linker this is a GUI executable so launching it does not open a console window.
__attribute__((section(".drectve"), used))
static const char ct_subsystem_directive[] = "-subsystem:windows -entry:mainCRTStartup";
#endif
#include <windows.h>
#include <limits.h>
#include <winreg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <wincodec.h>
#include <wchar.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include "cliptools_icon.h"
#include "win_panel.h"
#include "win_shot.h"

static void *ct_alloc(size_t n) { return malloc(n ? n : 1); }

typedef struct { uint8_t *data; size_t len; size_t cap; } CtBuf;
static int buf_reserve(CtBuf *b, size_t extra) {
    if (b->len + extra <= b->cap) return 1;
    size_t next = b->cap ? b->cap * 2 : 256;
    while (next < b->len + extra) next *= 2;
    uint8_t *p = (uint8_t *)realloc(b->data, next);
    if (!p) return 0;
    b->data = p; b->cap = next; return 1;
}
static int buf_append(CtBuf *b, const void *src, size_t n) {
    if (!buf_reserve(b, n)) return 0;
    if (n) memcpy(b->data + b->len, src, n);
    b->len += n; return 1;
}
static void buf_free(CtBuf *b) { free(b->data); b->data = NULL; b->len = b->cap = 0; }

static wchar_t *utf8_to_wide(const uint8_t *s, size_t len) {
    if (!s) { s = (const uint8_t *)""; len = 0; }
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)len, NULL, 0);
    if (n < 0) n = 0;
    wchar_t *out = (wchar_t *)ct_alloc((size_t)(n + 1) * sizeof(wchar_t));
    if (!out) return NULL;
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)len, out, n);
    out[n] = 0; return out;
}
static int wide_to_utf8_buf(const wchar_t *w, int wlen, CtBuf *out) {
    if (wlen < 0) wlen = (int)wcslen(w);
    if (wlen == 0) return 1;
    int n = WideCharToMultiByte(CP_UTF8, 0, w, wlen, NULL, 0, NULL, NULL);
    if (n <= 0) return 1;
    if (!buf_reserve(out, (size_t)n)) return 0;
    WideCharToMultiByte(CP_UTF8, 0, w, wlen, (char *)(out->data + out->len), n, NULL, NULL);
    out->len += (size_t)n; return 1;
}

static HWND g_clip_owner = NULL;
static LRESULT CALLBACK clip_wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    return DefWindowProcW(h, m, w, l);
}
static HWND clip_owner(void) {
    if (g_clip_owner) return g_clip_owner;
    WNDCLASSW wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = clip_wnd_proc; wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"CliptoolsClipOwner";
    RegisterClassW(&wc);
    g_clip_owner = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
    return g_clip_owner;
}
static int clip_open(void) {
    for (int i = 0; i < 10; i++) {
        if (OpenClipboard(clip_owner())) return 1;
        Sleep(10);
    }
    return 0;
}
uint32_t ct_is_linux(void) { return 0; }
uint32_t ct_is_macos(void) { return 0; }
uint32_t ct_clip_capture_blocked(void) { return 0; }
uint32_t ct_hotkey_code(const uint8_t *name, uint64_t len, uint32_t vk) {
    (void)name;
    (void)len;
    return vk;
}

// Capture checks privacy flags, sizes and data under one clipboard lock.
// A busy clipboard is retried by the next UI tick, without blocking the panel.
static _Thread_local int capturing_clipboard;
static _Thread_local CtBuf captured_png;
static _Thread_local DWORD written_sequence;

uint32_t ct_clip_begin_capture(void) {
    if (capturing_clipboard || !OpenClipboard(clip_owner())) return 0;
    capturing_clipboard = 1;
    return 1;
}

void ct_clip_end_capture(void) {
    capturing_clipboard = 0;
    buf_free(&captured_png);
    CloseClipboard();
}

static int clip_open_read(void) {
    return capturing_clipboard || clip_open();
}

static void clip_close_read(void) {
    if (!capturing_clipboard) CloseClipboard();
}

static UINT fmt_html(void) { static UINT x; if (!x) x = RegisterClipboardFormatW(L"HTML Format"); return x; }
static UINT fmt_rtf(void) { static UINT x; if (!x) x = RegisterClipboardFormatW(L"Rich Text Format"); return x; }
static UINT fmt_png(void) { static UINT x; if (!x) x = RegisterClipboardFormatW(L"PNG"); return x; }
static UINT fmt_jpeg(void) { static UINT x; if (!x) x = RegisterClipboardFormatW(L"JPEG"); return x; }
static UINT fmt_cvi(void) { static UINT x; if (!x) x = RegisterClipboardFormatW(L"Clipboard Viewer Ignore"); return x; }
static UINT fmt_excl(void) { static UINT x; if (!x) x = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing"); return x; }
static UINT fmt_todesk(void) { static UINT x; if (!x) x = RegisterClipboardFormatW(L"dyn.com.todesk.owner"); return x; }
static UINT fmt_concealed(void) { static UINT x; if (!x) x = RegisterClipboardFormatW(L"org.nspasteboard.ConcealedType"); return x; }
static UINT fmt_caninclude(void) { static UINT x; if (!x) x = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory"); return x; }

static int get_global(UINT fmt, CtBuf *out) {
    HANDLE h = GetClipboardData(fmt);
    if (!h) return 0;
    SIZE_T sz = GlobalSize(h);
    void *p = GlobalLock(h);
    if (!p) return 0;
    if (sz > 0 && !buf_append(out, p, (size_t)sz)) { GlobalUnlock(h); return 0; }
    GlobalUnlock(h);
    return 1;
}

uint32_t ct_clip_sequence(void) { return (uint32_t)GetClipboardSequenceNumber(); }

uint64_t ct_clip_read_text(uint8_t *out, uint64_t cap) {
    if (!clip_open_read()) return 0;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    CtBuf b = {0};
    int ok = 0;
    if (h) {
        const wchar_t *w = (const wchar_t *)GlobalLock(h);
        if (w) { ok = wide_to_utf8_buf(w, -1, &b); GlobalUnlock(h); }
        if (ok && b.len > 0 && b.data[b.len - 1] == 0) b.len -= 1;
        if (ok && b.len >= 2 && b.data[b.len - 1] == 0 && b.data[b.len - 2] == 0) b.len -= 2;
    }
    clip_close_read();
    uint64_t need = ok ? (uint64_t)b.len : 0;
    if (out && cap > 0 && need > 0) {
        size_t n = need <= cap ? (size_t)need : (size_t)cap;
        memcpy(out, b.data, n);
    }
    buf_free(&b);
    return need;
}

uint64_t ct_clip_read_format(int which, uint8_t *out, uint64_t cap) {
    UINT fmt = which == 1 ? fmt_html() : which == 2 ? fmt_rtf() : fmt_png();
    if (!clip_open_read()) return 0;
    CtBuf b = {0};
    int ok = get_global(fmt, &b);
    clip_close_read();
    if (ok && (which == 1 || which == 2)) {
        while (b.len > 0 && b.data[b.len - 1] == 0) b.len--;
    }
    uint64_t need = ok ? (uint64_t)b.len : 0;
    if (out && cap > 0 && need > 0) {
        size_t n = need <= cap ? (size_t)need : (size_t)cap;
        memcpy(out, b.data, n);
    }
    buf_free(&b);
    return need;
}

uint64_t ct_clip_read_files(uint8_t *out, uint64_t cap) {
    if (!clip_open_read()) return 0;
    HDROP hd = (HDROP)GetClipboardData(CF_HDROP);
    CtBuf b = {0};
    int ok = 0;
    if (hd) {
        ok = 1;
        UINT count = DragQueryFileW(hd, 0xFFFFFFFFu, NULL, 0);
        for (UINT i = 0; i < count; i++) {
            UINT n = DragQueryFileW(hd, i, NULL, 0);
            wchar_t *path = (wchar_t *)ct_alloc(((size_t)n + 1) * sizeof(wchar_t));
            if (!path) { ok = 0; break; }
            DragQueryFileW(hd, i, path, n + 1);
            if (i > 0) { uint8_t z = 0; if (!buf_append(&b, &z, 1)) { free(path); ok = 0; break; } }
            if (!wide_to_utf8_buf(path, (int)n, &b)) { free(path); ok = 0; break; }
            free(path);
        }
    }
    clip_close_read();
    uint64_t need = ok ? (uint64_t)b.len : 0;
    if (out && cap > 0 && need > 0) {
        size_t n = need <= cap ? (size_t)need : (size_t)cap;
        memcpy(out, b.data, n);
    }
    buf_free(&b);
    return need;
}

static int excludes_history_bytes(const uint8_t *p, size_t n) {
    if (n >= 4 && p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 0) return 1;
    return n == 1 && p[0] == '0';
}

uint32_t ct_clip_is_concealed(void) {
    if (!clip_open_read()) return 0;
    UINT todesk = fmt_todesk(), cvi = fmt_cvi(), excl = fmt_excl(), concealed = fmt_concealed(), caninc = fmt_caninclude();
    int result = 0;
    UINT f = 0;
    int has_caninc = 0;
    while ((f = EnumClipboardFormats(f)) != 0) {
        // Remote echoes may have lost the original privacy flags. Never change the clipboard itself.
        if (f == todesk || f == cvi || f == excl || f == concealed) { result = 1; break; }
        if (f == caninc) has_caninc = 1;
    }
    if (!result && has_caninc) {
        CtBuf b = {0};
        if (get_global(caninc, &b)) {
            if (excludes_history_bytes(b.data, b.len)) result = 1;
            buf_free(&b);
        }
    }
    clip_close_read();
    return (uint32_t)result;
}

uint64_t ct_clip_read_png(uint8_t *out, uint64_t cap);

static HGLOBAL utf16_global(const uint8_t *data, size_t len) {
    wchar_t *w = utf8_to_wide(data, (size_t)len);
    if (!w) return NULL;
    size_t wlen = wcslen(w);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (wlen + 1) * sizeof(wchar_t));
    if (!mem) { free(w); return NULL; }
    wchar_t *dst = (wchar_t *)GlobalLock(mem);
    if (!dst) { GlobalFree(mem); free(w); return NULL; }
    memcpy(dst, w, (wlen + 1) * sizeof(wchar_t));
    GlobalUnlock(mem); free(w);
    return mem;
}

// Snapshot the revision at publication, before any history I/O. Closing may
// synthesize formats, so only trust the final number while we still own it.
static uint32_t finish_clip_write(int ok) {
    written_sequence = 0;
    if (!CloseClipboard() || !ok) return 0;
    DWORD revision = GetClipboardSequenceNumber();
    if (g_clip_owner && GetClipboardOwner() == g_clip_owner) written_sequence = revision;
    return 1;
}

static uint32_t write_text(const uint8_t *data, uint64_t len, int concealed) {
    if (!data || !len || len > INT_MAX) return 0;
    if (concealed && (memchr(data, 0, len) ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)data, (int)len, NULL, 0))) return 0;
    HGLOBAL mem = utf16_global(data, (size_t)len);
    if (!mem) return 0;
    HGLOBAL marker = concealed ? GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DWORD)) : NULL;
    if ((concealed && (!marker || !fmt_excl())) || !clip_open()) {
        if (marker) GlobalFree(marker);
        GlobalFree(mem);
        return 0;
    }
    // Never publish a sensitive command without its exclusion marker.
    int ok = EmptyClipboard();
    if (marker) {
        ok = ok && SetClipboardData(fmt_excl(), marker) != NULL;
        if (!ok) GlobalFree(marker);
    }
    ok = ok && SetClipboardData(CF_UNICODETEXT, mem) != NULL;
    if (!ok) GlobalFree(mem);
    return finish_clip_write(ok);
}

uint32_t ct_clip_write_text(const uint8_t *data, uint64_t len) {
    return write_text(data, len, 0);
}

uint32_t ct_clip_write_concealed_text(const uint8_t *data, uint64_t len) {
    return write_text(data, len, 1);
}

void ct_clear_vault_copy(uint32_t expected) {
    if (!expected || expected != written_sequence || !g_clip_owner || !clip_open()) return;
    if (GetClipboardOwner() == g_clip_owner && GetClipboardSequenceNumber() == expected &&
        IsClipboardFormatAvailable(fmt_excl()) && EmptyClipboard()) written_sequence = 0;
    CloseClipboard();
}

static HGLOBAL utf8_global(const uint8_t *data, size_t len, int nul_terminate) {
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, len + (nul_terminate ? 1 : 0));
    if (!mem) return NULL;
    uint8_t *dst = (uint8_t *)GlobalLock(mem);
    if (!dst) { GlobalFree(mem); return NULL; }
    if (len) memcpy(dst, data, len);
    if (nul_terminate) dst[len] = 0;
    GlobalUnlock(mem);
    return mem;
}

uint32_t ct_clip_write_rich(const uint8_t *text, uint64_t text_len, const uint8_t *html, uint64_t html_len, const uint8_t *rtf, uint64_t rtf_len) {
    if (text_len == 0 && html_len == 0 && rtf_len == 0) return 0;
    if (!clip_open()) return 0;
    if (!EmptyClipboard()) { CloseClipboard(); return 0; }
    int ok = 1;
    if (text_len > 0) {
        HGLOBAL mem = utf16_global(text, (size_t)text_len);
        if (!mem || !SetClipboardData(CF_UNICODETEXT, mem)) { if (mem) GlobalFree(mem); ok = 0; }
    }
    if (html_len > 0) {
        const char *prefix = "Version:0.9\r\nStartHTML:%010zu\r\nEndHTML:%010zu\r\nStartFragment:%010zu\r\nEndFragment:%010zu\r\n";
        char header[256];
        size_t header_base = (size_t)snprintf(header, sizeof(header), prefix, (size_t)0, (size_t)0, (size_t)0, (size_t)0);
        size_t start = header_base;
        size_t end = header_base + (size_t)html_len;
        int hn = snprintf(header, sizeof(header), prefix, start, end, start, end);
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (size_t)hn + (size_t)html_len + 1);
        if (!mem) { ok = 0; }
        else {
            char *dst = (char *)GlobalLock(mem);
            if (!dst) { GlobalFree(mem); ok = 0; }
            else {
                memcpy(dst, header, (size_t)hn);
                memcpy(dst + hn, html, (size_t)html_len);
                dst[hn + html_len] = 0;
                GlobalUnlock(mem);
                if (!SetClipboardData(fmt_html(), mem)) { GlobalFree(mem); ok = 0; }
            }
        }
    }
    if (rtf_len > 0) {
        HGLOBAL mem = utf8_global(rtf, (size_t)rtf_len, 1);
        if (!mem || !SetClipboardData(fmt_rtf(), mem)) { if (mem) GlobalFree(mem); ok = 0; }
    }
    return finish_clip_write(ok);
}

uint32_t ct_clip_write_files(const uint8_t *paths, uint64_t len) {
    if (len == 0) return 0;
    CtBuf wide = {0};
    DROPFILES df; memset(&df, 0, sizeof(df));
    df.pFiles = sizeof(DROPFILES); df.fWide = TRUE;
    if (!buf_append(&wide, &df, sizeof(df))) return 0;
    size_t start = 0; int count = 0;
    for (size_t i = 0; i <= (size_t)len; i++) {
        if (i == (size_t)len || paths[i] == 0) {
            if (i > start) {
                wchar_t *w = utf8_to_wide(paths + start, i - start);
                if (!w) { buf_free(&wide); return 0; }
                size_t wl = (wcslen(w) + 1) * sizeof(wchar_t);
                if (!buf_append(&wide, w, wl)) { free(w); buf_free(&wide); return 0; }
                free(w); count++;
            }
            start = i + 1;
        }
    }
    if (count == 0) { buf_free(&wide); return 0; }
    wchar_t z = 0;
    if (!buf_append(&wide, &z, sizeof(z))) { buf_free(&wide); return 0; }
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, wide.len);
    if (!mem) { buf_free(&wide); return 0; }
    void *dst = GlobalLock(mem);
    if (!dst) { GlobalFree(mem); buf_free(&wide); return 0; }
    memcpy(dst, wide.data, wide.len);
    GlobalUnlock(mem); buf_free(&wide);
    if (!clip_open()) { GlobalFree(mem); return 0; }
    int ok = 0;
    if (EmptyClipboard() && SetClipboardData(CF_HDROP, mem) != NULL) ok = 1;
    if (!ok) GlobalFree(mem);
    return finish_clip_write(ok);
}

// ---------- WIC PNG/DIB helpers ----------
static int wic_factory(IWICImagingFactory **out, int *uninitialize) {
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) return 0;
    *uninitialize = SUCCEEDED(hr);
    hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)out);
    if (FAILED(hr) && *uninitialize) CoUninitialize();
    return SUCCEEDED(hr);
}

static int encode_png_from_bgra(const uint8_t *bgra, UINT w, UINT h, UINT stride, CtBuf *out) {
    IWICImagingFactory *fac = NULL;
    IWICBitmap *bmp = NULL; IStream *stm = NULL;
    IWICBitmapEncoder *enc = NULL; IWICBitmapFrameEncode *frame = NULL;
    int ok = 0;
    int uninitialize = 0;
    if (!wic_factory(&fac, &uninitialize)) return 0;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(IWICImagingFactory_CreateBitmapFromMemory(fac, w, h, &GUID_WICPixelFormat32bppBGRA, stride, stride * h, (BYTE *)bgra, &bmp)) &&
        SUCCEEDED(CreateStreamOnHGlobal(NULL, TRUE, &stm)) &&
        SUCCEEDED(IWICImagingFactory_CreateEncoder(fac, &GUID_ContainerFormatPng, NULL, &enc)) &&
        SUCCEEDED(IWICBitmapEncoder_Initialize(enc, stm, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(enc, &frame, NULL)) &&
        SUCCEEDED(IWICBitmapFrameEncode_Initialize(frame, NULL)) &&
        SUCCEEDED(IWICBitmapFrameEncode_SetPixelFormat(frame, &fmt)) &&
        SUCCEEDED(IWICBitmapFrameEncode_SetSize(frame, w, h)) &&
        SUCCEEDED(IWICBitmapFrameEncode_WriteSource(frame, (IWICBitmapSource *)bmp, NULL)) &&
        SUCCEEDED(IWICBitmapFrameEncode_Commit(frame)) &&
        SUCCEEDED(IWICBitmapEncoder_Commit(enc))) {
        HGLOBAL hg = NULL;
        if (SUCCEEDED(GetHGlobalFromStream(stm, &hg)) && hg) {
            STATSTG info = {0};
            SIZE_T sz = SUCCEEDED(IStream_Stat(stm, &info, STATFLAG_NONAME)) &&
                info.cbSize.QuadPart <= GlobalSize(hg) ? (SIZE_T)info.cbSize.QuadPart : 0;
            void *p = GlobalLock(hg);
            if (p) { ok = buf_append(out, p, (size_t)sz); GlobalUnlock(hg); }
        }
    }
    if (frame) IWICBitmapFrameEncode_Release(frame);
    if (enc) IWICBitmapEncoder_Release(enc);
    if (stm) IStream_Release(stm);
    if (bmp) IWICBitmap_Release(bmp);
    IWICImagingFactory_Release(fac);
    if (uninitialize) CoUninitialize();
    return ok;
}

typedef struct {
    IWICImagingFactory *factory;
    IWICStream *stream;
    IWICBitmapDecoder *decoder;
    IWICBitmapFrameDecode *frame;
    UINT width, height;
    int uninitialize;
} WicImage;

static void close_wic_image(WicImage *image) {
    if (image->frame) IWICBitmapFrameDecode_Release(image->frame);
    if (image->decoder) IWICBitmapDecoder_Release(image->decoder);
    if (image->stream) IWICStream_Release(image->stream);
    IWICImagingFactory_Release(image->factory);
    if (image->uninitialize) CoUninitialize();
}

// The stream borrows the input for the duration of this synchronous decode.
static int open_wic_image(WicImage *image, const uint8_t *data, uint64_t len) {
    if (!data || !len || len > UINT32_MAX) return 0;
    if (!wic_factory(&image->factory, &image->uninitialize)) return 0;
    if (FAILED(IWICImagingFactory_CreateStream(image->factory, &image->stream)) ||
        FAILED(IWICStream_InitializeFromMemory(image->stream, (BYTE *)data, (DWORD)len)) ||
        FAILED(IWICImagingFactory_CreateDecoderFromStream(image->factory, (IStream *)image->stream, NULL,
            WICDecodeMetadataCacheOnLoad, &image->decoder)) ||
        FAILED(IWICBitmapDecoder_GetFrame(image->decoder, 0, &image->frame)) ||
        FAILED(IWICBitmapFrameDecode_GetSize(image->frame, &image->width, &image->height)) ||
        !image->width || !image->height) {
        close_wic_image(image);
        return 0;
    }
    return 1;
}

// Scale premultiplied pixels to avoid dark fringes around transparent edges.
// WIC pulls from the frame rather than an application-owned full-size bitmap.
static int copy_wic_pixels(WicImage *image, UINT width, UINT height, uint8_t *out) {
    const int scaled = width != image->width || height != image->height;
    const WICPixelFormatGUID *format = scaled ? &GUID_WICPixelFormat32bppPBGRA : &GUID_WICPixelFormat32bppBGRA;
    IWICFormatConverter *converter = NULL;
    IWICBitmapScaler *scaler = NULL;
    int ok = SUCCEEDED(IWICImagingFactory_CreateFormatConverter(image->factory, &converter)) &&
        SUCCEEDED(IWICFormatConverter_Initialize(converter, (IWICBitmapSource *)image->frame, format,
            WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeMedianCut));
    IWICBitmapSource *source = (IWICBitmapSource *)converter;
    if (ok && scaled) {
        ok = SUCCEEDED(IWICImagingFactory_CreateBitmapScaler(image->factory, &scaler)) &&
             SUCCEEDED(IWICBitmapScaler_Initialize(scaler, source, width, height, WICBitmapInterpolationModeFant));
        source = (IWICBitmapSource *)scaler;
    }
    if (ok) ok = SUCCEEDED(IWICBitmapSource_CopyPixels(source, NULL, width * 4, width * height * 4, out));
    if (scaler) IWICBitmapScaler_Release(scaler);
    if (converter) IWICFormatConverter_Release(converter);
    return ok;
}

// Only clipboard conversion and HICON creation need natural-size BGRA.
static int decode_png_to_bgra(const uint8_t *png, size_t len, UINT *out_w, UINT *out_h, CtBuf *out) {
    WicImage image = {0};
    if (!open_wic_image(&image, png, len)) return 0;
    uint64_t pixels = (uint64_t)image.width * image.height;
    int ok = pixels <= UINT32_MAX / 4 && buf_reserve(out, (size_t)pixels * 4) &&
             copy_wic_pixels(&image, image.width, image.height, out->data);
    if (ok) {
        out->len = (size_t)pixels * 4;
        *out_w = image.width;
        *out_h = image.height;
    } else {
        buf_free(out);
    }
    close_wic_image(&image);
    return ok;
}

uint8_t *win_shot_encode(const uint8_t *pixels, int w, int h, size_t *length) {
    CtBuf png = {0};
    if (!encode_png_from_bgra(pixels, w, h, w * 4, &png) || !png.len) {
        buf_free(&png);
        return NULL;
    }
    *length = png.len;
    return png.data;
}

uint8_t *win_shot_decode(const uint8_t *data, uint64_t length, int *w, int *h) {
    WicImage image = {0};
    if (!open_wic_image(&image, data, length)) return NULL;
    uint64_t count = (uint64_t)image.width * image.height;
    uint8_t *pixels = count <= 64u * 1024 * 1024 ? malloc(count * 4) : NULL;
    if (pixels && !copy_wic_pixels(&image, image.width, image.height, pixels)) {
        free(pixels);
        pixels = NULL;
    }
    *w = image.width;
    *h = image.height;
    close_wic_image(&image);
    return pixels;
}

uint64_t ct_image_dimensions(const uint8_t *data, uint64_t len) {
    WicImage image = {0};
    if (!open_wic_image(&image, data, len)) return 0;
    uint64_t result = ((uint64_t)image.width << 32) | image.height;
    close_wic_image(&image);
    return result;
}

uint64_t ct_decode_image_rgba(const uint8_t *png, uint64_t len, uint32_t tw, uint32_t th, uint8_t *out, uint64_t cap) {
    if (!out || !tw || !th || tw > 4096u || th > 4096u) return 0;
    uint64_t need = (uint64_t)tw * th * 4;
    if (cap < need) return 0;
    WicImage image = {0};
    if (!open_wic_image(&image, png, len)) return 0;
    int scaled = tw != image.width || th != image.height;
    int ok = copy_wic_pixels(&image, tw, th, out);
    close_wic_image(&image);
    if (!ok) return 0;
    // Blood uploads straight-alpha RGBA, whereas the scaler emits PBGRA.
    for (size_t i = 0; i < need; i += 4) {
        uint8_t blue = out[i];
        out[i] = out[i + 2];
        out[i + 2] = blue;
        unsigned alpha = out[i + 3];
        if (!scaled || !alpha || alpha == 255) continue;
        for (size_t c = 0; c < 3; ++c) {
            unsigned value = (out[i + c] * 255u + alpha / 2) / alpha;
            out[i + c] = (uint8_t)(value > 255 ? 255 : value);
        }
    }
    return need;
}

uint64_t ct_app_icon_rgba(uint32_t size, uint8_t *out, uint64_t cap) {
    if (size > 256) return 0;
    return ct_decode_image_rgba(ct_icon_png_32, sizeof(ct_icon_png_32), size, size, out, cap);
}

static HICON create_icon_from_png(const unsigned char *png, size_t len) {
    UINT w = 0, h = 0;
    CtBuf bgra = {0};
    if (!decode_png_to_bgra(png, len, &w, &h, &bgra) || w == 0 || h == 0) {
        buf_free(&bgra);
        return NULL;
    }
    BITMAPV5HEADER bi;
    memset(&bi, 0, sizeof(bi));
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = (LONG)w;
    bi.bV5Height = -(LONG)h;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000u;
    bi.bV5GreenMask = 0x0000FF00u;
    bi.bV5BlueMask = 0x000000FFu;
    bi.bV5AlphaMask = 0xFF000000u;
    HDC dc = GetDC(NULL);
    void *bits = NULL;
    HBITMAP color = CreateDIBSection(dc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HICON icon = NULL;
    if (color && bits) {
        memcpy(bits, bgra.data, (size_t)w * (size_t)h * 4u);
        size_t mstride = (((size_t)w + 15u) / 16u) * 2u;
        uint8_t *mbits = (uint8_t *)calloc(1, mstride * (size_t)h);
        if (mbits) {
            HBITMAP mask = CreateBitmap((int)w, (int)h, 1, 1, mbits);
            free(mbits);
            if (mask) {
                ICONINFO ii;
                memset(&ii, 0, sizeof(ii));
                ii.fIcon = TRUE;
                ii.hbmMask = mask;
                ii.hbmColor = color;
                icon = CreateIconIndirect(&ii);
                DeleteObject(mask);
            }
        }
    }
    if (color) DeleteObject(color);
    if (dc) ReleaseDC(NULL, dc);
    buf_free(&bgra);
    return icon;
}

static HICON g_icon_small = NULL;
static HICON g_icon_big = NULL;

static HICON app_icon_small(void) {
    if (!g_icon_small) {
        g_icon_small = create_icon_from_png(ct_icon_png_32, sizeof(ct_icon_png_32));
        if (!g_icon_small) g_icon_small = LoadIconW(NULL, IDI_APPLICATION);
    }
    return g_icon_small;
}

static HICON app_icon_big(void) {
    if (!g_icon_big) {
        g_icon_big = create_icon_from_png(ct_icon_png_64, sizeof(ct_icon_png_64));
        if (!g_icon_big) g_icon_big = LoadIconW(NULL, IDI_APPLICATION);
    }
    return g_icon_big;
}

static BOOL CALLBACK find_own_window(HWND h, LPARAM lp);

HWND ct_panel_window(void) {
    HWND h = NULL;
    EnumWindows(find_own_window, (LPARAM)&h);
    return h;
}

void ct_set_window_icon(uint64_t host_handle) {
    (void)host_handle;
    HWND h = ct_panel_window();
    if (!h || !IsWindow(h)) return;
    HICON hsmall = app_icon_small();
    HICON hbig = app_icon_big();
    if (hsmall) (void)SendMessageW(h, WM_SETICON, (WPARAM)ICON_SMALL, (LPARAM)hsmall);
    if (hbig) (void)SendMessageW(h, WM_SETICON, (WPARAM)ICON_BIG, (LPARAM)hbig);
}

static int dib_to_png(const uint8_t *dib, size_t len, CtBuf *out) {
    if (len < 40) return 0;
    const BITMAPINFOHEADER *bi = (const BITMAPINFOHEADER *)dib;
    if (bi->biSize < 40 || len < bi->biSize) return 0;
    int w = bi->biWidth;
    int h = bi->biHeight;
    int top_down = h < 0;
    UINT width = (UINT)w;
    UINT height = (UINT)(top_down ? -h : h);
    if (w <= 0 || height == 0 || width > 16384 || height > 16384) return 0;
    if (bi->biBitCount != 24 && bi->biBitCount != 32) return 0;
    if (bi->biCompression != BI_RGB && bi->biCompression != BI_BITFIELDS) return 0;
    size_t bpp = bi->biBitCount / 8;
    size_t row = ((size_t)w * bi->biBitCount + 31) / 32 * 4;
    size_t offset = bi->biSize;
    if (bi->biBitCount <= 8) offset += (size_t)(1u << bi->biBitCount) * 4;
    if (bi->biCompression == BI_BITFIELDS && bi->biSize == 40) offset += 12;
    if (offset + row * height > len) return 0;
    CtBuf bgra = {0};
    if (!buf_reserve(&bgra, (size_t)width * height * 4)) return 0;
    bgra.len = (size_t)width * height * 4;
    int any_alpha = 0;
    for (UINT y = 0; y < height; y++) {
        UINT src_y = top_down ? y : (height - 1 - y);
        const uint8_t *src = dib + offset + (size_t)src_y * row;
        uint8_t *dst = bgra.data + (size_t)y * width * 4;
        for (UINT x = 0; x < width; x++) {
            dst[x * 4 + 0] = src[x * bpp + 0];
            dst[x * 4 + 1] = src[x * bpp + 1];
            dst[x * 4 + 2] = src[x * bpp + 2];
            dst[x * 4 + 3] = bpp == 4 ? src[x * 4 + 3] : 255;
            if (bpp == 4 && src[x * 4 + 3] != 0) any_alpha = 1;
        }
    }
    if (bpp == 4 && !any_alpha) {
        for (size_t i = 0; i < bgra.len; i += 4) bgra.data[i + 3] = 255;
    }
    int ok = encode_png_from_bgra(bgra.data, width, height, width * 4, out);
    buf_free(&bgra);
    return ok;
}

static CtBuf read_png_locked(void) {
    CtBuf result = {0};
    CtBuf direct = {0};
    int have = get_global(fmt_png(), &direct);
    if (have && direct.len > 0) {
        result = direct;
    } else {
        buf_free(&direct);
        CtBuf dib = {0};
        if (get_global(CF_DIBV5, &dib) || get_global(CF_DIB, &dib)) {
            dib_to_png(dib.data, dib.len, &result);
            buf_free(&dib);
        }
        if (result.len == 0) {
            CtBuf jpg = {0};
            if (get_global(fmt_jpeg(), &jpg) && jpg.len > 0) {
                UINT w = 0, h = 0;
                CtBuf bgra = {0};
                if (decode_png_to_bgra(jpg.data, jpg.len, &w, &h, &bgra) && w > 0 && h > 0) {
                    encode_png_from_bgra(bgra.data, w, h, (size_t)w * 4, &result);
                }
                buf_free(&bgra);
            }
            buf_free(&jpg);
        }
    }
    return result;
}

uint64_t ct_clip_read_png(uint8_t *out, uint64_t cap) {
    if (!clip_open_read()) return 0;
    // Blood first probes the length, then requests the bytes under the same lock.
    CtBuf image = captured_png.len ? captured_png : read_png_locked();
    clip_close_read();
    uint64_t need = image.len;
    if (out && cap && need) {
        if (cap < need) need = 0;
        else memcpy(out, image.data, image.len);
    }
    if (capturing_clipboard) captured_png = image;
    else buf_free(&image);
    return need;
}

// A screenshot already owns the full-resolution BGRA surface. Reuse it for
// CF_DIB instead of decoding the freshly encoded PNG again.
uint32_t win_publish_image(const uint8_t *png, uint64_t len, const uint8_t *bgra, UINT w, UINT h) {
    HGLOBAL dib_mem = NULL;
    if (bgra) {
        size_t row = (size_t)w * 4;
        size_t pixels = row * h;
        size_t total = sizeof(BITMAPINFOHEADER) + pixels;
        dib_mem = GlobalAlloc(GMEM_MOVEABLE, total);
        if (dib_mem) {
            uint8_t *dst = (uint8_t *)GlobalLock(dib_mem);
            if (!dst) { GlobalFree(dib_mem); dib_mem = NULL; }
            else {
                BITMAPINFOHEADER bi; memset(&bi, 0, sizeof(bi));
                bi.biSize = sizeof(BITMAPINFOHEADER);
                bi.biWidth = (LONG)w; bi.biHeight = (LONG)h;
                bi.biPlanes = 1; bi.biBitCount = 32; bi.biCompression = BI_RGB;
                memcpy(dst, &bi, sizeof(bi));
                for (UINT y = 0; y < h; y++) {
                    const uint8_t *src = bgra + (size_t)(h - 1 - y) * row;
                    memcpy(dst + sizeof(bi) + (size_t)y * row, src, row);
                }
                GlobalUnlock(dib_mem);
            }
        }
    }
    HGLOBAL png_mem = utf8_global(png, (size_t)len, 0);
    if (!png_mem) { if (dib_mem) GlobalFree(dib_mem); return 0; }
    if (!clip_open()) { GlobalFree(png_mem); if (dib_mem) GlobalFree(dib_mem); return 0; }
    int ok = 0;
    if (EmptyClipboard()) {
        ok = 1;
        if (dib_mem && !SetClipboardData(CF_DIB, dib_mem)) { GlobalFree(dib_mem); }
        if (!SetClipboardData(fmt_png(), png_mem)) { GlobalFree(png_mem); ok = 0; }
    } else {
        GlobalFree(png_mem); if (dib_mem) GlobalFree(dib_mem);
    }
    return finish_clip_write(ok);
}

uint32_t ct_clip_write_png(const uint8_t *png, uint64_t len) {
    if (!png || len == 0) return 0;
    UINT w = 0, h = 0;
    CtBuf bgra = {0};
    int decoded = decode_png_to_bgra(png, (size_t)len, &w, &h, &bgra);
    uint32_t result = win_publish_image(png, len, decoded ? bgra.data : NULL, w, h);
    buf_free(&bgra);
    return result;
}

// ---------- single instance per data directory ----------
static HANDLE g_instance_mutex = NULL;
static HANDLE g_activate_event = NULL;
static wchar_t g_activation_name[96];
static const wchar_t tray_class[] = L"CliptoolsTrayWindow";

static uint64_t fnv1a_bytes(const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; i++) { h ^= (uint64_t)p[i]; h *= 1099511628211ULL; }
    return h;
}

// A launch from Explorer may transfer foreground permission to the existing
// instance. Only grant it to the same executable and data-directory instance.
static void allow_instance_foreground(void) {
    HWND tray = FindWindowExW(HWND_MESSAGE, NULL, tray_class, g_activation_name);
    DWORD pid = 0;
    if (!tray || !GetWindowThreadProcessId(tray, &pid) || !pid) return;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return;
    wchar_t own[MAX_PATH], other[MAX_PATH];
    DWORD count = ARRAYSIZE(other);
    DWORD length = GetModuleFileNameW(NULL, own, ARRAYSIZE(own));
    if (length && length < ARRAYSIZE(own) &&
        QueryFullProcessImageNameW(process, 0, other, &count) &&
        _wcsicmp(own, other) == 0) {
        AllowSetForegroundWindow(pid);
    }
    CloseHandle(process);
}

uint32_t ct_single_instance(const uint8_t *key, uint64_t len) {
    if (g_instance_mutex) return 1;
    uint64_t h = fnv1a_bytes(key, (size_t)len);
    const wchar_t *workspace = ct_workspace_init(h);
    wchar_t mname[96];
    swprintf_s(mname, ARRAYSIZE(mname), L"Local\\cliptools_mutex_%ls%016llx",
               workspace ? L"http_" : L"", (unsigned long long)h);
    if (workspace) wcscpy_s(g_activation_name, ARRAYSIZE(g_activation_name), workspace);
    else swprintf_s(g_activation_name, ARRAYSIZE(g_activation_name),
                    L"Local\\cliptools_activate_%016llx", (unsigned long long)h);
    HANDLE m = CreateMutexW(NULL, TRUE, mname);
    if (!m) return workspace ? 0u : 1u;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(m);
        for (int i = 0; i < 30; i++) {
            HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, g_activation_name);
            if (ev) {
                if (workspace) ct_workspace_allow_foreground();
                else allow_instance_foreground();
                SetEvent(ev);
                CloseHandle(ev);
                break;
            }
            Sleep(10);
        }
        return 0;
    }
    g_instance_mutex = m;
    g_activate_event = CreateEventW(NULL, FALSE, FALSE, g_activation_name);
    return !workspace || g_activate_event != NULL;
}

uint32_t ct_instance_activate_poll(void) {
    BOOL activated = g_activate_event && WaitForSingleObject(g_activate_event, 0u) == WAIT_OBJECT_0;
    ct_workspace_pump(activated);
    return activated;
}

// ---------- command line flags and per-user autostart ----------
#define CT_RUN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define CT_APPROVAL_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run"
#define CT_AUTOSTART_VALUE L"cliptools"

uint32_t ct_has_arg(const uint8_t *arg, uint64_t len) {
    if (!arg || len == 0u) return 0u;
    wchar_t *want = utf8_to_wide(arg, (size_t)len);
    if (!want) return 0u;
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    uint32_t found = 0u;
    if (argv) {
        for (int i = 1; i < argc; i++) {
            if (wcscmp(argv[i], want) == 0) { found = 1u; break; }
        }
        LocalFree((HLOCAL)argv);
    }
    free(want);
    return found;
}

static int autostart_delete_value(const wchar_t *subkey) {
    HKEY key = NULL;
    LONG rc = RegOpenKeyExW(HKEY_CURRENT_USER, subkey, 0, KEY_SET_VALUE, &key);
    if (rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND) return 1;
    if (rc != ERROR_SUCCESS) return 0;
    rc = RegDeleteValueW(key, CT_AUTOSTART_VALUE);
    RegCloseKey(key);
    return (rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND) ? 1 : 0;
}

static int autostart_approval_disabled(void) {
    HKEY key = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, CT_APPROVAL_KEY, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return 0;
    unsigned char data[64];
    DWORD size = (DWORD)sizeof(data);
    DWORD type = 0;
    LONG rc = RegQueryValueExW(key, CT_AUTOSTART_VALUE, NULL, &type, data, &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || size < 1u) return 0;
    // StartupApproved binary data: odd first byte means disabled in Task Manager / Settings.
    return (data[0] & 1u) != 0u ? 1 : 0;
}

// macOS privacy panes are unavailable on this platform.
uint32_t ct_permission_granted(uint32_t) { return 0; }
uint32_t ct_permission_open(uint32_t) { return 0; }

uint32_t ct_autostart_enabled(void) {
    HKEY key = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, CT_RUN_KEY, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return 0u;
    DWORD size = 0;
    DWORD type = 0;
    LONG rc = RegQueryValueExW(key, CT_AUTOSTART_VALUE, NULL, &type, NULL, &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || type != REG_SZ || size < sizeof(wchar_t)) return 0u;
    if (autostart_approval_disabled()) return 0u;
    return 1u;
}

uint32_t ct_autostart_set(uint32_t enabled) {
    if (enabled) {
        wchar_t exe[2048];
        DWORD n = GetModuleFileNameW(NULL, exe, (DWORD)(sizeof(exe) / sizeof(exe[0])));
        if (n == 0u || n >= (DWORD)(sizeof(exe) / sizeof(exe[0]))) return 0u;
        wchar_t cmd[2100];
        int m = _snwprintf(cmd, (size_t)(sizeof(cmd) / sizeof(cmd[0])), L"\"%ls\" --autostart", exe);
        if (m <= 0 || (size_t)m >= sizeof(cmd) / sizeof(cmd[0])) return 0u;
        cmd[m] = 0;
        HKEY key = NULL;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, CT_RUN_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) != ERROR_SUCCESS) return 0u;
        DWORD bytes = (DWORD)((wcslen(cmd) + 1u) * sizeof(wchar_t));
        LONG rc = RegSetValueExW(key, CT_AUTOSTART_VALUE, 0, REG_SZ, (const BYTE *)cmd, bytes);
        RegCloseKey(key);
        if (rc != ERROR_SUCCESS) return 0u;
        (void)autostart_delete_value(CT_APPROVAL_KEY);
        return 1u;
    }
    if (!autostart_delete_value(CT_RUN_KEY)) return 0u;
    (void)autostart_delete_value(CT_APPROVAL_KEY);
    return 1u;
}

// 1 when Windows apps are in dark mode, 0 when light mode.
uint32_t ct_system_dark(void) {
    HKEY key = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return 1u;
    DWORD type = 0, value = 0, size = sizeof(value);
    LONG rc = RegQueryValueExW(key, L"AppsUseLightTheme", NULL, &type, (BYTE *)&value, &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || type != REG_DWORD) return 1u;
    return value == 0u ? 1u : 0u;
}

// ---------- foreground, paste, centering ----------
uint32_t ct_tick_ms(void) { return (uint32_t)GetTickCount(); }

uint64_t ct_epoch_ms(void) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (uint64_t)((u.QuadPart - 116444736000000000ULL) / 10000ULL);
}

uint64_t ct_format_local_time(uint64_t epoch_ms, uint8_t *out, uint64_t cap) {
    ULARGE_INTEGER u;
    u.QuadPart = 116444736000000000ULL + epoch_ms * 10000ULL;
    FILETIME utc;
    utc.dwLowDateTime = u.LowPart;
    utc.dwHighDateTime = u.HighPart;
    FILETIME local;
    SYSTEMTIME st;
    if (!FileTimeToLocalFileTime(&utc, &local) || !FileTimeToSystemTime(&local, &st)) return 0;
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u",
                     (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay,
                     (unsigned)st.wHour, (unsigned)st.wMinute);
    if (n <= 0) return 0;
    if (out && cap > 0) {
        size_t copy = (size_t)n < (size_t)cap ? (size_t)n : (size_t)cap;
        memcpy(out, buf, copy);
    }
    return (uint64_t)n;
}

uint32_t ct_foreground_is_ours(void) {
    HWND fg = GetForegroundWindow();
    // The panel and native editors share the UI thread. The tray menu does not.
    return fg && IsWindowVisible(fg) && GetWindowThreadProcessId(fg, NULL) == GetCurrentThreadId();
}

static int send_ctrl_v(void) {
    INPUT in[4]; memset(in, 0, sizeof(in));
    for (int i = 0; i < 4; i++) in[i].type = INPUT_KEYBOARD;
    in[0].ki.wVk = VK_CONTROL; in[0].ki.dwFlags = 0;
    in[1].ki.wVk = 'V'; in[1].ki.dwFlags = 0;
    in[2].ki.wVk = 'V'; in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].ki.wVk = VK_CONTROL; in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    UINT sent = SendInput(4, in, sizeof(INPUT));
    return sent == 4u ? 1 : 0;
}

static HWND g_prev_foreground = NULL;
typedef struct { HWND target; DWORD pid, sequence; } PasteTarget;
typedef enum { PASTE_NO_TARGET, PASTE_FOCUS_CHANGED, PASTE_CONTENT_CHANGED, PASTE_KEYS_HELD, PASTE_INPUT_FAILED } PasteFailure;
static void notify_paste_failure(PasteFailure reason);

static DWORD WINAPI paste_thread(LPVOID arg) {
    PasteTarget target = *(PasteTarget *)arg;
    free(arg);
    Sleep(180);
    // Wait for the user to release Alt/Shift before synthesizing Ctrl+V.
    for (int i = 0; i < 40; ++i) {
        DWORD pid = 0;
        if (GetForegroundWindow() != target.target || !GetWindowThreadProcessId(target.target, &pid) || pid != target.pid) {
            notify_paste_failure(PASTE_FOCUS_CHANGED);
            return 0;
        }
        if (GetClipboardSequenceNumber() != target.sequence) {
            notify_paste_failure(PASTE_CONTENT_CHANGED);
            return 0;
        }
        if (!((GetAsyncKeyState(VK_MENU) | GetAsyncKeyState(VK_SHIFT) | GetAsyncKeyState(VK_CONTROL)) & 0x8000)) {
            if (!send_ctrl_v()) notify_paste_failure(PASTE_INPUT_FAILED);
            return 0;
        }
        Sleep(20);
    }
    notify_paste_failure(PASTE_KEYS_HELD);
    return 0;
}

uint32_t ct_schedule_paste(void) {
    HWND dest = g_prev_foreground;
    DWORD pid = 0;
    if (!dest || !GetWindowThreadProcessId(dest, &pid) || pid == GetCurrentProcessId()) {
        notify_paste_failure(PASTE_NO_TARGET);
        return 0;
    }
    if (!written_sequence || GetClipboardSequenceNumber() != written_sequence) {
        notify_paste_failure(PASTE_CONTENT_CHANGED);
        return 0;
    }
    PasteTarget *target = malloc(sizeof *target);
    if (!target) { notify_paste_failure(PASTE_INPUT_FAILED); return 0; }
    target->target = dest;
    target->pid = pid;
    target->sequence = written_sequence;
    HANDLE t = CreateThread(NULL, 0, paste_thread, target, 0, NULL);
    if (!t) { free(target); notify_paste_failure(PASTE_INPUT_FAILED); return 0; }
    CloseHandle(t);
    return 1;
}

uint32_t ct_send_paste_now(void) { return (uint32_t)send_ctrl_v(); }

static BOOL CALLBACK find_own_window(HWND h, LPARAM lp) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    wchar_t cls[128];
    if (GetClassNameW(h, cls, 128) > 0 && wcscmp(cls, L"BloodUiWindowClass") == 0) {
        *(HWND *)lp = h;
        return FALSE;
    }
    return TRUE;
}

// Move while hidden so Windows applies the target monitor's DPI before we size the panel.
static void position_panel(HWND panel, int width_pt, int height_pt) {
    POINT cursor;
    HMONITOR monitor = GetCursorPos(&cursor)
        ? MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST)
        : MonitorFromWindow(panel, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info = { .cbSize = sizeof(info) };
    if (!GetMonitorInfoW(monitor, &info)) return;
    RECT area = info.rcWork;
    int width = area.right - area.left;
    int height = area.bottom - area.top;
    if (width <= 0 || height <= 0) return;

    UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
    if (MonitorFromWindow(panel, MONITOR_DEFAULTTONULL) != monitor) {
        RECT current;
        if (!GetWindowRect(panel, &current)) return;
        int x = area.left + (width - (current.right - current.left)) / 2;
        int y = area.top + (height - (current.bottom - current.top)) / 2;
        if (!SetWindowPos(panel, NULL, x, y, 0, 0, flags | SWP_NOSIZE)) return;
    }
    UINT dpi = GetDpiForWindow(panel);
    if (!dpi) dpi = USER_DEFAULT_SCREEN_DPI;
    int w = MulDiv(width_pt, dpi, USER_DEFAULT_SCREEN_DPI);
    int h = MulDiv(height_pt, dpi, USER_DEFAULT_SCREEN_DPI);
    int cap_w = (width * 9) / 10;
    int cap_h = (height * 9) / 10;
    if (w > cap_w) w = cap_w;
    if (h > cap_h) h = cap_h;
    SetWindowPos(panel, NULL, area.left + (width - w) / 2, area.top + (height - h) / 2,
                 w, h, flags);
}

static int foreground_attach_and_set(HWND panel) {
    HWND fg = GetForegroundWindow();
    DWORD cur = GetCurrentThreadId();
    DWORD fg_tid = fg ? GetWindowThreadProcessId(fg, NULL) : 0;
    DWORD own_tid = GetWindowThreadProcessId(panel, NULL);
    int attached_fg = 0;
    int attached_own = 0;
    if (fg_tid && fg_tid != cur) attached_fg = AttachThreadInput(cur, fg_tid, TRUE) != 0;
    if (own_tid && own_tid != cur && own_tid != fg_tid) attached_own = AttachThreadInput(cur, own_tid, TRUE) != 0;
    SetWindowPos(panel, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    BOOL ok = SetForegroundWindow(panel);
    if (attached_own) AttachThreadInput(cur, own_tid, FALSE);
    if (attached_fg) AttachThreadInput(cur, fg_tid, FALSE);
    return ok != 0;
}

uint32_t ct_focus_own_window(uint32_t width_pt, uint32_t height_pt) {
    HWND panel = ct_panel_window();
    if (!panel || !width_pt || !height_pt || width_pt > INT_MAX || height_pt > INT_MAX) return 0;
    if (ct_is_workspace()) {
        ct_workspace_reveal(panel);
    } else if (!IsWindowVisible(panel)) {
        position_panel(panel, (int)width_pt, (int)height_pt);
        ShowWindow(panel, SW_SHOW);
    }
    if (!foreground_attach_and_set(panel)) {
        // Allow a click to activate the panel without stealing keyboard input.
        SetWindowPos(panel, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    return ct_foreground_is_ours();
}

static int window_belongs_to_us(HWND h) {
    DWORD pid = 0;
    if (!h) return 0;
    GetWindowThreadProcessId(h, &pid);
    return pid == GetCurrentProcessId() ? 1 : 0;
}

// Remember the application that was in front before the panel opened, so hiding or
// pasting can return focus to it (hiding the foreground window picks an arbitrary window).
uint32_t ct_remember_foreground(void) {
    HWND fg = GetForegroundWindow();
    if (!fg || window_belongs_to_us(fg)) return 0;
    g_prev_foreground = fg;
    return 1;
}

uint32_t ct_restore_foreground(void) {
    HWND h = g_prev_foreground;
    g_prev_foreground = NULL;
    if (!h || !IsWindow(h) || !IsWindowVisible(h)) return 0;
    SetForegroundWindow(h);
    return GetForegroundWindow() == h ? 1u : 0u;
}

void ct_clear_foreground(void) {
    g_prev_foreground = NULL;
}

// ---------- tray icon ----------
enum { TrayClipboard = 1, TrayJSON, TrayAPI, TrayQuit, TrayVault, TrayShot };
static HANDLE g_tray_thread = NULL;
static HWND g_tray_hwnd = NULL;
static volatile LONG g_tray_cmd = 0;
#define CT_TRAY_MSG (WM_APP + 77)
#define CT_TRAY_ID 1
#define CT_PASTE_FAILURE (WM_APP + 78)
#define CT_IMPORT_UNCONFIRMED (WM_APP + 79)

static void notify_paste_failure(PasteFailure reason) {
    if (g_tray_hwnd) PostMessageW(g_tray_hwnd, CT_PASTE_FAILURE, reason, 0);
}

void ct_workspace_import_unconfirmed(void) {
    if (g_tray_hwnd) PostMessageW(g_tray_hwnd, CT_IMPORT_UNCONFIRMED, 0, 0);
}

// Never include clipboard content or a window title in a notification.
static const wchar_t *paste_notice(PasteFailure reason) {
    switch (reason) {
        case PASTE_NO_TARGET: return L"没有找到原窗口。请在目标输入框中按 Ctrl+V。";
        case PASTE_FOCUS_CHANGED: return L"目标窗口已切换或关闭。请回到目标输入框后重新粘贴。";
        case PASTE_CONTENT_CHANGED: return L"剪贴板内容已变化。请重新选择要粘贴的记录。";
        case PASTE_KEYS_HELD: return L"请松开组合键，在目标输入框中按 Ctrl+V。";
        default: return L"未能发送粘贴快捷键。请在目标输入框中按 Ctrl+V。";
    }
}

static void tray_notice(HWND h, const wchar_t *title, const wchar_t *tip) {
    NOTIFYICONDATAW nid = {0};
    nid.cbSize = sizeof(nid);
    nid.hWnd = h;
    nid.uID = CT_TRAY_ID;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
    wcscpy_s(nid.szInfoTitle, ARRAYSIZE(nid.szInfoTitle), title);
    wcscpy_s(nid.szInfo, ARRAYSIZE(nid.szInfo), tip);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

static LRESULT CALLBACK tray_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == CT_PASTE_FAILURE) {
        tray_notice(h, L"cliptools · 粘贴中断", paste_notice((PasteFailure)w));
        return 0;
    }
    if (m == CT_IMPORT_UNCONFIRMED) {
        tray_notice(h, L"cliptools · 导入 cURL", L"API 窗口未确认接收，请检查后再试");
        return 0;
    }
    if (m == CT_TRAY_MSG) {
        if (l == WM_LBUTTONUP || l == WM_LBUTTONDBLCLK) {
            InterlockedExchange(&g_tray_cmd, TrayClipboard);
        } else if (l == WM_RBUTTONUP || l == WM_CONTEXTMENU) {
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, TrayClipboard, L"剪贴板历史");
            AppendMenuW(menu, MF_STRING, TrayJSON, L"JSON 格式化");
            AppendMenuW(menu, MF_STRING, TrayAPI, L"API 调试");
            AppendMenuW(menu, MF_STRING, TrayVault, L"密钥");
            AppendMenuW(menu, MF_STRING, TrayShot, L"截图");
            AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(menu, MF_STRING, TrayQuit, L"退出 cliptools");
            POINT pt; GetCursorPos(&pt);
            HWND previous = GetForegroundWindow();
            SetForegroundWindow(h);
            int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, h, NULL);
            DestroyMenu(menu);
            // Let the overlay remember the original application, not this hidden menu owner.
            if (cmd == TrayShot && GetForegroundWindow() == h && IsWindowVisible(previous))
                SetForegroundWindow(previous);
            if (cmd) InterlockedExchange(&g_tray_cmd, cmd);
        }
        return 0;
    }
    if (m == WM_CLOSE) {
        NOTIFYICONDATAW nid; memset(&nid, 0, sizeof(nid));
        nid.cbSize = sizeof(nid); nid.hWnd = h; nid.uID = CT_TRAY_ID;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        DestroyWindow(h);
        return 0;
    }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

static DWORD WINAPI tray_thread(LPVOID arg) {
    (void)arg;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    WNDCLASSW wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = tray_proc; wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = tray_class;
    RegisterClassW(&wc);
    HWND w = CreateWindowExW(0, wc.lpszClassName, g_activation_name, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
    if (!w) { CoUninitialize(); return 0; }
    g_tray_hwnd = w;
    NOTIFYICONDATAW nid; memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid); nid.hWnd = w; nid.uID = CT_TRAY_ID;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = CT_TRAY_MSG;
    nid.hIcon = app_icon_small();
    wcscpy_s(nid.szTip, 128, L"cliptools");
    Shell_NotifyIconW(NIM_ADD, &nid);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    Shell_NotifyIconW(NIM_DELETE, &nid);
    CoUninitialize();
    return 0;
}

uint32_t ct_tray_start(void) {
    if (g_tray_thread) return 1;
    g_tray_thread = CreateThread(NULL, 0, tray_thread, NULL, 0, NULL);
    if (!g_tray_thread) return 0;
    return 1;
}

int32_t ct_tray_poll(void) {
    return (int32_t)InterlockedExchange(&g_tray_cmd, 0);
}

void ct_tray_stop(void) {
    if (g_tray_hwnd) PostMessageW(g_tray_hwnd, WM_CLOSE, 0, 0);
    if (g_tray_thread) {
        WaitForSingleObject(g_tray_thread, 2000);
        CloseHandle(g_tray_thread);
        g_tray_thread = NULL;
        g_tray_hwnd = NULL;
    }
}

// Foreground process name (no window title), used as a lightweight source hint.
uint64_t ct_clip_source(uint8_t *out, uint64_t cap) {
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (!fg || !GetWindowThreadProcessId(fg, &pid) || !pid) return 0;
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return 0;
    WCHAR path[MAX_PATH];
    DWORD len = MAX_PATH;
    BOOL ok = QueryFullProcessImageNameW(proc, 0, path, &len);
    CloseHandle(proc);
    if (!ok || !len || len >= MAX_PATH) return 0;
    WCHAR *slash = wcsrchr(path, L'\\');
    WCHAR *name = slash ? slash + 1 : path;
    WCHAR *dot = wcsrchr(name, L'.');
    if (dot) *dot = 0;
    int n = WideCharToMultiByte(CP_UTF8, 0, name, -1, (char *)out, (int)cap, NULL, NULL);
    return n > 0 ? (uint64_t)(n - 1) : 0;
}
