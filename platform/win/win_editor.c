// Single panel, UI thread only. Blood owns the document and the layout slots.
#include <windows.h>
#include <uxtheme.h>
#include <windowsx.h>
#include <commdlg.h>
#include <richedit.h>
#include <richole.h>
#include <tom.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <wctype.h>
#include "win_panel.h"

float ct_panel_scale(void);

enum { SOURCE, PREVIEW, SECRET, BODY, DIFF, VISIT, SLOT_COUNT };
typedef struct {
    HWND edit, gutter, frame;
    RECT bounds;
    WNDPROC original;
    HFONT font;
    int dpi;
    BOOL dirty, updating, composing, reading;
    LONG fold_start, fold_end, fold_tail, folded_lines;
    LONG err_from, err_to;
    int err_row;
} Pane;
static Pane panes[SLOT_COUNT];
static BOOL editable_document(const Pane *p) {
    return p == &panes[SOURCE] || p == &panes[VISIT] || p == &panes[BODY] || p == &panes[DIFF];
}

// One byte per line in the read-only JSON baseline, through the last deletion.
static uint8_t *removed_lines;
static uint64_t removed_count;
void ct_editor_diff_marks(const uint8_t *lines, uint64_t len) {
    if (len == removed_count && (!len || !memcmp(lines, removed_lines, (size_t)len))) return;
    uint8_t *next = len ? malloc((size_t)len) : NULL;
    if (next) memcpy(next, lines, (size_t)len);
    free(removed_lines);
    removed_lines = next;
    removed_count = next ? len : 0;
    if (panes[PREVIEW].gutter) InvalidateRect(panes[PREVIEW].gutter, NULL, FALSE);
}

static HWND panel;
static WNDPROC host_proc;
static RECT wheel_area;
static int wheel_delta;
static UINT quick_slot;
static BOOL recording;
static char recorded[80];

static WCHAR *decode(const uint8_t *p, uint64_t len) {
    if (len > INT_MAX) return NULL;
    WCHAR *s = calloc(len+1, sizeof(WCHAR));
    if (s && len) MultiByteToWideChar(CP_UTF8,0,(const char *)p,(int)len,s,(int)len);
    return s;
}
static WCHAR *read_text(Pane *p) {
    int count = GetWindowTextLengthW(p->edit);
    WCHAR *s = calloc((size_t)count+2, sizeof(WCHAR));
    if (!s) return NULL;
    if (p == &panes[SECRET]) GetWindowTextW(p->edit,s,count+1);
    else {
        GETTEXTEX gt = { .cb = (DWORD)((count+2)*sizeof(WCHAR)), .codepage = 1200 };
        SendMessageW(p->edit,EM_GETTEXTEX,(WPARAM)&gt,(LPARAM)s);
        for (int i=0; s[i]; ++i) if (s[i]=='\r') s[i]='\n';
    }
    return s;
}
static LONG caret(HWND h) {
    CHARRANGE sel;
    SendMessageW(h,EM_EXGETSEL,0,(LPARAM)&sel);
    return sel.cpMin;
}
static void select_range(HWND h, LONG start, LONG end) {
    CHARRANGE sel = {start,end};
    SendMessageW(h,EM_EXSETSEL,0,(LPARAM)&sel);
}
#include "editor_style.h"

static const WCHAR *scrollbar_theme;
void ct_editor_theme(uint32_t dark) {
    scrollbar_theme = dark ? L"DarkMode_Explorer" : L"Explorer";
    if (dark) {
        editor_bg = RGB(30,30,32);
        editor_fg = RGB(245,245,247);
        editor_gutter_ink = RGB(176,176,182);
        editor_fold_ink = RGB(137,197,255);
        editor_key_ink = RGB(142,203,255);
        editor_str_ink = RGB(137,218,182);
        editor_num_ink = RGB(255,196,132);
        editor_word_ink = RGB(211,165,255);
    } else {
        editor_bg = RGB(255,255,255);
        editor_fg = RGB(29,29,31);
        editor_gutter_ink = RGB(87,87,93);
        editor_fold_ink = RGB(0,86,174);
        editor_key_ink = RGB(0,102,204);
        editor_str_ink = RGB(24,128,72);
        editor_num_ink = RGB(168,82,0);
        editor_word_ink = RGB(120,60,160);
    }
    for (int i = 0; i < SLOT_COUNT; i++) {
        Pane *p = &panes[i];
        if (!p->edit) continue;
        SetWindowTheme(p->edit, scrollbar_theme, NULL);
        SendMessageW(p->edit, EM_SETBKGNDCOLOR, 0, editor_bg);
        if (i != SECRET) {
            WCHAR *s = read_text(p);
            if (s) { highlight(p, s); free(s); }
        }
        InvalidateRect(p->frame, NULL, TRUE);
        if (p->gutter) InvalidateRect(p->gutter, NULL, TRUE);
    }
}

