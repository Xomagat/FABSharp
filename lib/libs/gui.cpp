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

/* ==========================================================================
   Common widget layer (shared by all backends)
   ========================================================================== */

/* Backend hooks implemented once per platform at the bottom of this file. */
typedef struct FabWidget FabWidget;
void fab_gui_pump(void);
static FabWindow* fab_backend_last_window(void);
static void fab_backend_widget_destroy(FabWidget* w);
static void fab_backend_widget_sync(FabWidget* w);
static void fab_backend_widget_draw(FabWidget* w);
static void fab_backend_widget_focus(FabWidget* w);

typedef enum {
    FAB_W_TEXTBOX = 1,
    FAB_W_CHECKBOX,
    FAB_W_RADIO,
    FAB_W_COMBOBOX,
    FAB_W_LISTBOX,
    FAB_W_PROGRESSBAR,
    FAB_W_SLIDER,
    FAB_W_PANEL,
    FAB_W_CANVAS
} FabWidgetKind;

enum {
    FAB_DRAW_CLEAR = 0,
    FAB_DRAW_LINE,
    FAB_DRAW_RECT,
    FAB_DRAW_FILL_RECT,
    FAB_DRAW_CIRCLE,
    FAB_DRAW_FILL_CIRCLE,
    FAB_DRAW_TEXT
};

typedef struct {
    int op;
    int x1, y1, x2, y2;
    unsigned int color;
    char* text;
} FabDrawOp;

typedef struct FabWidget {
    int kind;
    void* handle;
    FabWindow* owner;
    char* text;
    int x, y, w, h;
    bool visible;
    bool enabled;
    bool clicked;
    bool changed;
    int click_x, click_y;
    int value;              /* checked / selected index / progress / slider */
    int min, max;           /* range for progressbar and slider */
    bool readonly;
    bool multiline;
    bool password;
    char** items;
    int item_count, item_cap;
    int items_version;
    int applied_items_version;
    int applied_style;
    unsigned int color;     /* 0xRRGGBB */
    unsigned int bg;        /* 0xRRGGBB */
    FabDrawOp* ops;
    int op_count, op_cap;
    int ops_version;
    int applied_ops_version;
} FabWidget;

static FabWidget* fab_widget_get(void* p, int kind) {
    if (!p) return NULL;
    FabWidget* w = (FabWidget*)p;
    if (kind && w->kind != kind) return NULL;
    return w;
}

static unsigned int fab_rgb(int r, int g, int b) {
    if (r < 0) r = 0; if (r > 255) r = 255;
    if (g < 0) g = 0; if (g > 255) g = 255;
    if (b < 0) b = 0; if (b > 255) b = 255;
    return ((unsigned int)r << 16) | ((unsigned int)g << 8) | (unsigned int)b;
}

static void fab_widget_items_clear(FabWidget* w) {
    if (!w) return;
    for (int i = 0; i < w->item_count; ++i) free(w->items[i]);
    free(w->items);
    w->items = NULL;
    w->item_count = w->item_cap = 0;
    w->items_version++;
}

static void fab_widget_items_add(FabWidget* w, int index, const char* s) {
    if (!w) return;
    if (index < 0 || index > w->item_count) index = w->item_count;
    if (w->item_count >= w->item_cap) {
        int nc = w->item_cap ? w->item_cap * 2 : 8;
        char** ni = (char**)realloc(w->items, (size_t)nc * sizeof(char*));
        if (!ni) return;
        w->items = ni;
        w->item_cap = nc;
    }
    char* copy = fab_dup(s ? s : "");
    if (!copy) return;
    for (int i = w->item_count; i > index; --i) w->items[i] = w->items[i - 1];
    w->items[index] = copy;
    w->item_count++;
    if (w->value >= index && w->kind == FAB_W_COMBOBOX) { /* keep selection stable */ }
    w->items_version++;
}

static void fab_widget_ops_clear(FabWidget* w) {
    if (!w) return;
    for (int i = 0; i < w->op_count; ++i) free(w->ops[i].text);
    free(w->ops);
    w->ops = NULL;
    w->op_count = w->op_cap = 0;
    w->ops_version++;
}

static void fab_widget_op_add(FabWidget* w, int op, int x1, int y1, int x2, int y2, const char* text) {
    if (!w || w->kind != FAB_W_CANVAS) return;
    if (w->op_count >= w->op_cap) {
        int nc = w->op_cap ? w->op_cap * 2 : 32;
        FabDrawOp* no = (FabDrawOp*)realloc(w->ops, (size_t)nc * sizeof(FabDrawOp));
        if (!no) return;
        w->ops = no;
        w->op_cap = nc;
    }
    FabDrawOp* d = &w->ops[w->op_count++];
    memset(d, 0, sizeof(*d));
    d->op = op;
    d->x1 = x1; d->y1 = y1; d->x2 = x2; d->y2 = y2;
    d->color = w->color;
    if (text) d->text = fab_dup(text);
    w->ops_version++;
}

static void* fab_widget_new(int kind) {
    FabWidget* w = (FabWidget*)calloc(1, sizeof(FabWidget));
    if (!w) return NULL;
    w->kind = kind;
    w->w = 200; w->h = 28;
    w->visible = true; w->enabled = true;
    w->min = 0; w->max = 100;
    w->color = 0x000000;
    w->bg = 0xFFFFFF;
    w->applied_style = -1;
    w->applied_items_version = -1;
    w->applied_ops_version = -1;
    w->text = fab_dup("");
    switch (kind) {
    case FAB_W_TEXTBOX:     w->w = 200; w->h = 24; break;
    case FAB_W_CHECKBOX:    w->w = 140; w->h = 24; break;
    case FAB_W_RADIO:       w->w = 140; w->h = 24; break;
    case FAB_W_COMBOBOX:    w->w = 180; w->h = 24; break;
    case FAB_W_LISTBOX:     w->w = 180; w->h = 120; break;
    case FAB_W_PROGRESSBAR: w->w = 200; w->h = 24; break;
    case FAB_W_SLIDER:      w->w = 200; w->h = 32; break;
    case FAB_W_PANEL:       w->w = 260; w->h = 180; break;
    case FAB_W_CANVAS:      w->w = 300; w->h = 200; w->bg = 0xFFFFFF; break;
    }
    return w;
}

static void fab_widget_free(void* p) {
    FabWidget* w = fab_widget_get(p, 0);
    if (!w) return;
    fab_backend_widget_destroy(w);
    fab_widget_items_clear(w);
    fab_widget_ops_clear(w);
    free(w->text);
    free(w);
}

static void fab_widget_attach(void* p, void* win) {
    FabWidget* w = fab_widget_get(p, 0);
    if (!w) return;
    w->owner = (FabWindow*)win;
    if (!w->owner) w->owner = fab_backend_last_window();
    fab_backend_widget_sync(w);
}

static void fab_widget_sync(void* p) {
    FabWidget* w = fab_widget_get(p, 0);
    if (!w) return;
    if (!w->owner) w->owner = fab_backend_last_window();
    fab_backend_widget_sync(w);
}

static void fab_widget_set_position(void* p, int32_t x, int32_t y) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return;
    w->x = x; w->y = y; fab_widget_sync(p);
}
static void fab_widget_set_size(void* p, int32_t w_, int32_t h_) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return;
    w->w = w_; w->h = h_; fab_widget_sync(p);
}
static void fab_widget_set_bounds(void* p, int32_t x, int32_t y, int32_t w_, int32_t h_) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return;
    w->x = x; w->y = y; w->w = w_; w->h = h_; fab_widget_sync(p);
}
static void fab_widget_set_x(void* p, int32_t x) { FabWidget* w = fab_widget_get(p, 0); if (w) fab_widget_set_position(p, x, w->y); }
static void fab_widget_set_y(void* p, int32_t y) { FabWidget* w = fab_widget_get(p, 0); if (w) fab_widget_set_position(p, w->x, y); }
static void fab_widget_set_width(void* p, int32_t v) { FabWidget* w = fab_widget_get(p, 0); if (w) fab_widget_set_size(p, v, w->h); }
static void fab_widget_set_height(void* p, int32_t v) { FabWidget* w = fab_widget_get(p, 0); if (w) fab_widget_set_size(p, w->w, v); }
static int32_t fab_widget_get_x(void* p) { FabWidget* w = fab_widget_get(p, 0); return w ? w->x : 0; }
static int32_t fab_widget_get_y(void* p) { FabWidget* w = fab_widget_get(p, 0); return w ? w->y : 0; }
static int32_t fab_widget_get_width(void* p) { FabWidget* w = fab_widget_get(p, 0); return w ? w->w : 0; }
static int32_t fab_widget_get_height(void* p) { FabWidget* w = fab_widget_get(p, 0); return w ? w->h : 0; }

