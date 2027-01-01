#define _GNU_SOURCE
#include <stdint.h>
#ifndef CT_GTK
#include "linux_headless.h"
#else
#include <errno.h>
#include <fcntl.h>
#include <gdk/gdkx.h>
#include <gtksourceview/gtksource.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../editor_palette.h"

extern uint64_t cliptools_xid(uint64_t);
extern float cliptools_scale(uint64_t);
extern uint64_t blood_ui_post_event(uint64_t, uint64_t, uint64_t, int64_t, int64_t);

enum { SOURCE, PREVIEW, SECRET, BODY, DIFF, VISIT, SLOTS };
typedef struct {
    GtkWidget *window, *view;
    GtkTextBuffer *buffer;
    GtkTextTag *error, *removed;
    int x, y, w, h;
    int match_start, match_end;
    bool dirty, setting;
} Pane;
static Pane panes[SLOTS];
static uint64_t host;
static GdkWindow *parent;
static bool ready, dark, reading, body_close;

// X11 routes keys to the child under the pointer when the ancestor has
// focus. After Ctrl+F or a click outside the editor the Blood window owns
// the keyboard, even if the pointer stays above a GtkTextView.
static gboolean route_key(GtkWidget *, GdkEventKey *event, gpointer) {
    if (!parent) return FALSE;
    Window current;
    int revert;
    Display *d = GDK_WINDOW_XDISPLAY(parent);
    XGetInputFocus(d, &current, &revert);
    if (current != GDK_WINDOW_XID(parent)) return FALSE;
    bool press = event->type == GDK_KEY_PRESS;
    XEvent key = {.xkey = {
        .type = press ? KeyPress : KeyRelease, .display = d, .window = current,
        .root = DefaultRootWindow(d), .time = event->time, .state = event->state,
        .keycode = event->hardware_keycode, .same_screen = True
    }};
    XSendEvent(d, current, False, press ? KeyPressMask : KeyReleaseMask, &key);
    XFlush(d);
    return TRUE;
}

void linux_editor_attach(uint64_t handle) {
    host = handle;
    Window xid = cliptools_xid(handle);
    gdk_set_allowed_backends(xid ? "x11" : "wayland");
    ready = gtk_init_check(NULL, NULL);
    if (!ready) {
        fputs("cliptools: cannot open GTK display\n", stderr);
        return;
    }
    if (xid) parent = gdk_x11_window_foreign_new_for_display(gdk_display_get_default(), xid);
    GtkSettings *settings = gtk_settings_get_default();
    g_object_set(settings, "gtk-application-prefer-dark-theme", dark, NULL);
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        "#ct-code { font: 13px monospace; } #ct-reading { font: 14px sans-serif; }"
        "#ct-secret { padding: 0 4px; min-height: 0; border: none; box-shadow: none; }", -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
}

uint32_t ct_editor_detached(void) { return ready && !parent; }

void linux_editor_close(void) {
    if (!ready) return;
    GdkDisplay *display = gdk_display_get_default();
    // The host may already have destroyed the parent X window on WM_DELETE.
    if (parent) gdk_x11_display_error_trap_push(display);
    for (int i = 0; i < SLOTS; ++i) {
        if (panes[i].window) gtk_widget_destroy(panes[i].window);
        panes[i] = (Pane){0};
    }
    if (parent) {
        g_clear_object(&parent);
        gdk_display_sync(display);
        gdk_x11_display_error_trap_pop_ignored(display);
    }
    ready = false;
}

static void focus(Pane *p) {
    gtk_widget_grab_focus(p->view);
    if (parent) {
        GdkWindow *child = gtk_widget_get_window(p->window);
        if (gdk_window_is_viewable(child))
            XSetInputFocus(GDK_WINDOW_XDISPLAY(child), GDK_WINDOW_XID(child), RevertToParent, CurrentTime);
        gdk_display_flush(gdk_display_get_default());
    } else gtk_window_present(GTK_WINDOW(p->window));
}