static BOOL json_assist;
void ct_editor_json(uint32_t enabled) { json_assist = enabled != 0; }

static void indent(HWND h) {
    LONG pos = caret(h);
    LONG start = (LONG)SendMessageW(h,EM_LINEINDEX,SendMessageW(h,EM_EXLINEFROMCHAR,0,pos),0);
    WCHAR line[1030] = {0};
    if (start < 0 || pos < start) return;
    LONG end = pos - start > 1024 ? start + 1024 : pos;
    TEXTRANGEW range = { {start,end}, line };
    int n = (int)SendMessageW(h,EM_GETTEXTRANGE,0,(LPARAM)&range);
    int i=0;
    while (i<n && (line[i]==' ' || line[i]=='\t')) ++i;
    while (n>i && iswspace(line[n-1])) --n;
    BOOL deeper = n>i && (line[n-1]=='{' || line[n-1]=='[');
    memmove(line+1,line,i*sizeof(WCHAR));
    line[0]='\r';
    if (deeper) { for (int n=0; n<4; ++n) line[++i]=' '; }
    line[i+1]=0;
    SendMessageW(h,EM_REPLACESEL,TRUE,(LPARAM)line);
}
static BOOL down(int k) { return GetKeyState(k) & 0x8000; }
static LRESULT CALLBACK editor_proc(HWND h, UINT msg, WPARAM key, LPARAM lp) {
    Pane *p = (Pane *)GetWindowLongPtrW(h,GWLP_USERDATA);
    BOOL document = editable_document(p);
    if (msg==WM_IME_STARTCOMPOSITION) {
        if (p->fold_end) fold(p,0,0);
        p->composing=TRUE;
    }
    if (msg==WM_IME_ENDCOMPOSITION) p->composing=FALSE;
    if (msg==WM_KEYDOWN && !p->composing) {
        if (p==&panes[SECRET] && down(VK_CONTROL) && key=='A')
            return SendMessageW(h,EM_SETSEL,0,-1);
        if (document && down(VK_CONTROL) && key=='V')
            return SendMessageW(h,WM_PASTE,0,0);
        if (document && key==VK_RETURN && !down(VK_CONTROL)) {
            if (p->fold_end) fold(p,0,0);
            if (p==&panes[BODY] && !json_assist) SendMessageW(h,EM_REPLACESEL,TRUE,(LPARAM)L"\r");
            else indent(h);
            return 0;
        }
        if (document && down(VK_CONTROL) && (key=='Z'||key=='Y')) {
            if (p->fold_end) fold(p,0,0);
            return SendMessageW(h,key=='Y'||down(VK_SHIFT)?EM_REDO:EM_UNDO,0,0);
        }
        if (key==VK_ESCAPE || key==VK_F1 || (down(VK_CONTROL) && ((key>='1' && key<='3') || key==VK_OEM_COMMA ||
            key==VK_RETURN || key==VK_TAB || key=='N' || key=='W' || key=='P' || key=='F' || (key=='S' && !down(VK_SHIFT)) || (down(VK_SHIFT) && (key=='C'||key=='H'||key=='M'||key=='E'))))) {
            if (key=='F' && !down(VK_SHIFT)) SetForegroundWindow(panel);
            return SendMessageW(panel,msg,key,lp);
        }
    }
    if (json_assist && p==&panes[BODY] && !p->composing && msg==WM_CHAR && (key=='{' || key=='[')) {
        CHARRANGE sel;
        SendMessageW(h,EM_EXGETSEL,0,(LPARAM)&sel);
        if (sel.cpMin==sel.cpMax) {
            SendMessageW(h,EM_REPLACESEL,TRUE,(LPARAM)(key=='{'?L"{}":L"[]"));
            SendMessageW(h,EM_SETSEL,sel.cpMin+1,sel.cpMin+1);
            return 0;
        }
    }
    if (p==&panes[SECRET] && msg==WM_CHAR && key==1) return 0;
    if (msg==WM_CHAR && (key==VK_ESCAPE || key=='\n' || (down(VK_CONTROL) &&
        (key==6 || key==9 || key==14 || key==16 || key==23 || (down(VK_SHIFT) && (key==3 || key==5 || key==26 || key=='M' || key=='m')))))) return 0;
    if (document && !p->composing) {
        if (p->fold_end && (msg==WM_CHAR || msg==WM_KEYDOWN || msg==WM_CUT || msg==WM_PASTE))
            fold(p,0,0);
        if (msg==WM_CHAR && (key=='\r' || key==26 || key==25 || key==22)) return 0;
        if (msg==WM_CHAR && key=='\t') return SendMessageW(h,EM_REPLACESEL,TRUE,(LPARAM)(p==&panes[BODY]?L"\t":L"  "));
        if (msg==WM_PASTE) return SendMessageW(h,EM_PASTESPECIAL,CF_UNICODETEXT,0);
    }
    LRESULT r = CallWindowProcW(p->original,h,msg,key,lp);
    if (msg == WM_PAINT && p->fold_end) paint_fold_hint(p);
    if (p->gutter && (msg==WM_VSCROLL || msg==WM_MOUSEWHEEL || msg==WM_KEYDOWN || msg==WM_CHAR ||
        msg==WM_SIZE || msg==WM_PAINT)) InvalidateRect(p->gutter,NULL,FALSE);
    return r;
}