static void fab_widget_show(void* p) { FabWidget* w = fab_widget_get(p, 0); if (!w) return; w->visible = true; fab_widget_sync(p); }
static void fab_widget_hide(void* p) { FabWidget* w = fab_widget_get(p, 0); if (!w) return; w->visible = false; fab_widget_sync(p); }
static void fab_widget_set_visible(void* p, bool v) { FabWidget* w = fab_widget_get(p, 0); if (!w) return; w->visible = v; fab_widget_sync(p); }
static bool fab_widget_get_visible(void* p) { FabWidget* w = fab_widget_get(p, 0); return w ? w->visible : false; }
static void fab_widget_toggle_visible(void* p) { FabWidget* w = fab_widget_get(p, 0); if (w) fab_widget_set_visible(p, !w->visible); }
static void fab_widget_set_enabled(void* p, bool v) { FabWidget* w = fab_widget_get(p, 0); if (!w) return; w->enabled = v; fab_widget_sync(p); }
static bool fab_widget_get_enabled(void* p) { FabWidget* w = fab_widget_get(p, 0); return w ? w->enabled : false; }
static void fab_widget_enable(void* p) { fab_widget_set_enabled(p, true); }
static void fab_widget_disable(void* p) { fab_widget_set_enabled(p, false); }
static void fab_widget_toggle_enabled(void* p) { FabWidget* w = fab_widget_get(p, 0); if (w) fab_widget_set_enabled(p, !w->enabled); }
static void fab_widget_focus(void* p) { FabWidget* w = fab_widget_get(p, 0); if (w) fab_backend_widget_focus(w); }

static void fab_widget_select_item_by_text(FabWidget* w, const char* s) {
    if (!w || (w->kind != FAB_W_COMBOBOX && w->kind != FAB_W_LISTBOX) || !s) return;
    for (int i = 0; i < w->item_count; ++i)
        if (w->items[i] && strcmp(w->items[i], s) == 0) { w->value = i; break; }
}

static void fab_widget_set_text(void* p, const char* text) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return;
    fab_setstr(&w->text, text);
    if (w->kind == FAB_W_COMBOBOX || w->kind == FAB_W_LISTBOX)
        fab_widget_select_item_by_text(w, w->text);
    fab_widget_sync(p);
}
static const char* fab_widget_get_text(void* p) {
    FabWidget* w = fab_widget_get(p, 0);
    if (!w) return fab_dup("");
    if ((w->kind == FAB_W_COMBOBOX || w->kind == FAB_W_LISTBOX)
        && w->value >= 0 && w->value < w->item_count && w->items[w->value])
        return fab_dup(w->items[w->value]);
    return fab_dup(w->text ? w->text : "");
}
static void fab_widget_clear(void* p) { fab_widget_set_text(p, ""); }

static bool fab_widget_is_clicked(void* p) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return false;
    fab_gui_pump();
    bool v = w->clicked; w->clicked = false; return v;
}
static bool fab_widget_is_changed(void* p) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return false;
    fab_gui_pump();
    bool v = w->changed; w->changed = false; return v;
}
static void fab_widget_reset_changed(void* p) { FabWidget* w = fab_widget_get(p, 0); if (w) w->changed = false; }
static int32_t fab_widget_get_click_x(void* p) { FabWidget* w = fab_widget_get(p, 0); return w ? w->click_x : 0; }
static int32_t fab_widget_get_click_y(void* p) { FabWidget* w = fab_widget_get(p, 0); return w ? w->click_y : 0; }

static void fab_widget_set_readonly(void* p, bool v) { FabWidget* w = fab_widget_get(p, FAB_W_TEXTBOX); if (!w) return; w->readonly = v; fab_widget_sync(p); }
static bool fab_widget_get_readonly(void* p) { FabWidget* w = fab_widget_get(p, FAB_W_TEXTBOX); return w ? w->readonly : false; }
static void fab_widget_set_multiline(void* p, bool v) { FabWidget* w = fab_widget_get(p, FAB_W_TEXTBOX); if (!w) return; w->multiline = v; fab_widget_sync(p); }
static bool fab_widget_get_multiline(void* p) { FabWidget* w = fab_widget_get(p, FAB_W_TEXTBOX); return w ? w->multiline : false; }
static void fab_widget_set_password(void* p, bool v) { FabWidget* w = fab_widget_get(p, FAB_W_TEXTBOX); if (!w) return; w->password = v; fab_widget_sync(p); }
static bool fab_widget_get_password(void* p) { FabWidget* w = fab_widget_get(p, FAB_W_TEXTBOX); return w ? w->password : false; }

static void fab_widget_set_checked(void* p, bool v) { FabWidget* w = fab_widget_get(p, 0); if (!w) return; w->value = v ? 1 : 0; fab_widget_sync(p); }
static bool fab_widget_get_checked(void* p) { FabWidget* w = fab_widget_get(p, 0); return w ? w->value != 0 : false; }
static void fab_widget_toggle_checked(void* p) { FabWidget* w = fab_widget_get(p, 0); if (w) fab_widget_set_checked(p, w->value == 0); }

static void fab_widget_add_item(void* p, const char* s) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return;
    if (w->kind != FAB_W_COMBOBOX && w->kind != FAB_W_LISTBOX) return;
    fab_widget_items_add(w, w->item_count, s);
    if (w->kind == FAB_W_COMBOBOX && w->item_count == 1) w->value = 0;
    fab_widget_sync(p);
}
static void fab_widget_insert_item(void* p, int32_t index, const char* s) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return;
    if (w->kind != FAB_W_COMBOBOX && w->kind != FAB_W_LISTBOX) return;
    fab_widget_items_add(w, index, s);
    if (w->value >= index) w->value++;
    fab_widget_sync(p);
}
static void fab_widget_remove_item(void* p, int32_t index) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return;
    if (w->kind != FAB_W_COMBOBOX && w->kind != FAB_W_LISTBOX) return;
    if (index < 0 || index >= w->item_count) return;
    free(w->items[index]);
    for (int i = index; i + 1 < w->item_count; ++i) w->items[i] = w->items[i + 1];
    w->item_count--;
    if (w->value >= w->item_count) w->value = w->item_count - 1;
    if (w->value < 0) w->value = 0;
    w->items_version++;
    fab_widget_sync(p);
}
static void fab_widget_set_item(void* p, int32_t index, const char* s) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return;
    if (w->kind != FAB_W_COMBOBOX && w->kind != FAB_W_LISTBOX) return;
    if (index < 0 || index >= w->item_count) return;
    fab_setstr(&w->items[index], s);
    w->items_version++;
    fab_widget_sync(p);
}
static const char* fab_widget_get_item(void* p, int32_t index) {
    FabWidget* w = fab_widget_get(p, 0);
    if (!w || (w->kind != FAB_W_COMBOBOX && w->kind != FAB_W_LISTBOX)) return fab_dup("");
    if (index < 0 || index >= w->item_count) return fab_dup("");
    return fab_dup(w->items[index] ? w->items[index] : "");
}
static int32_t fab_widget_item_count(void* p) {
    FabWidget* w = fab_widget_get(p, 0);
    return (w && (w->kind == FAB_W_COMBOBOX || w->kind == FAB_W_LISTBOX)) ? w->item_count : 0;
}
static void fab_widget_clear_items(void* p) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return;
    if (w->kind != FAB_W_COMBOBOX && w->kind != FAB_W_LISTBOX) return;
    fab_widget_items_clear(w);
    w->value = 0;
    fab_setstr(&w->text, "");
    fab_widget_sync(p);
}
static void fab_widget_set_selected(void* p, int32_t index) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return;
    if (w->kind != FAB_W_COMBOBOX && w->kind != FAB_W_LISTBOX) return;
    w->value = (index >= 0 && index < w->item_count) ? index : 0;
    fab_setstr(&w->text, (w->item_count > 0 && w->items[w->value]) ? w->items[w->value] : "");
    fab_widget_sync(p);
}
static int32_t fab_widget_get_selected(void* p) {
    FabWidget* w = fab_widget_get(p, 0);
    return (w && (w->kind == FAB_W_COMBOBOX || w->kind == FAB_W_LISTBOX)) ? w->value : 0;
}

static void fab_widget_clamp_range(FabWidget* w) {
    if (!w) return;
    if (w->min > w->max) { int t = w->min; w->min = w->max; w->max = t; }
    if (w->value < w->min) w->value = w->min;
    if (w->value > w->max) w->value = w->max;
}
static void fab_widget_set_value(void* p, int32_t v) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return;
    if (w->kind != FAB_W_PROGRESSBAR && w->kind != FAB_W_SLIDER) return;
    w->value = v; fab_widget_clamp_range(w); fab_widget_sync(p);
}
static int32_t fab_widget_get_value(void* p) {
    FabWidget* w = fab_widget_get(p, 0);
    return (w && (w->kind == FAB_W_PROGRESSBAR || w->kind == FAB_W_SLIDER)) ? w->value : 0;
}
static void fab_widget_set_min(void* p, int32_t v) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return;
    if (w->kind != FAB_W_PROGRESSBAR && w->kind != FAB_W_SLIDER) return;
    w->min = v; fab_widget_clamp_range(w); fab_widget_sync(p);
}
static int32_t fab_widget_get_min(void* p) {
    FabWidget* w = fab_widget_get(p, 0);
    return (w && (w->kind == FAB_W_PROGRESSBAR || w->kind == FAB_W_SLIDER)) ? w->min : 0;
}
static void fab_widget_set_max(void* p, int32_t v) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return;
    if (w->kind != FAB_W_PROGRESSBAR && w->kind != FAB_W_SLIDER) return;
    w->max = v; fab_widget_clamp_range(w); fab_widget_sync(p);
}
static int32_t fab_widget_get_max(void* p) {
    FabWidget* w = fab_widget_get(p, 0);
    return (w && (w->kind == FAB_W_PROGRESSBAR || w->kind == FAB_W_SLIDER)) ? w->max : 0;
}
static void fab_widget_set_range(void* p, int32_t lo, int32_t hi) {
    FabWidget* w = fab_widget_get(p, 0); if (!w) return;
    if (w->kind != FAB_W_PROGRESSBAR && w->kind != FAB_W_SLIDER) return;
    w->min = lo; w->max = hi; fab_widget_clamp_range(w); fab_widget_sync(p);
}

