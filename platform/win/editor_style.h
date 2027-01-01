#include "../editor_palette.h"

static const CTEditorPalette *editor_colors = &editor_dark;

static COLORREF editor_rgb(uint32_t rgb) {
    return RGB(rgb >> 16, (rgb >> 8) & 255, rgb & 255);
}
#define EDITOR_BG editor_rgb(editor_colors->surface)
#define EDITOR_FG editor_rgb(editor_colors->text)

#ifndef CFU_NONE
#define CFU_NONE 0
#define CFU_WAVE 10
#endif
// RichEdit positions index UTF-16 code units with a single CR per line.
static void format_range(Pane *p,LONG first,LONG last,COLORREF color,BOOL hidden) {
    CHARFORMAT2W fmt={.cbSize=sizeof fmt,.dwMask=CFM_HIDDEN|CFM_COLOR|CFM_UNDERLINE|CFM_UNDERLINETYPE,
        .dwEffects=hidden?CFE_HIDDEN:0,.bUnderlineType=(BYTE)CFU_NONE,.crTextColor=color};
    select_range(p->edit,first,last);
    SendMessageW(p->edit,EM_SETCHARFORMAT,SCF_SELECTION,(LPARAM)&fmt);
}
static void style_document(Pane *p,const WCHAR *s,LONG from,LONG to) {
    HWND h=p->edit;
    IRichEditOle *ole=NULL;
    ITextDocument *doc=NULL;
    static const GUID iid={0x8CC497C0,0xA1DF,0x11CE,{0x80,0x98,0,0xAA,0,0x47,0xBE,0x5D}};
    if (!SendMessageW(h,EM_GETOLEINTERFACE,0,(LPARAM)&ole) || !ole) return;
    ole->lpVtbl->QueryInterface(ole,&iid,(void **)&doc);
    ole->lpVtbl->Release(ole);
    if (!doc) return;
    CHARRANGE saved;
    POINT scroll;
    BOOL updating=p->updating;
    p->updating=TRUE;
    SendMessageW(h,EM_EXGETSEL,0,(LPARAM)&saved);
    SendMessageW(h,EM_GETSCROLLPOS,0,(LPARAM)&scroll);
    SendMessageW(h,WM_SETREDRAW,FALSE,0);
    ITextDocument_Undo(doc,tomSuspend,NULL);
    if (!s) {
        if (p->fold_end) format_range(p,p->fold_start,p->fold_end,EDITOR_FG,FALSE);
        if (to) format_range(p,from,to,EDITOR_FG,TRUE);
        p->fold_start=from;
        p->fold_end=to;
    } else {
        format_range(p,0,-1,EDITOR_FG,FALSE);
        // One live TOM range can color tokens without moving the selection
        // or scrolling the entire paragraph for each token in compact JSON.
        ITextRange *range=NULL;
        ITextFont *font=NULL;
        if (!p->reading && wcslen(s)<=16384 && SUCCEEDED(ITextDocument_Range(doc,0,0,&range)) && range)
            ITextRange_GetFont(range,&font);
        // TOM treats font changes as edits. The preview stays read-only outside
        // this synchronous, redraw-suspended pass on the window thread.
        BOOL preview=font && p==&panes[PREVIEW];
        if (preview) SendMessageW(h,EM_SETREADONLY,FALSE,0);
        int tokens=0;
        for (LONG i=0; font && s[i] && tokens<512;) {
            LONG start=i;
            COLORREF color;
            if (s[i]=='"') {
                i++;
                while (s[i] && s[i]!='"') {
                    if (s[i]=='\\' && s[i+1]) ++i;
                    ++i;
                }
                if (s[i]) ++i;
                LONG k=i;
                while (iswspace(s[k])) ++k;
                color=s[k]==':'?editor_rgb(editor_colors->key):editor_rgb(editor_colors->string);
            } else if (iswdigit(s[i]) || s[i]=='-') {
                while (s[i] && wcschr(L"0123456789.eE+-",s[i])) ++i;
                color=editor_rgb(editor_colors->number);
            } else if (iswalpha(s[i])) {
                while (iswalpha(s[i])) ++i;
                color=editor_rgb(editor_colors->literal);
            } else { ++i; continue; }
            if (FAILED(ITextRange_SetRange(range,start,i)) || FAILED(ITextFont_SetForeColor(font,color))) break;
            ++tokens;
        }
        if (preview) SendMessageW(h,EM_SETREADONLY,TRUE,0);
        if (font) ITextFont_Release(font);
        if (range) ITextRange_Release(range);
    }
    if (s && p->fold_end) format_range(p,p->fold_start,p->fold_end,EDITOR_FG,TRUE);
    SendMessageW(h,EM_EXSETSEL,0,(LPARAM)&saved);
    // Clear the insertion format when there is no text.
    if (s && !*s) format_range(p,0,0,EDITOR_FG,FALSE);
    ITextDocument_Undo(doc,tomResume,NULL);
    ITextDocument_Release(doc);
    SendMessageW(h,EM_SETSCROLLPOS,0,(LPARAM)&scroll);
    SendMessageW(h,WM_SETREDRAW,TRUE,0);
    InvalidateRect(h,NULL,TRUE);
    InvalidateRect(p->gutter,NULL,FALSE);
    p->updating=updating;
}
static void highlight(Pane *p,const WCHAR *s) {
    style_document(p,s,0,0);
}
static void fold(Pane *p,LONG from,LONG to) {
    style_document(p,NULL,from,to);
    if (!to) {
        WCHAR *s=read_text(p);
        if (s) { highlight(p,s); free(s); }
    }
}
static LONG opener(const WCHAR *s,LONG start) {
    BOOL quoted=FALSE;
    for (LONG i=start;s[i] && s[i]!='\n';i++) {
        if (quoted && s[i]=='\\' && s[i+1]) { ++i; continue; }
        if (s[i]=='"') quoted=!quoted;
        if (!quoted && (s[i]=='{' || s[i]=='[')) {
            LONG k=i+1;
            while (s[k]==' ' || s[k]=='\t') ++k;
            if (s[k]=='\n') return i;
        }
    }
    return -1;
}
static void toggle_fold(Pane *p,const WCHAR *s,LONG open) {
    if (open+1==p->fold_start) { fold(p,0,0); return; }
    int depth=1;
    LONG lines=0;
    BOOL quoted=FALSE;
    for (LONG i=open+1;s[i];i++) {
        if (s[i]=='\n') lines++;
        if (quoted && s[i]=='\\' && s[i+1]) { ++i; continue; }
        if (s[i]=='"') quoted=!quoted;
        if (quoted) continue;
        if (s[i]=='{' || s[i]=='[') ++depth;
        if ((s[i]=='}' || s[i]==']') && --depth==0) {
            LONG end = s[i+1] == ',' ? i+2 : i+1;
            p->folded_lines = lines;
            p->fold_tail = !s[end] || s[end] == '\n' ? end : 0;
            select_range(p->edit,open,open);
            fold(p,open+1,i);
            return;
        }
    }
}
// Draw after the closing punctuation. RichEdit keeps its original text
// and undo history, and a non-empty suffix must never be covered.
static void paint_fold_hint(Pane *p) {
    if (!p->fold_tail || !p->folded_lines) return;
    POINTL pt = {0};
    if (SendMessageW(p->edit, EM_POSFROMCHAR, (WPARAM)&pt, p->fold_tail) < 0) return;
    HDC dc = GetDC(p->edit);
    if (!dc) return;
    HGDIOBJ old = SelectObject(dc, p->font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, editor_rgb(editor_colors->accent));
    WCHAR label[48];
    int n = swprintf(label, 48, L"  …  已折叠 %ld 行", p->folded_lines);
    if (n > 0) TextOutW(dc, pt.x, pt.y, label, n);
    SelectObject(dc, old);
    ReleaseDC(p->edit, dc);
}