static void record_key(UINT key) {
    if (key==VK_SHIFT || key==VK_CONTROL || key==VK_MENU || key==VK_LWIN || key==VK_RWIN) return;
    char name[16];
    if (key==VK_ESCAPE) strcpy_s(name,sizeof name,"cancel");
    else if ((key>='A' && key<='Z') || (key>='0' && key<='9')) snprintf(name,sizeof name,"%c",key);
    else if (key>=VK_F1 && key<=VK_F24) snprintf(name,sizeof name,"F%u",key-VK_F1+1);
    else strcpy_s(name,sizeof name,key==VK_SPACE ? "space" : "unsupported");
    snprintf(recorded,sizeof recorded,"%s%s%s%s%s",down(VK_CONTROL)?"ctrl+":"",down(VK_MENU)?"alt+":"",
        down(VK_SHIFT)?"shift+":"",down(VK_LWIN)||down(VK_RWIN)?"win+":"",name);
}
static LRESULT CALLBACK panel_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    ct_panel_resize_msg(h, m, wp, lp);
    if (m==WM_KILLFOCUS) {
        for (int i=0;i<SLOT_COUNT;i++) {
            if (wp && ((HWND)wp==panes[i].edit || (HWND)wp==panes[i].frame)) return 0;
        }
    }
    if (m==WM_COMMAND && HIWORD(wp)==EN_CHANGE) {
        for (int i=0;i<SLOT_COUNT;i++) {
            Pane *p=&panes[i];
            if ((HWND)lp==p->edit && !p->updating && i!=PREVIEW) {
                p->dirty=TRUE;
            }
        }
    }
    // Blood dispatches all mouse buttons. Only return focus from the native editor.
    if ((m==WM_LBUTTONDOWN || m==WM_RBUTTONDOWN) && GetFocus()!=h) SetFocus(h);
    if (recording) {
        if (m==WM_KEYDOWN || m==WM_SYSKEYDOWN || m==WM_HOTKEY) {
            record_key(m==WM_HOTKEY ? HIWORD(lp) : (UINT)wp);
            return 0;
        }
        if (m==WM_CHAR || m==WM_SYSCHAR) return 0;
    }
    // The window host emits character shortcuts only with Ctrl or Win.
    if (!IsRectEmpty(&wheel_area) && m==WM_SYSKEYDOWN && down(VK_MENU) &&
        !down(VK_CONTROL) && !down(VK_SHIFT) && wp>='1' && wp<='9') {
        if (!(lp & (1L<<30))) quick_slot=(UINT)(wp-'0');
        return 0;
    }
    if (m==WM_SYSCHAR && wp>='1' && wp<='9' && !IsRectEmpty(&wheel_area)) return 0;
    if (m==WM_MOUSEWHEEL) {
        POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(h,&pt);
        if (PtInRect(&wheel_area,pt)) { wheel_delta -= GET_WHEEL_DELTA_WPARAM(wp); return 0; }
    }
    return CallWindowProcW(host_proc,h,m,wp,lp);
}
extern HWND ct_panel_window(void);
void ct_panel_attach(uint64_t host) {
    (void)host;
    panel=ct_panel_window();
    if (!panel) return;
    host_proc=(WNDPROC)SetWindowLongPtrW(panel,GWLP_WNDPROC,(LONG_PTR)panel_proc);
    ct_panel_enable_resize(panel);
    LoadLibraryW(L"Msftedit.dll");
}
float ct_panel_scale(void) {
    UINT dpi = GetDpiForWindow(panel);
    return dpi ? (float)dpi / USER_DEFAULT_SCREEN_DPI : 1.f;
}
static RECT pixels(float x,float y,float w,float h) {
    float k=ct_panel_scale();
    RECT r={(LONG)(x*k+.5f),(LONG)(y*k+.5f),(LONG)((x+w)*k+.5f),(LONG)((y+h)*k+.5f)};
    return r;
}
uint32_t ct_quick_slot(void) {
    UINT slot=quick_slot;
    quick_slot=0;
    return slot;
}
int32_t ct_panel_wheel(float x,float y,float w,float h) {
    wheel_area=pixels(x,y,w,h);
    if (!w) wheel_delta=0;
    int lines=wheel_delta/WHEEL_DELTA;
    wheel_delta%=WHEEL_DELTA;
    return lines;
}
uint64_t ct_record_key(uint32_t enabled,uint8_t *out,uint64_t cap) {
    recording=enabled;
    size_t n=enabled ? strlen(recorded) : 0;
    if (n>cap) n=0;
    if (n) { memcpy(out,recorded,n); recording=FALSE; }
    *recorded=0;
    return n;
}
// The renderer composites over HWND children. An owned frame keeps edit controls
// above its swapchain and follows the panel when it is hidden or moved.
static LRESULT CALLBACK frame_proc(HWND h,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_COMMAND || msg==WM_CLOSE) return SendMessageW(panel,msg,w,l);
    if (msg==WM_CTLCOLOREDIT) {
        SetTextColor((HDC)w,EDITOR_FG);
        SetBkColor((HDC)w,EDITOR_BG);
        SetDCBrushColor((HDC)w,EDITOR_BG);
        return (LRESULT)GetStockObject(DC_BRUSH);
    }
    if (msg==WM_SETFOCUS) {
        for (int i=0;i<SLOT_COUNT;++i) if (panes[i].frame==h) SetFocus(panes[i].edit);
    }
    return DefWindowProcW(h,msg,w,l);
}
static BOOL create_pane(Pane *p) {
    BOOL secret=p==&panes[SECRET];
    DWORD style=WS_CHILD|WS_TABSTOP|ES_AUTOHSCROLL;
    if (secret) style|=ES_PASSWORD;
    else style|=WS_VSCROLL|WS_HSCROLL|ES_AUTOVSCROLL|ES_MULTILINE|ES_WANTRETURN|ES_NOHIDESEL;
    if (p==&panes[PREVIEW]) style|=ES_READONLY;
    WNDCLASSW cls={.lpfnWndProc=frame_proc,.lpszClassName=L"CliptoolsEditor",.hInstance=GetModuleHandleW(NULL)};
    RegisterClassW(&cls);
    p->frame=CreateWindowExW(WS_EX_TOOLWINDOW,cls.lpszClassName,L"",WS_POPUP,0,0,1,1,panel,NULL,cls.hInstance,NULL);
    if (!p->frame) return FALSE;
    HWND h=CreateWindowExW(0,secret?L"EDIT":MSFTEDIT_CLASS,L"",style,0,0,1,1,p->frame,NULL,NULL,NULL);
    if (!h) { DestroyWindow(p->frame); return FALSE; }
    p->edit=h;
    SetWindowTheme(h,scrollbar_theme,NULL);
    SetWindowLongPtrW(h,GWLP_USERDATA,(LONG_PTR)p);
    p->original=(WNDPROC)SetWindowLongPtrW(h,GWLP_WNDPROC,(LONG_PTR)editor_proc);
    if (!secret) {
        SendMessageW(h,EM_EXLIMITTEXT,0,0x7ffffffe);
        SendMessageW(h,EM_SETBKGNDCOLOR,0,EDITOR_BG);
        SendMessageW(h,EM_SETEVENTMASK,0,ENM_CHANGE);
        SendMessageW(h,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,MAKELONG(8,8));
        p->gutter=make_gutter(p);
    }
    return TRUE;
}
void ct_editor_hide(uint32_t index) {
    if (index>=SLOT_COUNT) return;
    Pane *p=&panes[index];
    if (!p->edit || !(GetWindowLongW(p->edit,GWL_STYLE)&WS_VISIBLE)) return;
    if (GetForegroundWindow()==p->frame && IsWindowVisible(panel)) SetForegroundWindow(panel);
    ShowWindow(p->frame,SW_HIDE);
    ShowWindow(p->edit,SW_HIDE);
}
// SendMessageW forwards Ctrl+W without transferring focus away from RichEdit.
uint32_t ct_editor_take_body_close(void) { return 0; }

