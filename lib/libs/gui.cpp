//
// Created by OpenCode on 14.12.2026
// Cross-platform GUI backend for FAB# (Win32 native, X11 on Linux, stub elsewhere)
//

#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FabWindow {
    void* handle;
    bool closed;
    int w;
    int h;
    int x;
    int y;
    char* title;
    char* icon;
    bool visible;
    bool enabled;
    bool topmost;
} FabWindow;

typedef struct FabLabel {
    void* handle;
    FabWindow* owner;
    char* text;
    int x;
    int y;
    int w;
    int h;
    bool visible;
    bool enabled;
} FabLabel;

typedef struct FabButton {
    void* handle;
    FabWindow* owner;
    char* text;
    int x;
    int y;
    int w;
    int h;
    bool clicked;
    bool visible;
    bool enabled;
} FabButton;

static char* fab_dup(const char* s) {
    size_t n = s ? strlen(s) : 0;
    char* r = (char*)malloc(n + 1);
    if (!r) return NULL;
    if (n) memcpy(r, s, n);
    r[n] = '\0';
    return r;
}

static void fab_setstr(char** dst, const char* s) {
    if (*dst) free(*dst);
    *dst = fab_dup(s ? s : "");
}

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static const char* kFabWndClass = "FabSharpWindow";
static bool g_wndClassReady = false;
static FabWindow* g_lastWindow = NULL;

static void fab_gui_pump(void) {
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

static LRESULT CALLBACK FabWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    FabWindow* self = (FabWindow*)GetWindowLongPtrA(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CLOSE:
        if (self) self->closed = true;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (self) { self->closed = true; self->handle = NULL; }
        return 0;
    case WM_COMMAND:
        if (HIWORD(wp) == BN_CLICKED) {
            FabButton* b = (FabButton*)GetPropA((HWND)lp, "FAB_BTN");
            if (b) b->clicked = true;
        }
        return 0;
    default:
        return DefWindowProcA(hwnd, msg, wp, lp);
    }
}

static void fab_gui_ensure_class(void) {
    if (g_wndClassReady) return;
    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = FabWndProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = kFabWndClass;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassA(&wc);
    g_wndClassReady = true;
}

void* fab_window_new(void) {
    fab_gui_ensure_class();
    FabWindow* w = (FabWindow*)calloc(1, sizeof(FabWindow));
    w->w = 400; w->h = 400; w->x = 100; w->y = 100;
    w->title = fab_dup("Window");
    w->icon = fab_dup("");
    w->visible = true; w->enabled = true; w->topmost = false;
    HWND hwnd = CreateWindowExA(
        0, kFabWndClass, w->title,
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, w->w, w->h,
        NULL, NULL, GetModuleHandleA(NULL), NULL);
    w->handle = hwnd;
    g_lastWindow = w;
    if (hwnd) {
        SetWindowLongPtrA(hwnd, GWLP_USERDATA, (LONG_PTR)w);
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
    } else {
        w->closed = true;
    }
    return w;
}

void fab_window_free(void* p) {
    if (!p) return;
    FabWindow* w = (FabWindow*)p;
    HWND hwnd = (HWND)w->handle;
    if (hwnd && IsWindow(hwnd)) {
        SetWindowLongPtrA(hwnd, GWLP_USERDATA, 0);
        DestroyWindow(hwnd);
    }
    w->handle = NULL;
    if (w->title) free(w->title);
    if (w->icon) free(w->icon);
    free(w);
}

void fab_window_set_size(void* p, int32_t width, int32_t height) {
    if (!p) return;
    FabWindow* w = (FabWindow*)p;
    w->w = width; w->h = height;
    HWND hwnd = (HWND)w->handle;
    if (hwnd) SetWindowPos(hwnd, NULL, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER);
}

void fab_window_set_width(void* p, int32_t width) {
    FabWindow* w = (FabWindow*)p; if (!w) return; fab_window_set_size(p, width, w->h);
}

void fab_window_set_height(void* p, int32_t height) {
    FabWindow* w = (FabWindow*)p; if (!w) return; fab_window_set_size(p, w->w, height);
}