static void release(Pane *p) {
    if (!parent || !gtk_widget_get_visible(p->window)) return;
    Window current;
    int revert;
    Display *d = GDK_WINDOW_XDISPLAY(parent);
    XGetInputFocus(d, &current, &revert);
    if (current == GDK_WINDOW_XID(gtk_widget_get_window(p->window))) {
        XSetInputFocus(d, GDK_WINDOW_XID(parent), RevertToParent, CurrentTime);
        XFlush(d);
    }
}

static gboolean clicked(GtkWidget *, GdkEventButton *, gpointer data) {
    focus(data);
    return FALSE;
}

static bool json_assist;
void ct_editor_json(uint32_t enabled) { json_assist = enabled != 0; }

static gboolean key_pressed(GtkWidget *, GdkEventKey *event, gpointer data) {
    Pane *p = data;
    guint key = gdk_keyval_to_lower(event->keyval);
    bool ctrl = event->state & GDK_CONTROL_MASK;
    bool shift = event->state & GDK_SHIFT_MASK;
    if (event->state & (GDK_MOD1_MASK | GDK_SUPER_MASK)) return FALSE;
    if (!ctrl && json_assist && p == &panes[BODY] && (key == '{' || key == '[') &&
        !gtk_text_buffer_get_has_selection(p->buffer)) {
        GtkTextIter caret;
        gtk_text_buffer_begin_user_action(p->buffer);
        gtk_text_buffer_insert_at_cursor(p->buffer, key == '{' ? "{}" : "[]", 2);
        gtk_text_buffer_get_iter_at_mark(p->buffer, &caret, gtk_text_buffer_get_insert(p->buffer));
        gtk_text_iter_backward_char(&caret);
        gtk_text_buffer_place_cursor(p->buffer, &caret);
        gtk_text_buffer_end_user_action(p->buffer);
        return TRUE;
    }
    if (ctrl && p->buffer && p != &panes[PREVIEW] && (key == 'z' || key == 'y')) {
        GtkSourceBuffer *buf = GTK_SOURCE_BUFFER(p->buffer);
        if (shift || key == 'y') {
            if (gtk_source_buffer_can_redo(buf)) gtk_source_buffer_redo(buf);
        } else if (gtk_source_buffer_can_undo(buf)) gtk_source_buffer_undo(buf);
        return TRUE;
    }
    if (key == GDK_KEY_Escape) {
        if (!parent) { gtk_widget_hide(p->window); return TRUE; }
        key = 27;
    } else if (key == GDK_KEY_F1) key = 0xf704;
    else if (!ctrl) return FALSE;
    else if (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter) key = 13;
    else if (key == GDK_KEY_Tab || key == GDK_KEY_ISO_Left_Tab) key = 9;
    else if (!key || key > 127 || !strchr(shift ? "cefh" : "fnswp", key)) return FALSE;
    if (key == 'w') body_close = p == &panes[BODY];
    if (!parent && key != 'c') gtk_widget_hide(p->window);
    else if (key != 13 && key != 'c') release(p);
    blood_ui_post_event(host, 7, (ctrl ? 1 : 0) | (shift ? 2 : 0), key, 0);
    return TRUE;
}

static void changed(GObject *, gpointer data) {
    Pane *p = data;
    p->match_end = 0;
    if (!p->setting) p->dirty = true;
}

// GtkSourceView 4 loads color schemes from files only. Read the two static
// palettes once in a private directory, then keep just the parsed schemes.
// No editor text, URLs or other application data go through this directory.
static char *scheme_xml(const char *name, const CTEditorPalette *c) {
    return g_strdup_printf(
        "<style-scheme id='%s' name='%s' version='1.0'>"
        "<style name='text' foreground='#%06x' background='#%06x'/>"
        "<style name='cursor' foreground='#%06x'/>"
        "<style name='selection' foreground='#ffffff' background='#245bd1'/>"
        "<style name='line-numbers' foreground='#%06x' background='#%06x'/>"
        "<style name='current-line-number' foreground='#%06x' background='#%06x'/>"
        "<style name='bracket-match' foreground='#%06x' background='#%06x' bold='true'/>"
        "<style name='bracket-mismatch' foreground='#%06x' underline='error'/>"
        "<style name='json:keyname' foreground='#%06x'/>"
        "<style name='json:string' foreground='#%06x'/>"
        "<style name='json:special-char' foreground='#%06x'/>"
        "<style name='json:decimal' foreground='#%06x'/>"
        "<style name='json:float' use-style='json:decimal'/>"
        "<style name='json:boolean' foreground='#%06x'/>"
        "<style name='json:null-value' use-style='json:boolean'/>"
        "<style name='json:error' foreground='#%06x' underline='error'/>"
        "</style-scheme>",
        name, name, c->text, c->surface, c->accent, c->muted, c->gutter, c->accent, c->gutter,
        c->accent, c->divider, c->error, c->key, c->string, c->literal, c->number, c->literal, c->error);
}