// The window host already dispatches these editors on its own event loop.
void ct_editor_pump(void) {}

uint32_t ct_editor_dirty(uint32_t index) {
    return index<SLOT_COUNT && panes[index].dirty && !panes[index].composing;
}
uint64_t ct_editor_read(uint32_t index,uint8_t *out,uint64_t cap) {
    if (index>=SLOT_COUNT || !panes[index].edit) return 0;
    Pane *p=&panes[index];
    WCHAR *s=read_text(p);
    if (!s) return 0;
    int len=WideCharToMultiByte(CP_UTF8,0,s,(int)wcslen(s),NULL,0,NULL,NULL);
    if ((uint64_t)len<=cap) {
        if (len) WideCharToMultiByte(CP_UTF8,0,s,(int)wcslen(s),(char *)out,len,NULL,NULL);
        p->dirty=FALSE;
        if (editable_document(p)) highlight(p,s);
    }
    free(s);
    return len;
}
// The read-only preview is shared by clipboard prose and code responses.
void ct_editor_reading(uint32_t enabled) {
    Pane *p=&panes[PREVIEW];
    p->reading=enabled!=0;
    p->dpi=0;
    SetRectEmpty(&p->bounds);
}
uint32_t ct_editor_detached(void) { return 0; }

uint32_t ct_editor_show(uint32_t index,float x,float y,float w,float h,uint32_t focus) {
    if (index>=SLOT_COUNT) return 0;
    Pane *p=&panes[index];
    if (!p->edit && !create_pane(p)) return 0;
    RECT r=pixels(x,y,w,h);
    int dpi=GetDpiForWindow(panel), gutter=p->gutter && !p->reading ? MulDiv(58,dpi,96) : 0;
    if (dpi!=p->dpi) {
        p->dpi=dpi;
        HFONT old=p->font;
        extern int ct_fonts_ready(void);
        const WCHAR *face=p->reading ? L"Segoe UI" : (ct_fonts_ready() ? L"JetBrains Mono" : L"Consolas");
        p->font=CreateFontW(-MulDiv(p->reading ? 16 : 15,dpi,96),0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,
            0,0,CLEARTYPE_QUALITY,0,face);
        if (index==PREVIEW) SendMessageW(p->edit,EM_SETTARGETDEVICE,0,p->reading ? 0 : 1);
        SendMessageW(p->edit,WM_SETFONT,(WPARAM)p->font,TRUE);
        if (old) DeleteObject(old);
    }
    UINT flags=SWP_NOACTIVATE|SWP_NOZORDER|SWP_SHOWWINDOW;
    MapWindowPoints(panel,NULL,(POINT *)&r,2);
    if (!EqualRect(&r,&p->bounds) || !IsWindowVisible(p->frame)) {
        p->bounds=r;
        int width=r.right-r.left, height=r.bottom-r.top;
        if (gutter) SetWindowPos(p->gutter,NULL,0,0,gutter,height,flags);
        else if (p->gutter) ShowWindow(p->gutter,SW_HIDE);
        SetWindowPos(p->edit,NULL,gutter,0,width-gutter,height,flags);
        SetWindowPos(p->frame,NULL,r.left,r.top,width,height,flags);
        if (p->gutter) InvalidateRect(p->gutter,NULL,FALSE);
    }
    if (focus && GetFocus()!=p->edit && (GetForegroundWindow()==panel || GetForegroundWindow()==panes[PREVIEW].frame)) {
        SetForegroundWindow(p->frame);
        SetFocus(p->edit);
    }
    return 1;
}
void ct_editor_set(uint32_t index,uint32_t reset,const uint8_t *data,uint64_t len) {
    if (index>=SLOT_COUNT) return;
    Pane *p=&panes[index];
    if (!p->edit || p->dirty) return;
    WCHAR *s=decode(data,len);
    if (!s) return;
    p->updating=TRUE;
    if (p->fold_end) fold(p,0,0);
    if (editable_document(p)) {
        SendMessageW(p->edit,EM_STOPGROUPTYPING,0,0);
        select_range(p->edit,0,-1);
        SendMessageW(p->edit,EM_REPLACESEL,TRUE,(LPARAM)s);
        select_range(p->edit,0,0);
        SendMessageW(p->edit,EM_SCROLLCARET,0,0);
    } else SetWindowTextW(p->edit,s);
    if (index!=SECRET) {
        p->err_from=p->err_to=0;
        p->err_row=0;
        if (reset) SendMessageW(p->edit,EM_EMPTYUNDOBUFFER,0,0);
        WCHAR *actual=read_text(p);
        if (actual) { highlight(p,actual); free(actual); }
    }
    p->updating=FALSE;
    free(s);
}