void fab_window_set_position(void* p, int32_t x, int32_t y) {
    if (!p) return;
    FabWindow* w = (FabWindow*)p;
    HWND hwnd = (HWND)w->handle;
    if (!hwnd) return;
    int px = x, py = y;
    if (x == -1 || y == -1) {
        RECT rc; GetWindowRect(hwnd, &rc);
        int ww = rc.right - rc.left;
        int hh = rc.bottom - rc.top;
        int sw = GetSystemMetrics(SM_CXSCREEN);
        int sh = GetSystemMetrics(SM_CYSCREEN);
        if (x == -1) px = (sw - ww) / 2;
        if (y == -1) py = (sh - hh) / 2;
    }
    w->x = px; w->y = py;
    SetWindowPos(hwnd, NULL, px, py, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
}

void fab_window_set_title(void* p, const char* title) {
    if (!p) return;
    FabWindow* w = (FabWindow*)p;
    fab_setstr(&w->title, title);
    HWND hwnd = (HWND)w->handle;
    if (hwnd) SetWindowTextA(hwnd, w->title);
}

void fab_window_set_icon(void* p, const char* path) {
    if (!p) return;
    FabWindow* w = (FabWindow*)p;
    fab_setstr(&w->icon, path);
    HWND hwnd = (HWND)w->handle;
    if (!hwnd || !w->icon || !w->icon[0]) return;
    HICON icon = (HICON)LoadImageA(NULL, w->icon, IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE);
    if (icon) {
        SendMessageA(hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
        SendMessageA(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);
    }
}
const char* fab_window_get_title(void* p) { return fab_dup((p && ((FabWindow*)p)->title) ? ((FabWindow*)p)->title : ""); }
int32_t fab_window_get_width(void* p)  { return p ? ((FabWindow*)p)->w : 0; }
int32_t fab_window_get_height(void* p) { return p ? ((FabWindow*)p)->h : 0; }
int32_t fab_window_get_x(void* p)      { return p ? ((FabWindow*)p)->x : 0; }
int32_t fab_window_get_y(void* p)      { return p ? ((FabWindow*)p)->y : 0; }
void fab_window_set_x(void* p, int32_t x) { if(!p) return; FabWindow* w=(FabWindow*)p; fab_window_set_position(p, x, w->y); }
void fab_window_set_y(void* p, int32_t y) { if(!p) return; FabWindow* w=(FabWindow*)p; fab_window_set_position(p, w->x, y); }
void fab_window_close(void* p) {
    if (!p) return; FabWindow* w=(FabWindow*)p; w->closed=true;
    HWND hwnd=(HWND)w->handle; if(hwnd && IsWindow(hwnd)) DestroyWindow(hwnd);
}

bool fab_window_is_closed(void* p) {
    if (!p) return true;
    FabWindow* w = (FabWindow*)p;
    fab_gui_pump();
    HWND hwnd = (HWND)w->handle;
    return w->closed || hwnd == NULL;
}

void fab_window_show(void* p) {
    if (!p) return;
    FabWindow* w = (FabWindow*)p;
    w->visible = true;
    HWND hwnd = (HWND)w->handle;
    if (hwnd) { ShowWindow(hwnd, SW_SHOW); UpdateWindow(hwnd); }
}
void fab_window_hide(void* p) { if(!p) return; FabWindow* w=(FabWindow*)p; w->visible=false; HWND hwnd=(HWND)w->handle; if(hwnd) ShowWindow(hwnd, SW_HIDE); }
void fab_window_minimize(void* p) { if(!p) return; HWND hwnd=(HWND)((FabWindow*)p)->handle; if(hwnd) ShowWindow(hwnd, SW_MINIMIZE); }
void fab_window_maximize(void* p) { if(!p) return; HWND hwnd=(HWND)((FabWindow*)p)->handle; if(hwnd) ShowWindow(hwnd, SW_MAXIMIZE); }
void fab_window_restore(void* p) { if(!p) return; HWND hwnd=(HWND)((FabWindow*)p)->handle; if(hwnd) ShowWindow(hwnd, SW_RESTORE); }
void fab_window_center(void* p) { fab_window_set_position(p, -1, -1); }
void fab_window_set_visible(void* p, bool v) { if(v) fab_window_show(p); else fab_window_hide(p); }
bool fab_window_get_visible(void* p) { if(!p) return false; HWND hwnd=(HWND)((FabWindow*)p)->handle; return hwnd ? IsWindowVisible(hwnd) != 0 : false; }
void fab_window_focus(void* p) { if(!p) return; HWND hwnd=(HWND)((FabWindow*)p)->handle; if(hwnd) { SetForegroundWindow(hwnd); SetFocus(hwnd); } }
void fab_window_set_enabled(void* p, bool v) { if(!p) return; FabWindow* w=(FabWindow*)p; w->enabled=v; HWND hwnd=(HWND)w->handle; if(hwnd) EnableWindow(hwnd, v ? TRUE : FALSE); }
bool fab_window_get_enabled(void* p) { if(!p) return false; FabWindow* w=(FabWindow*)p; HWND hwnd=(HWND)w->handle; return hwnd ? IsWindowEnabled(hwnd) != 0 : w->enabled; }
void fab_window_set_topmost(void* p, bool v) { if(!p) return; FabWindow* w=(FabWindow*)p; w->topmost=v; HWND hwnd=(HWND)w->handle; if(hwnd) SetWindowPos(hwnd, v?HWND_TOPMOST:HWND_NOTOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE); }
bool fab_window_get_topmost(void* p) { return p ? ((FabWindow*)p)->topmost : false; }
void fab_window_resize(void* p, int32_t w, int32_t h) { fab_window_set_size(p,w,h); }
void fab_window_move(void* p, int32_t x, int32_t y) { fab_window_set_position(p,x,y); }
const char* fab_window_get_icon(void* p) { return fab_dup((p && ((FabWindow*)p)->icon) ? ((FabWindow*)p)->icon : ""); }
bool fab_window_is_minimized(void* p) { if(!p) return false; HWND hwnd=(HWND)((FabWindow*)p)->handle; return hwnd ? IsIconic(hwnd) != 0 : false; }
bool fab_window_is_maximized(void* p) { if(!p) return false; HWND hwnd=(HWND)((FabWindow*)p)->handle; return hwnd ? IsZoomed(hwnd) != 0 : false; }
void fab_window_redraw(void* p) { if(!p) return; HWND hwnd=(HWND)((FabWindow*)p)->handle; if(hwnd){ InvalidateRect(hwnd,NULL,TRUE); UpdateWindow(hwnd);} }
void fab_window_set_bounds(void* p, int32_t x,int32_t y,int32_t w,int32_t h){ fab_window_set_position(p,x,y); fab_window_set_size(p,w,h); }
void fab_window_bring_to_front(void* p){ fab_window_focus(p); }
void fab_window_send_to_back(void* p){ if(!p) return; HWND hwnd=(HWND)((FabWindow*)p)->handle; if(hwnd) SetWindowPos(hwnd,HWND_BOTTOM,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE); }
bool fab_window_is_open(void* p){ return !fab_window_is_closed(p); }
void fab_window_update(void* p){ fab_window_redraw(p); }
void fab_window_toggle_visible(void* p){ if(!p) return; if(fab_window_get_visible(p)) fab_window_hide(p); else fab_window_show(p); }
void fab_window_toggle_topmost(void* p){ if(!p) return; fab_window_set_topmost(p, !fab_window_get_topmost(p)); }

void fab_window_poll(void* p) {
    (void)p;
    fab_gui_pump();
    MsgWaitForMultipleObjects(0, NULL, FALSE, 16, QS_ALLINPUT);
}

void* fab_label_new(void) {
    FabLabel* l = (FabLabel*)calloc(1, sizeof(FabLabel));
    l->text = fab_dup("");
    l->x = 0; l->y = 0; l->w = 300; l->h = 24; l->visible=true; l->enabled=true;
    return l;
}

void fab_label_free(void* p) {
    if (!p) return;
    FabLabel* l = (FabLabel*)p;
    HWND hwnd = (HWND)l->handle;
    if (hwnd && IsWindow(hwnd)) DestroyWindow(hwnd);
    if (l->text) free(l->text);
    free(l);
}

static void fab_label_realize(FabLabel* l) {
    if (!l || !l->owner) return;
    HWND parent = (HWND)l->owner->handle;
    if (!parent) return;
    HWND hwnd = (HWND)l->handle;
    if (hwnd && IsWindow(hwnd)) { SetWindowTextA(hwnd, l->text ? l->text : ""); return; }
    hwnd = CreateWindowExA(0, "STATIC", l->text ? l->text : "",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        l->x, l->y, l->w > 0 ? l->w : 300, l->h > 0 ? l->h : 24,
        parent, NULL, GetModuleHandleA(NULL), NULL);
    l->handle = hwnd;
    ShowWindow(hwnd, l->visible ? SW_SHOW : SW_HIDE);
    EnableWindow(hwnd, l->enabled ? TRUE : FALSE);
}

void fab_label_attach(void* p, void* win) {
    if (!p) return;
    FabLabel* l = (FabLabel*)p;
    l->owner = (FabWindow*)win;
    fab_label_realize(l);
}

void fab_label_set_position(void* p, int32_t x, int32_t y) {
    if (!p) return;
    FabLabel* l = (FabLabel*)p;
    l->x = x; l->y = y;
    if (!l->owner) l->owner = g_lastWindow;
    fab_label_realize(l);
    HWND hwnd = (HWND)l->handle;
    if (hwnd && IsWindow(hwnd)) SetWindowPos(hwnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
}

void fab_label_set_text(void* p, const char* text) {
    if (!p) return;
    FabLabel* l = (FabLabel*)p;
    fab_setstr(&l->text, text);
    if (!l->owner) l->owner = g_lastWindow;
    fab_label_realize(l);
    HWND hwnd = (HWND)l->handle;
    if (hwnd && IsWindow(hwnd)) SetWindowTextA(hwnd, l->text);
}
const char* fab_label_get_text(void* p) { return fab_dup((p && ((FabLabel*)p)->text) ? ((FabLabel*)p)->text : ""); }
int32_t fab_label_get_x(void* p) { return p ? ((FabLabel*)p)->x : 0; }
int32_t fab_label_get_y(void* p) { return p ? ((FabLabel*)p)->y : 0; }
void fab_label_set_x(void* p, int32_t x) { if(!p) return; FabLabel* l=(FabLabel*)p; fab_label_set_position(p, x, l->y); }
void fab_label_set_y(void* p, int32_t y) { if(!p) return; FabLabel* l=(FabLabel*)p; fab_label_set_position(p, l->x, y); }
void fab_label_hide(void* p) { if(!p) return; HWND hwnd=(HWND)((FabLabel*)p)->handle; if(hwnd) ShowWindow(hwnd, SW_HIDE); }
void fab_label_show(void* p) { if(!p) return; FabLabel* l=(FabLabel*)p; if(!l->owner) l->owner=g_lastWindow; fab_label_realize(l); HWND hwnd=(HWND)l->handle; if(hwnd) ShowWindow(hwnd, SW_SHOW); }
void fab_label_set_visible(void* p, bool v) { if(!p) return; ((FabLabel*)p)->visible=v; if(v) fab_label_show(p); else fab_label_hide(p); }
bool fab_label_get_visible(void* p) { if(!p) return false; return ((FabLabel*)p)->visible; }
void fab_label_set_enabled(void* p, bool v) { if(!p) return; FabLabel* l=(FabLabel*)p; l->enabled=v; HWND hwnd=(HWND)l->handle; if(hwnd) EnableWindow(hwnd, v?TRUE:FALSE); }
bool fab_label_get_enabled(void* p) { if(!p) return false; return ((FabLabel*)p)->enabled; }
void fab_label_set_size(void* p, int32_t w, int32_t h) { if(!p) return; FabLabel* l=(FabLabel*)p; l->w=w; l->h=h; if(!l->owner) l->owner=g_lastWindow; fab_label_realize(l); HWND hwnd=(HWND)l->handle; if(hwnd && IsWindow(hwnd)) SetWindowPos(hwnd,NULL,0,0,w,h,SWP_NOMOVE|SWP_NOZORDER); }
int32_t fab_label_get_width(void* p) { return p ? ((FabLabel*)p)->w : 0; }
int32_t fab_label_get_height(void* p) { return p ? ((FabLabel*)p)->h : 0; }
void fab_label_set_width(void* p, int32_t w) { if(!p) return; FabLabel* l=(FabLabel*)p; fab_label_set_size(p,w,l->h); }
void fab_label_set_height(void* p, int32_t h) { if(!p) return; FabLabel* l=(FabLabel*)p; fab_label_set_size(p,l->w,h); }

void* fab_button_new(void) {
    FabButton* b = (FabButton*)calloc(1, sizeof(FabButton));
    b->text = fab_dup("Button");
    b->x = 0; b->y = 0; b->w = 100; b->h = 30;
    b->clicked = false; b->visible=true; b->enabled=true;
    return b;
}

void fab_button_free(void* p) {
    if (!p) return;
    FabButton* b = (FabButton*)p;
    HWND hwnd = (HWND)b->handle;
    if (hwnd && IsWindow(hwnd)) {
        RemovePropA(hwnd, "FAB_BTN");
        DestroyWindow(hwnd);
    }
    if (b->text) free(b->text);
    free(b);
}

static void fab_button_realize(FabButton* b) {
    if (!b || !b->owner) return;
    HWND parent = (HWND)b->owner->handle;
    if (!parent) return;
    HWND hwnd = (HWND)b->handle;
    if (hwnd && IsWindow(hwnd)) {
        SetWindowTextA(hwnd, b->text ? b->text : "");
        return;
    }
    hwnd = CreateWindowExA(0, "BUTTON", b->text ? b->text : "Button",
        WS_TABSTOP | WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON,
        b->x, b->y, b->w > 0 ? b->w : 100, b->h > 0 ? b->h : 30,
        parent, NULL, GetModuleHandleA(NULL), NULL);
    b->handle = hwnd;
    if (hwnd) { SetPropA(hwnd, "FAB_BTN", (HANDLE)b); ShowWindow(hwnd, b->visible?SW_SHOW:SW_HIDE); EnableWindow(hwnd, b->enabled?TRUE:FALSE); }
}

void fab_button_attach(void* p, void* win) {
    if (!p) return;
    FabButton* b = (FabButton*)p;
    b->owner = (FabWindow*)win;
    fab_button_realize(b);
}

void fab_button_set_position(void* p, int32_t x, int32_t y) {
    if (!p) return;
    FabButton* b = (FabButton*)p;
    b->x = x; b->y = y;
    if (!b->owner) b->owner = g_lastWindow;
    fab_button_realize(b);
    HWND hwnd = (HWND)b->handle;
    if (hwnd && IsWindow(hwnd)) SetWindowPos(hwnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
}

void fab_button_set_size(void* p, int32_t w, int32_t h) {
    if (!p) return;
    FabButton* b = (FabButton*)p;
    b->w = w; b->h = h;
    if (!b->owner) b->owner = g_lastWindow;
    fab_button_realize(b);
    HWND hwnd = (HWND)b->handle;
    if (hwnd && IsWindow(hwnd)) SetWindowPos(hwnd, NULL, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER);
}

void fab_button_set_text(void* p, const char* text) {
    if (!p) return;
    FabButton* b = (FabButton*)p;
    fab_setstr(&b->text, text);
    if (!b->owner) b->owner = g_lastWindow;
    fab_button_realize(b);
    HWND hwnd = (HWND)b->handle;
    if (hwnd && IsWindow(hwnd)) SetWindowTextA(hwnd, b->text);
}

bool fab_button_is_clicked(void* p) {
    if (!p) return false;
    FabButton* b = (FabButton*)p;
    fab_gui_pump();
    bool v = b->clicked;
    b->clicked = false;
    return v;
}
const char* fab_button_get_text(void* p) { return fab_dup((p && ((FabButton*)p)->text) ? ((FabButton*)p)->text : ""); }
int32_t fab_button_get_x(void* p) { return p ? ((FabButton*)p)->x : 0; }
int32_t fab_button_get_y(void* p) { return p ? ((FabButton*)p)->y : 0; }
int32_t fab_button_get_width(void* p) { return p ? ((FabButton*)p)->w : 0; }
int32_t fab_button_get_height(void* p) { return p ? ((FabButton*)p)->h : 0; }
void fab_button_set_x(void* p, int32_t x) { if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_position(p, x, b->y); }
void fab_button_set_y(void* p, int32_t y) { if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_position(p, b->x, y); }
void fab_button_set_width(void* p, int32_t w) { if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_size(p, w, b->h); }
void fab_button_set_height(void* p, int32_t h) { if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_size(p, b->w, h); }
void fab_button_hide(void* p) { if(!p) return; HWND hwnd=(HWND)((FabButton*)p)->handle; if(hwnd) ShowWindow(hwnd, SW_HIDE); }
void fab_button_show(void* p) { if(!p) return; FabButton* b=(FabButton*)p; if(!b->owner) b->owner=g_lastWindow; fab_button_realize(b); HWND hwnd=(HWND)b->handle; if(hwnd) ShowWindow(hwnd, SW_SHOW); }
void fab_button_set_visible(void* p, bool v) { if(!p) return; ((FabButton*)p)->visible=v; if(v) fab_button_show(p); else fab_button_hide(p); }
bool fab_button_get_visible(void* p) { if(!p) return false; return ((FabButton*)p)->visible; }
void fab_button_set_enabled(void* p, bool v) { if(!p) return; FabButton* b=(FabButton*)p; b->enabled=v; HWND hwnd=(HWND)b->handle; if(hwnd) EnableWindow(hwnd, v ? TRUE : FALSE); }
bool fab_button_get_enabled(void* p) { if(!p) return false; return ((FabButton*)p)->enabled; }
void fab_button_click(void* p) { if(!p) return; FabButton* b=(FabButton*)p; b->clicked = true; }
void fab_button_focus(void* p) { if(!p) return; HWND hwnd=(HWND)((FabButton*)p)->handle; if(hwnd) SetFocus(hwnd); }
void fab_button_toggle_visible(void* p){ if(!p) return; fab_button_set_visible(p, !fab_button_get_visible(p)); }
void fab_button_toggle_enabled(void* p){ if(!p) return; fab_button_set_enabled(p, !fab_button_get_enabled(p)); }
void fab_button_set_bounds(void* p,int32_t x,int32_t y,int32_t w,int32_t h){ fab_button_set_position(p,x,y); fab_button_set_size(p,w,h); }
bool fab_button_is_pressed(void* p){ if(!p) return false; HWND hwnd=(HWND)((FabButton*)p)->handle; return hwnd ? ((SendMessageA(hwnd,BM_GETSTATE,0,0) & BST_PUSHED) != 0) : false; }

void fab_window_enable(void* p) { fab_window_set_enabled(p, true); }
void fab_window_disable(void* p) { fab_window_set_enabled(p, false); }
void fab_window_set_size_pos(void* p, int32_t x, int32_t y, int32_t w, int32_t h) { fab_window_set_position(p,x,y); fab_window_set_size(p,w,h); }
bool fab_window_is_visible(void* p) { return fab_window_get_visible(p); }
bool fab_window_is_enabled(void* p) { return fab_window_get_enabled(p); }
bool fab_window_is_topmost(void* p) { return fab_window_get_topmost(p); }

void fab_label_move(void* p, int32_t x, int32_t y) { fab_label_set_position(p,x,y); }
void fab_label_resize(void* p, int32_t w, int32_t h) { fab_label_set_size(p,w,h); }
void fab_label_enable(void* p) { fab_label_set_enabled(p,true); }
void fab_label_disable(void* p) { fab_label_set_enabled(p,false); }
bool fab_label_is_visible(void* p) { return fab_label_get_visible(p); }
bool fab_label_is_enabled(void* p) { return fab_label_get_enabled(p); }
void fab_label_toggle_visible(void* p){ if(!p) return; fab_label_set_visible(p, !fab_label_get_visible(p)); }
void fab_label_clear(void* p){ fab_label_set_text(p, ""); }
void fab_label_set_bounds(void* p,int32_t x,int32_t y,int32_t w,int32_t h){ fab_label_set_position(p,x,y); fab_label_set_size(p,w,h); }

void fab_button_move(void* p, int32_t x, int32_t y) { fab_button_set_position(p,x,y); }
void fab_button_resize(void* p, int32_t w, int32_t h) { fab_button_set_size(p,w,h); }
void fab_button_enable(void* p) { fab_button_set_enabled(p,true); }
void fab_button_disable(void* p) { fab_button_set_enabled(p,false); }
bool fab_button_is_visible(void* p) { return fab_button_get_visible(p); }
bool fab_button_is_enabled(void* p) { return fab_button_get_enabled(p); }

#elif defined(__linux__)
/* Linux backend (X11 via dlopen). No link-time X11 dependency. */
#include <dlfcn.h>
#include <unistd.h>
#include <sys/select.h>
#include <stdint.h>

typedef unsigned long XID;
typedef XID Window;
typedef XID Drawable;
typedef XID Atom;
typedef void Display;
typedef unsigned long XPixel;
typedef struct { int type; long serial; int send_event; Display* display; Window window; Atom message_type; int format; union { char b[20]; short s[10]; long l[5]; } data; } XClientMessageEvent;
typedef struct { int type; Display* display; Window window; int x,y,width,height; } XConfigureEvent;
typedef struct { int type; Display* display; Window window; } XDestroyWindowEvent;
typedef struct { int type; Display* display; Window window; unsigned int button; } XButtonEvent;
typedef union { int type; XClientMessageEvent xclient; XConfigureEvent xconfigure; XDestroyWindowEvent xdestroywindow; XButtonEvent xbutton; long pad[24]; } XEvent;
typedef struct { long flags; int x,y,width,height; } XSizeHints;
static Display* g_dpy = NULL;
static int g_screen = 0;
static Atom g_wm_delete = 0;
static FabWindow* g_lastWindow = NULL;
static void* g_x11 = NULL;

static Display* (*pXOpenDisplay)(const char*) = NULL;
static int (*pXDefaultScreen)(Display*) = NULL;
static Window (*pXRootWindow)(Display*,int) = NULL;
static Window (*pXCreateSimpleWindow)(Display*,Window,int,int,unsigned,unsigned,unsigned,unsigned long,unsigned long) = NULL;
static int (*pXSelectInput)(Display*,Window,long) = NULL;
static int (*pXMapWindow)(Display*,Window) = NULL;
static int (*pXUnmapWindow)(Display*,Window) = NULL;
static int (*pXDestroyWindow)(Display*,Window) = NULL;
static int (*pXResizeWindow)(Display*,Window,unsigned,unsigned) = NULL;
static int (*pXMoveWindow)(Display*,Window,int,int) = NULL;
static int (*pXMoveResizeWindow)(Display*,Window,int,int,unsigned,unsigned) = NULL;
static int (*pXStoreName)(Display*,Window,const char*) = NULL;
static int (*pXFlush)(Display*) = NULL;
static int (*pXPending)(Display*) = NULL;
static int (*pXNextEvent)(Display*,XEvent*) = NULL;
static Atom (*pXInternAtom)(Display*,const char*,int) = NULL;
static int (*pXSetWMProtocols)(Display*,Window,Atom*,int) = NULL;
static int (*pXDrawString)(Display*,Drawable,void*,int,int,const char*,int) = NULL;
static void* (*pXCreateGC)(Display*,Drawable,unsigned long,const void*) = NULL;
static int (*pXFreeGC)(Display*,void*) = NULL;
static int (*pXSetForeground)(Display*,void*,unsigned long) = NULL;
static int (*pXClearWindow)(Display*,Window) = NULL;
static int (*pXClearArea)(Display*,Window,int,int,unsigned,unsigned,int) = NULL;
static int (*pXDrawRectangle)(Display*,Drawable,void*,int,int,unsigned,unsigned) = NULL;
static unsigned long (*pXBlackPixel)(Display*,int) = NULL;
static unsigned long (*pXWhitePixel)(Display*,int) = NULL;
static int (*pXDisplayWidth)(Display*,int) = NULL;
static int (*pXDisplayHeight)(Display*,int) = NULL;
static int (*pXConnectionNumber)(Display*) = NULL;
static int (*pXIconifyWindow)(Display*,Window,int) = NULL;
static int (*pXRaiseWindow)(Display*,Window) = NULL;
static int (*pXLowerWindow)(Display*,Window) = NULL;
static int (*pXSetInputFocus)(Display*,Window,int,unsigned long) = NULL;
static int (*pXChangeProperty)(Display*,Window,Atom,Atom,int,int,const unsigned char*,int) = NULL;
static int (*pXGetWindowProperty)(Display*,Window,Atom,long,long,int,Atom,Atom*,int*,unsigned long*,unsigned long*,unsigned char**) = NULL;
static int (*pXFree)(void*) = NULL;
static int (*pXSendEvent)(Display*,Window,int,long,XEvent*) = NULL;

static int fab_x11_load(void){
    if(g_x11) return g_dpy != NULL;
    g_x11 = dlopen("libX11.so.6", RTLD_LAZY);
    if(!g_x11) g_x11 = dlopen("libX11.so", RTLD_LAZY);
    if(!g_x11) return 0;
    #define L(n,t) p##n = (t)dlsym(g_x11, #n)
    L(XOpenDisplay, Display*(*)(const char*));
    L(XDefaultScreen, int(*)(Display*));
    L(XRootWindow, Window(*)(Display*,int));
    L(XCreateSimpleWindow, Window(*)(Display*,Window,int,int,unsigned,unsigned,unsigned,unsigned long,unsigned long));
    L(XSelectInput, int(*)(Display*,Window,long));
    L(XMapWindow, int(*)(Display*,Window));
    L(XUnmapWindow, int(*)(Display*,Window));
    L(XDestroyWindow, int(*)(Display*,Window));
    L(XResizeWindow, int(*)(Display*,Window,unsigned,unsigned));
    L(XMoveWindow, int(*)(Display*,Window,int,int));
    L(XMoveResizeWindow, int(*)(Display*,Window,int,int,unsigned,unsigned));
    L(XStoreName, int(*)(Display*,Window,const char*));
    L(XFlush, int(*)(Display*));
    L(XPending, int(*)(Display*));
    L(XNextEvent, int(*)(Display*,XEvent*));
    L(XInternAtom, Atom(*)(Display*,const char*,int));
    L(XSetWMProtocols, int(*)(Display*,Window,Atom*,int));
    L(XDrawString, int(*)(Display*,Drawable,void*,int,int,const char*,int));
    L(XCreateGC, void*(*)(Display*,Drawable,unsigned long,const void*));
    L(XFreeGC, int(*)(Display*,void*));
    L(XSetForeground, int(*)(Display*,void*,unsigned long));
    L(XClearWindow, int(*)(Display*,Window));
    L(XClearArea, int(*)(Display*,Window,int,int,unsigned,unsigned,int));
    L(XDrawRectangle, int(*)(Display*,Drawable,void*,int,int,unsigned,unsigned));
    L(XBlackPixel, unsigned long(*)(Display*,int));
    L(XWhitePixel, unsigned long(*)(Display*,int));
    L(XDisplayWidth, int(*)(Display*,int));
    L(XDisplayHeight, int(*)(Display*,int));
    L(XConnectionNumber, int(*)(Display*));
    L(XIconifyWindow, int(*)(Display*,Window,int));
    L(XRaiseWindow, int(*)(Display*,Window));
    L(XLowerWindow, int(*)(Display*,Window));
    L(XSetInputFocus, int(*)(Display*,Window,int,unsigned long));
    L(XChangeProperty, int(*)(Display*,Window,Atom,Atom,int,int,const unsigned char*,int));
    L(XGetWindowProperty, int(*)(Display*,Window,Atom,long,long,int,Atom,Atom*,int*,unsigned long*,unsigned long*,unsigned char**));
    L(XFree, int(*)(void*));
    L(XSendEvent, int(*)(Display*,Window,int,long,XEvent*));
    #undef L
    if(!pXOpenDisplay) return 0;
    g_dpy = pXOpenDisplay(NULL);
    if(!g_dpy) return 0;
    g_screen = pXDefaultScreen ? pXDefaultScreen(g_dpy) : 0;
    g_wm_delete = pXInternAtom ? pXInternAtom(g_dpy, "WM_DELETE_WINDOW", 0) : 0;
    return 1;
}

static void fab_gui_ensure_display(void){ fab_x11_load(); }

static void fab_gui_pump(void) {
    if (!g_dpy || !pXPending || !pXNextEvent) return;
    while (pXPending(g_dpy) > 0) {
        XEvent ev; memset(&ev,0,sizeof(ev));
        pXNextEvent(g_dpy, &ev);
        if (ev.type == 33) { /* ClientMessage */
            FabWindow* w = g_lastWindow;
            if (w && (Atom)ev.xclient.data.l[0] == g_wm_delete) w->closed = true;
        } else if (ev.type == 17) { /* DestroyNotify */
            FabWindow* w = g_lastWindow;
            if (w && w->handle == (void*)(uintptr_t)ev.xdestroywindow.window) { w->closed = true; w->handle = NULL; }
        } else if (ev.type == 4) { /* ButtonPress */
            FabWindow* w = g_lastWindow; (void)w;
            Window child = ev.xbutton.window;
            Atom a = pXInternAtom ? pXInternAtom(g_dpy, "FAB_BTN_PTR", 0) : 0;
            Atom type=0; int fmt=0; unsigned long n=0,left=0; unsigned char* data=NULL;
            if (pXGetWindowProperty && pXGetWindowProperty(g_dpy, child, a, 0, sizeof(long)/4, 0, 0, &type,&fmt,&n,&left,&data)==0 && data) {
                long ptrv = 0; memcpy(&ptrv, data, sizeof(long)); if(pXFree) pXFree(data);
                FabButton* b = (FabButton*)(uintptr_t)ptrv;
                if (b && b->enabled) b->clicked = true;
            }
        } else if (ev.type == 22) { /* ConfigureNotify */
            FabWindow* w = g_lastWindow;
            if (w && w->handle == (void*)(uintptr_t)ev.xconfigure.window) {
                w->x = ev.xconfigure.x; w->y = ev.xconfigure.y; w->w = ev.xconfigure.width; w->h = ev.xconfigure.height;
            }
        } else if (ev.type == 12) { /* Expose */ }
    }
}

static void fab_apply_window_hints(FabWindow* w) {
    if (!g_dpy || !w || !w->handle) return;
    Window win = (Window)(uintptr_t)w->handle;
    if(pXStoreName) pXStoreName(g_dpy, win, w->title ? w->title : "Window");
    if(pXSetWMProtocols && g_wm_delete) pXSetWMProtocols(g_dpy, win, &g_wm_delete, 1);
}

void* fab_window_new(void) {
    fab_gui_ensure_display();
    FabWindow* w=(FabWindow*)calloc(1,sizeof(FabWindow));
    w->w=400; w->h=400; w->x=100; w->y=100;
    w->title=fab_dup("Window"); w->icon=fab_dup(""); w->visible=true; w->enabled=true; w->topmost=false;
    if (!g_dpy || !pXCreateSimpleWindow) { w->closed = true; g_lastWindow = w; return w; }
    Window root = pXRootWindow ? pXRootWindow(g_dpy,g_screen) : 0;
    Window win = pXCreateSimpleWindow(g_dpy, root, w->x, w->y, (unsigned)w->w, (unsigned)w->h,
                                     0, pXBlackPixel?pXBlackPixel(g_dpy,g_screen):0, pXWhitePixel?pXWhitePixel(g_dpy,g_screen):0xFFFFFF);
    w->handle = (void*)(uintptr_t)win;
    g_lastWindow = w;
    if(pXSelectInput) pXSelectInput(g_dpy, win, (1L<<15) | (1L<<17) | (1L<<0)); /* Exposure|StructureNotify|KeyPress */
    fab_apply_window_hints(w);
    if(pXMapWindow) pXMapWindow(g_dpy, win);
    if(pXFlush) pXFlush(g_dpy);
    return w;
}
void fab_window_free(void* p){ if(!p) return; FabWindow* w=(FabWindow*)p; if(g_dpy && w->handle && pXDestroyWindow){ pXDestroyWindow(g_dpy,(Window)(uintptr_t)w->handle); if(pXFlush)pXFlush(g_dpy);} w->handle=NULL; if(w->title) free(w->title); if(w->icon) free(w->icon); free(w);} 
void fab_window_set_size(void* p, int32_t width, int32_t height){ if(!p) return; FabWindow* w=(FabWindow*)p; w->w=width; w->h=height; if(g_dpy && w->handle && pXResizeWindow){ pXResizeWindow(g_dpy,(Window)(uintptr_t)w->handle,(unsigned)width,(unsigned)height); if(pXFlush)pXFlush(g_dpy);} }
void fab_window_set_width(void* p, int32_t width){ if(!p) return; fab_window_set_size(p,width,((FabWindow*)p)->h); }
void fab_window_set_height(void* p, int32_t height){ if(!p) return; fab_window_set_size(p,((FabWindow*)p)->w,height); }
void fab_window_set_position(void* p, int32_t x, int32_t y){ if(!p) return; FabWindow* w=(FabWindow*)p; if(x==-1||y==-1){ if(g_dpy && pXDisplayWidth){ int sw=pXDisplayWidth(g_dpy,g_screen), sh=pXDisplayHeight(g_dpy,g_screen); if(x==-1) x=(sw-w->w)/2; if(y==-1) y=(sh-w->h)/2; } else { if(x==-1) x=100; if(y==-1) y=100; } } w->x=x; w->y=y; if(g_dpy && w->handle && pXMoveWindow){ pXMoveWindow(g_dpy,(Window)(uintptr_t)w->handle,x,y); if(pXFlush)pXFlush(g_dpy);} }
void fab_window_set_title(void* p, const char* title){ if(!p) return; FabWindow* w=(FabWindow*)p; fab_setstr(&w->title,title); if(g_dpy && w->handle && pXStoreName){ pXStoreName(g_dpy,(Window)(uintptr_t)w->handle,w->title); if(pXFlush)pXFlush(g_dpy);} }
void fab_window_set_icon(void* p, const char* path){ if(!p) return; fab_setstr(&((FabWindow*)p)->icon,path); }
bool fab_window_is_closed(void* p){ if(!p) return true; fab_gui_pump(); FabWindow* w=(FabWindow*)p; return w->closed || w->handle==NULL; }
void fab_window_show(void* p){ if(!p) return; FabWindow* w=(FabWindow*)p; w->visible=true; if(g_dpy && w->handle && pXMapWindow){ pXMapWindow(g_dpy,(Window)(uintptr_t)w->handle); if(pXFlush)pXFlush(g_dpy);} }
void fab_window_hide(void* p){ if(!p) return; FabWindow* w=(FabWindow*)p; w->visible=false; if(g_dpy && w->handle && pXUnmapWindow){ pXUnmapWindow(g_dpy,(Window)(uintptr_t)w->handle); if(pXFlush)pXFlush(g_dpy);} }
void fab_window_poll(void* p){ (void)p; fab_gui_pump(); if(!g_dpy || !pXPending){ usleep(16000); return; } if(pXPending(g_dpy)==0 && pXConnectionNumber){ int fd=pXConnectionNumber(g_dpy); fd_set rfds; FD_ZERO(&rfds); FD_SET(fd,&rfds); struct timeval tv; tv.tv_sec=0; tv.tv_usec=16000; select(fd+1,&rfds,NULL,NULL,&tv);} }
const char* fab_window_get_title(void* p){ return fab_dup((p && ((FabWindow*)p)->title) ? ((FabWindow*)p)->title : ""); }
int32_t fab_window_get_width(void* p){ return p ? ((FabWindow*)p)->w : 0; }
int32_t fab_window_get_height(void* p){ return p ? ((FabWindow*)p)->h : 0; }
int32_t fab_window_get_x(void* p){ return p ? ((FabWindow*)p)->x : 0; }
int32_t fab_window_get_y(void* p){ return p ? ((FabWindow*)p)->y : 0; }
void fab_window_set_x(void* p, int32_t x){ if(!p) return; FabWindow* w=(FabWindow*)p; fab_window_set_position(p,x,w->y); }
void fab_window_set_y(void* p, int32_t y){ if(!p) return; FabWindow* w=(FabWindow*)p; fab_window_set_position(p,w->x,y); }
void fab_window_close(void* p){ if(!p) return; FabWindow* w=(FabWindow*)p; w->closed=true; if(g_dpy && w->handle && pXDestroyWindow){ pXDestroyWindow(g_dpy,(Window)(uintptr_t)w->handle); if(pXFlush)pXFlush(g_dpy); w->handle=NULL; } }
void fab_window_minimize(void* p){ if(!p||!g_dpy||!((FabWindow*)p)->handle||!pXIconifyWindow) return; pXIconifyWindow(g_dpy,(Window)(uintptr_t)((FabWindow*)p)->handle,g_screen); if(pXFlush)pXFlush(g_dpy); }
void fab_window_maximize(void* p){ if(!p) return; FabWindow* w=(FabWindow*)p; if(g_dpy && pXDisplayWidth){ fab_window_set_position(p,0,0); fab_window_set_size(p, pXDisplayWidth(g_dpy,g_screen), pXDisplayHeight(g_dpy,g_screen)); } }
void fab_window_restore(void* p){ if(!p) return; fab_window_show(p); }
void fab_window_center(void* p){ fab_window_set_position(p,-1,-1); }
void fab_window_set_visible(void* p, bool v){ if(v) fab_window_show(p); else fab_window_hide(p); }
bool fab_window_get_visible(void* p){ return p ? ((FabWindow*)p)->visible : false; }
void fab_window_focus(void* p){ if(!p||!g_dpy||!((FabWindow*)p)->handle) return; if(pXRaiseWindow) pXRaiseWindow(g_dpy,(Window)(uintptr_t)((FabWindow*)p)->handle); if(pXSetInputFocus) pXSetInputFocus(g_dpy,(Window)(uintptr_t)((FabWindow*)p)->handle,1,0); if(pXFlush)pXFlush(g_dpy); }

void* fab_label_new(void){ FabLabel* l=(FabLabel*)calloc(1,sizeof(FabLabel)); l->text=fab_dup(""); l->w=300; l->h=24; l->visible=true; l->enabled=true; return l; }
void fab_label_free(void* p){ if(!p) return; FabLabel* l=(FabLabel*)p; if(g_dpy && l->handle && pXDestroyWindow){ pXDestroyWindow(g_dpy,(Window)(uintptr_t)l->handle); } if(l->text) free(l->text); free(l); }
static void fab_label_realize(FabLabel* l){ if(!l||!l->owner||!g_dpy||!l->owner->handle) return; Window parent=(Window)(uintptr_t)l->owner->handle; Window win=(Window)(uintptr_t)l->handle; if(!win && pXCreateSimpleWindow){ win=pXCreateSimpleWindow(g_dpy,parent,l->x,l->y,(unsigned)(l->w>0?l->w:300),(unsigned)(l->h>0?l->h:24),0,pXBlackPixel?pXBlackPixel(g_dpy,g_screen):0,pXWhitePixel?pXWhitePixel(g_dpy,g_screen):0xFFFFFF); l->handle=(void*)(uintptr_t)win; if(pXSelectInput) pXSelectInput(g_dpy,win,(1L<<15)); if(l->visible && pXMapWindow) pXMapWindow(g_dpy,win); } else if(win && pXMoveResizeWindow) { pXMoveResizeWindow(g_dpy,win,l->x,l->y,(unsigned)(l->w>0?l->w:300),(unsigned)(l->h>0?l->h:24)); }
    if(win && pXCreateGC){ void* gc=pXCreateGC(g_dpy,win,0,NULL); if(gc){ if(pXSetForeground) pXSetForeground(g_dpy,gc,pXBlackPixel?pXBlackPixel(g_dpy,g_screen):0); if(pXClearWindow) pXClearWindow(g_dpy,win); if(l->text && pXDrawString) pXDrawString(g_dpy,win,gc,4,16,l->text,(int)strlen(l->text)); if(pXFreeGC) pXFreeGC(g_dpy,gc); } if(pXFlush)pXFlush(g_dpy);} }
void fab_label_attach(void* p, void* win){ if(!p) return; FabLabel* l=(FabLabel*)p; l->owner=(FabWindow*)win; fab_label_realize(l); }
void fab_label_set_position(void* p, int32_t x, int32_t y){ if(!p) return; FabLabel* l=(FabLabel*)p; l->x=x; l->y=y; fab_label_realize(l); }
void fab_label_set_text(void* p, const char* text){ if(!p) return; FabLabel* l=(FabLabel*)p; fab_setstr(&l->text,text); fab_label_realize(l); }
const char* fab_label_get_text(void* p){ return fab_dup((p && ((FabLabel*)p)->text) ? ((FabLabel*)p)->text : ""); }
int32_t fab_label_get_x(void* p){ return p ? ((FabLabel*)p)->x : 0; }
int32_t fab_label_get_y(void* p){ return p ? ((FabLabel*)p)->y : 0; }
void fab_label_set_x(void* p, int32_t x){ if(!p) return; FabLabel* l=(FabLabel*)p; fab_label_set_position(p,x,l->y); }
void fab_label_set_y(void* p, int32_t y){ if(!p) return; FabLabel* l=(FabLabel*)p; fab_label_set_position(p,l->x,y); }
void fab_label_hide(void* p){ if(!p) return; FabLabel* l=(FabLabel*)p; l->visible=false; if(g_dpy&&l->handle&&pXUnmapWindow) { pXUnmapWindow(g_dpy,(Window)(uintptr_t)l->handle); if(pXFlush)pXFlush(g_dpy);} }
void fab_label_show(void* p){ if(!p) return; FabLabel* l=(FabLabel*)p; l->visible=true; if(!l->handle) fab_label_realize(l); else if(g_dpy&&pXMapWindow){ pXMapWindow(g_dpy,(Window)(uintptr_t)l->handle); if(pXFlush)pXFlush(g_dpy);} }
void fab_label_set_visible(void* p, bool v){ if(v) fab_label_show(p); else fab_label_hide(p); }
bool fab_label_get_visible(void* p){ return p ? ((FabLabel*)p)->visible : false; }

void* fab_button_new(void){ FabButton* b=(FabButton*)calloc(1,sizeof(FabButton)); b->text=fab_dup("Button"); b->w=100; b->h=30; b->visible=true; b->enabled=true; return b; }
void fab_button_free(void* p){ if(!p) return; FabButton* b=(FabButton*)p; if(g_dpy && b->handle && pXDestroyWindow){ pXDestroyWindow(g_dpy,(Window)(uintptr_t)b->handle);} if(b->text) free(b->text); free(b); }
static void fab_button_realize(FabButton* b){ if(!b||!b->owner||!g_dpy||!b->owner->handle) return; Window parent=(Window)(uintptr_t)b->owner->handle; Window win=(Window)(uintptr_t)b->handle; if(!win && pXCreateSimpleWindow){ win=pXCreateSimpleWindow(g_dpy,parent,b->x,b->y,(unsigned)(b->w>0?b->w:100),(unsigned)(b->h>0?b->h:30),1,pXBlackPixel?pXBlackPixel(g_dpy,g_screen):0,0xD0D0D0); b->handle=(void*)(uintptr_t)win; if(pXSelectInput) pXSelectInput(g_dpy,win,(1L<<15)|(1L<<2)|(1L<<3)); if(pXInternAtom&&pXChangeProperty){ Atom a=pXInternAtom(g_dpy,"FAB_BTN_PTR",0); long ptrv=(long)(uintptr_t)b; pXChangeProperty(g_dpy,win,a,19/*XA_INTEGER*/,32,0,(unsigned char*)&ptrv,1);} if(b->visible && pXMapWindow) pXMapWindow(g_dpy,win);} else if(win && pXMoveResizeWindow) { pXMoveResizeWindow(g_dpy,win,b->x,b->y,(unsigned)(b->w>0?b->w:100),(unsigned)(b->h>0?b->h:30)); }
    if(win && pXCreateGC){ void* gc=pXCreateGC(g_dpy,win,0,NULL); if(gc){ if(pXSetForeground) pXSetForeground(g_dpy,gc,pXBlackPixel?pXBlackPixel(g_dpy,g_screen):0); if(pXClearWindow) pXClearWindow(g_dpy,win); if(pXDrawRectangle) pXDrawRectangle(g_dpy,win,gc,0,0,(unsigned)(b->w>0?b->w-1:99),(unsigned)(b->h>0?b->h-1:29)); if(b->text && pXDrawString) pXDrawString(g_dpy,win,gc,8,(b->h>0?b->h/2+4:19),b->text,(int)strlen(b->text)); if(pXFreeGC) pXFreeGC(g_dpy,gc);} if(pXFlush)pXFlush(g_dpy);} }
void fab_button_attach(void* p, void* win){ if(!p) return; FabButton* b=(FabButton*)p; b->owner=(FabWindow*)win; fab_button_realize(b); }
void fab_button_set_position(void* p, int32_t x, int32_t y){ if(!p) return; FabButton* b=(FabButton*)p; b->x=x; b->y=y; fab_button_realize(b); }
void fab_button_set_size(void* p, int32_t w, int32_t h){ if(!p) return; FabButton* b=(FabButton*)p; b->w=w; b->h=h; fab_button_realize(b); }
void fab_button_set_text(void* p, const char* text){ if(!p) return; FabButton* b=(FabButton*)p; fab_setstr(&b->text,text); fab_button_realize(b); }
bool fab_button_is_clicked(void* p){ if(!p) return false; FabButton* b=(FabButton*)p; fab_gui_pump(); bool v=b->clicked; b->clicked=false; return v; }

void fab_window_set_enabled(void* p,bool v){ if(p)((FabWindow*)p)->enabled=v; }
bool fab_window_get_enabled(void* p){ return p?((FabWindow*)p)->enabled:false; }
void fab_window_set_topmost(void* p,bool v){ if(!p) return; FabWindow* w=(FabWindow*)p; w->topmost=v; if(g_dpy && w->handle && pXInternAtom && pXSendEvent && pXRootWindow){ Atom state=pXInternAtom(g_dpy,"_NET_WM_STATE",0); Atom above=pXInternAtom(g_dpy,"_NET_WM_STATE_ABOVE",0); XEvent e; memset(&e,0,sizeof(e)); e.xclient.type=33; e.xclient.window=(Window)(uintptr_t)w->handle; e.xclient.message_type=state; e.xclient.format=32; e.xclient.data.l[0]=v?1:0; e.xclient.data.l[1]=(long)above; e.xclient.data.l[3]=1; pXSendEvent(g_dpy,pXRootWindow(g_dpy,g_screen),0,(1L<<20)|(1L<<19),&e); if(pXFlush)pXFlush(g_dpy);} }
bool fab_window_get_topmost(void* p){ return p ? ((FabWindow*)p)->topmost : false; }
void fab_window_resize(void* p,int32_t w,int32_t h){ fab_window_set_size(p,w,h); }
void fab_window_move(void* p,int32_t x,int32_t y){ fab_window_set_position(p,x,y); }
const char* fab_window_get_icon(void* p){ return fab_dup((p && ((FabWindow*)p)->icon)?((FabWindow*)p)->icon:""); }
void fab_window_enable(void* p){ fab_window_set_enabled(p,true); }
void fab_window_disable(void* p){ fab_window_set_enabled(p,false); }
void fab_window_set_size_pos(void* p,int32_t x,int32_t y,int32_t w,int32_t h){ fab_window_set_position(p,x,y); fab_window_set_size(p,w,h); }
bool fab_window_is_visible(void* p){ return fab_window_get_visible(p); }
bool fab_window_is_enabled(void* p){ return fab_window_get_enabled(p); }
bool fab_window_is_topmost(void* p){ return fab_window_get_topmost(p); }
bool fab_window_is_minimized(void* p){ (void)p; return false; }
bool fab_window_is_maximized(void* p){ (void)p; return false; }
void fab_window_redraw(void* p){ if(!p) return; FabWindow* w=(FabWindow*)p; if(g_dpy && w->handle && pXClearArea){ pXClearArea(g_dpy,(Window)(uintptr_t)w->handle,0,0,0,0,1); if(pXFlush)pXFlush(g_dpy);} }
void fab_window_set_bounds(void* p,int32_t x,int32_t y,int32_t w,int32_t h){ fab_window_set_position(p,x,y); fab_window_set_size(p,w,h); }
void fab_window_bring_to_front(void* p){ fab_window_focus(p); }
void fab_window_send_to_back(void* p){ if(!p||!g_dpy||!((FabWindow*)p)->handle||!pXLowerWindow) return; pXLowerWindow(g_dpy,(Window)(uintptr_t)((FabWindow*)p)->handle); if(pXFlush)pXFlush(g_dpy); }
bool fab_window_is_open(void* p){ return !fab_window_is_closed(p); }
void fab_window_update(void* p){ fab_window_redraw(p); }
void fab_window_toggle_visible(void* p){ if(!p) return; if(fab_window_get_visible(p)) fab_window_hide(p); else fab_window_show(p); }
void fab_window_toggle_topmost(void* p){ if(!p) return; fab_window_set_topmost(p, !fab_window_get_topmost(p)); }

void fab_label_set_enabled(void* p,bool v){ if(p)((FabLabel*)p)->enabled=v; }
bool fab_label_get_enabled(void* p){ return p?((FabLabel*)p)->enabled:false; }
void fab_label_set_size(void* p,int32_t w,int32_t h){ if(!p) return; FabLabel* l=(FabLabel*)p; l->w=w; l->h=h; fab_label_realize(l); }
int32_t fab_label_get_width(void* p){ return p?((FabLabel*)p)->w:0; }
int32_t fab_label_get_height(void* p){ return p?((FabLabel*)p)->h:0; }
void fab_label_set_width(void* p,int32_t w){ if(!p) return; FabLabel* l=(FabLabel*)p; fab_label_set_size(p,w,l->h); }
void fab_label_set_height(void* p,int32_t h){ if(!p) return; FabLabel* l=(FabLabel*)p; fab_label_set_size(p,l->w,h); }
void fab_label_move(void* p,int32_t x,int32_t y){ fab_label_set_position(p,x,y); }
void fab_label_resize(void* p,int32_t w,int32_t h){ fab_label_set_size(p,w,h); }
void fab_label_enable(void* p){ fab_label_set_enabled(p,true); }
void fab_label_disable(void* p){ fab_label_set_enabled(p,false); }
bool fab_label_is_visible(void* p){ return fab_label_get_visible(p); }
bool fab_label_is_enabled(void* p){ return fab_label_get_enabled(p); }
void fab_label_toggle_visible(void* p){ if(!p) return; fab_label_set_visible(p, !fab_label_get_visible(p)); }
void fab_label_clear(void* p){ fab_label_set_text(p, ""); }
void fab_label_set_bounds(void* p,int32_t x,int32_t y,int32_t w,int32_t h){ fab_label_set_position(p,x,y); fab_label_set_size(p,w,h); }

const char* fab_button_get_text(void* p){ return fab_dup((p && ((FabButton*)p)->text) ? ((FabButton*)p)->text : ""); }
int32_t fab_button_get_x(void* p){ return p ? ((FabButton*)p)->x : 0; }
int32_t fab_button_get_y(void* p){ return p ? ((FabButton*)p)->y : 0; }
int32_t fab_button_get_width(void* p){ return p ? ((FabButton*)p)->w : 0; }
int32_t fab_button_get_height(void* p){ return p ? ((FabButton*)p)->h : 0; }
void fab_button_set_x(void* p, int32_t x){ if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_position(p,x,b->y); }
void fab_button_set_y(void* p, int32_t y){ if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_position(p,b->x,y); }
void fab_button_set_width(void* p, int32_t w){ if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_size(p,w,b->h); }
void fab_button_set_height(void* p, int32_t h){ if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_size(p,b->w,h); }
void fab_button_hide(void* p){ if(!p) return; FabButton* b=(FabButton*)p; b->visible=false; if(g_dpy&&b->handle&&pXUnmapWindow){ pXUnmapWindow(g_dpy,(Window)(uintptr_t)b->handle); if(pXFlush)pXFlush(g_dpy);} }
void fab_button_show(void* p){ if(!p) return; FabButton* b=(FabButton*)p; b->visible=true; if(!b->handle) fab_button_realize(b); else if(g_dpy&&pXMapWindow){ pXMapWindow(g_dpy,(Window)(uintptr_t)b->handle); if(pXFlush)pXFlush(g_dpy);} }
void fab_button_set_visible(void* p, bool v){ if(v) fab_button_show(p); else fab_button_hide(p); }
bool fab_button_get_visible(void* p){ return p ? ((FabButton*)p)->visible : false; }
void fab_button_set_enabled(void* p, bool v){ if(p)((FabButton*)p)->enabled=v; }
bool fab_button_get_enabled(void* p){ return p ? ((FabButton*)p)->enabled : false; }
void fab_button_click(void* p){ if(!p) return; ((FabButton*)p)->clicked = true; }
void fab_button_focus(void* p){ if(!p||!g_dpy||!((FabButton*)p)->handle||!pXSetInputFocus) return; pXSetInputFocus(g_dpy,(Window)(uintptr_t)((FabButton*)p)->handle,1,0); if(pXFlush)pXFlush(g_dpy); }
void fab_button_move(void* p, int32_t x, int32_t y) { fab_button_set_position(p,x,y); }
void fab_button_resize(void* p, int32_t w, int32_t h) { fab_button_set_size(p,w,h); }
void fab_button_enable(void* p) { fab_button_set_enabled(p,true); }
void fab_button_disable(void* p) { fab_button_set_enabled(p,false); }
bool fab_button_is_visible(void* p) { return fab_button_get_visible(p); }
bool fab_button_is_enabled(void* p) { return fab_button_get_enabled(p); }
void fab_button_toggle_visible(void* p){ if(!p) return; fab_button_set_visible(p, !fab_button_get_visible(p)); }
void fab_button_toggle_enabled(void* p){ if(!p) return; fab_button_set_enabled(p, !fab_button_get_enabled(p)); }
void fab_button_set_bounds(void* p,int32_t x,int32_t y,int32_t w,int32_t h){ fab_button_set_position(p,x,y); fab_button_set_size(p,w,h); }
bool fab_button_is_pressed(void* p){ (void)p; return false; }
#else
/* Portable stub backend: compiles everywhere; no native window. */
static void fab_gui_pump(void) {}

void* fab_window_new(void) { FabWindow* w=(FabWindow*)calloc(1,sizeof(FabWindow)); w->w=400; w->h=400; w->title=fab_dup("Window"); w->icon=fab_dup(""); return w; }
void fab_window_free(void* p){ if(!p) return; FabWindow* w=(FabWindow*)p; if(w->title) free(w->title); if(w->icon) free(w->icon); free(w);} 
void fab_window_set_size(void* p, int32_t width, int32_t height){ if(!p) return; ((FabWindow*)p)->w=width; ((FabWindow*)p)->h=height; }
void fab_window_set_width(void* p, int32_t width){ if(!p) return; ((FabWindow*)p)->w=width; }
void fab_window_set_height(void* p, int32_t height){ if(!p) return; ((FabWindow*)p)->h=height; }
void fab_window_set_position(void* p, int32_t x, int32_t y){ if(!p) return; ((FabWindow*)p)->x=x; ((FabWindow*)p)->y=y; }
void fab_window_set_title(void* p, const char* title){ if(!p) return; fab_setstr(&((FabWindow*)p)->title,title); }
void fab_window_set_icon(void* p, const char* path){ if(!p) return; fab_setstr(&((FabWindow*)p)->icon,path); }
bool fab_window_is_closed(void* p){ if(!p) return true; fab_gui_pump(); return ((FabWindow*)p)->closed; }
void fab_window_show(void* p){ (void)p; }
void fab_window_poll(void* p){ (void)p; fab_gui_pump(); }
const char* fab_window_get_title(void* p){ return fab_dup((p && ((FabWindow*)p)->title) ? ((FabWindow*)p)->title : ""); }
int32_t fab_window_get_width(void* p){ return p ? ((FabWindow*)p)->w : 0; }
int32_t fab_window_get_height(void* p){ return p ? ((FabWindow*)p)->h : 0; }
int32_t fab_window_get_x(void* p){ return p ? ((FabWindow*)p)->x : 0; }
int32_t fab_window_get_y(void* p){ return p ? ((FabWindow*)p)->y : 0; }
void fab_window_set_x(void* p, int32_t x){ if(!p) return; FabWindow* w=(FabWindow*)p; fab_window_set_position(p,x,w->y); }
void fab_window_set_y(void* p, int32_t y){ if(!p) return; FabWindow* w=(FabWindow*)p; fab_window_set_position(p,w->x,y); }
void fab_window_close(void* p){ if(!p) return; ((FabWindow*)p)->closed = true; }
void fab_window_hide(void* p){ (void)p; }
void fab_window_minimize(void* p){ (void)p; }
void fab_window_maximize(void* p){ (void)p; }
void fab_window_restore(void* p){ (void)p; }
void fab_window_center(void* p){ fab_window_set_position(p,-1,-1); }
void fab_window_set_visible(void* p, bool v){ (void)p; (void)v; }
bool fab_window_get_visible(void* p){ (void)p; return true; }
void fab_window_focus(void* p){ (void)p; }

void* fab_label_new(void){ FabLabel* l=(FabLabel*)calloc(1,sizeof(FabLabel)); l->text=fab_dup(""); return l; }
void fab_label_free(void* p){ if(!p) return; FabLabel* l=(FabLabel*)p; if(l->text) free(l->text); free(l); }
void fab_label_attach(void* p, void* win){ if(!p) return; ((FabLabel*)p)->owner=(FabWindow*)win; }
void fab_label_set_position(void* p, int32_t x, int32_t y){ if(!p) return; FabLabel* l=(FabLabel*)p; l->x=x; l->y=y; }
void fab_label_set_text(void* p, const char* text){ if(!p) return; fab_setstr(&((FabLabel*)p)->text,text); }const char* fab_label_get_text(void* p){ return fab_dup((p && ((FabLabel*)p)->text) ? ((FabLabel*)p)->text : ""); }
int32_t fab_label_get_x(void* p){ return p ? ((FabLabel*)p)->x : 0; }
int32_t fab_label_get_y(void* p){ return p ? ((FabLabel*)p)->y : 0; }
void fab_label_set_x(void* p, int32_t x){ if(!p) return; FabLabel* l=(FabLabel*)p; fab_label_set_position(p,x,l->y); }
void fab_label_set_y(void* p, int32_t y){ if(!p) return; FabLabel* l=(FabLabel*)p; fab_label_set_position(p,l->x,y); }void fab_label_hide(void* p){ (void)p; }
void fab_label_show(void* p){ (void)p; }
void fab_label_set_visible(void* p, bool v){ (void)p; (void)v; }
bool fab_label_get_visible(void* p){ (void)p; return true; }

void* fab_button_new(void){ FabButton* b=(FabButton*)calloc(1,sizeof(FabButton)); b->text=fab_dup("Button"); b->w=100; b->h=30; return b; }
void fab_button_free(void* p){ if(!p) return; FabButton* b=(FabButton*)p; if(b->text) free(b->text); free(b); }
void fab_button_attach(void* p, void* win){ if(!p) return; ((FabButton*)p)->owner=(FabWindow*)win; }
void fab_button_set_position(void* p, int32_t x, int32_t y){ if(!p) return; FabButton* b=(FabButton*)p; b->x=x; b->y=y; }
void fab_button_set_size(void* p, int32_t w, int32_t h){ if(!p) return; FabButton* b=(FabButton*)p; b->w=w; b->h=h; }
void fab_button_set_text(void* p, const char* text){ if(!p) return; fab_setstr(&((FabButton*)p)->text,text); }
bool fab_button_is_clicked(void* p){ if(!p) return false; FabButton* b=(FabButton*)p; bool v=b->clicked; b->clicked=false; return v; }
void fab_window_set_enabled(void* p,bool v){ (void)p;(void)v; }
bool fab_window_get_enabled(void* p){ (void)p; return true; }
void fab_window_set_topmost(void* p,bool v){ (void)p;(void)v; }
bool fab_window_get_topmost(void* p){ (void)p; return false; }
void fab_window_resize(void* p,int32_t w,int32_t h){ fab_window_set_size(p,w,h); }
void fab_window_move(void* p,int32_t x,int32_t y){ fab_window_set_position(p,x,y); }
const char* fab_window_get_icon(void* p){ return fab_dup((p && ((FabWindow*)p)->icon)?((FabWindow*)p)->icon:""); }
void fab_window_enable(void* p){ fab_window_set_enabled(p,true); }
void fab_window_disable(void* p){ fab_window_set_enabled(p,false); }
void fab_window_set_size_pos(void* p,int32_t x,int32_t y,int32_t w,int32_t h){ fab_window_set_position(p,x,y); fab_window_set_size(p,w,h); }
bool fab_window_is_visible(void* p){ return fab_window_get_visible(p); }
bool fab_window_is_enabled(void* p){ return fab_window_get_enabled(p); }
bool fab_window_is_topmost(void* p){ return fab_window_get_topmost(p); }
bool fab_window_is_minimized(void* p){ (void)p; return false; }
bool fab_window_is_maximized(void* p){ (void)p; return false; }
void fab_window_redraw(void* p){ (void)p; }
void fab_window_set_bounds(void* p,int32_t x,int32_t y,int32_t w,int32_t h){ fab_window_set_position(p,x,y); fab_window_set_size(p,w,h); }
void fab_window_bring_to_front(void* p){ (void)p; }
void fab_window_send_to_back(void* p){ (void)p; }
bool fab_window_is_open(void* p){ return !fab_window_is_closed(p); }
void fab_window_update(void* p){ fab_window_redraw(p); }
void fab_window_toggle_visible(void* p){ if(!p) return; if(fab_window_get_visible(p)) fab_window_hide(p); else fab_window_show(p); }
void fab_window_toggle_topmost(void* p){ if(!p) return; fab_window_set_topmost(p, !fab_window_get_topmost(p)); }

void fab_label_set_enabled(void* p,bool v){ if(p)((FabLabel*)p)->enabled=v; }
bool fab_label_get_enabled(void* p){ return p?((FabLabel*)p)->enabled:false; }
void fab_label_set_size(void* p,int32_t w,int32_t h){ if(!p) return; FabLabel* l=(FabLabel*)p; l->w=w; l->h=h; }
int32_t fab_label_get_width(void* p){ return p?((FabLabel*)p)->w:0; }
int32_t fab_label_get_height(void* p){ return p?((FabLabel*)p)->h:0; }
void fab_label_set_width(void* p,int32_t w){ if(!p) return; ((FabLabel*)p)->w=w; }
void fab_label_set_height(void* p,int32_t h){ if(!p) return; ((FabLabel*)p)->h=h; }
void fab_label_move(void* p,int32_t x,int32_t y){ fab_label_set_position(p,x,y); }
void fab_label_resize(void* p,int32_t w,int32_t h){ fab_label_set_size(p,w,h); }
void fab_label_enable(void* p){ fab_label_set_enabled(p,true); }
void fab_label_disable(void* p){ fab_label_set_enabled(p,false); }
bool fab_label_is_visible(void* p){ return fab_label_get_visible(p); }
bool fab_label_is_enabled(void* p){ return fab_label_get_enabled(p); }
void fab_label_toggle_visible(void* p){ if(!p) return; fab_label_set_visible(p, !fab_label_get_visible(p)); }
void fab_label_clear(void* p){ fab_label_set_text(p, ""); }
void fab_label_set_bounds(void* p,int32_t x,int32_t y,int32_t w,int32_t h){ fab_label_set_position(p,x,y); fab_label_set_size(p,w,h); }

void fab_button_move(void* p,int32_t x,int32_t y){ fab_button_set_position(p,x,y); }
void fab_button_resize(void* p,int32_t w,int32_t h){ fab_button_set_size(p,w,h); }
void fab_button_enable(void* p){ fab_button_set_enabled(p,true); }
void fab_button_disable(void* p){ fab_button_set_enabled(p,false); }
bool fab_button_is_visible(void* p){ return fab_button_get_visible(p); }
bool fab_button_is_enabled(void* p){ return fab_button_get_enabled(p); }
void fab_button_toggle_visible(void* p){ if(!p) return; fab_button_set_visible(p, !fab_button_get_visible(p)); }
void fab_button_toggle_enabled(void* p){ if(!p) return; fab_button_set_enabled(p, !fab_button_get_enabled(p)); }
void fab_button_set_bounds(void* p,int32_t x,int32_t y,int32_t w,int32_t h){ fab_button_set_position(p,x,y); fab_button_set_size(p,w,h); }
bool fab_button_is_pressed(void* p){ (void)p; return false; }const char* fab_button_get_text(void* p){ return fab_dup((p && ((FabButton*)p)->text) ? ((FabButton*)p)->text : ""); }
int32_t fab_button_get_x(void* p){ return p ? ((FabButton*)p)->x : 0; }
int32_t fab_button_get_y(void* p){ return p ? ((FabButton*)p)->y : 0; }
int32_t fab_button_get_width(void* p){ return p ? ((FabButton*)p)->w : 0; }
int32_t fab_button_get_height(void* p){ return p ? ((FabButton*)p)->h : 0; }
void fab_button_set_x(void* p, int32_t x){ if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_position(p,x,b->y); }
void fab_button_set_y(void* p, int32_t y){ if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_position(p,b->x,y); }
void fab_button_set_width(void* p, int32_t w){ if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_size(p,w,b->h); }
void fab_button_set_height(void* p, int32_t h){ if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_size(p,b->w,h); }void fab_button_hide(void* p){ (void)p; }
void fab_button_show(void* p){ (void)p; }
void fab_button_set_visible(void* p, bool v){ (void)p; (void)v; }
bool fab_button_get_visible(void* p){ (void)p; return true; }
void fab_button_set_enabled(void* p, bool v){ (void)p; (void)v; }
bool fab_button_get_enabled(void* p){ (void)p; return true; }
void fab_button_click(void* p){ if(!p) return; ((FabButton*)p)->clicked = true; }
void fab_button_focus(void* p){ (void)p; }

#endif

#ifdef __cplusplus
}
#endif