static void fab_widget_set_color(void* p, int32_t r, int32_t g, int32_t b) {
    FabWidget* w = fab_widget_get(p, FAB_W_CANVAS); if (!w) return;
    w->color = fab_rgb(r, g, b);
}
static void fab_widget_set_color_rgb(void* p, int32_t rgb) {
    FabWidget* w = fab_widget_get(p, FAB_W_CANVAS); if (!w) return;
    w->color = (unsigned int)rgb & 0xFFFFFFu;
}
static void fab_widget_set_bg(void* p, int32_t r, int32_t g, int32_t b) {
    FabWidget* w = fab_widget_get(p, FAB_W_CANVAS); if (!w) return;
    w->bg = fab_rgb(r, g, b);
    fab_widget_sync(p);
}
static void fab_widget_set_bg_rgb(void* p, int32_t rgb) {
    FabWidget* w = fab_widget_get(p, FAB_W_CANVAS); if (!w) return;
    w->bg = (unsigned int)rgb & 0xFFFFFFu;
    fab_widget_sync(p);
}
static void fab_widget_canvas_clear(void* p) {
    FabWidget* w = fab_widget_get(p, FAB_W_CANVAS); if (!w) return;
    fab_widget_ops_clear(w);
    fab_widget_op_add(w, FAB_DRAW_CLEAR, 0, 0, 0, 0, NULL);
    fab_widget_sync(p);
}
static void fab_widget_draw_line(void* p, int32_t x1, int32_t y1, int32_t x2, int32_t y2) {
    fab_widget_op_add(fab_widget_get(p, FAB_W_CANVAS), FAB_DRAW_LINE, x1, y1, x2, y2, NULL);
    fab_widget_sync(p);
}
static void fab_widget_draw_rect(void* p, int32_t x, int32_t y, int32_t w_, int32_t h_) {
    fab_widget_op_add(fab_widget_get(p, FAB_W_CANVAS), FAB_DRAW_RECT, x, y, x + w_, y + h_, NULL);
    fab_widget_sync(p);
}
static void fab_widget_fill_rect(void* p, int32_t x, int32_t y, int32_t w_, int32_t h_) {
    fab_widget_op_add(fab_widget_get(p, FAB_W_CANVAS), FAB_DRAW_FILL_RECT, x, y, x + w_, y + h_, NULL);
    fab_widget_sync(p);
}
static void fab_widget_draw_circle(void* p, int32_t x, int32_t y, int32_t r) {
    fab_widget_op_add(fab_widget_get(p, FAB_W_CANVAS), FAB_DRAW_CIRCLE, x, y, r, 0, NULL);
    fab_widget_sync(p);
}
static void fab_widget_fill_circle(void* p, int32_t x, int32_t y, int32_t r) {
    fab_widget_op_add(fab_widget_get(p, FAB_W_CANVAS), FAB_DRAW_FILL_CIRCLE, x, y, r, 0, NULL);
    fab_widget_sync(p);
}
static void fab_widget_draw_text(void* p, int32_t x, int32_t y, const char* text) {
    fab_widget_op_add(fab_widget_get(p, FAB_W_CANVAS), FAB_DRAW_TEXT, x, y, 0, 0, text);
    fab_widget_sync(p);
}

void fab_gui_poll(void) { fab_gui_pump(); }

/* Public per-widget C ABI: shared logic, distinct exported symbols. */
#define FAB_WIDGET_BASE(NAME, KIND) \
void* fab_##NAME##_new(void) { return fab_widget_new(KIND); } \
void fab_##NAME##_free(void* p) { fab_widget_free(p); } \
void fab_##NAME##_attach(void* p, void* win) { fab_widget_attach(p, win); } \
void fab_##NAME##_set_position(void* p, int32_t x, int32_t y) { fab_widget_set_position(p, x, y); } \
void fab_##NAME##_set_size(void* p, int32_t w, int32_t h) { fab_widget_set_size(p, w, h); } \
void fab_##NAME##_set_bounds(void* p, int32_t x, int32_t y, int32_t w, int32_t h) { fab_widget_set_bounds(p, x, y, w, h); } \
void fab_##NAME##_move(void* p, int32_t x, int32_t y) { fab_widget_set_position(p, x, y); } \
void fab_##NAME##_resize(void* p, int32_t w, int32_t h) { fab_widget_set_size(p, w, h); } \
void fab_##NAME##_set_x(void* p, int32_t x) { fab_widget_set_x(p, x); } \
void fab_##NAME##_set_y(void* p, int32_t y) { fab_widget_set_y(p, y); } \
void fab_##NAME##_set_width(void* p, int32_t w) { fab_widget_set_width(p, w); } \
void fab_##NAME##_set_height(void* p, int32_t h) { fab_widget_set_height(p, h); } \
int32_t fab_##NAME##_get_x(void* p) { return fab_widget_get_x(p); } \
int32_t fab_##NAME##_get_y(void* p) { return fab_widget_get_y(p); } \
int32_t fab_##NAME##_get_width(void* p) { return fab_widget_get_width(p); } \
int32_t fab_##NAME##_get_height(void* p) { return fab_widget_get_height(p); } \
void fab_##NAME##_show(void* p) { fab_widget_show(p); } \
void fab_##NAME##_hide(void* p) { fab_widget_hide(p); } \
void fab_##NAME##_set_visible(void* p, bool v) { fab_widget_set_visible(p, v); } \
bool fab_##NAME##_get_visible(void* p) { return fab_widget_get_visible(p); } \
bool fab_##NAME##_is_visible(void* p) { return fab_widget_get_visible(p); } \
void fab_##NAME##_toggle_visible(void* p) { fab_widget_toggle_visible(p); } \
void fab_##NAME##_enable(void* p) { fab_widget_enable(p); } \
void fab_##NAME##_disable(void* p) { fab_widget_disable(p); } \
void fab_##NAME##_set_enabled(void* p, bool v) { fab_widget_set_enabled(p, v); } \
bool fab_##NAME##_get_enabled(void* p) { return fab_widget_get_enabled(p); } \
bool fab_##NAME##_is_enabled(void* p) { return fab_widget_get_enabled(p); } \
void fab_##NAME##_toggle_enabled(void* p) { fab_widget_toggle_enabled(p); } \
void fab_##NAME##_focus(void* p) { fab_widget_focus(p); } \
bool fab_##NAME##_is_clicked(void* p) { return fab_widget_is_clicked(p); } \
bool fab_##NAME##_is_changed(void* p) { return fab_widget_is_changed(p); } \
void fab_##NAME##_reset_changed(void* p) { fab_widget_reset_changed(p); } \
int32_t fab_##NAME##_get_click_x(void* p) { return fab_widget_get_click_x(p); } \
int32_t fab_##NAME##_get_click_y(void* p) { return fab_widget_get_click_y(p); }

#define FAB_WIDGET_TEXT(NAME) \
void fab_##NAME##_set_text(void* p, const char* text) { fab_widget_set_text(p, text); } \
const char* fab_##NAME##_get_text(void* p) { return fab_widget_get_text(p); } \
void fab_##NAME##_clear(void* p) { fab_widget_clear(p); }

#define FAB_WIDGET_TOGGLE(NAME) \
void fab_##NAME##_set_checked(void* p, bool v) { fab_widget_set_checked(p, v); } \
bool fab_##NAME##_get_checked(void* p) { return fab_widget_get_checked(p); } \
bool fab_##NAME##_is_checked(void* p) { return fab_widget_get_checked(p); } \
void fab_##NAME##_toggle_checked(void* p) { fab_widget_toggle_checked(p); } \
FAB_WIDGET_TEXT(NAME)

#define FAB_WIDGET_ITEMS(NAME) \
void fab_##NAME##_add_item(void* p, const char* s) { fab_widget_add_item(p, s); } \
void fab_##NAME##_insert_item(void* p, int32_t index, const char* s) { fab_widget_insert_item(p, index, s); } \
void fab_##NAME##_remove_item(void* p, int32_t index) { fab_widget_remove_item(p, index); } \
void fab_##NAME##_set_item(void* p, int32_t index, const char* s) { fab_widget_set_item(p, index, s); } \
const char* fab_##NAME##_get_item(void* p, int32_t index) { return fab_widget_get_item(p, index); } \
int32_t fab_##NAME##_item_count(void* p) { return fab_widget_item_count(p); } \
void fab_##NAME##_clear_items(void* p) { fab_widget_clear_items(p); } \
void fab_##NAME##_set_selected(void* p, int32_t index) { fab_widget_set_selected(p, index); } \
int32_t fab_##NAME##_get_selected(void* p) { return fab_widget_get_selected(p); } \
FAB_WIDGET_TEXT(NAME)

#define FAB_WIDGET_RANGE(NAME) \
void fab_##NAME##_set_value(void* p, int32_t v) { fab_widget_set_value(p, v); } \
int32_t fab_##NAME##_get_value(void* p) { return fab_widget_get_value(p); } \
void fab_##NAME##_set_min(void* p, int32_t v) { fab_widget_set_min(p, v); } \
int32_t fab_##NAME##_get_min(void* p) { return fab_widget_get_min(p); } \
void fab_##NAME##_set_max(void* p, int32_t v) { fab_widget_set_max(p, v); } \
int32_t fab_##NAME##_get_max(void* p) { return fab_widget_get_max(p); } \
void fab_##NAME##_set_range(void* p, int32_t lo, int32_t hi) { fab_widget_set_range(p, lo, hi); }