void ct_editor_reveal(uint32_t index, const uint8_t *prefix, uint64_t len) {
    if ((index!=PREVIEW && index!=DIFF) || len>INT_MAX) return;
    Pane *p=&panes[index];
    if (!p->edit) return;
    // RichEdit counts UTF-16 units and stores each CRLF as a single CR.
    LONG at=len ? MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,(const char *)prefix,(int)len,NULL,0) : 0;
    if (len && !at) return;
    for (uint64_t i=1;i<len;++i) if (prefix[i-1]=='\r' && prefix[i]=='\n') --at;
    if (p->fold_end) fold(p,0,0);
    select_range(p->edit,at,at);
    SendMessageW(p->edit,EM_SCROLLCARET,0,0);
}

// Position tokens stay in memory and use platform-local character offsets.
uint64_t ct_editor_position(uint32_t index, uint32_t restore, uint64_t value) {
    if (index>=SLOT_COUNT || !panes[index].edit) return 0;
    HWND edit=panes[index].edit;
    POINT scroll={0,(LONG)(value>>32)};
    CHARRANGE range={(LONG)value,(LONG)value};
    if (restore) {
        SendMessageW(edit,EM_EXSETSEL,0,(LPARAM)&range);
        SendMessageW(edit,EM_SETSCROLLPOS,0,(LPARAM)&scroll);
        return value;
    }
    SendMessageW(edit,EM_EXGETSEL,0,(LPARAM)&range);
    SendMessageW(edit,EM_GETSCROLLPOS,0,(LPARAM)&scroll);
    return ((uint64_t)(uint32_t)scroll.y<<32) | (uint32_t)range.cpMin;
}

