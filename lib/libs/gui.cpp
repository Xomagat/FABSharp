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
} FabWindow;

typedef struct FabLabel {
    void* handle;
    FabWindow* owner;
    char* text;
    int x;
    int y;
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
    HWND hwnd = (HWND)w->handle;
    if (hwnd) { ShowWindow(hwnd, SW_SHOW); UpdateWindow(hwnd); }
}

void fab_window_poll(void* p) {
    (void)p;
    fab_gui_pump();
    MsgWaitForMultipleObjects(0, NULL, FALSE, 16, QS_ALLINPUT);
}

void* fab_label_new(void) {
    FabLabel* l = (FabLabel*)calloc(1, sizeof(FabLabel));
    l->text = fab_dup("");
    l->x = 0; l->y = 0;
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
        l->x, l->y, 300, 24,
        parent, NULL, GetModuleHandleA(NULL), NULL);
    l->handle = hwnd;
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

void* fab_button_new(void) {
    FabButton* b = (FabButton*)calloc(1, sizeof(FabButton));
    b->text = fab_dup("Button");
    b->x = 0; b->y = 0; b->w = 100; b->h = 30;
    b->clicked = false;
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
    if (hwnd) SetPropA(hwnd, "FAB_BTN", (HANDLE)b);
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

#elif defined(__linux__)
/* Linux backend placeholder.
 * A real native backend can be implemented with X11/GTK; kept as a portable stub
 * by default so fabstd builds without extra system deps. */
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

void* fab_label_new(void){ FabLabel* l=(FabLabel*)calloc(1,sizeof(FabLabel)); l->text=fab_dup(""); return l; }
void fab_label_free(void* p){ if(!p) return; FabLabel* l=(FabLabel*)p; if(l->text) free(l->text); free(l); }
void fab_label_attach(void* p, void* win){ if(!p) return; ((FabLabel*)p)->owner=(FabWindow*)win; }
void fab_label_set_position(void* p, int32_t x, int32_t y){ if(!p) return; FabLabel* l=(FabLabel*)p; l->x=x; l->y=y; }
void fab_label_set_text(void* p, const char* text){ if(!p) return; fab_setstr(&((FabLabel*)p)->text,text); }

void* fab_button_new(void){ FabButton* b=(FabButton*)calloc(1,sizeof(FabButton)); b->text=fab_dup("Button"); b->w=100; b->h=30; return b; }
void fab_button_free(void* p){ if(!p) return; FabButton* b=(FabButton*)p; if(b->text) free(b->text); free(b); }
void fab_button_attach(void* p, void* win){ if(!p) return; ((FabButton*)p)->owner=(FabWindow*)win; }
void fab_button_set_position(void* p, int32_t x, int32_t y){ if(!p) return; FabButton* b=(FabButton*)p; b->x=x; b->y=y; }
void fab_button_set_size(void* p, int32_t w, int32_t h){ if(!p) return; FabButton* b=(FabButton*)p; b->w=w; b->h=h; }
void fab_button_set_text(void* p, const char* text){ if(!p) return; fab_setstr(&((FabButton*)p)->text,text); }
bool fab_button_is_clicked(void* p){ if(!p) return false; FabButton* b=(FabButton*)p; bool v=b->clicked; b->clicked=false; return v; }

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

void* fab_label_new(void){ FabLabel* l=(FabLabel*)calloc(1,sizeof(FabLabel)); l->text=fab_dup(""); return l; }
void fab_label_free(void* p){ if(!p) return; FabLabel* l=(FabLabel*)p; if(l->text) free(l->text); free(l); }
void fab_label_attach(void* p, void* win){ if(!p) return; ((FabLabel*)p)->owner=(FabWindow*)win; }
void fab_label_set_position(void* p, int32_t x, int32_t y){ if(!p) return; FabLabel* l=(FabLabel*)p; l->x=x; l->y=y; }
void fab_label_set_text(void* p, const char* text){ if(!p) return; fab_setstr(&((FabLabel*)p)->text,text); }

void* fab_button_new(void){ FabButton* b=(FabButton*)calloc(1,sizeof(FabButton)); b->text=fab_dup("Button"); b->w=100; b->h=30; return b; }
void fab_button_free(void* p){ if(!p) return; FabButton* b=(FabButton*)p; if(b->text) free(b->text); free(b); }
void fab_button_attach(void* p, void* win){ if(!p) return; ((FabButton*)p)->owner=(FabWindow*)win; }
void fab_button_set_position(void* p, int32_t x, int32_t y){ if(!p) return; FabButton* b=(FabButton*)p; b->x=x; b->y=y; }
void fab_button_set_size(void* p, int32_t w, int32_t h){ if(!p) return; FabButton* b=(FabButton*)p; b->w=w; b->h=h; }
void fab_button_set_text(void* p, const char* text){ if(!p) return; fab_setstr(&((FabButton*)p)->text,text); }
bool fab_button_is_clicked(void* p){ if(!p) return false; FabButton* b=(FabButton*)p; bool v=b->clicked; b->clicked=false; return v; }

#endif

#ifdef __cplusplus
}
#endif