static GtkSourceStyleScheme *editor_scheme(void) {
    static GtkSourceStyleSchemeManager *manager;
    const char *names[] = {"cliptools-light", "cliptools-dark"};
    if (!manager) {
        manager = gtk_source_style_scheme_manager_new();
        char *dir = g_dir_make_tmp("cliptools-colors-XXXXXX", NULL);
        char *search[] = {dir, NULL};
        gtk_source_style_scheme_manager_set_search_path(manager, search);
        if (dir) {
            char *paths[] = {g_build_filename(dir, "light.xml", NULL), g_build_filename(dir, "dark.xml", NULL)};
            for (int i = 0; i < 2; ++i) {
                char *xml = scheme_xml(names[i], i ? &editor_dark : &editor_light);
                g_file_set_contents(paths[i], xml, -1, NULL);
                g_free(xml);
            }
            gtk_source_style_scheme_manager_get_scheme_ids(manager);
            for (int i = 0; i < 2; ++i) {
                unlink(paths[i]);
                g_free(paths[i]);
            }
            rmdir(dir);
            g_free(dir);
        }
    }
    GtkSourceStyleScheme *scheme = gtk_source_style_scheme_manager_get_scheme(manager, names[dark]);
    if (scheme) return scheme;
    return gtk_source_style_scheme_manager_get_scheme(gtk_source_style_scheme_manager_get_default(),
                                                       dark ? "oblivion" : "tango");
}

static void style(Pane *p) {
    if (!p->buffer) return;
    bool plain = p == &panes[PREVIEW] && reading;
    gtk_widget_set_name(p->view, plain ? "ct-reading" : "ct-code");
    gtk_source_view_set_show_line_numbers(GTK_SOURCE_VIEW(p->view), !plain);
    gtk_source_buffer_set_style_scheme(GTK_SOURCE_BUFFER(p->buffer), editor_scheme());
    g_object_set(p->removed, "background", dark ? "#512f3c" : "#ffe1e5", NULL);
}

void ct_editor_theme(uint32_t value) {
    dark = value != 0;
    if (ready) g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", dark, NULL);
    for (int i = 0; i < SLOTS; ++i) style(&panes[i]);
}
void ct_editor_reading(uint32_t value) { reading = value != 0; style(&panes[PREVIEW]); }