static uint32_t find_direction(uint32_t index,const uint8_t *data,uint64_t len, int backwards) {
    if (index!=SOURCE && index!=VISIT && index!=BODY && index!=PREVIEW) return 0;
    Pane *p=&panes[index];
    WCHAR *s=decode(data,len);
    if (!s || !p->edit) { free(s); return 0; }
    if (p->fold_end) fold(p,0,0);
    FINDTEXTEXW f={.lpstrText=s};
    SendMessageW(p->edit,EM_EXGETSEL,0,(LPARAM)&f.chrg);
    if (!backwards) f.chrg.cpMin=f.chrg.cpMax;
    f.chrg.cpMax=backwards ? 0 : -1;
    LRESULT pos=SendMessageW(p->edit,EM_FINDTEXTEXW,backwards ? 0 : FR_DOWN,(LPARAM)&f);
    if (pos<0) {
        f.chrg.cpMin=backwards ? GetWindowTextLengthW(p->edit) : 0;
        pos=SendMessageW(p->edit,EM_FINDTEXTEXW,backwards ? 0 : FR_DOWN,(LPARAM)&f);
    }
    free(s);
    if (pos<0) return 0;
    SendMessageW(p->edit,EM_EXSETSEL,0,(LPARAM)&f.chrgText);
    SendMessageW(p->edit,EM_SCROLLCARET,0,0);
    return 1;
}
uint32_t ct_editor_find(uint32_t index, const uint8_t *data, uint64_t len) {
    return find_direction(index, data, len, 0);
}
uint32_t ct_editor_previous(uint32_t index, const uint8_t *data, uint64_t len) {
    return find_direction(index, data, len, 1);
}