#define FAB_WIDGET_CANVAS(NAME) \
void fab_##NAME##_set_color(void* p, int32_t r, int32_t g, int32_t b) { fab_widget_set_color(p, r, g, b); } \
void fab_##NAME##_set_color_rgb(void* p, int32_t rgb) { fab_widget_set_color_rgb(p, rgb); } \
void fab_##NAME##_set_bg(void* p, int32_t r, int32_t g, int32_t b) { fab_widget_set_bg(p, r, g, b); } \
void fab_##NAME##_set_bg_rgb(void* p, int32_t rgb) { fab_widget_set_bg_rgb(p, rgb); } \
void fab_##NAME##_clear(void* p) { fab_widget_canvas_clear(p); } \
void fab_##NAME##_draw_line(void* p, int32_t x1, int32_t y1, int32_t x2, int32_t y2) { fab_widget_draw_line(p, x1, y1, x2, y2); } \
void fab_##NAME##_draw_rect(void* p, int32_t x, int32_t y, int32_t w, int32_t h) { fab_widget_draw_rect(p, x, y, w, h); } \
void fab_##NAME##_fill_rect(void* p, int32_t x, int32_t y, int32_t w, int32_t h) { fab_widget_fill_rect(p, x, y, w, h); } \
void fab_##NAME##_draw_circle(void* p, int32_t x, int32_t y, int32_t r) { fab_widget_draw_circle(p, x, y, r); } \
void fab_##NAME##_fill_circle(void* p, int32_t x, int32_t y, int32_t r) { fab_widget_fill_circle(p, x, y, r); } \
void fab_##NAME##_draw_text(void* p, int32_t x, int32_t y, const char* text) { fab_widget_draw_text(p, x, y, text); }

FAB_WIDGET_BASE(textbox, FAB_W_TEXTBOX)
FAB_WIDGET_TEXT(textbox)
void fab_textbox_set_readonly(void* p, bool v) { fab_widget_set_readonly(p, v); }
bool fab_textbox_get_readonly(void* p) { return fab_widget_get_readonly(p); }
void fab_textbox_set_multiline(void* p, bool v) { fab_widget_set_multiline(p, v); }
bool fab_textbox_get_multiline(void* p) { return fab_widget_get_multiline(p); }
void fab_textbox_set_password(void* p, bool v) { fab_widget_set_password(p, v); }
bool fab_textbox_get_password(void* p) { return fab_widget_get_password(p); }

FAB_WIDGET_BASE(checkbox, FAB_W_CHECKBOX)
FAB_WIDGET_TOGGLE(checkbox)

FAB_WIDGET_BASE(radio, FAB_W_RADIO)
FAB_WIDGET_TOGGLE(radio)

FAB_WIDGET_BASE(combobox, FAB_W_COMBOBOX)
FAB_WIDGET_ITEMS(combobox)

FAB_WIDGET_BASE(listbox, FAB_W_LISTBOX)
FAB_WIDGET_ITEMS(listbox)

FAB_WIDGET_BASE(progressbar, FAB_W_PROGRESSBAR)
FAB_WIDGET_RANGE(progressbar)

FAB_WIDGET_BASE(slider, FAB_W_SLIDER)
FAB_WIDGET_RANGE(slider)

FAB_WIDGET_BASE(panel, FAB_W_PANEL)
FAB_WIDGET_TEXT(panel)

FAB_WIDGET_BASE(canvas, FAB_W_CANVAS)
FAB_WIDGET_CANVAS(canvas)

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>

static const char* kFabWndClass = "FabSharpWindow";
static const char* kFabCanvasClass = "FabSharpCanvas";
static bool g_wndClassReady = false;
static FabWindow* g_lastWindow = NULL;
static UINT_PTR g_widgetId = 1000;