static void create(uint32_t index) {
    Pane *p = &panes[index];
    p->window = gtk_window_new(parent ? GTK_WINDOW_POPUP : GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(p->window), index == SECRET ? "认证信息" :
                         index == PREVIEW ? "响应预览" : "请求正文");
    if (!parent) {
        gtk_window_set_default_size(GTK_WINDOW(p->window), 680, index == SECRET ? 48 : 460);
        g_signal_connect(p->window, "delete-event", G_CALLBACK(gtk_widget_hide_on_delete), NULL);
    }
    if (index == SECRET) {
        p->view = gtk_entry_new();
        gtk_widget_set_name(p->view, "ct-secret");
        gtk_entry_set_visibility(GTK_ENTRY(p->view), FALSE);
        gtk_entry_set_input_purpose(GTK_ENTRY(p->view), GTK_INPUT_PURPOSE_PASSWORD);
        gtk_container_add(GTK_CONTAINER(p->window), p->view);
        g_signal_connect(p->view, "changed", G_CALLBACK(changed), p);
    } else {
        GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
        gtk_container_add(GTK_CONTAINER(p->window), scroll);
        p->view = gtk_source_view_new();
        gtk_container_add(GTK_CONTAINER(scroll), p->view);
        GtkTextView *view = GTK_TEXT_VIEW(p->view);
        p->buffer = gtk_text_view_get_buffer(view);
        gtk_text_view_set_editable(view, index != PREVIEW);
        gtk_text_view_set_wrap_mode(view, GTK_WRAP_WORD_CHAR);
        gtk_text_view_set_left_margin(view, 10);
        gtk_text_view_set_right_margin(view, 8);
        gtk_text_view_set_top_margin(view, 4);
        gtk_text_view_set_pixels_below_lines(view, 1);
        gtk_source_view_set_tab_width(GTK_SOURCE_VIEW(view), 2);
        gtk_source_view_set_insert_spaces_instead_of_tabs(GTK_SOURCE_VIEW(view), TRUE);
        gtk_source_view_set_auto_indent(GTK_SOURCE_VIEW(view), TRUE);
        gtk_source_buffer_set_max_undo_levels(GTK_SOURCE_BUFFER(p->buffer), 100);
        p->error = gtk_text_buffer_create_tag(p->buffer, NULL, "underline", PANGO_UNDERLINE_ERROR, NULL);
        p->removed = gtk_text_buffer_create_tag(p->buffer, NULL, NULL);
        g_signal_connect(p->buffer, "changed", G_CALLBACK(changed), p);
        style(p);
    }
    g_signal_connect(p->window, "key-press-event", G_CALLBACK(route_key), NULL);
    g_signal_connect(p->window, "key-release-event", G_CALLBACK(route_key), NULL);
    g_signal_connect(p->view, "button-press-event", G_CALLBACK(clicked), p);
    g_signal_connect(p->view, "key-press-event", G_CALLBACK(key_pressed), p);
    gtk_widget_realize(p->window);
    if (parent) gdk_window_reparent(gtk_widget_get_window(p->window), parent, 0, 0);
}

uint32_t ct_editor_show(uint32_t index, float x, float y, float w, float h, uint32_t take_focus) {
    if (!ready || index >= SLOTS || w <= 0 || h <= 0) return 0;
    Pane *p = &panes[index];
    if (!p->window) create(index);
    if (parent) {
        float scale = cliptools_scale(host) / gtk_widget_get_scale_factor(p->window);
        int left = (int)(x * scale + .5f), top = (int)(y * scale + .5f);
        int width = (int)(w * scale + .5f), height = (int)(h * scale + .5f);
        if (width <= 0 || height <= 0) return 0;
        if (left != p->x || top != p->y || width != p->w || height != p->h) {
            p->x = left; p->y = top; p->w = width; p->h = height;
            gtk_window_move(GTK_WINDOW(p->window), left, top);
            gtk_window_resize(GTK_WINDOW(p->window), width, height);
            gdk_window_move_resize(gtk_widget_get_window(p->window), left, top, width, height);
        }
    }
    if (parent || take_focus) {
        if (!gtk_widget_get_visible(p->window)) gtk_widget_show_all(p->window);
        if (take_focus) focus(p);
    }
    return 1;
}

void ct_editor_hide(uint32_t index) {
    if (index >= SLOTS || !panes[index].window || !gtk_widget_get_visible(panes[index].window)) return;
    release(&panes[index]);
    gtk_widget_hide(panes[index].window);
    gdk_display_flush(gdk_display_get_default());
}

uint32_t ct_editor_take_body_close(void) {
    bool result = body_close;
    body_close = false;
    return result;
}

int linux_editor_copy(const uint8_t *text, size_t len) {
    if (!parent || !len || len > G_MAXINT || !text) return 0;
    GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gtk_clipboard_set_text(clipboard, (const char *)text, len);
    gdk_display_flush(gdk_display_get_default());
    return 1;
}

int linux_editor_fd(void) {
    return parent ? ConnectionNumber(GDK_WINDOW_XDISPLAY(parent)) : -1;
}