void ct_editor_error(uint32_t index,const uint8_t *data,uint64_t len) {
    if (index>=SLOT_COUNT || !editable_document(&panes[index])) return;
    Pane *p=&panes[index];
    if (!p->edit) return;
    CHARRANGE saved;
    SendMessageW(p->edit,EM_EXGETSEL,0,(LPARAM)&saved);
    WCHAR *s=decode(data,len);
    int row=0,col=0;
    int parsed=s ? swscanf_s(s,L"第 %d 行，第 %d 列",&row,&col) : 0;
    free(s);
    if (p->err_from<p->err_to) {
        CHARFORMAT2W clear={.cbSize=sizeof clear,.dwMask=CFM_UNDERLINE|CFM_UNDERLINETYPE|CFM_COLOR,
            .dwEffects=0,.bUnderlineType=(BYTE)CFU_NONE,.crTextColor=EDITOR_FG};
        select_range(p->edit,p->err_from,p->err_to);
        SendMessageW(p->edit,EM_SETCHARFORMAT,SCF_SELECTION,(LPARAM)&clear);
    }
    p->err_from=p->err_to=0;
    p->err_row=0;
    SendMessageW(p->edit,EM_EXSETSEL,0,(LPARAM)&saved);
    if (p->gutter) InvalidateRect(p->gutter,NULL,FALSE);
    if (parsed!=2 || row<1 || col<1) return;
    if (p->fold_end) fold(p,0,0);
    LONG start=(LONG)SendMessageW(p->edit,EM_LINEINDEX,row-1,0);
    if (start<0) return;
    LONG at=start+col-1;
    LONG total=(LONG)SendMessageW(p->edit,WM_GETTEXTLENGTH,0,0);
    if (at>=total) at=total>0?total-1:0;
    LONG end=at+2<total?at+2:total;
    CHARFORMAT2W wave={.cbSize=sizeof wave,.dwMask=CFM_UNDERLINE|CFM_UNDERLINETYPE|CFM_COLOR,
        .dwEffects=CFE_UNDERLINE,.bUnderlineType=(BYTE)CFU_WAVE,.crTextColor=RGB(255,105,106)};
    select_range(p->edit,at,end);
    SendMessageW(p->edit,EM_SETCHARFORMAT,SCF_SELECTION,(LPARAM)&wave);
    p->err_from=at;
    p->err_to=end;
    p->err_row=row;
    // Live validation must never steal the caret while the user is typing.
    SendMessageW(p->edit,EM_EXSETSEL,0,(LPARAM)&saved);
    if (p->gutter) InvalidateRect(p->gutter,NULL,FALSE);
}