void fab_gui_pump(void) {
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

static unsigned int fab_win32_rgb(unsigned int rgb) {
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

static void fab_win32_paint_canvas(HWND hwnd, FabWidget* w) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    HBRUSH bg = CreateSolidBrush(fab_win32_rgb(w->bg));
    if (bg) { FillRect(hdc, &rc, bg); DeleteObject(bg); }
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
    HBRUSH brush = CreateSolidBrush(RGB(0, 0, 0));
    HPEN oldPen = (HPEN)SelectObject(hdc, pen);
    HBRUSH oldBrush = (HBRUSH)SelectObject(hdc, brush);
    SetBkMode(hdc, TRANSPARENT);
    for (int i = 0; i < w->op_count; ++i) {
        FabDrawOp* d = &w->ops[i];
        COLORREF col = fab_win32_rgb(d->color);
        switch (d->op) {
        case FAB_DRAW_CLEAR: {
            HBRUSH c = CreateSolidBrush(col);
            if (c) { FillRect(hdc, &rc, c); DeleteObject(c); }
            break;
        }
        case FAB_DRAW_LINE: {
            HPEN p = CreatePen(PS_SOLID, 1, col);
            HPEN prev = (HPEN)SelectObject(hdc, p);
            MoveToEx(hdc, d->x1, d->y1, NULL);
            LineTo(hdc, d->x2, d->y2);
            SelectObject(hdc, prev);
            DeleteObject(p);
            break;
        }
        case FAB_DRAW_RECT: {
            HBRUSH nullbr = (HBRUSH)GetStockObject(NULL_BRUSH);
            SelectObject(hdc, nullbr);
            HPEN p = CreatePen(PS_SOLID, 1, col);
            HPEN prev = (HPEN)SelectObject(hdc, p);
            Rectangle(hdc, d->x1, d->y1, d->x2, d->y2);
            SelectObject(hdc, prev);
            DeleteObject(p);
            break;
        }
        case FAB_DRAW_FILL_RECT: {
            HBRUSH c = CreateSolidBrush(col);
            if (c) {
                RECT r = { d->x1, d->y1, d->x2, d->y2 };
                FillRect(hdc, &r, c);
                DeleteObject(c);
            }
            break;
        }
        case FAB_DRAW_CIRCLE: {
            HBRUSH nullbr = (HBRUSH)GetStockObject(NULL_BRUSH);
            SelectObject(hdc, nullbr);
            HPEN p = CreatePen(PS_SOLID, 1, col);
            HPEN prev = (HPEN)SelectObject(hdc, p);
            Ellipse(hdc, d->x1 - d->x2, d->y1 - d->x2, d->x1 + d->x2, d->y1 + d->x2);
            SelectObject(hdc, prev);
            DeleteObject(p);
            break;
        }
        case FAB_DRAW_FILL_CIRCLE: {
            HBRUSH c = CreateSolidBrush(col);
            HBRUSH prev = (HBRUSH)SelectObject(hdc, c);
            HPEN p = CreatePen(PS_SOLID, 1, col);
            HPEN prevPen = (HPEN)SelectObject(hdc, p);
            Ellipse(hdc, d->x1 - d->x2, d->y1 - d->x2, d->x1 + d->x2, d->y1 + d->x2);
            SelectObject(hdc, prevPen);
            SelectObject(hdc, prev);
            DeleteObject(p);
            DeleteObject(c);
            break;
        }
        case FAB_DRAW_TEXT:
            SetTextColor(hdc, col);
            if (d->text) TextOutA(hdc, d->x1, d->y1, d->text, (int)strlen(d->text));
            break;
        }
    }
    SelectObject(hdc, oldBrush);
    SelectObject(hdc, oldPen);
    DeleteObject(brush);
    DeleteObject(pen);
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK FabCanvasProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    FabWidget* w = (FabWidget*)GetPropA(hwnd, "FAB_WIDGET");
    switch (msg) {
    case WM_PAINT:
        if (w) fab_win32_paint_canvas(hwnd, w);
        else DefWindowProcA(hwnd, msg, wp, lp);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
        if (w) {
            w->click_x = (int)(short)LOWORD(lp);
            w->click_y = (int)(short)HIWORD(lp);
            if (msg == WM_LBUTTONDOWN) w->clicked = true;
        }
        return 0;
    default:
        return DefWindowProcA(hwnd, msg, wp, lp);
    }
}

static void fab_win32_widget_event(FabWidget* w, HWND child, WORD code) {
    if (!w || !child) return;
    char buf[1024];
    switch (w->kind) {
    case FAB_W_TEXTBOX:
        if (code == EN_CHANGE) {
            int n = GetWindowTextA(child, buf, (int)sizeof(buf));
            if (n < 0) n = 0;
            buf[n] = '\0';
            if (!w->text || strcmp(w->text, buf) != 0) {
                fab_setstr(&w->text, buf);
                w->changed = true;
            }
        }
        break;
    case FAB_W_CHECKBOX:
    case FAB_W_RADIO:
        if (code == BN_CLICKED) {
            int v = (SendMessageA(child, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
            if (w->value != v) { w->value = v; w->changed = true; }
            w->clicked = true;
        }
        break;
    case FAB_W_COMBOBOX:
        if (code == CBN_SELCHANGE) {
            int sel = (int)SendMessageA(child, CB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < w->item_count && sel != w->value) {
                w->value = sel;
                fab_setstr(&w->text, w->items[sel]);
                w->changed = true;
            }
        }
        break;
    case FAB_W_LISTBOX:
        if (code == LBN_SELCHANGE) {
            int sel = (int)SendMessageA(child, LB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < w->item_count && sel != w->value) {
                w->value = sel;
                fab_setstr(&w->text, w->items[sel]);
                w->changed = true;
            }
            w->clicked = true;
        }
        break;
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
    case WM_COMMAND: {
        HWND child = (HWND)lp;
        FabWidget* fw = (FabWidget*)GetPropA(child, "FAB_WIDGET");
        if (fw) { fab_win32_widget_event(fw, child, HIWORD(wp)); return 0; }
        if (HIWORD(wp) == BN_CLICKED) {
            FabButton* b = (FabButton*)GetPropA(child, "FAB_BTN");
            if (b) b->clicked = true;
        }
        return 0;
    }
    case WM_HSCROLL:
    case WM_VSCROLL: {
        HWND child = (HWND)lp;
        FabWidget* fw = (FabWidget*)GetPropA(child, "FAB_WIDGET");
        if (fw && fw->kind == FAB_W_SLIDER && fw->handle == child) {
            int v = (int)SendMessageA(child, TBM_GETPOS, 0, 0);
            if (v != fw->value) { fw->value = v; fw->changed = true; }
            fw->clicked = true;
            return 0;
        }
        break;
    }
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void fab_gui_ensure_class(void) {
    if (g_wndClassReady) return;
    INITCOMMONCONTROLSEX icc;
    memset(&icc, 0, sizeof(icc));
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_PROGRESS_CLASS | ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = FabWndProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = kFabWndClass;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassA(&wc);

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = FabCanvasProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = kFabCanvasClass;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.style = CS_HREDRAW | CS_VREDRAW;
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

/* Win32 widget backend hooks */
static FabWindow* fab_backend_last_window(void) { return g_lastWindow; }

static DWORD fab_win32_widget_style(FabWidget* w) {
    DWORD style = WS_CHILD | WS_TABSTOP;
    switch (w->kind) {
    case FAB_W_TEXTBOX:
        style |= WS_BORDER | ES_AUTOHSCROLL;
        if (w->multiline) style |= ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL;
        if (w->readonly) style |= ES_READONLY;
        if (w->password) style |= ES_PASSWORD;
        break;
    case FAB_W_CHECKBOX:  style |= BS_AUTOCHECKBOX; break;
    case FAB_W_RADIO:     style |= BS_AUTORADIOBUTTON; break;
    case FAB_W_COMBOBOX:  style |= WS_BORDER | CBS_DROPDOWNLIST | CBS_HASSTRINGS | WS_VSCROLL; break;
    case FAB_W_LISTBOX:   style |= LBS_NOTIFY | LBS_HASSTRINGS | WS_BORDER | WS_VSCROLL; break;
    case FAB_W_PROGRESSBAR: style |= 0; break;
    case FAB_W_SLIDER:    style |= TBS_HORZ; break;
    case FAB_W_PANEL:     style |= BS_GROUPBOX | WS_TABSTOP; break;
    case FAB_W_CANVAS:    style |= WS_BORDER; break;
    }
    return style;
}

static const char* fab_win32_widget_class(FabWidget* w) {
    switch (w->kind) {
    case FAB_W_TEXTBOX:     return "EDIT";
    case FAB_W_CHECKBOX:
    case FAB_W_RADIO:
    case FAB_W_PANEL:       return "BUTTON";
    case FAB_W_COMBOBOX:    return "COMBOBOX";
    case FAB_W_LISTBOX:     return "LISTBOX";
    case FAB_W_PROGRESSBAR: return PROGRESS_CLASSA;
    case FAB_W_SLIDER:      return TRACKBAR_CLASSA;
    case FAB_W_CANVAS:      return kFabCanvasClass;
    }
    return "STATIC";
}

static void fab_backend_widget_sync(FabWidget* w) {
    if (!w || !w->owner || !w->owner->handle) return;
    fab_gui_ensure_class();
    HWND parent = (HWND)w->owner->handle;
    HWND hwnd = (HWND)w->handle;
    DWORD style = fab_win32_widget_style(w);
    int ww = w->w > 0 ? w->w : 100;
    int hh = w->h > 0 ? w->h : 24;
    int ch = (w->kind == FAB_W_COMBOBOX) ? hh + 120 : hh;

    if (!hwnd || !IsWindow(hwnd) || w->applied_style != (int)style) {
        if (hwnd && IsWindow(hwnd)) {
            RemovePropA(hwnd, "FAB_WIDGET");
            DestroyWindow(hwnd);
        }
        hwnd = CreateWindowExA(0, fab_win32_widget_class(w), w->text ? w->text : "",
                               style, w->x, w->y, ww, ch, parent,
                               (HMENU)(uintptr_t)(++g_widgetId), GetModuleHandleA(NULL), NULL);
        if (!hwnd) { w->handle = NULL; return; }
        w->handle = hwnd;
        w->applied_style = (int)style;
        SetPropA(hwnd, "FAB_WIDGET", (HANDLE)w);
        w->applied_items_version = -1;
        w->applied_ops_version = -1;
    }

    SetWindowPos(hwnd, NULL, w->x, w->y, ww, ch, SWP_NOZORDER);
    ShowWindow(hwnd, w->visible ? SW_SHOW : SW_HIDE);
    EnableWindow(hwnd, w->enabled ? TRUE : FALSE);

    if (w->kind == FAB_W_TEXTBOX || w->kind == FAB_W_CHECKBOX || w->kind == FAB_W_RADIO || w->kind == FAB_W_PANEL) {
        char buf[1024];
        int n = GetWindowTextA(hwnd, buf, (int)sizeof(buf));
        if (n < 0) n = 0;
        buf[n] = '\0';
        if (!w->text || strcmp(w->text, buf) != 0) SetWindowTextA(hwnd, w->text ? w->text : "");
    }
    if (w->kind == FAB_W_CHECKBOX || w->kind == FAB_W_RADIO) {
        LRESULT want = w->value ? BST_CHECKED : BST_UNCHECKED;
        if (SendMessageA(hwnd, BM_GETCHECK, 0, 0) != want) SendMessageA(hwnd, BM_SETCHECK, want, 0);
    }
    if ((w->kind == FAB_W_COMBOBOX || w->kind == FAB_W_LISTBOX)
        && w->applied_items_version != w->items_version) {
        UINT reset = (w->kind == FAB_W_COMBOBOX) ? CB_RESETCONTENT : LB_RESETCONTENT;
        UINT add = (w->kind == FAB_W_COMBOBOX) ? CB_ADDSTRING : LB_ADDSTRING;
        SendMessageA(hwnd, reset, 0, 0);
        for (int i = 0; i < w->item_count; ++i)
            SendMessageA(hwnd, add, 0, (LPARAM)(w->items[i] ? w->items[i] : ""));
        w->applied_items_version = w->items_version;
    }
    if (w->kind == FAB_W_COMBOBOX) {
        int idx = (w->item_count > 0 && w->value >= 0 && w->value < w->item_count) ? w->value : -1;
        SendMessageA(hwnd, CB_SETCURSEL, (WPARAM)idx, 0);
    }
    if (w->kind == FAB_W_LISTBOX) {
        int idx = (w->item_count > 0 && w->value >= 0 && w->value < w->item_count) ? w->value : -1;
        SendMessageA(hwnd, LB_SETCURSEL, (WPARAM)idx, 0);
    }
    if (w->kind == FAB_W_PROGRESSBAR) {
        int v = w->value;
        if (v < w->min) v = w->min;
        if (v > w->max) v = w->max;
        SendMessageA(hwnd, PBM_SETRANGE32, (WPARAM)w->min, (LPARAM)w->max);
        SendMessageA(hwnd, PBM_SETPOS, (WPARAM)v, 0);
    }
    if (w->kind == FAB_W_SLIDER) {
        int v = w->value;
        if (v < w->min) v = w->min;
        if (v > w->max) v = w->max;
        SendMessageA(hwnd, TBM_SETRANGEMIN, TRUE, (LPARAM)w->min);
        SendMessageA(hwnd, TBM_SETRANGEMAX, TRUE, (LPARAM)w->max);
        SendMessageA(hwnd, TBM_SETPOS, TRUE, (LPARAM)v);
    }
    if (w->kind == FAB_W_CANVAS && w->applied_ops_version != w->ops_version)
        fab_backend_widget_draw(w);
}

static void fab_backend_widget_draw(FabWidget* w) {
    if (!w || w->kind != FAB_W_CANVAS) return;
    HWND hwnd = (HWND)w->handle;
    w->applied_ops_version = w->ops_version;
    if (hwnd && IsWindow(hwnd)) {
        InvalidateRect(hwnd, NULL, FALSE);
        UpdateWindow(hwnd);
    }
}

static void fab_backend_widget_destroy(FabWidget* w) {
    if (!w) return;
    HWND hwnd = (HWND)w->handle;
    if (hwnd && IsWindow(hwnd)) {
        RemovePropA(hwnd, "FAB_WIDGET");
        DestroyWindow(hwnd);
    }
    w->handle = NULL;
}

static void fab_backend_widget_focus(FabWidget* w) {
    HWND hwnd = w ? (HWND)w->handle : NULL;
    if (hwnd && IsWindow(hwnd)) SetFocus(hwnd);
}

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
typedef struct { int type; unsigned long serial; int send_event; Display* display; Window window; } XAnyEvent;
typedef struct { int type; unsigned long serial; int send_event; Display* display; Window window; Atom message_type; int format; union { char b[20]; short s[10]; long l[5]; } data; } XClientMessageEvent;
typedef struct { int type; unsigned long serial; int send_event; Display* display; Window window; int x,y,width,height,border_width; Window above; int override_redirect; } XConfigureEvent;
typedef struct { int type; unsigned long serial; int send_event; Display* display; Window window; } XDestroyWindowEvent;
typedef struct { int type; unsigned long serial; int send_event; Display* display; Window window; int x,y,width,height,count; } XExposeEvent;
typedef struct { int type; unsigned long serial; int send_event; Display* display; Window window; Window root; int x,y,x_root,y_root; unsigned int state; unsigned int button; int same_screen; } XButtonEvent;
typedef struct { int type; unsigned long serial; int send_event; Display* display; Window window; Window root; int x,y,x_root,y_root; unsigned int state; unsigned int detail; int same_screen; } XMotionEvent;
typedef struct { int type; unsigned long serial; int send_event; Display* display; Window window; Window root; int x,y,x_root,y_root; unsigned int state; unsigned int keycode; int same_screen; } XKeyEvent;
typedef union { int type; XAnyEvent xany; XClientMessageEvent xclient; XConfigureEvent xconfigure; XDestroyWindowEvent xdestroywindow; XExposeEvent xexpose; XButtonEvent xbutton; XMotionEvent xmotion; XKeyEvent xkey; long pad[24]; } XEvent;
typedef struct { long flags; int x,y,width,height; } XSizeHints;
typedef struct { void* ext_data; unsigned long visualid; int screen; int c_class; unsigned long red_mask, green_mask, blue_mask; int bits_per_rgb; int map_entries; } Visual;
static Display* g_dpy = NULL;
static int g_screen = 0;
static Atom g_wm_delete = 0;
static FabWindow* g_lastWindow = NULL;
static void* g_x11 = NULL;
static Visual* g_visual = NULL;
static FabWidget* g_widgets[512];
static int g_widget_count = 0;
static FabWidget* g_focusWidget = NULL;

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
static int (*pXDrawLine)(Display*,Drawable,void*,int,int,int,int) = NULL;
static int (*pXFillRectangle)(Display*,Drawable,void*,int,int,unsigned,unsigned) = NULL;
static int (*pXDrawArc)(Display*,Drawable,void*,int,int,unsigned,unsigned,int,int) = NULL;
static int (*pXFillArc)(Display*,Drawable,void*,int,int,unsigned,unsigned,int,int) = NULL;
static Visual* (*pXDefaultVisual)(Display*,int) = NULL;
static int (*pXLookupString)(XKeyEvent*,char*,int,void*,void*) = NULL;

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
    L(XDrawLine, int(*)(Display*,Drawable,void*,int,int,int,int));
    L(XFillRectangle, int(*)(Display*,Drawable,void*,int,int,unsigned,unsigned));
    L(XDrawArc, int(*)(Display*,Drawable,void*,int,int,unsigned,unsigned,int,int));
    L(XFillArc, int(*)(Display*,Drawable,void*,int,int,unsigned,unsigned,int,int));
    L(XDefaultVisual, Visual*(*)(Display*,int));
    L(XLookupString, int(*)(XKeyEvent*,char*,int,void*,void*));
    #undef L
    if(!pXOpenDisplay) return 0;
    g_dpy = pXOpenDisplay(NULL);
    if(!g_dpy) return 0;
    g_screen = pXDefaultScreen ? pXDefaultScreen(g_dpy) : 0;
    g_visual = pXDefaultVisual ? pXDefaultVisual(g_dpy, g_screen) : NULL;
    g_wm_delete = pXInternAtom ? pXInternAtom(g_dpy, "WM_DELETE_WINDOW", 0) : 0;
    return 1;
}

static void fab_gui_ensure_display(void){ fab_x11_load(); }

static unsigned long fab_x11_color(unsigned int rgb) {
    unsigned long black = pXBlackPixel ? pXBlackPixel(g_dpy, g_screen) : 0;
    unsigned long white = pXWhitePixel ? pXWhitePixel(g_dpy, g_screen) : 0xFFFFFF;
    if (g_visual && g_visual->c_class == 4 /* TrueColor */) {
        int r = (rgb >> 16) & 255, g = (rgb >> 8) & 255, b = rgb & 255;
        return ((unsigned long)(r * g_visual->red_mask) / 255)
             | ((unsigned long)(g * g_visual->green_mask) / 255)
             | ((unsigned long)(b * g_visual->blue_mask) / 255);
    }
    return ((rgb >> 16) + (rgb >> 8) + rgb) < 384 ? black : white;
}

static FabWidget* fab_x11_find_widget(Window win) {
    for (int i = 0; i < g_widget_count; ++i)
        if (g_widgets[i] && g_widgets[i]->handle == (void*)(uintptr_t)win) return g_widgets[i];
    return NULL;
}

static void fab_x11_sync_selection_text(FabWidget* w) {
    if (!w || (w->kind != FAB_W_COMBOBOX && w->kind != FAB_W_LISTBOX)) return;
    if (w->value >= 0 && w->value < w->item_count && w->items[w->value])
        fab_setstr(&w->text, w->items[w->value]);
    else
        fab_setstr(&w->text, "");
}

static void fab_x11_widget_click(FabWidget* w, int mx, int my) {
    if (!w || !w->enabled) return;
    g_focusWidget = w;
    if (pXSetInputFocus && w->handle) {
        pXSetInputFocus(g_dpy, (Window)(uintptr_t)w->handle, 1, 0);
        if (pXFlush) pXFlush(g_dpy);
    }
    w->clicked = true;
    switch (w->kind) {
    case FAB_W_CHECKBOX:
        w->value = w->value ? 0 : 1;
        w->changed = true;
        break;
    case FAB_W_RADIO:
        if (!w->value) {
            for (int i = 0; i < g_widget_count; ++i) {
                FabWidget* o = g_widgets[i];
                if (o && o != w && o->kind == FAB_W_RADIO && o->owner == w->owner && o->value) {
                    o->value = 0;
                    fab_backend_widget_draw(o);
                }
            }
            w->value = 1;
            w->changed = true;
        }
        break;
    case FAB_W_COMBOBOX:
        if (w->item_count > 0) {
            w->value = (w->value + 1) % w->item_count;
            fab_x11_sync_selection_text(w);
            w->changed = true;
        }
        break;
    case FAB_W_LISTBOX: {
        int idx = (my - 4) / 18;
        if (idx >= 0 && idx < w->item_count && idx != w->value) {
            w->value = idx;
            fab_x11_sync_selection_text(w);
            w->changed = true;
        }
        break;
    }
    case FAB_W_SLIDER: {
        int span = w->w > 16 ? w->w - 16 : 1;
        int frac = (mx - 8) * (w->max - w->min) / span;
        int v = w->min + frac;
        if (v < w->min) v = w->min;
        if (v > w->max) v = w->max;
        if (v != w->value) { w->value = v; w->changed = true; }
        break;
    }
    case FAB_W_CANVAS:
        w->click_x = mx;
        w->click_y = my;
        break;
    default:
        break;
    }
    fab_backend_widget_draw(w);
}

static void fab_x11_widget_key(FabWidget* w, XKeyEvent* ke) {
    if (!w || w->kind != FAB_W_TEXTBOX || w->readonly) return;
    char buf[16];
    int n = pXLookupString ? pXLookupString(ke, buf, (int)sizeof(buf) - 1, NULL, NULL) : 0;
    if (n < 0) n = 0;
    buf[n] = '\0';
    if (n == 1 && (buf[0] == '\b' || ke->keycode == 22)) {
        size_t len = w->text ? strlen(w->text) : 0;
        if (len) {
            char* nt = fab_dup(w->text);
            if (nt) { nt[len - 1] = '\0'; free(w->text); w->text = nt; w->changed = true; }
        }
        fab_backend_widget_draw(w);
        return;
    }
    if (n > 0) {
        char* add = (char*)malloc((size_t)n + 1);
        if (!add) return;
        int m = 0;
        for (int i = 0; i < n; ++i) {
            unsigned char c = (unsigned char)buf[i];
            if (c == '\r' || c == '\n') { if (!w->multiline) continue; c = '\n'; }
            else if (c < 32) continue;
            add[m++] = (char)c;
        }
        add[m] = '\0';
        if (m > 0) {
            size_t len = w->text ? strlen(w->text) : 0;
            char* nt = (char*)realloc(w->text, len + (size_t)m + 1);
            if (nt) {
                memcpy(nt + len, add, (size_t)m + 1);
                w->text = nt;
                w->changed = true;
            }
        }
        free(add);
        fab_backend_widget_draw(w);
    }
}

static void fab_x11_store_ptr(Window win, const char* atom_name, const void* ptr) {
    if (!g_dpy || !pXInternAtom || !pXChangeProperty || !win) return;
    Atom a = pXInternAtom(g_dpy, atom_name, 0);
    if (!a) return;
    uintptr_t v = (uintptr_t)ptr;
    long parts[2] = { (long)(unsigned int)(v & 0xFFFFFFFFu), (long)(unsigned int)(v >> 32) };
    pXChangeProperty(g_dpy, win, a, 19 /* XA_INTEGER */, 32, 0, (unsigned char*)parts, 2);
}

static void* fab_x11_load_ptr(Window win, const char* atom_name) {
    if (!g_dpy || !pXInternAtom || !pXGetWindowProperty || !win) return NULL;
    Atom a = pXInternAtom(g_dpy, atom_name, 0);
    if (!a) return NULL;
    Atom type = 0; int fmt = 0; unsigned long n = 0, left = 0; unsigned char* data = NULL;
    if (pXGetWindowProperty(g_dpy, win, a, 0, 2, 0, 0, &type, &fmt, &n, &left, &data) == 0 && data) {
        uintptr_t v = 0;
        if (n >= 1) {
            long* l = (long*)data;
            v = (uintptr_t)(unsigned int)l[0];
            if (n >= 2) v |= ((uintptr_t)(unsigned int)l[1]) << 32;
        }
        if (pXFree) pXFree(data);
        return (void*)v;
    }
    return NULL;
}

static FabWindow* fab_x11_find_window(Window win) {
    FabWindow* w = (FabWindow*)fab_x11_load_ptr(win, "FAB_WIN_PTR");
    return w ? w : g_lastWindow;
}

void fab_gui_pump(void) {
    if (!g_dpy || !pXPending || !pXNextEvent) return;
    while (pXPending(g_dpy) > 0) {
        XEvent ev; memset(&ev,0,sizeof(ev));
        pXNextEvent(g_dpy, &ev);
        if (ev.type == 33) { /* ClientMessage */
            if ((Atom)ev.xclient.data.l[0] == g_wm_delete) {
                FabWindow* w = fab_x11_find_window(ev.xclient.window);
                if (w) w->closed = true;
            }
        } else if (ev.type == 17) { /* DestroyNotify */
            FabWindow* w = fab_x11_find_window(ev.xdestroywindow.window);
            if (w && w->handle == (void*)(uintptr_t)ev.xdestroywindow.window) { w->closed = true; w->handle = NULL; }
        } else if (ev.type == 4) { /* ButtonPress */
            Window child = ev.xbutton.window;
            FabWidget* fw = fab_x11_find_widget(child);
            if (fw) { fab_x11_widget_click(fw, ev.xbutton.x, ev.xbutton.y); continue; }
            FabButton* b = (FabButton*)fab_x11_load_ptr(child, "FAB_BTN_PTR");
            if (b && b->enabled) b->clicked = true;
        } else if (ev.type == 6) { /* MotionNotify */
            FabWidget* fw = fab_x11_find_widget(ev.xmotion.window);
            if (fw && fw->enabled && fw->kind == FAB_W_SLIDER && (ev.xmotion.state & (1U << 8))) {
                int span = fw->w > 16 ? fw->w - 16 : 1;
                int v = fw->min + (ev.xmotion.x - 8) * (fw->max - fw->min) / span;
                if (v < fw->min) v = fw->min;
                if (v > fw->max) v = fw->max;
                if (v != fw->value) { fw->value = v; fw->changed = true; fab_backend_widget_draw(fw); }
            }
        } else if (ev.type == 2) { /* KeyPress */
            FabWidget* fw = g_focusWidget;
            if (fw && fw->enabled &&
                (fw->handle == (void*)(uintptr_t)ev.xkey.window ||
                 (fw->owner && fw->owner->handle == (void*)(uintptr_t)ev.xkey.window)))
                fab_x11_widget_key(fw, &ev.xkey);
        } else if (ev.type == 22) { /* ConfigureNotify */
            FabWindow* w = fab_x11_find_window(ev.xconfigure.window);
            if (w && w->handle == (void*)(uintptr_t)ev.xconfigure.window) {
                w->x = ev.xconfigure.x; w->y = ev.xconfigure.y; w->w = ev.xconfigure.width; w->h = ev.xconfigure.height;
            }
        } else if (ev.type == 12) { /* Expose */
            FabWidget* fw = fab_x11_find_widget(ev.xexpose.window);
            if (fw) fab_backend_widget_draw(fw);
        }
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
    fab_x11_store_ptr(win, "FAB_WIN_PTR", w);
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
static void fab_button_realize(FabButton* b){ if(!b||!b->owner||!g_dpy||!b->owner->handle) return; Window parent=(Window)(uintptr_t)b->owner->handle; Window win=(Window)(uintptr_t)b->handle; if(!win && pXCreateSimpleWindow){ win=pXCreateSimpleWindow(g_dpy,parent,b->x,b->y,(unsigned)(b->w>0?b->w:100),(unsigned)(b->h>0?b->h:30),1,pXBlackPixel?pXBlackPixel(g_dpy,g_screen):0,0xD0D0D0); b->handle=(void*)(uintptr_t)win; if(pXSelectInput) pXSelectInput(g_dpy,win,(1L<<15)|(1L<<2)|(1L<<3)); fab_x11_store_ptr(win,"FAB_BTN_PTR",b); if(b->visible && pXMapWindow) pXMapWindow(g_dpy,win);} else if(win && pXMoveResizeWindow) { pXMoveResizeWindow(g_dpy,win,b->x,b->y,(unsigned)(b->w>0?b->w:100),(unsigned)(b->h>0?b->h:30)); }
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

/* X11 widget backend hooks */
static FabWindow* fab_backend_last_window(void) { return g_lastWindow; }

static void fab_backend_widget_draw(FabWidget* w) {
    if (!w || !g_dpy || !w->handle) return;
    Window win = (Window)(uintptr_t)w->handle;
    void* gc = pXCreateGC ? pXCreateGC(g_dpy, win, 0, NULL) : NULL;
    if (!gc) return;
    unsigned long black = pXBlackPixel ? pXBlackPixel(g_dpy, g_screen) : 0;
    unsigned long white = pXWhitePixel ? pXWhitePixel(g_dpy, g_screen) : 0xFFFFFF;
    int ww = w->w > 0 ? w->w : 100;
    int hh = w->h > 0 ? w->h : 24;
    if (pXSetForeground) pXSetForeground(g_dpy, gc, black);
    if (pXClearWindow) pXClearWindow(g_dpy, win);

    switch (w->kind) {
    case FAB_W_TEXTBOX:
        if (pXDrawRectangle) pXDrawRectangle(g_dpy, win, gc, 0, 0, (unsigned)(ww - 1), (unsigned)(hh - 1));
        if (w->text && pXDrawString)
            pXDrawString(g_dpy, win, gc, 4, (w->multiline ? 14 : hh / 2 + 4), w->text, (int)strlen(w->text));
        break;
    case FAB_W_CHECKBOX: {
        int by = (hh - 14) / 2;
        if (pXDrawRectangle) pXDrawRectangle(g_dpy, win, gc, 4, by, 13, 13);
        if (w->value && pXDrawLine) {
            pXDrawLine(g_dpy, win, gc, 6, by + 7, 9, by + 11);
            pXDrawLine(g_dpy, win, gc, 9, by + 11, 15, by + 3);
        }
        if (w->text && pXDrawString)
            pXDrawString(g_dpy, win, gc, 24, hh / 2 + 4, w->text, (int)strlen(w->text));
        break;
    }
    case FAB_W_RADIO: {
        int by = (hh - 14) / 2;
        if (pXDrawArc) pXDrawArc(g_dpy, win, gc, 4, by, 14, 14, 0, 360 * 64);
        if (w->value && pXFillArc) pXFillArc(g_dpy, win, gc, 8, by + 4, 6, 6, 0, 360 * 64);
        if (w->text && pXDrawString)
            pXDrawString(g_dpy, win, gc, 24, hh / 2 + 4, w->text, (int)strlen(w->text));
        break;
    }
    case FAB_W_COMBOBOX: {
        if (pXDrawRectangle) pXDrawRectangle(g_dpy, win, gc, 0, 0, (unsigned)(ww - 1), (unsigned)(hh - 1));
        if (pXFillRectangle) pXFillRectangle(g_dpy, win, gc, ww - 18, 1, 17, (unsigned)(hh - 2));
        if (pXSetForeground) pXSetForeground(g_dpy, gc, black);
        if (pXDrawLine) {
            pXDrawLine(g_dpy, win, gc, ww - 14, hh / 2 - 2, ww - 9, hh / 2 - 2);
            pXDrawLine(g_dpy, win, gc, ww - 9, hh / 2 - 2, ww - 6, hh / 2 + 1);
            pXDrawLine(g_dpy, win, gc, ww - 6, hh / 2 + 1, ww - 3, hh / 2 - 2);
        }
        const char* t = (w->value >= 0 && w->value < w->item_count && w->items[w->value])
                        ? w->items[w->value] : (w->text ? w->text : "");
        if (pXDrawString) pXDrawString(g_dpy, win, gc, 4, hh / 2 + 4, t, (int)strlen(t));
        break;
    }
    case FAB_W_LISTBOX: {
        if (pXDrawRectangle) pXDrawRectangle(g_dpy, win, gc, 0, 0, (unsigned)(ww - 1), (unsigned)(hh - 1));
        for (int i = 0; i < w->item_count; ++i) {
            int y = 4 + i * 18;
            if (y + 16 > hh) break;
            if (i == w->value && pXFillRectangle) pXFillRectangle(g_dpy, win, gc, 2, y - 2, (unsigned)(ww - 5), 17);
            if (pXSetForeground) pXSetForeground(g_dpy, gc, (i == w->value) ? white : black);
            if (w->items[i] && pXDrawString)
                pXDrawString(g_dpy, win, gc, 5, y + 11, w->items[i], (int)strlen(w->items[i]));
        }
        break;
    }
    case FAB_W_PROGRESSBAR: {
        if (pXDrawRectangle) pXDrawRectangle(g_dpy, win, gc, 0, 0, (unsigned)(ww - 1), (unsigned)(hh - 1));
        int span = (w->max > w->min) ? (w->max - w->min) : 1;
        int v = w->value;
        if (v < w->min) v = w->min;
        if (v > w->max) v = w->max;
        int fill = (ww - 4) * (v - w->min) / span;
        if (fill > 0 && pXFillRectangle) pXFillRectangle(g_dpy, win, gc, 2, 2, (unsigned)fill, (unsigned)(hh - 4));
        break;
    }
    case FAB_W_SLIDER: {
        int ty = hh / 2;
        if (pXDrawLine) pXDrawLine(g_dpy, win, gc, 8, ty, ww - 8, ty);
        int span = (w->max > w->min) ? (w->max - w->min) : 1;
        int v = w->value;
        if (v < w->min) v = w->min;
        if (v > w->max) v = w->max;
        int tx = 8 + (ww - 16) * (v - w->min) / span;
        if (pXFillRectangle) pXFillRectangle(g_dpy, win, gc, tx - 5, ty - 9, 10, 18);
        if (pXSetForeground) pXSetForeground(g_dpy, gc, white);
        if (pXDrawRectangle) pXDrawRectangle(g_dpy, win, gc, tx - 5, ty - 9, 9, 17);
        if (pXSetForeground) pXSetForeground(g_dpy, gc, black);
        break;
    }
    case FAB_W_PANEL:
        if (pXDrawRectangle) pXDrawRectangle(g_dpy, win, gc, 0, 0, (unsigned)(ww - 1), (unsigned)(hh - 1));
        if (w->text && pXDrawString) pXDrawString(g_dpy, win, gc, 8, 12, w->text, (int)strlen(w->text));
        break;
    case FAB_W_CANVAS:
        if (pXSetForeground) pXSetForeground(g_dpy, gc, fab_x11_color(w->bg));
        if (pXFillRectangle) pXFillRectangle(g_dpy, win, gc, 0, 0, (unsigned)ww, (unsigned)hh);
        for (int i = 0; i < w->op_count; ++i) {
            FabDrawOp* d = &w->ops[i];
            unsigned long col = fab_x11_color(d->color);
            if (pXSetForeground) pXSetForeground(g_dpy, gc, col);
            switch (d->op) {
            case FAB_DRAW_CLEAR:
                if (pXSetForeground) pXSetForeground(g_dpy, gc, col);
                if (pXFillRectangle) pXFillRectangle(g_dpy, win, gc, 0, 0, (unsigned)ww, (unsigned)hh);
                break;
            case FAB_DRAW_LINE:
                if (pXDrawLine) pXDrawLine(g_dpy, win, gc, d->x1, d->y1, d->x2, d->y2);
                break;
            case FAB_DRAW_RECT:
                if (pXDrawRectangle) pXDrawRectangle(g_dpy, win, gc, d->x1, d->y1,
                    (unsigned)(d->x2 - d->x1), (unsigned)(d->y2 - d->y1));
                break;
            case FAB_DRAW_FILL_RECT:
                if (pXFillRectangle) pXFillRectangle(g_dpy, win, gc, d->x1, d->y1,
                    (unsigned)(d->x2 - d->x1), (unsigned)(d->y2 - d->y1));
                break;
            case FAB_DRAW_CIRCLE:
                if (pXDrawArc) pXDrawArc(g_dpy, win, gc, d->x1 - d->x2, d->y1 - d->x2,
                    (unsigned)(d->x2 * 2), (unsigned)(d->x2 * 2), 0, 360 * 64);
                break;
            case FAB_DRAW_FILL_CIRCLE:
                if (pXFillArc) pXFillArc(g_dpy, win, gc, d->x1 - d->x2, d->y1 - d->x2,
                    (unsigned)(d->x2 * 2), (unsigned)(d->x2 * 2), 0, 360 * 64);
                break;
            case FAB_DRAW_TEXT:
                if (d->text && pXDrawString)
                    pXDrawString(g_dpy, win, gc, d->x1, d->y1, d->text, (int)strlen(d->text));
                break;
            }
        }
        break;
    }
    if (pXFreeGC) pXFreeGC(g_dpy, gc);
    if (pXFlush) pXFlush(g_dpy);
}

static void fab_backend_widget_sync(FabWidget* w) {
    if (!w || !w->owner || !w->owner->handle) return;
    fab_gui_ensure_display();
    if (!g_dpy || !pXCreateSimpleWindow) return;
    Window parent = (Window)(uintptr_t)w->owner->handle;
    Window win = (Window)(uintptr_t)w->handle;
    int ww = w->w > 0 ? w->w : 100;
    int hh = w->h > 0 ? w->h : 24;
    unsigned long black = pXBlackPixel ? pXBlackPixel(g_dpy, g_screen) : 0;
    unsigned long white = pXWhitePixel ? pXWhitePixel(g_dpy, g_screen) : 0xFFFFFF;
    if (!win) {
        win = pXCreateSimpleWindow(g_dpy, parent, w->x, w->y, (unsigned)ww, (unsigned)hh,
                                   0, black, white);
        if (!win) return;
        w->handle = (void*)(uintptr_t)win;
        if (g_widget_count < 512) g_widgets[g_widget_count++] = w;
        long mask = (1L << 15) | (1L << 2) | (1L << 0); /* Exposure | ButtonPress | KeyPress */
        if (w->kind == FAB_W_SLIDER || w->kind == FAB_W_CANVAS) mask |= (1L << 13); /* ButtonMotionMask */
        if (pXSelectInput) pXSelectInput(g_dpy, win, mask);
    } else if (pXMoveResizeWindow) {
        pXMoveResizeWindow(g_dpy, win, w->x, w->y, (unsigned)ww, (unsigned)hh);
    }
    if (w->visible) { if (pXMapWindow) pXMapWindow(g_dpy, win); }
    else { if (pXUnmapWindow) pXUnmapWindow(g_dpy, win); }
    fab_backend_widget_draw(w);
}

static void fab_backend_widget_destroy(FabWidget* w) {
    if (!w) return;
    Window win = (Window)(uintptr_t)w->handle;
    if (win && g_dpy && pXDestroyWindow) pXDestroyWindow(g_dpy, win);
    for (int i = 0; i < g_widget_count; ++i) {
        if (g_widgets[i] == w) {
            g_widgets[i] = g_widgets[g_widget_count - 1];
            g_widgets[--g_widget_count] = NULL;
            break;
        }
    }
    if (g_focusWidget == w) g_focusWidget = NULL;
    w->handle = NULL;
}

static void fab_backend_widget_focus(FabWidget* w) {
    if (!w || !w->handle || !g_dpy) return;
    g_focusWidget = w;
    if (pXSetInputFocus) pXSetInputFocus(g_dpy, (Window)(uintptr_t)w->handle, 1, 0);
    if (pXFlush) pXFlush(g_dpy);
}

#else
/* Portable stub backend: compiles everywhere; no native window. */
void fab_gui_pump(void) {}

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

const char* fab_button_get_text(void* p){ return fab_dup((p && ((FabButton*)p)->text) ? ((FabButton*)p)->text : ""); }
int32_t fab_button_get_x(void* p){ return p ? ((FabButton*)p)->x : 0; }
int32_t fab_button_get_y(void* p){ return p ? ((FabButton*)p)->y : 0; }
int32_t fab_button_get_width(void* p){ return p ? ((FabButton*)p)->w : 0; }
int32_t fab_button_get_height(void* p){ return p ? ((FabButton*)p)->h : 0; }
void fab_button_set_x(void* p, int32_t x){ if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_position(p,x,b->y); }
void fab_button_set_y(void* p, int32_t y){ if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_position(p,b->x,y); }
void fab_button_set_width(void* p, int32_t w){ if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_size(p,w,b->h); }
void fab_button_set_height(void* p, int32_t h){ if(!p) return; FabButton* b=(FabButton*)p; fab_button_set_size(p,b->w,h); }
void fab_button_hide(void* p){ (void)p; }
void fab_button_show(void* p){ (void)p; }
void fab_button_set_visible(void* p, bool v){ (void)p; (void)v; }
bool fab_button_get_visible(void* p){ (void)p; return true; }
void fab_button_set_enabled(void* p, bool v){ (void)p; (void)v; }
bool fab_button_get_enabled(void* p){ (void)p; return true; }
void fab_button_move(void* p,int32_t x,int32_t y){ fab_button_set_position(p,x,y); }
void fab_button_resize(void* p,int32_t w,int32_t h){ fab_button_set_size(p,w,h); }
void fab_button_enable(void* p){ fab_button_set_enabled(p,true); }
void fab_button_disable(void* p){ fab_button_set_enabled(p,false); }
bool fab_button_is_visible(void* p){ return fab_button_get_visible(p); }
bool fab_button_is_enabled(void* p){ return fab_button_get_enabled(p); }
void fab_button_toggle_visible(void* p){ if(!p) return; fab_button_set_visible(p, !fab_button_get_visible(p)); }
void fab_button_toggle_enabled(void* p){ if(!p) return; fab_button_set_enabled(p, !fab_button_get_enabled(p)); }
void fab_button_set_bounds(void* p,int32_t x,int32_t y,int32_t w,int32_t h){ fab_button_set_position(p,x,y); fab_button_set_size(p,w,h); }
bool fab_button_is_pressed(void* p){ (void)p; return false; }
void fab_button_click(void* p){ if(!p) return; ((FabButton*)p)->clicked = true; }
void fab_button_focus(void* p){ (void)p; }

/* Stub widget backend hooks */
static FabWindow* fab_backend_last_window(void) { return NULL; }
static void fab_backend_widget_sync(FabWidget* w) { (void)w; }
static void fab_backend_widget_draw(FabWidget* w) { (void)w; }
static void fab_backend_widget_destroy(FabWidget* w) { if (w) w->handle = NULL; }
static void fab_backend_widget_focus(FabWidget* w) { (void)w; }

#endif

#ifdef __cplusplus
}
#endif