void ct_editor_pump(void) {
    if (!ready) return;
    for (int i = 0; i < 64 && g_main_context_iteration(NULL, FALSE); ++i) {}
}

uint32_t ct_editor_dirty(uint32_t index) {
    return index < SLOTS && panes[index].dirty;
}

static void line_feeds(char *text) {
    char *out = text;
    for (char *p = text; *p; ++p) {
        if (*p == '\r') { if (p[1] == '\n') ++p; *out++ = '\n'; }
        else *out++ = *p;
    }
    *out = 0;
}

uint64_t ct_editor_read(uint32_t index, uint8_t *out, uint64_t cap) {
    if (index >= SLOTS || !panes[index].window) return 0;
    Pane *p = &panes[index];
    char *text;
    if (index == SECRET) text = g_strdup(gtk_entry_get_text(GTK_ENTRY(p->view)));
    else {
        GtkTextIter start, end;
        gtk_text_buffer_get_bounds(p->buffer, &start, &end);
        text = gtk_text_buffer_get_text(p->buffer, &start, &end, TRUE);
        if (index != PREVIEW) line_feeds(text);
    }
    size_t len = strlen(text);
    if (!len || (out && cap >= len)) {
        if (len) memcpy(out, text, len);
        p->dirty = false;
    }
    g_free(text);
    return len;
}

void ct_editor_set(uint32_t index, uint32_t reset, const uint8_t *data, uint64_t len) {
    if (index >= SLOTS || !panes[index].window || (len && !data) || len > G_MAXINT) return;
    Pane *p = &panes[index];
    char *text = len ? g_utf8_make_valid((const char *)data, len) : g_strdup("");
    p->setting = true;
    if (index == SECRET) gtk_entry_set_text(GTK_ENTRY(p->view), text);
    else {
        if (index != PREVIEW) line_feeds(text);
        GtkSourceBuffer *buffer = GTK_SOURCE_BUFFER(p->buffer);
        GtkTextIter start, end;
        if (reset || index == PREVIEW) {
            gtk_source_buffer_begin_not_undoable_action(buffer);
            gtk_text_buffer_set_text(p->buffer, text, -1);
            gtk_source_buffer_end_not_undoable_action(buffer);
        } else {
            gtk_text_buffer_begin_user_action(p->buffer);
            gtk_text_buffer_get_bounds(p->buffer, &start, &end);
            gtk_text_buffer_delete(p->buffer, &start, &end);
            gtk_text_buffer_insert(p->buffer, &start, text, -1);
            gtk_text_buffer_end_user_action(p->buffer);
        }
        const char *first = text + strspn(text, " \t\r\n");
        bool json = (*first == '{' || *first == '[') && len < (512 << 10);
        GtkSourceLanguageManager *manager = gtk_source_language_manager_get_default();
        gtk_source_buffer_set_language(buffer, json ? gtk_source_language_manager_get_language(manager, "json") : NULL);
        gtk_text_buffer_get_start_iter(p->buffer, &start);
        gtk_text_buffer_place_cursor(p->buffer, &start);
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(p->view), &start, 0, TRUE, 0, 0);
    }
    p->dirty = p->setting = false;
    g_free(text);
}

// Position tokens stay in memory and use platform-local character offsets.
uint64_t ct_editor_position(uint32_t index, uint32_t restore, uint64_t value) {
    if (index >= SLOTS || !panes[index].buffer || !panes[index].view) return 0;
    Pane *p = &panes[index];
    GtkAdjustment *scroll = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(p->view));
    GtkTextIter caret;
    if (restore) {
        gtk_text_buffer_get_iter_at_offset(p->buffer, &caret, (int)(uint32_t)value);
        gtk_text_buffer_place_cursor(p->buffer, &caret);
        gtk_adjustment_set_value(scroll, value >> 32);
        return value;
    }
    gtk_text_buffer_get_iter_at_mark(p->buffer, &caret, gtk_text_buffer_get_insert(p->buffer));
    return ((uint64_t)MAX(0, gtk_adjustment_get_value(scroll)) << 32) | (uint32_t)gtk_text_iter_get_offset(&caret);
}