static LRESULT CALLBACK gutter_proc(HWND h,UINT msg,WPARAM w,LPARAM l) {
    Pane *p=(Pane *)GetWindowLongPtrW(h,GWLP_USERDATA);
    if (!p) return DefWindowProcW(h,msg,w,l);
    if (msg==WM_MOUSEWHEEL) return SendMessageW(p->edit,msg,w,l);
    if (msg!=WM_PAINT && msg!=WM_LBUTTONDOWN) return DefWindowProcW(h,msg,w,l);
    PAINTSTRUCT ps;
    HDC dc=msg==WM_PAINT ? BeginPaint(h,&ps):NULL;
    RECT r;
    GetClientRect(h,&r);
    if (dc) {
        SetDCBrushColor(dc,editor_rgb(editor_colors->gutter));
        FillRect(dc,&r,GetStockObject(DC_BRUSH));
        SelectObject(dc,p->font);
        SetBkMode(dc,TRANSPARENT);
    }
    HWND edit=p->edit;
    WCHAR *s=GetWindowTextLengthW(edit)<262144 ? read_text(p):NULL;
    LONG count=(LONG)SendMessageW(edit,EM_GETLINECOUNT,0,0);
    LONG line=(LONG)SendMessageW(edit,EM_GETFIRSTVISIBLELINE,0,0);
    LONG size=s?(LONG)wcslen(s):0;
    int step=MulDiv(18,p->dpi,96);
    for (int n=0;line<count && n<150;line++,n++) {
        LONG start=(LONG)SendMessageW(edit,EM_LINEINDEX,line,0);
        POINTL pt={0};
        if (start<0 || SendMessageW(edit,EM_POSFROMCHAR,(WPARAM)&pt,start)<0 || pt.y>=r.bottom) break;
        LONG open=start<size ? opener(s,start):-1;
        if (dc) {
            WCHAR label[32];
            swprintf(label,32,L"%ld",line+1);
            RECT box={0,pt.y,r.right-step,pt.y+step};
            BOOL removed = p == &panes[PREVIEW] && (uint64_t)line < removed_count && removed_lines[line];
            BOOL is_err = removed || ((int)(line+1)==p->err_row && p->err_row>0);
            if (is_err) {
                SetDCBrushColor(dc,editor_rgb(editor_colors->error));
                RECT bar={0,pt.y,3,pt.y+step};
                FillRect(dc,&bar,GetStockObject(DC_BRUSH));
            }
            SetTextColor(dc,is_err ? editor_rgb(editor_colors->error) : editor_rgb(editor_colors->muted));
            DrawTextW(dc,label,-1,&box,DT_RIGHT|DT_SINGLELINE);
            if (open>=0) {
                SetTextColor(dc,editor_rgb(editor_colors->accent));
                TextOutW(dc,r.right-step+3,pt.y,open+1==p->fold_start?L"+":L"−",1);
            }
        } else if (open>=0 && GET_Y_LPARAM(l)>=pt.y && GET_Y_LPARAM(l)<pt.y+step) {
            toggle_fold(p,s,open);
            SetFocus(edit);
            break;
        }
    }
    free(s);
    if (dc) EndPaint(h,&ps);
    return 0;
}
static HWND make_gutter(Pane *p) {
    WNDCLASSW cls={.lpfnWndProc=gutter_proc,.lpszClassName=L"CliptoolsLines",.hCursor=LoadCursorW(NULL,IDC_ARROW),.hInstance=GetModuleHandleW(NULL)};
    RegisterClassW(&cls);
    HWND h=CreateWindowW(cls.lpszClassName,NULL,WS_CHILD,0,0,1,1,p->frame,NULL,cls.hInstance,NULL);
    SetWindowLongPtrW(h,GWLP_USERDATA,(LONG_PTR)p);
    return h;
}