static uint32_t find_direction(uint32_t index, const uint8_t *data, uint64_t len, int backwards) {
    if (index >= SLOTS || !panes[index].buffer || !len || !data || len > G_MAXINT) return 0;
    Pane *p = &panes[index];
    GtkTextIter from, start, end;
    bool selected = gtk_text_buffer_get_selection_bounds(p->buffer, &start, &from);
    bool previous = selected && gtk_text_iter_get_offset(&start) == p->match_start &&
                    gtk_text_iter_get_offset(&from) == p->match_end;
    if (!selected)
        gtk_text_buffer_get_iter_at_mark(p->buffer, &from, gtk_text_buffer_get_insert(p->buffer));
    char *query = g_strndup((const char *)data, len);
    if (selected && backwards) from = start;
    bool found = (backwards ? gtk_text_iter_backward_search : gtk_text_iter_forward_search)(&from, query, GTK_TEXT_SEARCH_CASE_INSENSITIVE, &start, &end, NULL);
    if (!found) {
        (backwards ? gtk_text_buffer_get_end_iter : gtk_text_buffer_get_start_iter)(p->buffer, &from);
        found = (backwards ? gtk_text_iter_backward_search : gtk_text_iter_forward_search)(&from, query, GTK_TEXT_SEARCH_CASE_INSENSITIVE, &start, &end, NULL);
    }
    g_free(query);
    if (found) {
        if (!parent) { gtk_widget_show_all(p->window); focus(p); }
        p->match_start = gtk_text_iter_get_offset(&start);
        p->match_end = gtk_text_iter_get_offset(&end);
        gtk_text_buffer_select_range(p->buffer, &end, &start);
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(p->view), &start, .1, FALSE, 0, 0);
    } else {
        if (previous) {
            gtk_text_buffer_get_iter_at_mark(p->buffer, &end, gtk_text_buffer_get_insert(p->buffer));
            gtk_text_buffer_place_cursor(p->buffer, &end);
        }
        p->match_end = 0;
    }
    return found;
}
uint32_t ct_editor_find(uint32_t index, const uint8_t *data, uint64_t len) {
    return find_direction(index, data, len, 0);
}
uint32_t ct_editor_previous(uint32_t index, const uint8_t *data, uint64_t len) {
    return find_direction(index, data, len, 1);
}


void ct_editor_error(uint32_t index, const uint8_t *data, uint64_t len) {
    if (index >= SLOTS || !panes[index].buffer) return;
    Pane *p = &panes[index];
    GtkTextIter a, b;
    gtk_text_buffer_get_bounds(p->buffer, &a, &b);
    gtk_text_buffer_remove_tag(p->buffer, p->error, &a, &b);
    if (!len || !data || len > G_MAXINT) return;
    char *error = g_strndup((const char *)data, len);
    char *at = strstr(error, "第");
    int line, col;
    if (at && sscanf(at, "第 %d 行，第 %d 列", &line, &col) == 2 &&
        line > 0 && line <= gtk_text_buffer_get_line_count(p->buffer) && col > 0) {
        gtk_text_buffer_get_iter_at_line(p->buffer, &a, line - 1);
        int n = gtk_text_iter_get_chars_in_line(&a);
        if (n > 0) gtk_text_iter_set_line_offset(&a, MIN(n - 1, col - 1));
        b = a;
        gtk_text_iter_forward_char(&b);
        gtk_text_buffer_apply_tag(p->buffer, p->error, &a, &b);
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(p->view), &a, .1, FALSE, 0, 0);
    }
    g_free(error);
}

void ct_editor_reveal(uint32_t index, const uint8_t *data, uint64_t len) {
    if (index >= SLOTS || !panes[index].buffer || (len && !data) || len > G_MAXINT) return;
    Pane *p = &panes[index];
    GtkTextIter at;
    char *prefix = len ? g_strndup((const char *)data, len) : g_strdup("");
    if (index != PREVIEW) line_feeds(prefix);
    gtk_text_buffer_get_iter_at_offset(p->buffer, &at, g_utf8_strlen(prefix, -1));
    g_free(prefix);
    gtk_text_buffer_place_cursor(p->buffer, &at);
    gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(p->view), &at, .1, TRUE, .0, .5);
}

void ct_editor_diff_marks(const uint8_t *lines, uint64_t len) {
    Pane *p = &panes[PREVIEW];
    if (!p->buffer || (len && !lines)) return;
    GtkTextIter a, b;
    gtk_text_buffer_get_bounds(p->buffer, &a, &b);
    gtk_text_buffer_remove_tag(p->buffer, p->removed, &a, &b);
    for (uint64_t i = 0; i < len; ++i) {
        b = a;
        gtk_text_iter_forward_line(&b);
        if (lines[i]) gtk_text_buffer_apply_tag(p->buffer, p->removed, &a, &b);
        if (gtk_text_iter_is_end(&b)) break;
        a = b;
    }
}

// A file path exists only while the modal chooser is active. The request
// receives a snapshot and base name. The server never names an export file.
static char *choose_file(bool save, const char *suggested) {
    GtkWidget *dialog = gtk_file_chooser_dialog_new(save ? "响应另存为" : "选择要上传的文件", NULL,
        save ? GTK_FILE_CHOOSER_ACTION_SAVE : GTK_FILE_CHOOSER_ACTION_OPEN,
        "取消", GTK_RESPONSE_CANCEL, save ? "保存" : "打开", GTK_RESPONSE_ACCEPT, NULL);
    GtkFileChooser *chooser = GTK_FILE_CHOOSER(dialog);
    gtk_file_chooser_set_local_only(chooser, TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    if (save) {
        gtk_file_chooser_set_do_overwrite_confirmation(chooser, TRUE);
        gtk_file_chooser_set_current_name(chooser, suggested);
    }
    gtk_widget_realize(dialog);
    if (parent) gdk_window_set_transient_for(gtk_widget_get_window(dialog), parent);
    char *path = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT ?
                 gtk_file_chooser_get_filename(chooser) : NULL;
    gtk_widget_destroy(dialog);
    return path;
}

static int64_t snapshot(const char *path, uint8_t *name, uint64_t name_cap, uint8_t *data, uint64_t cap) {
    const char *base = strrchr(path, '/');
    if (!base || !*++base || strlen(base) > name_cap || !g_utf8_validate(base, -1, NULL)) return -1;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return -1;
    struct stat st;
    int64_t result = -1;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size >= 0) {
        size_t len = st.st_size, pos = 0;
        if (len > cap) result = -2;
        else {
            while (pos < len) {
                ssize_t n = read(fd, data + pos, len - pos);
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) break;
                pos += n;
            }
            if (pos == len && !fstat(fd, &st) && (size_t)st.st_size == len) {
                memcpy(name, base, strlen(base));
                result = ((int64_t)strlen(base) << 32) | len;
            }
        }
    }
    close(fd);
    return result;
}

int64_t ct_upload_pick(uint8_t *name, uint64_t name_cap, uint8_t *data, uint64_t cap) {
    if (!ready || !name || !data || cap > UINT32_MAX) return -1;
    char *path = choose_file(false, NULL);
    if (!path) return 0;
    int64_t result = snapshot(path, name, name_cap, data, cap);
    g_free(path);
    return result;
}

int32_t ct_response_save(const uint8_t *data, uint64_t len) {
    if (!ready || (len && !data) || len > G_MAXINT) return -1;
    const char *bytes = len ? (const char *)data : "";
    size_t i = 0;
    while (i < len && g_ascii_isspace(bytes[i])) ++i;
    const char *suggested = !g_utf8_validate(bytes, len, NULL) ? "response.bin" :
        (i < len && (bytes[i] == '[' || bytes[i] == '{')) ? "response.json" : "response.txt";
    char *path = choose_file(true, suggested);
    if (!path) return 0;
    bool ok = g_file_set_contents_full(path, bytes, len, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
    g_free(path);
    return ok ? 1 : -1;
}
#endif
