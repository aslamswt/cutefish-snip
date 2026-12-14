/* Cutefish Snip - the markup editor.
 *
 * The snip is kept as an untouched base image plus a list of annotation
 * objects and a crop rectangle. Every edit pushes a new immutable State, which
 * gives unlimited undo/redo; exporting renders base + objects inside the crop. */
#include "snip.h"
#include <math.h>
#include <string.h>

#define PAD_X 32.0
#define PAD_TOP 28.0
#define PAD_BOTTOM 96.0   /* room for the floating palette */

typedef enum {
    T_PEN, T_HIGHLIGHT, T_ERASER, T_LINE, T_ARROW, T_RECT, T_ELLIPSE, T_TEXT, T_PIXELATE, T_CROP, T_N
} Tool;

typedef enum { O_PEN, O_HIGHLIGHT, O_LINE, O_ARROW, O_RECT, O_ELLIPSE, O_TEXT, O_PIXELATE } ObjType;

typedef struct {
    int ref;
    ObjType type;
    GdkRGBA color;
    double size;        /* stroke width, font size or pixel block size */
    gboolean fill;
    GArray *pts;        /* x,y pairs in image coordinates */
    char *text;
} Obj;

typedef struct {
    GPtrArray *objs;
    GdkRectangle crop;
} State;

static const struct {
    const char *icon, *name, *key;
} tool_info[T_N] = {
    {"snip-pen-symbolic", "Pen", "P"},
    {"snip-highlighter-symbolic", "Highlighter", "H"},
    {"snip-eraser-symbolic", "Eraser", "E"},
    {"snip-line-symbolic", "Line", "L"},
    {"snip-arrow-symbolic", "Arrow", "A"},
    {"snip-rect-symbolic", "Rectangle", "R"},
    {"snip-ellipse-symbolic", "Ellipse", "O"},
    {"snip-text-symbolic", "Text", "T"},
    {"snip-pixelate-symbolic", "Redact (pixelate)", "X"},
    {"snip-crop-symbolic", "Crop", "C"},
};

static const char *palette[] = {
    "#000000", "#FFFFFF", "#E81123", "#FF8C00", "#FFD800", "#16C60C", "#0078D4", "#8E44AD", "#E3008C",
};

typedef struct {
    GtkWidget *win, *stack, *scroller, *area;
    GtkWidget *tool_btns[T_N];
    GtkWidget *opts_colors, *opts_size, *size_scale, *size_label, *fill_check;
    GtkWidget *opts_crop, *crop_label, *opts_eraser, *opts_hint;
    GtkWidget *color_btn;
    GPtrArray *swatches;
    GtkWidget *dims_label, *zoom_label, *toast_label, *toast_rev;
    GtkWidget *mode_image;

    cairo_surface_t *base;
    int W, H;
    GPtrArray *history;
    int hpos, saved_pos;
    char *path;

    Tool tool, prev_tool;
    GdkRGBA color[T_N];
    double size[T_N];
    gboolean fill[T_N];

    double zoom;
    gboolean fit;
    guint fit_idle;
    int last_alloc_w, last_alloc_h;

    Obj *cur;
    gboolean drawing;
    gboolean shift;
    GHashTable *erasing;

    Obj *text_obj;
    Obj *text_replacing;
    GtkIMContext *im;
    gboolean caret_on;
    guint caret_timer;

    GdkRectangle crop_tmp, crop_start;
    int crop_handle;
    double drag_x, drag_y;

    guint copy_timer, toast_timer;
    gboolean syncing;
} Ed;


/* ---------- objects and states ---------- */

static Obj *obj_new(ObjType t, const GdkRGBA *c, double size, gboolean fill)
{
    Obj *o = g_new0(Obj, 1);
    o->ref = 1;
    o->type = t;
    o->color = *c;
    o->size = size;
    o->fill = fill;
    o->pts = g_array_new(FALSE, FALSE, sizeof(double));
    return o;
}

static Obj *obj_ref(Obj *o) { o->ref++; return o; }

static void obj_unref(gpointer p)
{
    Obj *o = p;
    if (!o || --o->ref > 0) return;
    g_array_unref(o->pts);
    g_free(o->text);
    g_free(o);
}

static Obj *obj_copy(Obj *src)
{
    Obj *o = obj_new(src->type, &src->color, src->size, src->fill);
    g_array_append_vals(o->pts, src->pts->data, src->pts->len);
    o->text = g_strdup(src->text);
    return o;
}

static void obj_add_pt(Obj *o, double x, double y)
{
    g_array_append_val(o->pts, x);
    g_array_append_val(o->pts, y);
}

#define PX(o, i) g_array_index((o)->pts, double, 2 * (i))
#define PY(o, i) g_array_index((o)->pts, double, 2 * (i) + 1)
#define NPTS(o) ((o)->pts->len / 2)

static void obj_set_pt(Obj *o, guint i, double x, double y)
{
    while (NPTS(o) <= i) obj_add_pt(o, x, y);
    g_array_index(o->pts, double, 2 * i) = x;
    g_array_index(o->pts, double, 2 * i + 1) = y;
}

static State *state_new(void)
{
    State *s = g_new0(State, 1);
    s->objs = g_ptr_array_new_with_free_func(obj_unref);
    return s;
}

static State *state_copy(State *src)
{
    State *s = state_new();
    for (guint i = 0; i < src->objs->len; i++)
        g_ptr_array_add(s->objs, obj_ref(g_ptr_array_index(src->objs, i)));
    s->crop = src->crop;
    return s;
}

static void state_free(gpointer p)
{
    State *s = p;
    g_ptr_array_unref(s->objs);
    g_free(s);
}

static State *cur_state(Ed *ed) { return g_ptr_array_index(ed->history, ed->hpos); }
static gboolean is_dirty(Ed *ed) { return ed->base && ed->hpos != ed->saved_pos; }

/* ---------- rendering ---------- */

static void obj_rect(Obj *o, double *x, double *y, double *w, double *h)
{
    double x0 = PX(o, 0), y0 = PY(o, 0), x1 = NPTS(o) > 1 ? PX(o, 1) : x0, y1 = NPTS(o) > 1 ? PY(o, 1) : y0;
    *x = MIN(x0, x1); *y = MIN(y0, y1);
    *w = fabs(x1 - x0); *h = fabs(y1 - y0);
}

static void smooth_path(cairo_t *cr, Obj *o)
{
    guint n = NPTS(o);
    cairo_move_to(cr, PX(o, 0), PY(o, 0));
    if (n == 1) { cairo_line_to(cr, PX(o, 0) + 0.01, PY(o, 0)); return; }
    if (n == 2) { cairo_line_to(cr, PX(o, 1), PY(o, 1)); return; }
    for (guint i = 1; i + 1 < n; i++) {
        double qx = PX(o, i), qy = PY(o, i);
        double mx = (qx + PX(o, i + 1)) / 2, my = (qy + PY(o, i + 1)) / 2;
        double x0, y0;
        cairo_get_current_point(cr, &x0, &y0);
        cairo_curve_to(cr, x0 + 2.0 / 3 * (qx - x0), y0 + 2.0 / 3 * (qy - y0),
                       mx + 2.0 / 3 * (qx - mx), my + 2.0 / 3 * (qy - my), mx, my);
    }
    cairo_line_to(cr, PX(o, n - 1), PY(o, n - 1));
}

static PangoFontDescription *text_font(Obj *o)
{
    PangoFontDescription *fd = pango_font_description_from_string("Sans Bold");
    pango_font_description_set_absolute_size(fd, o->size * PANGO_SCALE);
    return fd;
}

static PangoLayout *text_layout_for(PangoContext *ctx, Obj *o)
{
    PangoLayout *l = pango_layout_new(ctx);
    PangoFontDescription *fd = text_font(o);
    pango_layout_set_font_description(l, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(l, o->text ? o->text : "", -1);
    return l;
}

static void text_extents(Obj *o, double *w, double *h)
{
    static PangoContext *ctx;
    if (!ctx) ctx = pango_font_map_create_context(pango_cairo_font_map_get_default());
    PangoLayout *l = text_layout_for(ctx, o);
    int tw, th;
    pango_layout_get_pixel_size(l, &tw, &th);
    g_object_unref(l);
    *w = MAX(tw, o->size * 0.6);
    *h = MAX(th, o->size * 1.2);
}

static void draw_arrow(cairo_t *cr, Obj *o)
{
    double x0 = PX(o, 0), y0 = PY(o, 0), x1 = PX(o, 1), y1 = PY(o, 1);
    double len = hypot(x1 - x0, y1 - y0);
    if (len < 0.5) return;
    double ux = (x1 - x0) / len, uy = (y1 - y0) / len;
    double head = MAX(10.0, o->size * 3.2);
    head = MIN(head, len);
    double wid = head * 0.55;
    double bx = x1 - ux * head, by = y1 - uy * head;
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr, x0, y0);
    cairo_line_to(cr, x1 - ux * head * 0.7, y1 - uy * head * 0.7);
    cairo_stroke(cr);
    cairo_move_to(cr, x1, y1);
    cairo_line_to(cr, bx - uy * wid, by + ux * wid);
    cairo_line_to(cr, bx + uy * wid, by - ux * wid);
    cairo_close_path(cr);
    cairo_fill(cr);
}

static void draw_pixelate(cairo_t *cr, Obj *o, cairo_surface_t *base, int W, int H)
{
    double x, y, w, h;
    obj_rect(o, &x, &y, &w, &h);
    int ix = (int)floor(MAX(0, x)), iy = (int)floor(MAX(0, y));
    int iw = (int)ceil(MIN(W, x + w)) - ix, ih = (int)ceil(MIN(H, y + h)) - iy;
    if (iw < 1 || ih < 1) return;
    double block = MAX(2.0, o->size);
    int sw = MAX(1, (int)ceil(iw / block)), sh = MAX(1, (int)ceil(ih / block));
    cairo_surface_t *small = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sw, sh);
    cairo_t *sc = cairo_create(small);
    cairo_scale(sc, (double)sw / iw, (double)sh / ih);
    cairo_set_source_surface(sc, base, -ix, -iy);
    cairo_pattern_set_filter(cairo_get_source(sc), CAIRO_FILTER_GOOD);
    cairo_paint(sc);
    cairo_destroy(sc);

    cairo_save(cr);
    cairo_rectangle(cr, ix, iy, iw, ih);
    cairo_clip(cr);
    cairo_translate(cr, ix, iy);
    cairo_scale(cr, (double)iw / sw, (double)ih / sh);
    cairo_set_source_surface(cr, small, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
    cairo_paint(cr);
    cairo_restore(cr);
    cairo_surface_destroy(small);
}

static void draw_obj(cairo_t *cr, Obj *o, cairo_surface_t *base, int W, int H)
{
    if (!o || NPTS(o) == 0) return;
    cairo_save(cr);
    gdk_cairo_set_source_rgba(cr, &o->color);
    cairo_set_line_width(cr, o->size);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    double x, y, w, h;
    switch (o->type) {
    case O_PEN:
        smooth_path(cr, o);
        cairo_stroke(cr);
        break;
    case O_HIGHLIGHT:
        cairo_push_group(cr);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_SQUARE);
        smooth_path(cr, o);
        cairo_stroke(cr);
        cairo_pop_group_to_source(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_MULTIPLY);
        cairo_paint_with_alpha(cr, 0.85);
        break;
    case O_LINE:
        if (NPTS(o) < 2) break;
        cairo_move_to(cr, PX(o, 0), PY(o, 0));
        cairo_line_to(cr, PX(o, 1), PY(o, 1));
        cairo_stroke(cr);
        break;
    case O_ARROW:
        if (NPTS(o) >= 2) draw_arrow(cr, o);
        break;
    case O_RECT:
        obj_rect(o, &x, &y, &w, &h);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
        cairo_rectangle(cr, x, y, w, h);
        if (o->fill) cairo_fill(cr); else cairo_stroke(cr);
        break;
    case O_ELLIPSE:
        obj_rect(o, &x, &y, &w, &h);
        if (w < 0.5 || h < 0.5) break;
        cairo_save(cr);
        cairo_translate(cr, x + w / 2, y + h / 2);
        cairo_scale(cr, w / 2, h / 2);
        cairo_arc(cr, 0, 0, 1, 0, 2 * G_PI);
        cairo_restore(cr);
        if (o->fill) cairo_fill(cr); else cairo_stroke(cr);
        break;
    case O_TEXT: {
        PangoLayout *l = pango_cairo_create_layout(cr);
        PangoFontDescription *fd = text_font(o);
        pango_layout_set_font_description(l, fd);
        pango_font_description_free(fd);
        pango_layout_set_text(l, o->text ? o->text : "", -1);
        cairo_move_to(cr, PX(o, 0), PY(o, 0));
        pango_cairo_show_layout(cr, l);
        g_object_unref(l);
        break;
    }
    case O_PIXELATE:
        draw_pixelate(cr, o, base, W, H);
        break;
    }
    cairo_restore(cr);
}

static void render_objects(cairo_t *cr, Ed *ed, State *s, gboolean live)
{
    for (guint i = 0; i < s->objs->len; i++) {
        Obj *o = g_ptr_array_index(s->objs, i);
        if (live && ed->erasing && g_hash_table_contains(ed->erasing, o)) continue;
        if (live && o == ed->text_replacing) continue;
        draw_obj(cr, o, ed->base, ed->W, ed->H);
    }
}

static cairo_surface_t *render_final(Ed *ed)
{
    if (!ed->base) return NULL;
    State *s = cur_state(ed);
    cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, s->crop.width, s->crop.height);
    cairo_t *cr = cairo_create(out);
    cairo_translate(cr, -s->crop.x, -s->crop.y);
    cairo_set_source_surface(cr, ed->base, 0, 0);
    cairo_paint(cr);
    render_objects(cr, ed, s, FALSE);
    cairo_destroy(cr);
    return out;
}

/* ---------- view geometry ---------- */

static GdkRectangle view_rect(Ed *ed)
{
    if (ed->tool == T_CROP) return (GdkRectangle){0, 0, ed->W, ed->H};
    return cur_state(ed)->crop;
}

static void view_origin(Ed *ed, double *ox, double *oy)
{
    GdkRectangle v = view_rect(ed);
    double aw = gtk_widget_get_allocated_width(ed->area), ah = gtk_widget_get_allocated_height(ed->area);
    *ox = MAX(PAD_X, floor((aw - v.width * ed->zoom) / 2));
    *oy = MAX(PAD_TOP, floor(PAD_TOP + (ah - PAD_TOP - PAD_BOTTOM - v.height * ed->zoom) / 2));
}

static void to_image(Ed *ed, double wx, double wy, double *ix, double *iy)
{
    double ox, oy;
    view_origin(ed, &ox, &oy);
    GdkRectangle v = view_rect(ed);
    *ix = (wx - ox) / ed->zoom + v.x;
    *iy = (wy - oy) / ed->zoom + v.y;
}

static void update_status(Ed *ed)
{
    if (!ed->base) return;
    GdkRectangle c = ed->tool == T_CROP ? ed->crop_tmp : cur_state(ed)->crop;
    g_autofree char *d = g_strdup_printf("%d × %d px", c.width, c.height);
    gtk_label_set_text(GTK_LABEL(ed->dims_label), d);
    if (ed->crop_label) gtk_label_set_text(GTK_LABEL(ed->crop_label), d);
    g_autofree char *z = g_strdup_printf("%d%%", (int)round(ed->zoom * 100));
    gtk_label_set_text(GTK_LABEL(ed->zoom_label), z);
}

static void update_canvas(Ed *ed)
{
    if (!ed->base) return;
    GdkRectangle v = view_rect(ed);
    if (ed->fit) {
        double aw = gtk_widget_get_allocated_width(ed->scroller);
        double ah = gtk_widget_get_allocated_height(ed->scroller);
        if (aw < 50 || ah < 50) { aw = 900; ah = 560; }
        double z = MIN((aw - 2 * PAD_X) / v.width, (ah - PAD_TOP - PAD_BOTTOM) / v.height);
        ed->zoom = CLAMP(MIN(z, 1.0), 0.05, 1.0);
    }
    gtk_widget_set_size_request(ed->area, (int)ceil(v.width * ed->zoom + 2 * PAD_X),
                                (int)ceil(v.height * ed->zoom + PAD_TOP + PAD_BOTTOM));
    gtk_widget_queue_draw(ed->area);
    update_status(ed);
}

static gboolean fit_idle_cb(gpointer data)
{
    Ed *ed = data;
    ed->fit_idle = 0;
    update_canvas(ed);
    return G_SOURCE_REMOVE;
}

static void on_scroller_alloc(GtkWidget *w, GdkRectangle *a, gpointer data)
{
    (void)w;
    Ed *ed = data;
    if (!ed->fit || (a->width == ed->last_alloc_w && a->height == ed->last_alloc_h)) return;
    ed->last_alloc_w = a->width;
    ed->last_alloc_h = a->height;
    if (!ed->fit_idle) ed->fit_idle = g_idle_add(fit_idle_cb, ed);
}

static void set_zoom(Ed *ed, double z)
{
    ed->fit = FALSE;
    ed->zoom = CLAMP(z, 0.05, 8.0);
    update_canvas(ed);
}

/* ---------- history ---------- */

static void update_actions(Ed *ed)
{
    GActionMap *m = G_ACTION_MAP(ed->win);
    gboolean img = ed->base != NULL;
    g_simple_action_set_enabled(G_SIMPLE_ACTION(g_action_map_lookup_action(m, "undo")), img && ed->hpos > 0);
    g_simple_action_set_enabled(G_SIMPLE_ACTION(g_action_map_lookup_action(m, "redo")),
                                img && ed->hpos + 1 < (int)ed->history->len);
    const char *need_img[] = {"copy", "save", "save-as", "print", "ocr", "zoom-in", "zoom-out", "zoom-fit",
                              "zoom-100", "erase-all"};
    for (guint i = 0; i < G_N_ELEMENTS(need_img); i++)
        g_simple_action_set_enabled(G_SIMPLE_ACTION(g_action_map_lookup_action(m, need_img[i])), img);
    for (int t = 0; t < T_N; t++) gtk_widget_set_sensitive(ed->tool_btns[t], img);
}

static gboolean auto_copy_cb(gpointer data)
{
    Ed *ed = data;
    ed->copy_timer = 0;
    cairo_surface_t *s = render_final(ed);
    if (s) { snip_copy_surface(s); cairo_surface_destroy(s); }
    return G_SOURCE_REMOVE;
}

static void push_state(Ed *ed, State *s)
{
    g_ptr_array_set_size(ed->history, ed->hpos + 1);
    g_ptr_array_add(ed->history, s);
    ed->hpos++;
    if (ed->saved_pos >= ed->hpos) ed->saved_pos = -1;
    update_actions(ed);
    update_canvas(ed);
    if (snip_settings()->auto_copy) {
        if (ed->copy_timer) g_source_remove(ed->copy_timer);
        ed->copy_timer = g_timeout_add(600, auto_copy_cb, ed);
    }
}

/* ---------- toast ---------- */

static gboolean toast_hide_cb(gpointer data)
{
    Ed *ed = data;
    ed->toast_timer = 0;
    gtk_revealer_set_reveal_child(GTK_REVEALER(ed->toast_rev), FALSE);
    return G_SOURCE_REMOVE;
}

static void toast(Ed *ed, const char *msg)
{
    gtk_label_set_text(GTK_LABEL(ed->toast_label), msg);
    gtk_revealer_set_reveal_child(GTK_REVEALER(ed->toast_rev), TRUE);
    if (ed->toast_timer) g_source_remove(ed->toast_timer);
    ed->toast_timer = g_timeout_add(2200, toast_hide_cb, ed);
}

/* ---------- text editing ---------- */

static gboolean caret_cb(gpointer data)
{
    Ed *ed = data;
    ed->caret_on = !ed->caret_on;
    gtk_widget_queue_draw(ed->area);
    return G_SOURCE_CONTINUE;
}

static void text_commit(Ed *ed)
{
    if (!ed->text_obj) return;
    Obj *t = ed->text_obj;
    Obj *old = ed->text_replacing;
    ed->text_obj = NULL;
    ed->text_replacing = NULL;
    if (ed->caret_timer) { g_source_remove(ed->caret_timer); ed->caret_timer = 0; }
    gtk_im_context_focus_out(ed->im);
    gtk_im_context_reset(ed->im);

    gboolean empty = TRUE;
    for (const char *c = t->text; c && *c; c++)
        if (!g_ascii_isspace(*c)) { empty = FALSE; break; }
    State *s = NULL;
    if (old) {
        State *cs = cur_state(ed);
        guint idx;
        if (g_ptr_array_find(cs->objs, old, &idx)) {
            gboolean same = !empty && g_strcmp0(old->text, t->text) == 0 && gdk_rgba_equal(&old->color, &t->color) &&
                            old->size == t->size && PX(old, 0) == PX(t, 0) && PY(old, 0) == PY(t, 0);
            if (!same) {
                s = state_copy(cs);
                if (empty) g_ptr_array_remove_index(s->objs, idx);
                else { obj_unref(g_ptr_array_index(s->objs, idx)); g_ptr_array_index(s->objs, idx) = obj_ref(t); }
            }
        }
    } else if (!empty) {
        s = state_copy(cur_state(ed));
        g_ptr_array_add(s->objs, obj_ref(t));
    }
    obj_unref(t);
    if (s) push_state(ed, s);
    gtk_widget_queue_draw(ed->area);
}

static void text_begin(Ed *ed, Obj *t, Obj *replacing)
{
    ed->text_obj = t;
    ed->text_replacing = replacing;
    if (!t->text) t->text = g_strdup("");
    gtk_widget_grab_focus(ed->area);
    gtk_im_context_focus_in(ed->im);
    ed->caret_on = TRUE;
    if (!ed->caret_timer) ed->caret_timer = g_timeout_add(530, caret_cb, ed);
    gtk_widget_queue_draw(ed->area);
}

static void on_im_commit(GtkIMContext *im, const char *str, gpointer data)
{
    (void)im;
    Ed *ed = data;
    if (!ed->text_obj) return;
    char *n = g_strconcat(ed->text_obj->text ? ed->text_obj->text : "", str, NULL);
    g_free(ed->text_obj->text);
    ed->text_obj->text = n;
    ed->caret_on = TRUE;
    gtk_widget_queue_draw(ed->area);
}

static void text_backspace(Ed *ed)
{
    char *t = ed->text_obj->text;
    if (!t || !*t) return;
    char *last = g_utf8_find_prev_char(t, t + strlen(t));
    if (last) *last = '\0';
    gtk_widget_queue_draw(ed->area);
}

/* ---------- tool options ---------- */

static void sync_swatches(Ed *ed)
{
    for (guint i = 0; i < ed->swatches->len; i++)
        gtk_widget_queue_draw(g_ptr_array_index(ed->swatches, i));
    ed->syncing = TRUE;
    gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(ed->color_btn), &ed->color[ed->tool]);
    ed->syncing = FALSE;
}

static void apply_style_to_text(Ed *ed)
{
    if (!ed->text_obj) return;
    ed->text_obj->color = ed->color[T_TEXT];
    ed->text_obj->size = ed->size[T_TEXT];
    gtk_widget_queue_draw(ed->area);
}

static void set_color(Ed *ed, const GdkRGBA *c)
{
    ed->color[ed->tool] = *c;
    sync_swatches(ed);
    apply_style_to_text(ed);
}

static void update_options(Ed *ed)
{
    Tool t = ed->tool;
    gboolean colors = t != T_ERASER && t != T_PIXELATE && t != T_CROP;
    gboolean size = t != T_ERASER && t != T_CROP;
    gtk_widget_set_visible(ed->opts_colors, colors);
    gtk_widget_set_visible(ed->opts_size, size);
    gtk_widget_set_visible(ed->fill_check, t == T_RECT || t == T_ELLIPSE);
    gtk_widget_set_visible(ed->opts_crop, t == T_CROP);
    gtk_widget_set_visible(ed->opts_eraser, t == T_ERASER);

    const char *hint = "";
    double lo = 1, hi = 40;
    switch (t) {
    case T_PEN: lo = 1; hi = 40; hint = "Drag to draw"; break;
    case T_HIGHLIGHT: lo = 6; hi = 60; hint = "Drag over text to highlight it"; break;
    case T_LINE: case T_ARROW: lo = 1; hi = 30; hint = "Drag to draw · hold Shift to snap the angle"; break;
    case T_RECT: case T_ELLIPSE: lo = 1; hi = 30; hint = "Drag to draw · hold Shift for a square or circle"; break;
    case T_TEXT: lo = 10; hi = 120; hint = "Click to type · click a text to change it · Esc to finish"; break;
    case T_PIXELATE: lo = 4; hi = 40; hint = "Drag over private details to hide them"; break;
    case T_ERASER: hint = "Click or drag over a mark to erase it"; break;
    case T_CROP: hint = "Drag the handles · Enter to apply · Esc to cancel"; break;
    default: break;
    }
    gtk_label_set_text(GTK_LABEL(ed->opts_hint), ed->base ? hint : "");
    gtk_label_set_text(GTK_LABEL(ed->size_label), t == T_TEXT ? "Font size" : t == T_PIXELATE ? "Block size" : "Size");
    ed->syncing = TRUE;
    gtk_range_set_range(GTK_RANGE(ed->size_scale), lo, hi);
    gtk_range_set_value(GTK_RANGE(ed->size_scale), ed->size[t]);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ed->fill_check), ed->fill[t]);
    ed->syncing = FALSE;
    sync_swatches(ed);
}

static void set_cursor(Ed *ed)
{
    GdkWindow *w = gtk_widget_get_window(ed->area);
    if (!w) return;
    const char *name = "crosshair";
    if (ed->tool == T_TEXT) name = "text";
    else if (ed->tool == T_CROP) name = "default";
    else if (ed->tool == T_ERASER) name = "cell";
    if (!ed->base) name = "default";
    GdkCursor *c = gdk_cursor_new_from_name(gtk_widget_get_display(ed->area), name);
    gdk_window_set_cursor(w, c);
    if (c) g_object_unref(c);
}

static void crop_apply(Ed *ed);
static void crop_cancel(Ed *ed);

static void select_tool(Ed *ed, Tool t)
{
    if (!ed->base) return;
    if (ed->text_obj) text_commit(ed);
    if (ed->tool == T_CROP && t != T_CROP) crop_apply(ed);
    if (t == T_CROP && ed->tool != T_CROP) {
        ed->prev_tool = ed->tool;
        ed->crop_tmp = cur_state(ed)->crop;
    }
    if ((t == T_CROP) != (ed->tool == T_CROP)) ed->fit = TRUE;
    ed->tool = t;
    ed->syncing = TRUE;
    for (int i = 0; i < T_N; i++)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ed->tool_btns[i]), i == (int)t);
    ed->syncing = FALSE;
    update_options(ed);
    set_cursor(ed);
    update_canvas(ed);
}

static void on_tool_toggled(GtkToggleButton *b, gpointer data)
{
    Ed *ed = data;
    if (ed->syncing) return;
    Tool t = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "tool"));
    if (!gtk_toggle_button_get_active(b)) {
        if (t == ed->tool) { ed->syncing = TRUE; gtk_toggle_button_set_active(b, TRUE); ed->syncing = FALSE; }
        return;
    }
    select_tool(ed, t);
}

/* ---------- crop ---------- */

static void crop_finish(Ed *ed)
{
    Tool back = ed->prev_tool == T_CROP ? T_PEN : ed->prev_tool;
    ed->tool = back; /* avoid recursion through select_tool */
    select_tool(ed, back);
}

static void crop_apply(Ed *ed)
{
    State *cs = cur_state(ed);
    GdkRectangle c = ed->crop_tmp;
    if (c.width >= 1 && c.height >= 1 &&
        (c.x != cs->crop.x || c.y != cs->crop.y || c.width != cs->crop.width || c.height != cs->crop.height)) {
        State *s = state_copy(cs);
        s->crop = c;
        ed->tool = T_PEN; /* view switches back to the crop */
        ed->fit = TRUE;
        push_state(ed, s);
    }
}

static void crop_cancel(Ed *ed)
{
    ed->crop_tmp = cur_state(ed)->crop;
    crop_finish(ed);
}

static void on_crop_apply(GtkButton *b, gpointer d) { (void)b; Ed *ed = d; crop_apply(ed); crop_finish(ed); }
static void on_crop_cancel(GtkButton *b, gpointer d) { (void)b; crop_cancel(d); }
static void on_crop_reset(GtkButton *b, gpointer d)
{
    (void)b;
    Ed *ed = d;
    ed->crop_tmp = (GdkRectangle){0, 0, ed->W, ed->H};
    update_status(ed);
    gtk_widget_queue_draw(ed->area);
}

/* handle positions: 0..7 = nw n ne e se s sw w, 8 = move, 9 = new */
static int crop_hit(Ed *ed, double wx, double wy)
{
    double ox, oy;
    view_origin(ed, &ox, &oy);
    GdkRectangle c = ed->crop_tmp;
    double x0 = ox + c.x * ed->zoom, y0 = oy + c.y * ed->zoom;
    double x1 = x0 + c.width * ed->zoom, y1 = y0 + c.height * ed->zoom;
    double mx = (x0 + x1) / 2, my = (y0 + y1) / 2;
    double hx[8] = {x0, mx, x1, x1, x1, mx, x0, x0};
    double hy[8] = {y0, y0, y0, my, y1, y1, y1, my};
    for (int i = 0; i < 8; i++)
        if (fabs(wx - hx[i]) <= 10 && fabs(wy - hy[i]) <= 10) return i;
    double tol = 6;
    if (wy > y0 && wy < y1 && fabs(wx - x0) < tol) return 7;
    if (wy > y0 && wy < y1 && fabs(wx - x1) < tol) return 3;
    if (wx > x0 && wx < x1 && fabs(wy - y0) < tol) return 1;
    if (wx > x0 && wx < x1 && fabs(wy - y1) < tol) return 5;
    if (wx > x0 && wx < x1 && wy > y0 && wy < y1) return 8;
    return 9;
}

static const char *crop_cursor_names[] = {"nw-resize", "n-resize", "ne-resize", "e-resize", "se-resize",
                                          "s-resize", "sw-resize", "w-resize", "move", "crosshair"};

static void crop_drag(Ed *ed, double ix, double iy)
{
    GdkRectangle s = ed->crop_start;
    double x0 = s.x, y0 = s.y, x1 = s.x + s.width, y1 = s.y + s.height;
    double dx = ix - ed->drag_x, dy = iy - ed->drag_y;
    int h = ed->crop_handle;
    if (h == 8) {
        double nx = CLAMP(x0 + dx, 0, ed->W - s.width), ny = CLAMP(y0 + dy, 0, ed->H - s.height);
        ed->crop_tmp = (GdkRectangle){(int)round(nx), (int)round(ny), s.width, s.height};
        return;
    }
    if (h == 9) {
        x0 = ed->drag_x; y0 = ed->drag_y; x1 = ix; y1 = iy;
    } else {
        if (h == 0 || h == 6 || h == 7) x0 += dx;
        if (h == 2 || h == 3 || h == 4) x1 += dx;
        if (h == 0 || h == 1 || h == 2) y0 += dy;
        if (h == 4 || h == 5 || h == 6) y1 += dy;
    }
    double ax = CLAMP(MIN(x0, x1), 0, ed->W), bx = CLAMP(MAX(x0, x1), 0, ed->W);
    double ay = CLAMP(MIN(y0, y1), 0, ed->H), by = CLAMP(MAX(y0, y1), 0, ed->H);
    ed->crop_tmp.x = (int)round(ax);
    ed->crop_tmp.y = (int)round(ay);
    ed->crop_tmp.width = MAX(1, (int)round(bx - ax));
    ed->crop_tmp.height = MAX(1, (int)round(by - ay));
}

/* ---------- eraser hit testing ---------- */

static double seg_dist(double px, double py, double ax, double ay, double bx, double by)
{
    double vx = bx - ax, vy = by - ay;
    double l2 = vx * vx + vy * vy;
    double t = l2 > 0 ? CLAMP(((px - ax) * vx + (py - ay) * vy) / l2, 0, 1) : 0;
    return hypot(px - (ax + t * vx), py - (ay + t * vy));
}

static gboolean obj_hit(Obj *o, double x, double y, double tol)
{
    double r = o->size / 2 + tol, rx, ry, rw, rh;
    switch (o->type) {
    case O_PEN:
    case O_HIGHLIGHT:
        if (NPTS(o) == 1) return hypot(x - PX(o, 0), y - PY(o, 0)) <= r;
        for (guint i = 0; i + 1 < NPTS(o); i++)
            if (seg_dist(x, y, PX(o, i), PY(o, i), PX(o, i + 1), PY(o, i + 1)) <= r) return TRUE;
        return FALSE;
    case O_LINE:
    case O_ARROW:
        return NPTS(o) >= 2 && seg_dist(x, y, PX(o, 0), PY(o, 0), PX(o, 1), PY(o, 1)) <= MAX(r, o->size * 1.6);
    case O_RECT:
        obj_rect(o, &rx, &ry, &rw, &rh);
        if (o->fill) return x >= rx - r && x <= rx + rw + r && y >= ry - r && y <= ry + rh + r;
        return seg_dist(x, y, rx, ry, rx + rw, ry) <= r || seg_dist(x, y, rx + rw, ry, rx + rw, ry + rh) <= r ||
               seg_dist(x, y, rx + rw, ry + rh, rx, ry + rh) <= r || seg_dist(x, y, rx, ry + rh, rx, ry) <= r;
    case O_ELLIPSE: {
        obj_rect(o, &rx, &ry, &rw, &rh);
        double a = MAX(rw / 2, 0.5), b = MAX(rh / 2, 0.5);
        double d = hypot((x - rx - a) / a, (y - ry - b) / b);
        if (o->fill && d <= 1) return TRUE;
        return fabs(d - 1) * MIN(a, b) <= r;
    }
    case O_TEXT: {
        double w, h;
        text_extents(o, &w, &h);
        return x >= PX(o, 0) - tol && x <= PX(o, 0) + w + tol && y >= PY(o, 0) - tol && y <= PY(o, 0) + h + tol;
    }
    case O_PIXELATE:
        obj_rect(o, &rx, &ry, &rw, &rh);
        return x >= rx - tol && x <= rx + rw + tol && y >= ry - tol && y <= ry + rh + tol;
    }
    return FALSE;
}

static void erase_at(Ed *ed, double x, double y)
{
    State *s = cur_state(ed);
    double tol = 6 / ed->zoom;
    for (int i = (int)s->objs->len - 1; i >= 0; i--) {
        Obj *o = g_ptr_array_index(s->objs, i);
        if (!g_hash_table_contains(ed->erasing, o) && obj_hit(o, x, y, tol)) {
            g_hash_table_add(ed->erasing, o);
            gtk_widget_queue_draw(ed->area);
        }
    }
}

/* ---------- drawing the canvas ---------- */

static gboolean on_draw(GtkWidget *w, cairo_t *cr, gpointer data)
{
    (void)w;
    Ed *ed = data;
    if (!ed->base) return FALSE;
    State *s = cur_state(ed);
    GdkRectangle v = view_rect(ed);
    double ox, oy;
    view_origin(ed, &ox, &oy);
    double vw = v.width * ed->zoom, vh = v.height * ed->zoom;

    /* soft, offset drop shadow plus a hairline edge */
    for (int i = 14; i >= 1; i--) {
        double r = i + 2;
        double x = ox - i, y = oy - i + 8, w = vw + 2 * i, h = vh + 2 * i;
        cairo_new_sub_path(cr);
        cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
        cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
        cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
        cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
        cairo_close_path(cr);
        cairo_set_source_rgba(cr, 0, 0, 0, snip_style_is_dark() ? 0.040 : 0.016);
        cairo_fill(cr);
    }
    cairo_rectangle(cr, ox - 0.5, oy - 0.5, vw + 1, vh + 1);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.10);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    /* checkerboard for transparent (freeform) snips */
    cairo_save(cr);
    cairo_rectangle(cr, ox, oy, vw, vh);
    cairo_clip(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    cairo_set_source_rgb(cr, 0.9, 0.9, 0.9);
    for (double yy = oy; yy < oy + vh; yy += 8)
        for (double xx = ox + (((int)((yy - oy) / 8)) % 2) * 8; xx < ox + vw; xx += 16)
            cairo_rectangle(cr, xx, yy, 8, 8);
    cairo_fill(cr);

    cairo_translate(cr, ox, oy);
    cairo_scale(cr, ed->zoom, ed->zoom);
    cairo_translate(cr, -v.x, -v.y);
    cairo_set_source_surface(cr, ed->base, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), ed->zoom >= 2 ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_GOOD);
    cairo_paint(cr);
    render_objects(cr, ed, s, TRUE);
    if (ed->cur) draw_obj(cr, ed->cur, ed->base, ed->W, ed->H);

    if (ed->text_obj) {
        Obj *t = ed->text_obj;
        draw_obj(cr, t, ed->base, ed->W, ed->H);
        double tw, th;
        text_extents(t, &tw, &th);
        double lw = 1.0 / ed->zoom;
        double dash[] = {4 * lw, 3 * lw};
        cairo_set_line_width(cr, lw);
        cairo_set_dash(cr, dash, 2, 0);
        cairo_set_source_rgba(cr, 0, 0.47, 0.84, 0.9);
        cairo_rectangle(cr, PX(t, 0) - 4 * lw, PY(t, 0) - 2 * lw, tw + 8 * lw, th + 4 * lw);
        cairo_stroke(cr);
        cairo_set_dash(cr, NULL, 0, 0);
        if (ed->caret_on) {
            PangoLayout *l = pango_cairo_create_layout(cr);
            PangoFontDescription *fd = text_font(t);
            pango_layout_set_font_description(l, fd);
            pango_font_description_free(fd);
            pango_layout_set_text(l, t->text ? t->text : "", -1);
            PangoRectangle pos;
            pango_layout_get_cursor_pos(l, t->text ? (int)strlen(t->text) : 0, &pos, NULL);
            g_object_unref(l);
            gdk_cairo_set_source_rgba(cr, &t->color);
            cairo_set_line_width(cr, MAX(1.5 * lw, t->size / 14));
            double cx = PX(t, 0) + pos.x / (double)PANGO_SCALE, cy = PY(t, 0) + pos.y / (double)PANGO_SCALE;
            cairo_move_to(cr, cx + 1, cy);
            cairo_line_to(cr, cx + 1, cy + MAX(pos.height / (double)PANGO_SCALE, t->size));
            cairo_stroke(cr);
        }
    }
    cairo_restore(cr);

    if (ed->tool == T_CROP) {
        GdkRectangle c = ed->crop_tmp;
        double x0 = ox + c.x * ed->zoom, y0 = oy + c.y * ed->zoom;
        double cw = c.width * ed->zoom, ch = c.height * ed->zoom;
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
        cairo_rectangle(cr, ox, oy, vw, vh);
        cairo_rectangle(cr, x0, y0, cw, ch);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
        cairo_fill(cr);
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.45);
        cairo_set_line_width(cr, 1);
        for (int i = 1; i < 3; i++) {
            cairo_move_to(cr, x0 + cw * i / 3, y0); cairo_line_to(cr, x0 + cw * i / 3, y0 + ch);
            cairo_move_to(cr, x0, y0 + ch * i / 3); cairo_line_to(cr, x0 + cw, y0 + ch * i / 3);
        }
        cairo_stroke(cr);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_set_line_width(cr, 1.5);
        cairo_rectangle(cr, x0, y0, cw, ch);
        cairo_stroke(cr);
        /* corner brackets */
        cairo_set_line_width(cr, 4);
        double L = MIN(18, MIN(cw, ch) / 2);
        double cxs[4] = {x0, x0 + cw, x0 + cw, x0}, cys[4] = {y0, y0, y0 + ch, y0 + ch};
        double sx[4] = {1, -1, -1, 1}, sy[4] = {1, 1, -1, -1};
        for (int i = 0; i < 4; i++) {
            cairo_move_to(cr, cxs[i] + sx[i] * L, cys[i]);
            cairo_line_to(cr, cxs[i], cys[i]);
            cairo_line_to(cr, cxs[i], cys[i] + sy[i] * L);
        }
        cairo_stroke(cr);
        double mxs[4] = {x0 + cw / 2, x0 + cw, x0 + cw / 2, x0}, mys[4] = {y0, y0 + ch / 2, y0 + ch, y0 + ch / 2};
        for (int i = 0; i < 4; i++) {
            cairo_rectangle(cr, mxs[i] - 5, mys[i] - 5, 10, 10);
        }
        cairo_fill(cr);
    }
    return FALSE;
}

/* ---------- pointer input ---------- */

static ObjType obj_type_for(Tool t)
{
    switch (t) {
    case T_HIGHLIGHT: return O_HIGHLIGHT;
    case T_LINE: return O_LINE;
    case T_ARROW: return O_ARROW;
    case T_RECT: return O_RECT;
    case T_ELLIPSE: return O_ELLIPSE;
    case T_PIXELATE: return O_PIXELATE;
    case T_TEXT: return O_TEXT;
    default: return O_PEN;
    }
}

static void constrain(Ed *ed, Obj *o, double *x, double *y)
{
    if (!ed->shift || NPTS(o) < 1) return;
    double x0 = PX(o, 0), y0 = PY(o, 0), dx = *x - x0, dy = *y - y0;
    if (o->type == O_LINE || o->type == O_ARROW) {
        double ang = atan2(dy, dx), len = hypot(dx, dy);
        ang = round(ang / (G_PI / 4)) * (G_PI / 4);
        *x = x0 + cos(ang) * len;
        *y = y0 + sin(ang) * len;
    } else if (o->type == O_RECT || o->type == O_ELLIPSE || o->type == O_PIXELATE) {
        double m = MAX(fabs(dx), fabs(dy));
        *x = x0 + (dx < 0 ? -m : m);
        *y = y0 + (dy < 0 ? -m : m);
    }
}

static gboolean on_press(GtkWidget *w, GdkEventButton *ev, gpointer data)
{
    Ed *ed = data;
    if (!ed->base || ev->type != GDK_BUTTON_PRESS || ev->button != 1) return FALSE;
    gtk_widget_grab_focus(w);
    double ix, iy;
    to_image(ed, ev->x, ev->y, &ix, &iy);
    ed->shift = (ev->state & GDK_SHIFT_MASK) != 0;

    switch (ed->tool) {
    case T_CROP:
        ed->crop_handle = crop_hit(ed, ev->x, ev->y);
        ed->crop_start = ed->crop_tmp;
        ed->drag_x = CLAMP(ix, 0, ed->W);
        ed->drag_y = CLAMP(iy, 0, ed->H);
        ed->drawing = TRUE;
        return TRUE;
    case T_ERASER:
        ed->erasing = g_hash_table_new(NULL, NULL);
        ed->drawing = TRUE;
        erase_at(ed, ix, iy);
        return TRUE;
    case T_TEXT: {
        if (ed->text_obj) { text_commit(ed); return TRUE; }
        State *s = cur_state(ed);
        for (int i = (int)s->objs->len - 1; i >= 0; i--) {
            Obj *o = g_ptr_array_index(s->objs, i);
            if (o->type == O_TEXT && obj_hit(o, ix, iy, 2 / ed->zoom)) {
                ed->color[T_TEXT] = o->color;
                ed->size[T_TEXT] = o->size;
                update_options(ed);
                text_begin(ed, obj_copy(o), o);
                return TRUE;
            }
        }
        Obj *t = obj_new(O_TEXT, &ed->color[T_TEXT], ed->size[T_TEXT], FALSE);
        obj_add_pt(t, ix, iy - ed->size[T_TEXT] * 0.6);
        text_begin(ed, t, NULL);
        return TRUE;
    }
    default: {
        Tool t = ed->tool;
        ed->cur = obj_new(obj_type_for(t), &ed->color[t], ed->size[t], ed->fill[t]);
        obj_add_pt(ed->cur, ix, iy);
        if (t != T_PEN && t != T_HIGHLIGHT) obj_add_pt(ed->cur, ix, iy);
        ed->drawing = TRUE;
        gtk_widget_queue_draw(w);
        return TRUE;
    }
    }
}

static gboolean on_motion(GtkWidget *w, GdkEventMotion *ev, gpointer data)
{
    Ed *ed = data;
    if (!ed->base) return FALSE;
    double ix, iy;
    to_image(ed, ev->x, ev->y, &ix, &iy);
    ed->shift = (ev->state & GDK_SHIFT_MASK) != 0;

    if (ed->tool == T_CROP && !ed->drawing) {
        int h = crop_hit(ed, ev->x, ev->y);
        GdkCursor *c = gdk_cursor_new_from_name(gtk_widget_get_display(w), crop_cursor_names[h]);
        gdk_window_set_cursor(gtk_widget_get_window(w), c);
        if (c) g_object_unref(c);
        return TRUE;
    }
    if (!ed->drawing) return FALSE;

    switch (ed->tool) {
    case T_CROP:
        crop_drag(ed, CLAMP(ix, 0, ed->W), CLAMP(iy, 0, ed->H));
        update_status(ed);
        break;
    case T_ERASER:
        erase_at(ed, ix, iy);
        break;
    case T_PEN:
    case T_HIGHLIGHT:
        if (ed->cur) {
            guint n = NPTS(ed->cur);
            if (hypot(ix - PX(ed->cur, n - 1), iy - PY(ed->cur, n - 1)) >= 1.0 / ed->zoom)
                obj_add_pt(ed->cur, ix, iy);
        }
        break;
    default:
        if (ed->cur) {
            constrain(ed, ed->cur, &ix, &iy);
            obj_set_pt(ed->cur, 1, ix, iy);
        }
        break;
    }
    gtk_widget_queue_draw(w);
    return TRUE;
}

static gboolean on_release(GtkWidget *w, GdkEventButton *ev, gpointer data)
{
    (void)ev;
    Ed *ed = data;
    if (!ed->drawing || ev->button != 1) return FALSE;
    ed->drawing = FALSE;

    if (ed->tool == T_CROP) {
        if (ed->crop_handle == 9 && (ed->crop_tmp.width < 4 || ed->crop_tmp.height < 4))
            ed->crop_tmp = ed->crop_start;
        update_status(ed);
        gtk_widget_queue_draw(w);
        return TRUE;
    }
    if (ed->tool == T_ERASER) {
        if (ed->erasing && g_hash_table_size(ed->erasing) > 0) {
            State *s = state_copy(cur_state(ed));
            for (int i = (int)s->objs->len - 1; i >= 0; i--)
                if (g_hash_table_contains(ed->erasing, g_ptr_array_index(s->objs, i)))
                    g_ptr_array_remove_index(s->objs, i);
            g_clear_pointer(&ed->erasing, g_hash_table_destroy);
            push_state(ed, s);
        }
        g_clear_pointer(&ed->erasing, g_hash_table_destroy);
        gtk_widget_queue_draw(w);
        return TRUE;
    }
    Obj *o = ed->cur;
    ed->cur = NULL;
    if (!o) return TRUE;
    gboolean keep = TRUE;
    if (o->type != O_PEN && o->type != O_HIGHLIGHT) {
        double x, y, ww, hh;
        obj_rect(o, &x, &y, &ww, &hh);
        keep = hypot(ww, hh) >= 2.0 / ed->zoom;
    }
    if (keep) {
        State *s = state_copy(cur_state(ed));
        g_ptr_array_add(s->objs, o);
        push_state(ed, s);
    } else {
        obj_unref(o);
        gtk_widget_queue_draw(w);
    }
    return TRUE;
}

static gboolean on_scroll(GtkWidget *w, GdkEventScroll *ev, gpointer data)
{
    (void)w;
    Ed *ed = data;
    if (!ed->base || !(ev->state & GDK_CONTROL_MASK)) return FALSE;
    double dy = 0;
    if (ev->direction == GDK_SCROLL_UP) dy = -1;
    else if (ev->direction == GDK_SCROLL_DOWN) dy = 1;
    else if (ev->direction == GDK_SCROLL_SMOOTH) gdk_event_get_scroll_deltas((GdkEvent *)ev, NULL, &dy);
    if (dy != 0) set_zoom(ed, ed->zoom * (dy < 0 ? 1.15 : 1 / 1.15));
    return TRUE;
}

static gboolean on_key(GtkWidget *w, GdkEventKey *ev, gpointer data)
{
    (void)w;
    Ed *ed = data;
    gboolean ctrl = (ev->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK)) != 0;

    if (ed->text_obj) {
        if (ev->keyval == GDK_KEY_Escape) { text_commit(ed); return TRUE; }
        if (ctrl && (ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter)) { text_commit(ed); return TRUE; }
        if (ctrl) return FALSE;
        if (gtk_im_context_filter_keypress(ed->im, ev)) return TRUE;
        if (ev->keyval == GDK_KEY_BackSpace) { text_backspace(ed); return TRUE; }
        if (ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter) { on_im_commit(ed->im, "\n", ed); return TRUE; }
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Shift_L || ev->keyval == GDK_KEY_Shift_R) {
        ed->shift = TRUE;
        return FALSE;
    }
    if (ed->tool == T_CROP) {
        if (ev->keyval == GDK_KEY_Escape) { crop_cancel(ed); return TRUE; }
        if (ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter) { on_crop_apply(NULL, ed); return TRUE; }
    }
    if (ctrl || !ed->base) return FALSE;
    guint k = gdk_keyval_to_upper(ev->keyval);
    for (int t = 0; t < T_N; t++)
        if (k == (guint)tool_info[t].key[0]) { select_tool(ed, t); return TRUE; }
    return FALSE;
}

static void on_area_realize(GtkWidget *w, gpointer data)
{
    Ed *ed = data;
    gtk_im_context_set_client_window(ed->im, gtk_widget_get_window(w));
    set_cursor(ed);
}

/* ---------- swatches ---------- */

static gboolean swatch_draw(GtkWidget *w, cairo_t *cr, gpointer data)
{
    Ed *ed = data;
    GdkRGBA *c = g_object_get_data(G_OBJECT(w), "rgba");
    double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    double r = MIN(W, H) / 2 - 3;
    gboolean sel = gdk_rgba_equal(c, &ed->color[ed->tool]);
    if (sel) {
        cairo_arc(cr, W / 2, H / 2, r + 2.5, 0, 2 * G_PI);
        cairo_set_source_rgb(cr, 0, 0.47, 0.84);
        cairo_set_line_width(cr, 2.5);
        cairo_stroke(cr);
    }
    cairo_arc(cr, W / 2, H / 2, sel ? r - 1.5 : r, 0, 2 * G_PI);
    gdk_cairo_set_source_rgba(cr, c);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.25);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    return TRUE;
}

static void on_swatch(GtkButton *b, gpointer data)
{
    Ed *ed = data;
    GdkRGBA *c = g_object_get_data(G_OBJECT(b), "rgba");
    set_color(ed, c);
}

static void on_color_set(GtkColorButton *b, gpointer data)
{
    Ed *ed = data;
    if (ed->syncing) return;
    GdkRGBA c;
    gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(b), &c);
    set_color(ed, &c);
}

static void on_size_changed(GtkRange *r, gpointer data)
{
    Ed *ed = data;
    if (ed->syncing) return;
    ed->size[ed->tool] = round(gtk_range_get_value(r));
    apply_style_to_text(ed);
}

static void on_fill_toggled(GtkToggleButton *b, gpointer data)
{
    Ed *ed = data;
    if (ed->syncing) return;
    ed->fill[ed->tool] = gtk_toggle_button_get_active(b);
}

/* ---------- actions ---------- */

#define ED_FROM_DATA Ed *ed = data; (void)a; (void)p

static void act_undo(GSimpleAction *a, GVariant *p, gpointer data)
{
    ED_FROM_DATA;
    if (ed->text_obj) { text_commit(ed); }
    if (ed->tool == T_CROP) crop_cancel(ed);
    if (ed->hpos > 0) { ed->hpos--; ed->fit = TRUE; update_actions(ed); update_canvas(ed); }
}

static void act_redo(GSimpleAction *a, GVariant *p, gpointer data)
{
    ED_FROM_DATA;
    if (ed->text_obj) text_commit(ed);
    if (ed->tool == T_CROP) crop_cancel(ed);
    if (ed->hpos + 1 < (int)ed->history->len) { ed->hpos++; ed->fit = TRUE; update_actions(ed); update_canvas(ed); }
}

static void act_copy(GSimpleAction *a, GVariant *p, gpointer data)
{
    ED_FROM_DATA;
    if (ed->text_obj) text_commit(ed);
    cairo_surface_t *s = render_final(ed);
    if (!s) return;
    snip_copy_surface(s);
    cairo_surface_destroy(s);
    toast(ed, "Copied to clipboard");
}

static gboolean save_to(Ed *ed, const char *path)
{
    cairo_surface_t *s = render_final(ed);
    GError *err = NULL;
    gboolean ok = snip_save_surface(s, path, &err);
    cairo_surface_destroy(s);
    if (!ok) {
        GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(ed->win), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
                                              GTK_BUTTONS_CLOSE, "Could not save the snip");
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", err->message);
        gtk_dialog_run(GTK_DIALOG(d));
        gtk_widget_destroy(d);
        g_error_free(err);
        return FALSE;
    }
    ed->saved_pos = ed->hpos;
    return TRUE;
}

static void update_title(Ed *ed)
{
    if (ed->path) {
        g_autofree char *b = g_path_get_basename(ed->path);
        g_autofree char *t = g_strdup_printf("%s — Snip", b);
        gtk_window_set_title(GTK_WINDOW(ed->win), t);
    } else {
        gtk_window_set_title(GTK_WINDOW(ed->win), "Snip");
    }
}

static gboolean save_as(Ed *ed)
{
    if (ed->text_obj) text_commit(ed);
    GtkFileChooserNative *fc = gtk_file_chooser_native_new("Save snip", GTK_WINDOW(ed->win),
                                                           GTK_FILE_CHOOSER_ACTION_SAVE, "_Save", "_Cancel");
    GtkFileChooser *ch = GTK_FILE_CHOOSER(fc);
    gtk_file_chooser_set_do_overwrite_confirmation(ch, TRUE);
    const char *names[] = {"PNG image", "JPEG image", "BMP image"};
    const char *pats[] = {"*.png", "*.jpg", "*.bmp"};
    for (int i = 0; i < 3; i++) {
        GtkFileFilter *f = gtk_file_filter_new();
        gtk_file_filter_set_name(f, names[i]);
        gtk_file_filter_add_pattern(f, pats[i]);
        if (i == 1) gtk_file_filter_add_pattern(f, "*.jpeg");
        gtk_file_chooser_add_filter(ch, f);
    }
    if (ed->path) {
        gtk_file_chooser_set_filename(ch, ed->path);
    } else {
        g_mkdir_with_parents(snip_settings()->save_dir, 0755);
        gtk_file_chooser_set_current_folder(ch, snip_settings()->save_dir);
        g_autofree char *name = snip_default_filename();
        gtk_file_chooser_set_current_name(ch, name);
    }
    gboolean ok = FALSE;
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
        g_autofree char *path = gtk_file_chooser_get_filename(ch);
        if (path) {
            g_autofree char *lower = g_ascii_strdown(path, -1);
            char *final = NULL;
            if (!g_str_has_suffix(lower, ".png") && !g_str_has_suffix(lower, ".jpg") &&
                !g_str_has_suffix(lower, ".jpeg") && !g_str_has_suffix(lower, ".bmp")) {
                GtkFileFilter *f = gtk_file_chooser_get_filter(ch);
                const char *fname = f ? gtk_file_filter_get_name(f) : NULL;
                const char *ext = fname && strstr(fname, "JPEG") ? ".jpg" : fname && strstr(fname, "BMP") ? ".bmp" : ".png";
                final = g_strconcat(path, ext, NULL);
            } else final = g_strdup(path);
            if (save_to(ed, final)) {
                g_free(ed->path);
                ed->path = final;
                update_title(ed);
                toast(ed, "Saved");
                ok = TRUE;
            } else g_free(final);
        }
    }
    g_object_unref(fc);
    return ok;
}

static void act_save(GSimpleAction *a, GVariant *p, gpointer data) { ED_FROM_DATA; save_as(ed); }

static void act_open(GSimpleAction *a, GVariant *p, gpointer data)
{
    ED_FROM_DATA;
    GtkFileChooserNative *fc = gtk_file_chooser_native_new("Open image", GTK_WINDOW(ed->win),
                                                           GTK_FILE_CHOOSER_ACTION_OPEN, "_Open", "_Cancel");
    GtkFileFilter *f = gtk_file_filter_new();
    gtk_file_filter_set_name(f, "Images");
    gtk_file_filter_add_pixbuf_formats(f);
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(fc), f);
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
        g_autofree char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
        GError *err = NULL;
        g_autoptr(GdkPixbuf) pb = path ? gdk_pixbuf_new_from_file(path, &err) : NULL;
        if (pb) {
            snip_editor_flush(ed->win);
            cairo_surface_t *s = snip_surface_from_pixbuf(pb);
            snip_editor_set_image(ed->win, s, NULL);
            cairo_surface_destroy(s);
        } else if (err) {
            toast(ed, err->message);
            g_error_free(err);
        }
    }
    g_object_unref(fc);
}

static void print_draw_page(GtkPrintOperation *op, GtkPrintContext *ctx, int page, gpointer data)
{
    (void)op; (void)page;
    cairo_surface_t *s = data;
    cairo_t *cr = gtk_print_context_get_cairo_context(ctx);
    double pw = gtk_print_context_get_width(ctx), ph = gtk_print_context_get_height(ctx);
    double iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s);
    double sc = MIN(1.0, MIN(pw / iw, ph / ih));
    cairo_translate(cr, (pw - iw * sc) / 2, 0);
    cairo_scale(cr, sc, sc);
    cairo_set_source_surface(cr, s, 0, 0);
    cairo_paint(cr);
}

static void act_print(GSimpleAction *a, GVariant *p, gpointer data)
{
    ED_FROM_DATA;
    if (ed->text_obj) text_commit(ed);
    cairo_surface_t *s = render_final(ed);
    if (!s) return;
    GtkPrintOperation *op = gtk_print_operation_new();
    gtk_print_operation_set_n_pages(op, 1);
    gtk_print_operation_set_job_name(op, "Snip");
    g_signal_connect(op, "draw-page", G_CALLBACK(print_draw_page), s);
    gtk_print_operation_run(op, GTK_PRINT_OPERATION_ACTION_PRINT_DIALOG, GTK_WINDOW(ed->win), NULL);
    g_object_unref(op);
    cairo_surface_destroy(s);
}

/* --- text extraction (OCR) --- */

static void ocr_copy_clicked(GtkButton *b, gpointer data)
{
    (void)b;
    GtkTextBuffer *buf = data;
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(buf, &s, &e);
    g_autofree char *t = gtk_text_buffer_get_text(buf, &s, &e, FALSE);
    gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), t, -1);
    gtk_button_set_label(b, "Copied");
}

static void show_text_dialog(Ed *ed, const char *title, const char *text, gboolean copy_button)
{
    GtkWidget *d = gtk_dialog_new_with_buttons(title, GTK_WINDOW(ed->win),
                                               GTK_DIALOG_DESTROY_WITH_PARENT | GTK_DIALOG_USE_HEADER_BAR,
                                               NULL, NULL);
    gtk_window_set_default_size(GTK_WINDOW(d), 560, 420);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    GtkWidget *tv = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(tv), 12);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(tv), 12);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(tv), 12);
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
    gtk_text_buffer_set_text(buf, text, -1);
    gtk_container_add(GTK_CONTAINER(sw), tv);
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_box_pack_start(GTK_BOX(content), sw, TRUE, TRUE, 0);
    if (copy_button) {
        GtkWidget *hb = gtk_dialog_get_header_bar(GTK_DIALOG(d));
        GtkWidget *b = gtk_button_new_with_label("Copy all text");
        gtk_style_context_add_class(gtk_widget_get_style_context(b), "suggested-action");
        g_signal_connect(b, "clicked", G_CALLBACK(ocr_copy_clicked), buf);
        gtk_header_bar_pack_end(GTK_HEADER_BAR(hb), b);
    }
    g_signal_connect(d, "response", G_CALLBACK(gtk_widget_destroy), NULL);
    gtk_widget_show_all(d);
}

typedef struct { Ed *ed; char *png; } OcrJob;

static void ocr_done(GObject *src, GAsyncResult *res, gpointer data)
{
    OcrJob *job = data;
    g_autofree char *out = NULL, *err_out = NULL;
    GError *err = NULL;
    gboolean ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, &err_out, &err);
    g_unlink(job->png);
    if (ok && g_subprocess_get_successful(G_SUBPROCESS(src))) {
        g_strstrip(out);
        if (*out) show_text_dialog(job->ed, "Text in this snip", out, TRUE);
        else toast(job->ed, "No text found in this snip");
    } else {
        show_text_dialog(job->ed, "Text extraction failed", err ? err->message : (err_out ? err_out : "unknown error"), FALSE);
    }
    g_clear_error(&err);
    g_free(job->png);
    g_free(job);
}

static void act_ocr(GSimpleAction *a, GVariant *p, gpointer data)
{
    ED_FROM_DATA;
    g_autofree char *tess = g_find_program_in_path("tesseract");
    if (!tess) {
        show_text_dialog(ed, "Text extraction needs Tesseract",
                         "Text extraction uses the Tesseract OCR engine, which is not installed.\n\n"
                         "Install it from a terminal with:\n\n"
                         "    sudo apt install tesseract-ocr\n\n"
                         "Extra languages are separate packages, for example tesseract-ocr-ara or tesseract-ocr-urd.",
                         FALSE);
        return;
    }
    if (ed->text_obj) text_commit(ed);
    cairo_surface_t *s = render_final(ed);
    if (!s) return;
    /* OCR works best on larger text: upscale small snips. */
    int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
    double sc = MAX(w, h) < 1200 ? 2.0 : 1.0;
    cairo_surface_t *big = cairo_image_surface_create(CAIRO_FORMAT_RGB24, (int)(w * sc), (int)(h * sc));
    cairo_t *cr = cairo_create(big);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    cairo_scale(cr, sc, sc);
    cairo_set_source_surface(cr, s, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    g_autofree char *dir = g_build_filename(g_get_user_runtime_dir(), "cutefish-snip", NULL);
    g_mkdir_with_parents(dir, 0700);
    OcrJob *job = g_new0(OcrJob, 1);
    job->ed = ed;
    job->png = g_build_filename(dir, "ocr.png", NULL);
    cairo_surface_write_to_png(big, job->png);
    cairo_surface_destroy(big);

    /* Use every installed language except the orientation model. */
    g_autofree char *langs = NULL;
    {
        g_autofree char *lo = NULL;
        const char *argv[] = {tess, "--list-langs", NULL};
        if (g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &lo, NULL, NULL, NULL) && lo) {
            GString *gs = g_string_new(NULL);
            g_auto(GStrv) lines = g_strsplit(lo, "\n", -1);
            for (int i = 1; lines[i]; i++) {
                g_strstrip(lines[i]);
                if (!*lines[i] || strcmp(lines[i], "osd") == 0) continue;
                if (gs->len) g_string_append_c(gs, '+');
                g_string_append(gs, lines[i]);
            }
            langs = g_string_free(gs, gs->len == 0);
        }
    }
    GError *err = NULL;
    GSubprocess *proc = langs
        ? g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE, &err,
                           tess, job->png, "-", "-l", langs, NULL)
        : g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE, &err,
                           tess, job->png, "-", NULL);
    if (!proc) {
        show_text_dialog(ed, "Text extraction failed", err->message, FALSE);
        g_error_free(err);
        g_free(job->png);
        g_free(job);
        return;
    }
    toast(ed, "Reading text…");
    g_subprocess_communicate_utf8_async(proc, NULL, NULL, ocr_done, job);
    g_object_unref(proc);
}

static void act_zoom_in(GSimpleAction *a, GVariant *p, gpointer data) { ED_FROM_DATA; set_zoom(ed, ed->zoom * 1.25); }
static void act_zoom_out(GSimpleAction *a, GVariant *p, gpointer data) { ED_FROM_DATA; set_zoom(ed, ed->zoom / 1.25); }
static void act_zoom_100(GSimpleAction *a, GVariant *p, gpointer data) { ED_FROM_DATA; set_zoom(ed, 1.0); }
static void act_zoom_fit(GSimpleAction *a, GVariant *p, gpointer data) { ED_FROM_DATA; ed->fit = TRUE; update_canvas(ed); }

static void act_erase_all(GSimpleAction *a, GVariant *p, gpointer data)
{
    ED_FROM_DATA;
    if (ed->text_obj) text_commit(ed);
    State *cs = cur_state(ed);
    if (cs->objs->len == 0) return;
    State *s = state_new();
    s->crop = cs->crop;
    push_state(ed, s);
}

static void act_tool(GSimpleAction *a, GVariant *p, gpointer data)
{
    ED_FROM_DATA;
    const char *name = g_variant_get_string(p, NULL);
    for (int t = 0; t < T_N; t++)
        if (g_ascii_strcasecmp(name, tool_info[t].name) == 0) select_tool(ed, t);
}

static void act_close(GSimpleAction *a, GVariant *p, gpointer data)
{
    ED_FROM_DATA;
    gtk_window_close(GTK_WINDOW(ed->win));
}

static void act_shortcuts(GSimpleAction *a, GVariant *p, gpointer data)
{
    ED_FROM_DATA;
    show_text_dialog(ed, "Keyboard shortcuts",
        "Anywhere\n"
        "  Super+Shift+S        New snip\n"
        "  Super+Print          New snip\n\n"
        "While snipping\n"
        "  Esc / right click    Cancel\n"
        "  Enter                Snip the window under the pointer (Window mode)\n\n"
        "Editor\n"
        "  Ctrl+N               New snip\n"
        "  Ctrl+R               Record the screen\n"
        "  Ctrl+C               Copy\n"
        "  Ctrl+S               Save as\n"
        "  Ctrl+O               Open an image\n"
        "  Ctrl+P               Print\n"
        "  Ctrl+T               Extract text\n"
        "  Ctrl+Z / Ctrl+Y      Undo / Redo\n"
        "  Ctrl+= / Ctrl+-      Zoom in / out\n"
        "  Ctrl+0 / Ctrl+1      Fit / Actual size\n"
        "  Ctrl+wheel           Zoom\n"
        "  Ctrl+W               Close\n\n"
        "Tools\n"
        "  P Pen   H Highlighter   E Eraser   L Line   A Arrow\n"
        "  R Rectangle   O Ellipse   T Text   X Redact   C Crop\n"
        "  Shift while drawing  Snap angle / square / circle\n"
        "  Enter / Esc          Apply / cancel crop\n"
        "  Esc or Ctrl+Enter    Finish typing text",
        FALSE);
}

/* ---------- close handling ---------- */

void snip_editor_flush(GtkWidget *win)
{
    Ed *ed = g_object_get_data(G_OBJECT(win), "snip-ed");
    if (!ed || !ed->base) return;
    if (ed->text_obj) text_commit(ed);
    if (ed->tool == T_CROP) crop_apply(ed);
    if (is_dirty(ed) && ed->path && snip_settings()->auto_save)
        save_to(ed, ed->path);
}

static gboolean on_delete(GtkWidget *w, GdkEvent *e, gpointer data)
{
    (void)w; (void)e;
    Ed *ed = data;
    if (!ed->base) return FALSE;
    if (ed->text_obj) text_commit(ed);
    if (ed->tool == T_CROP) crop_apply(ed);
    if (!is_dirty(ed)) return FALSE;
    if (ed->path && snip_settings()->auto_save) { save_to(ed, ed->path); return FALSE; }
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(ed->win), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                                          GTK_BUTTONS_NONE, "Save changes to this snip?");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "Your markup will be lost if you don't save it.");
    gtk_dialog_add_buttons(GTK_DIALOG(d), "_Don't save", GTK_RESPONSE_NO, "_Cancel", GTK_RESPONSE_CANCEL,
                           "_Save", GTK_RESPONSE_YES, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_YES);
    int r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    if (r == GTK_RESPONSE_NO) return FALSE;
    if (r == GTK_RESPONSE_YES) return !save_as(ed);
    return TRUE;
}

static void ed_free(gpointer data)
{
    Ed *ed = data;
    if (ed->caret_timer) g_source_remove(ed->caret_timer);
    if (ed->copy_timer) g_source_remove(ed->copy_timer);
    if (ed->toast_timer) g_source_remove(ed->toast_timer);
    if (ed->fit_idle) g_source_remove(ed->fit_idle);
    if (ed->text_obj) obj_unref(ed->text_obj);
    if (ed->cur) obj_unref(ed->cur);
    g_clear_pointer(&ed->erasing, g_hash_table_destroy);
    g_clear_object(&ed->im);
    g_clear_pointer(&ed->history, g_ptr_array_unref);
    g_clear_pointer(&ed->base, cairo_surface_destroy);
    g_ptr_array_unref(ed->swatches);
    g_free(ed->path);
    g_free(ed);
}

/* ---------- construction ---------- */

static GtkWidget *icon_button(const char *icon, const char *tip, const char *action)
{
    GtkWidget *b = gtk_button_new();
    gtk_button_set_image(GTK_BUTTON(b), snip_icon(icon, 16));
    gtk_button_set_always_show_image(GTK_BUTTON(b), TRUE);
    gtk_widget_set_tooltip_text(b, tip);
    if (action) gtk_actionable_set_action_name(GTK_ACTIONABLE(b), action);
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    return b;
}

static GMenuModel *build_mode_menu(void)
{
    GMenu *menu = g_menu_new();
    GMenu *modes = g_menu_new();
    const char *ids[] = {"rect", "window", "freeform", "full"};
    for (int m = 0; m < SNIP_N_MODES; m++) {
        g_autofree char *target = g_strdup_printf("app.mode::%s", ids[m]);
        GMenuItem *it = g_menu_item_new(snip_mode_name(m), target);
        g_menu_item_set_attribute_value(it, "verb-icon", g_variant_new_string(snip_mode_icon(m)));
        g_menu_append_item(modes, it);
        g_object_unref(it);
    }
    g_menu_append_section(menu, "Snipping mode", G_MENU_MODEL(modes));
    GMenu *delays = g_menu_new();
    g_menu_append(delays, "No delay", "app.delay::0");
    g_menu_append(delays, "Delay 3 seconds", "app.delay::3");
    g_menu_append(delays, "Delay 5 seconds", "app.delay::5");
    g_menu_append(delays, "Delay 10 seconds", "app.delay::10");
    g_menu_append_section(menu, "Delay", G_MENU_MODEL(delays));
    g_object_unref(modes);
    g_object_unref(delays);
    return G_MENU_MODEL(menu);
}

static GMenuModel *build_main_menu(void)
{
    GMenu *menu = g_menu_new();
    GMenu *file = g_menu_new();
    g_menu_append(file, "Open image…", "win.open");
    g_menu_append(file, "Save as…", "win.save-as");
    g_menu_append(file, "Print…", "win.print");
    g_menu_append(file, "Open screenshots folder", "app.open-folder");
    g_menu_append_section(menu, NULL, G_MENU_MODEL(file));
    GMenu *tools = g_menu_new();
    g_menu_append(tools, "Extract text", "win.ocr");
    g_menu_append(tools, "Erase all markup", "win.erase-all");
    g_menu_append(tools, "Record screen", "app.record");
    g_menu_append_section(menu, NULL, G_MENU_MODEL(tools));
    GMenu *prefs = g_menu_new();
    g_menu_append(prefs, "Copy snips to clipboard automatically", "app.auto-copy");
    g_menu_append(prefs, "Save snips automatically", "app.auto-save");
    g_menu_append(prefs, "Open editor after snipping", "app.open-editor");
    g_menu_append_section(menu, "Settings", G_MENU_MODEL(prefs));
    GMenu *help = g_menu_new();
    g_menu_append(help, "Keyboard shortcuts", "win.shortcuts");
    g_menu_append(help, "Quit", "app.quit");
    g_menu_append_section(menu, NULL, G_MENU_MODEL(help));
    g_object_unref(file); g_object_unref(tools); g_object_unref(prefs); g_object_unref(help);
    return G_MENU_MODEL(menu);
}

static void on_mode_state(GSimpleAction *a, GParamSpec *ps, gpointer data)
{
    (void)ps;
    Ed *ed = data;
    g_autoptr(GVariant) st = g_action_get_state(G_ACTION(a));
    const char *id = g_variant_get_string(st, NULL);
    const char *ids[] = {"rect", "window", "freeform", "full"};
    for (int m = 0; m < SNIP_N_MODES; m++)
        if (strcmp(id, ids[m]) == 0)
            snip_icon_set(ed->mode_image, snip_mode_icon(m));
}

/* ---- macOS traffic-light window buttons, drawn by hand so they are true 12px dots ---- */

static gboolean tl_draw(GtkWidget *w, cairo_t *cr, gpointer data)
{
    int kind = GPOINTER_TO_INT(data);
    GtkWidget *top = gtk_widget_get_toplevel(w);
    GtkWidget *group = gtk_widget_get_parent(gtk_widget_get_parent(w));
    gboolean hover = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(group), "hover"));
    gboolean active = gtk_window_is_active(GTK_WINDOW(top)) || hover;
    static const double fill[3][3] = {{1.0, 0.373, 0.341}, {0.996, 0.737, 0.180}, {0.157, 0.784, 0.251}};
    static const double edge[3][3] = {{0.878, 0.267, 0.243}, {0.871, 0.631, 0.137}, {0.114, 0.678, 0.173}};
    double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    double cx = W / 2, cy = H / 2, r = 6;
    cairo_arc(cr, cx, cy, r, 0, 2 * G_PI);
    if (active) cairo_set_source_rgb(cr, fill[kind][0], fill[kind][1], fill[kind][2]);
    else if (snip_style_is_dark()) cairo_set_source_rgb(cr, 0.30, 0.30, 0.32);
    else cairo_set_source_rgb(cr, 0.83, 0.83, 0.85);
    cairo_fill_preserve(cr);
    if (active) cairo_set_source_rgb(cr, edge[kind][0], edge[kind][1], edge[kind][2]);
    else cairo_set_source_rgba(cr, 0, 0, 0, 0.10);
    cairo_set_line_width(cr, 0.8);
    cairo_stroke(cr);
    if (hover) {
        cairo_set_source_rgba(cr, 0.25, 0.05, 0.02, 0.75);
        cairo_set_line_width(cr, 1.3);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        if (kind == 0) {
            cairo_move_to(cr, cx - 2.6, cy - 2.6); cairo_line_to(cr, cx + 2.6, cy + 2.6);
            cairo_move_to(cr, cx + 2.6, cy - 2.6); cairo_line_to(cr, cx - 2.6, cy + 2.6);
            cairo_stroke(cr);
        } else if (kind == 1) {
            cairo_move_to(cr, cx - 3.2, cy); cairo_line_to(cr, cx + 3.2, cy);
            cairo_stroke(cr);
        } else {
            /* two arrow heads, like the macOS zoom glyph */
            cairo_move_to(cr, cx - 3, cy - 3); cairo_line_to(cr, cx + 1.2, cy - 3); cairo_line_to(cr, cx - 3, cy + 1.2);
            cairo_close_path(cr);
            cairo_move_to(cr, cx + 3, cy + 3); cairo_line_to(cr, cx - 1.2, cy + 3); cairo_line_to(cr, cx + 3, cy - 1.2);
            cairo_close_path(cr);
            cairo_fill(cr);
        }
    }
    return TRUE;
}

static gboolean tl_click(GtkWidget *w, GdkEventButton *ev, gpointer data)
{
    if (ev->button != 1 || ev->type != GDK_BUTTON_PRESS) return FALSE;
    GtkWindow *top = GTK_WINDOW(gtk_widget_get_toplevel(w));
    switch (GPOINTER_TO_INT(data)) {
    case 0: gtk_window_close(top); break;
    case 1: gtk_window_iconify(top); break;
    default:
        if (gtk_window_is_maximized(top)) gtk_window_unmaximize(top); else gtk_window_maximize(top);
    }
    return TRUE;
}

static gboolean tl_hover(GtkWidget *group, GdkEventCrossing *ev, gpointer data)
{
    if (ev->detail == GDK_NOTIFY_INFERIOR) return FALSE;
    g_object_set_data(G_OBJECT(group), "hover", data);
    gtk_widget_queue_draw(group);
    return FALSE;
}

static void tl_redraw(GObject *win, GParamSpec *ps, gpointer group) { (void)win; (void)ps; gtk_widget_queue_draw(group); }

static GtkWidget *traffic_lights(GtkWidget *win)
{
    GtkWidget *ev = gtk_event_box_new();
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(ev), FALSE);
    gtk_widget_add_events(ev, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_end(box, 10);
    const char *tips[] = {"Close", "Minimize", "Zoom"};
    for (int i = 0; i < 3; i++) {
        GtkWidget *da = gtk_drawing_area_new();
        gtk_widget_set_size_request(da, 14, 14);
        gtk_widget_set_valign(da, GTK_ALIGN_CENTER);
        gtk_widget_set_tooltip_text(da, tips[i]);
        gtk_widget_add_events(da, GDK_BUTTON_PRESS_MASK);
        g_signal_connect(da, "draw", G_CALLBACK(tl_draw), GINT_TO_POINTER(i));
        g_signal_connect(da, "button-press-event", G_CALLBACK(tl_click), GINT_TO_POINTER(i));
        gtk_box_pack_start(GTK_BOX(box), da, FALSE, FALSE, 0);
    }
    gtk_container_add(GTK_CONTAINER(ev), box);
    g_signal_connect(ev, "enter-notify-event", G_CALLBACK(tl_hover), GINT_TO_POINTER(1));
    g_signal_connect(ev, "leave-notify-event", G_CALLBACK(tl_hover), GINT_TO_POINTER(0));
    g_signal_connect_object(win, "notify::is-active", G_CALLBACK(tl_redraw), ev, 0);
    return ev;
}

static void on_win_destroy(GtkWidget *win, gpointer mode_action)
{
    Ed *ed = g_object_get_data(G_OBJECT(win), "snip-ed");
    g_signal_handlers_disconnect_by_func(mode_action, on_mode_state, ed);
}

static void install_css(void) { snip_style_init(); }

static GtkWidget *kbd(const char *text)
{
    GtkWidget *l = gtk_label_new(text);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "snip-kbd");
    return l;
}

static GtkWidget *build_empty_page(void)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
    GtkWidget *img = gtk_image_new_from_icon_name("cutefish-snip", GTK_ICON_SIZE_DIALOG);
    gtk_image_set_pixel_size(GTK_IMAGE(img), 88);
    GtkWidget *title = gtk_label_new("Snip anything on your screen");
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "snip-empty-title");
    GtkWidget *sub = gtk_label_new("Capture an area, a window or the whole screen, then mark it up.");
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "snip-empty-sub");

    GtkWidget *keys = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_halign(keys, GTK_ALIGN_CENTER);
    GtkWidget *press = gtk_label_new("Press");
    gtk_style_context_add_class(gtk_widget_get_style_context(press), "snip-empty-sub");
    GtkWidget *or = gtk_label_new("or");
    gtk_style_context_add_class(gtk_widget_get_style_context(or), "snip-empty-sub");
    GtkWidget *any = gtk_label_new("anywhere");
    gtk_style_context_add_class(gtk_widget_get_style_context(any), "snip-empty-sub");
    gtk_box_pack_start(GTK_BOX(keys), press, FALSE, FALSE, 2);
    gtk_box_pack_start(GTK_BOX(keys), kbd("Super"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(keys), kbd("Shift"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(keys), kbd("S"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(keys), or, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(keys), kbd("Super"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(keys), kbd("Print"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(keys), any, FALSE, FALSE, 2);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(row, 18);
    const char *ids[] = {"rect", "window", "freeform", "full"};
    for (int m = 0; m < SNIP_N_MODES; m++) {
        GtkWidget *b = gtk_button_new();
        gtk_style_context_add_class(gtk_widget_get_style_context(b), "snip-tile");
        GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        GtkWidget *ic = snip_icon(snip_mode_icon(m), 30);
        gtk_box_pack_start(GTK_BOX(inner), ic, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(inner), gtk_label_new(snip_mode_name(m)), FALSE, FALSE, 0);
        gtk_container_add(GTK_CONTAINER(b), inner);
        gtk_actionable_set_action_target(GTK_ACTIONABLE(b), "s", ids[m]);
        gtk_actionable_set_action_name(GTK_ACTIONABLE(b), "app.snip-now");
        gtk_box_pack_start(GTK_BOX(row), b, FALSE, FALSE, 0);
    }
    GtkWidget *open = gtk_button_new_with_mnemonic("_Open an image…");
    gtk_style_context_add_class(gtk_widget_get_style_context(open), "snip-link");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(open), "win.open");
    gtk_widget_set_halign(open, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(open, 8);

    gtk_box_pack_start(GTK_BOX(box), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), title, FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(box), sub, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), keys, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), open, FALSE, FALSE, 0);
    return box;
}

GtkWidget *snip_editor_new(GtkApplication *app)
{
    install_css();
    Ed *ed = g_new0(Ed, 1);
    ed->history = g_ptr_array_new_with_free_func(state_free);
    ed->swatches = g_ptr_array_new();
    ed->zoom = 1;
    ed->fit = TRUE;
    ed->tool = ed->prev_tool = T_PEN;
    ed->saved_pos = -1;
    GdkRGBA red, yellow, black;
    gdk_rgba_parse(&red, "#E81123");
    gdk_rgba_parse(&yellow, "#FFD800");
    gdk_rgba_parse(&black, "#000000");
    for (int t = 0; t < T_N; t++) { ed->color[t] = red; ed->size[t] = 4; }
    ed->color[T_HIGHLIGHT] = yellow;
    ed->size[T_HIGHLIGHT] = 20;
    ed->size[T_TEXT] = 28;
    ed->size[T_PIXELATE] = 12;
    (void)black;

    GtkWidget *win = gtk_application_window_new(app);
    ed->win = win;
    g_object_set_data_full(G_OBJECT(win), "snip-ed", ed, ed_free);
    gtk_window_set_title(GTK_WINDOW(win), "Snip");
    gtk_window_set_default_size(GTK_WINDOW(win), 1040, 700);
    gtk_window_set_icon_name(GTK_WINDOW(win), "cutefish-snip");

    GActionEntry entries[] = {
        {"undo", act_undo, NULL, NULL, NULL, {0}},
        {"redo", act_redo, NULL, NULL, NULL, {0}},
        {"copy", act_copy, NULL, NULL, NULL, {0}},
        {"save", act_save, NULL, NULL, NULL, {0}},
        {"save-as", act_save, NULL, NULL, NULL, {0}},
        {"open", act_open, NULL, NULL, NULL, {0}},
        {"print", act_print, NULL, NULL, NULL, {0}},
        {"ocr", act_ocr, NULL, NULL, NULL, {0}},
        {"zoom-in", act_zoom_in, NULL, NULL, NULL, {0}},
        {"zoom-out", act_zoom_out, NULL, NULL, NULL, {0}},
        {"zoom-fit", act_zoom_fit, NULL, NULL, NULL, {0}},
        {"zoom-100", act_zoom_100, NULL, NULL, NULL, {0}},
        {"erase-all", act_erase_all, NULL, NULL, NULL, {0}},
        {"tool", act_tool, "s", NULL, NULL, {0}},
        {"close", act_close, NULL, NULL, NULL, {0}},
        {"shortcuts", act_shortcuts, NULL, NULL, NULL, {0}},
    };
    g_action_map_add_action_entries(G_ACTION_MAP(win), entries, G_N_ELEMENTS(entries), ed);

    struct { const char *action; const char *accels[3]; } accels[] = {
        {"win.undo", {"<Control>z", NULL, NULL}},
        {"win.redo", {"<Control>y", "<Control><Shift>z", NULL}},
        {"win.copy", {"<Control>c", NULL, NULL}},
        {"win.save", {"<Control>s", NULL, NULL}},
        {"win.save-as", {"<Control><Shift>s", NULL, NULL}},
        {"win.open", {"<Control>o", NULL, NULL}},
        {"win.print", {"<Control>p", NULL, NULL}},
        {"win.ocr", {"<Control>t", NULL, NULL}},
        {"win.zoom-in", {"<Control>equal", "<Control>plus", NULL}},
        {"win.zoom-out", {"<Control>minus", NULL, NULL}},
        {"win.zoom-fit", {"<Control>0", NULL, NULL}},
        {"win.zoom-100", {"<Control>1", NULL, NULL}},
        {"win.close", {"<Control>w", NULL, NULL}},
        {"win.shortcuts", {"<Control>question", "F1", NULL}},
    };
    for (guint i = 0; i < G_N_ELEMENTS(accels); i++)
        gtk_application_set_accels_for_action(app, accels[i].action, accels[i].accels);

    gtk_style_context_add_class(gtk_widget_get_style_context(win), "snip-window");
    snip_style_watch(win);

    /* Unified toolbar: traffic lights | New ▾ ● | tools | undo redo | text copy save | ⋯ */
    GtkWidget *hb = gtk_header_bar_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(hb), "snip-titlebar");
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hb), TRUE);
    gtk_header_bar_set_decoration_layout(GTK_HEADER_BAR(hb), ":");
    gtk_header_bar_set_title(GTK_HEADER_BAR(hb), "Snip");
    gtk_window_set_titlebar(GTK_WINDOW(win), hb);

    GtkWidget *new_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(new_box), "snip-capsule");
    gtk_widget_set_valign(new_box, GTK_ALIGN_CENTER);
    GtkWidget *new_btn = gtk_button_new();
    GtkWidget *new_inner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    gtk_box_pack_start(GTK_BOX(new_inner), gtk_image_new_from_icon_name("list-add-symbolic", GTK_ICON_SIZE_BUTTON), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(new_inner), gtk_label_new("New"), FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(new_btn), new_inner);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(new_btn), "app.new-snip");
    gtk_widget_set_tooltip_text(new_btn, "New snip (Ctrl+N, or Super+Shift+S anywhere)");
    GtkWidget *mode_btn = gtk_menu_button_new();
    ed->mode_image = snip_icon(snip_mode_icon(snip_settings()->mode), 16);
    GtkWidget *mode_inner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_box_pack_start(GTK_BOX(mode_inner), ed->mode_image, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(mode_inner), gtk_image_new_from_icon_name("pan-down-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(mode_btn), mode_inner);
    g_autoptr(GMenuModel) mode_menu = build_mode_menu();
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(mode_btn), mode_menu);
    gtk_widget_set_tooltip_text(mode_btn, "Snipping mode and delay");
    GtkWidget *rec_btn = icon_button("media-record-symbolic", "Record the screen (Ctrl+R)", "app.record");
    gtk_box_pack_start(GTK_BOX(new_box), new_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(new_box), mode_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(new_box), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(new_box), rec_btn, FALSE, FALSE, 0);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(hb), traffic_lights(win));
    gtk_header_bar_pack_start(GTK_HEADER_BAR(hb), new_box);
    GAction *mode_action = g_action_map_lookup_action(G_ACTION_MAP(app), "mode");
    if (mode_action) {
        g_signal_connect(mode_action, "notify::state", G_CALLBACK(on_mode_state), ed);
        g_signal_connect(win, "destroy", G_CALLBACK(on_win_destroy), mode_action);
    }

    GtkWidget *tools = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_style_context_add_class(gtk_widget_get_style_context(tools), "snip-capsule");
    gtk_widget_set_valign(tools, GTK_ALIGN_CENTER);
    for (int t = 0; t < T_N; t++) {
        GtkWidget *b = gtk_toggle_button_new();
        gtk_button_set_image(GTK_BUTTON(b), snip_icon(tool_info[t].icon, 16));
        gtk_button_set_always_show_image(GTK_BUTTON(b), TRUE);
        g_autofree char *tip = g_strdup_printf("%s (%s)", tool_info[t].name, tool_info[t].key);
        gtk_widget_set_tooltip_text(b, tip);
        g_object_set_data(G_OBJECT(b), "tool", GINT_TO_POINTER(t));
        gtk_widget_set_can_focus(b, FALSE);
        g_signal_connect(b, "toggled", G_CALLBACK(on_tool_toggled), ed);
        ed->tool_btns[t] = b;
        gtk_box_pack_start(GTK_BOX(tools), b, FALSE, FALSE, 0);
        if (t == T_ERASER || t == T_ELLIPSE || t == T_PIXELATE)
            gtk_box_pack_start(GTK_BOX(tools), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);
    }
    gtk_header_bar_set_custom_title(GTK_HEADER_BAR(hb), tools);

    GtkWidget *menu_btn = gtk_menu_button_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(menu_btn), "snip-round");
    gtk_widget_set_valign(menu_btn, GTK_ALIGN_CENTER);
    gtk_button_set_image(GTK_BUTTON(menu_btn), gtk_image_new_from_icon_name("view-more-symbolic", GTK_ICON_SIZE_BUTTON));
    gtk_widget_set_tooltip_text(menu_btn, "More");
    g_autoptr(GMenuModel) main_menu = build_main_menu();
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu_btn), main_menu);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hb), menu_btn);

    GtkWidget *out = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_style_context_add_class(gtk_widget_get_style_context(out), "snip-capsule");
    gtk_widget_set_valign(out, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(out), icon_button("snip-ocr-symbolic", "Extract text (Ctrl+T)", "win.ocr"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(out), icon_button("edit-copy-symbolic", "Copy (Ctrl+C)", "win.copy"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(out), icon_button("document-save-symbolic", "Save as (Ctrl+S)", "win.save"), FALSE, FALSE, 0);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hb), out);

    GtkWidget *ur = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_style_context_add_class(gtk_widget_get_style_context(ur), "snip-capsule");
    gtk_widget_set_valign(ur, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(ur), icon_button("edit-undo-symbolic", "Undo (Ctrl+Z)", "win.undo"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ur), icon_button("edit-redo-symbolic", "Redo (Ctrl+Y)", "win.redo"), FALSE, FALSE, 0);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hb), ur);

    /* Body: canvas with floating glass palette and pills on top */
    GtkWidget *overlay = gtk_overlay_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(overlay), "snip-canvas-bg");

    GtkWidget *opts = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_style_context_add_class(gtk_widget_get_style_context(opts), "snip-palette");
    gtk_widget_set_halign(opts, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(opts, GTK_ALIGN_END);
    gtk_widget_set_margin_bottom(opts, 22);
    ed->opts_colors = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    for (guint i = 0; i < G_N_ELEMENTS(palette); i++) {
        GtkWidget *b = gtk_button_new();
        gtk_style_context_add_class(gtk_widget_get_style_context(b), "snip-swatch");
        gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
        GdkRGBA *c = g_new(GdkRGBA, 1);
        gdk_rgba_parse(c, palette[i]);
        g_object_set_data_full(G_OBJECT(b), "rgba", c, g_free);
        GtkWidget *da = gtk_drawing_area_new();
        gtk_widget_set_size_request(da, 24, 24);
        g_object_set_data(G_OBJECT(da), "rgba", c);
        g_signal_connect(da, "draw", G_CALLBACK(swatch_draw), ed);
        gtk_container_add(GTK_CONTAINER(b), da);
        gtk_widget_set_tooltip_text(b, palette[i]);
        gtk_widget_set_can_focus(b, FALSE);
        g_signal_connect(b, "clicked", G_CALLBACK(on_swatch), ed);
        g_ptr_array_add(ed->swatches, da);
        gtk_box_pack_start(GTK_BOX(ed->opts_colors), b, FALSE, FALSE, 0);
    }
    ed->color_btn = gtk_color_button_new();
    gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(ed->color_btn), TRUE);
    gtk_widget_set_tooltip_text(ed->color_btn, "Custom colour");
    gtk_widget_set_valign(ed->color_btn, GTK_ALIGN_CENTER);
    g_signal_connect(ed->color_btn, "color-set", G_CALLBACK(on_color_set), ed);
    gtk_box_pack_start(GTK_BOX(ed->opts_colors), ed->color_btn, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(ed->opts_colors), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(opts), ed->opts_colors, FALSE, FALSE, 0);

    ed->opts_size = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    ed->size_label = gtk_label_new("Size");
    gtk_style_context_add_class(gtk_widget_get_style_context(ed->size_label), "snip-caption");
    ed->size_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 1, 40, 1);
    gtk_scale_set_digits(GTK_SCALE(ed->size_scale), 0);
    gtk_scale_set_value_pos(GTK_SCALE(ed->size_scale), GTK_POS_RIGHT);
    gtk_widget_set_size_request(ed->size_scale, 150, -1);
    gtk_widget_set_can_focus(ed->size_scale, FALSE);
    g_signal_connect(ed->size_scale, "value-changed", G_CALLBACK(on_size_changed), ed);
    ed->fill_check = gtk_check_button_new_with_label("Fill");
    gtk_widget_set_can_focus(ed->fill_check, FALSE);
    g_signal_connect(ed->fill_check, "toggled", G_CALLBACK(on_fill_toggled), ed);
    gtk_box_pack_start(GTK_BOX(ed->opts_size), ed->size_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ed->opts_size), ed->size_scale, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ed->opts_size), ed->fill_check, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(opts), ed->opts_size, FALSE, FALSE, 0);

    ed->opts_crop = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    ed->crop_label = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(ed->crop_label), "snip-caption");
    GtkWidget *reset = gtk_button_new_with_label("Reset");
    gtk_style_context_add_class(gtk_widget_get_style_context(reset), "snip-plain");
    g_signal_connect(reset, "clicked", G_CALLBACK(on_crop_reset), ed);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    gtk_style_context_add_class(gtk_widget_get_style_context(cancel), "snip-plain");
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_crop_cancel), ed);
    GtkWidget *apply = gtk_button_new_with_label("Done");
    gtk_style_context_add_class(gtk_widget_get_style_context(apply), "snip-primary");
    g_signal_connect(apply, "clicked", G_CALLBACK(on_crop_apply), ed);
    gtk_box_pack_start(GTK_BOX(ed->opts_crop), ed->crop_label, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(ed->opts_crop), reset, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ed->opts_crop), cancel, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ed->opts_crop), apply, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(opts), ed->opts_crop, FALSE, FALSE, 0);

    ed->opts_eraser = gtk_button_new_with_label("Erase all markup");
    gtk_style_context_add_class(gtk_widget_get_style_context(ed->opts_eraser), "snip-plain");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(ed->opts_eraser), "win.erase-all");
    gtk_box_pack_start(GTK_BOX(opts), ed->opts_eraser, FALSE, FALSE, 0);

    ed->opts_hint = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(ed->opts_hint), "snip-hint");
    gtk_label_set_ellipsize(GTK_LABEL(ed->opts_hint), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(ed->opts_hint), 34);
    gtk_box_pack_start(GTK_BOX(opts), ed->opts_hint, FALSE, FALSE, 2);
    g_object_set_data(G_OBJECT(win), "opts-bar", opts);

    ed->stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(ed->stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_add_named(GTK_STACK(ed->stack), build_empty_page(), "empty");

    ed->scroller = gtk_scrolled_window_new(NULL, NULL);
    gtk_style_context_add_class(gtk_widget_get_style_context(ed->scroller), "snip-canvas");
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(ed->scroller), TRUE);
    g_signal_connect(ed->scroller, "size-allocate", G_CALLBACK(on_scroller_alloc), ed);
    ed->area = gtk_drawing_area_new();
    gtk_widget_set_can_focus(ed->area, TRUE);
    gtk_widget_add_events(ed->area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK |
                                        GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_KEY_PRESS_MASK);
    g_signal_connect(ed->area, "draw", G_CALLBACK(on_draw), ed);
    g_signal_connect(ed->area, "button-press-event", G_CALLBACK(on_press), ed);
    g_signal_connect(ed->area, "motion-notify-event", G_CALLBACK(on_motion), ed);
    g_signal_connect(ed->area, "button-release-event", G_CALLBACK(on_release), ed);
    g_signal_connect(ed->area, "scroll-event", G_CALLBACK(on_scroll), ed);
    g_signal_connect(ed->area, "realize", G_CALLBACK(on_area_realize), ed);
    gtk_container_add(GTK_CONTAINER(ed->scroller), ed->area);
    gtk_stack_add_named(GTK_STACK(ed->stack), ed->scroller, "canvas");
    gtk_container_add(GTK_CONTAINER(overlay), ed->stack);

    /* size pill (bottom left) */
    GtkWidget *dims = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(dims), "snip-pill");
    gtk_style_context_add_class(gtk_widget_get_style_context(dims), "snip-dims");
    gtk_widget_set_halign(dims, GTK_ALIGN_START);
    gtk_widget_set_valign(dims, GTK_ALIGN_END);
    gtk_widget_set_margin_start(dims, 16);
    gtk_widget_set_margin_bottom(dims, 28);
    ed->dims_label = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(dims), ed->dims_label, FALSE, FALSE, 0);
    g_object_set_data(G_OBJECT(win), "status-bar", dims);

    /* zoom pill (bottom right) */
    GtkWidget *zoom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(zoom), "snip-pill");
    gtk_style_context_add_class(gtk_widget_get_style_context(zoom), "snip-capsule");
    gtk_widget_set_halign(zoom, GTK_ALIGN_END);
    gtk_widget_set_valign(zoom, GTK_ALIGN_END);
    gtk_widget_set_margin_end(zoom, 16);
    gtk_widget_set_margin_bottom(zoom, 26);
    ed->zoom_label = gtk_label_new("100%");
    gtk_label_set_width_chars(GTK_LABEL(ed->zoom_label), 5);
    gtk_box_pack_start(GTK_BOX(zoom), icon_button("zoom-out-symbolic", "Zoom out (Ctrl+-)", "win.zoom-out"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(zoom), ed->zoom_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(zoom), icon_button("zoom-in-symbolic", "Zoom in (Ctrl+=)", "win.zoom-in"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(zoom), icon_button("zoom-fit-best-symbolic", "Fit to window (Ctrl+0)", "win.zoom-fit"), FALSE, FALSE, 0);
    g_object_set_data(G_OBJECT(win), "zoom-bar", zoom);

    /* toast (top centre) */
    ed->toast_rev = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(ed->toast_rev), GTK_REVEALER_TRANSITION_TYPE_CROSSFADE);
    gtk_revealer_set_transition_duration(GTK_REVEALER(ed->toast_rev), 180);
    gtk_widget_set_halign(ed->toast_rev, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(ed->toast_rev, GTK_ALIGN_START);
    gtk_widget_set_margin_top(ed->toast_rev, 16);
    ed->toast_label = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(ed->toast_label), "snip-toast");
    gtk_container_add(GTK_CONTAINER(ed->toast_rev), ed->toast_label);

    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), dims);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), zoom);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), opts);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), ed->toast_rev);
    gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), ed->toast_rev, TRUE);
    GtkWidget *vbox = overlay;
    GtkWidget *status = dims;
    gtk_container_add(GTK_CONTAINER(win), vbox);

    ed->im = gtk_im_multicontext_new();
    g_signal_connect(ed->im, "commit", G_CALLBACK(on_im_commit), ed);
    g_signal_connect(win, "key-press-event", G_CALLBACK(on_key), ed);
    g_signal_connect(win, "delete-event", G_CALLBACK(on_delete), ed);

    /* initial empty state */
    State *s = state_new();
    g_ptr_array_add(ed->history, s);
    gtk_widget_show_all(vbox);
    gtk_widget_show_all(hb);
    gtk_widget_set_visible(opts, FALSE);
    gtk_widget_set_visible(status, FALSE);
    gtk_widget_set_visible(zoom, FALSE);
    gtk_stack_set_visible_child_name(GTK_STACK(ed->stack), "empty");
    update_actions(ed);
    update_options(ed);
    return win;
}

gboolean snip_editor_has_image(GtkWidget *win)
{
    Ed *ed = g_object_get_data(G_OBJECT(win), "snip-ed");
    return ed && ed->base;
}

void snip_editor_set_image(GtkWidget *win, cairo_surface_t *image, const char *saved_path)
{
    Ed *ed = g_object_get_data(G_OBJECT(win), "snip-ed");
    if (!ed || !image) return;
    if (ed->text_obj) { obj_unref(ed->text_obj); ed->text_obj = NULL; ed->text_replacing = NULL; }
    if (ed->cur) { obj_unref(ed->cur); ed->cur = NULL; }
    ed->drawing = FALSE;
    g_clear_pointer(&ed->base, cairo_surface_destroy);
    ed->base = cairo_surface_reference(image);
    ed->W = cairo_image_surface_get_width(image);
    ed->H = cairo_image_surface_get_height(image);
    g_ptr_array_set_size(ed->history, 0);
    State *s = state_new();
    s->crop = (GdkRectangle){0, 0, ed->W, ed->H};
    g_ptr_array_add(ed->history, s);
    ed->hpos = 0;
    ed->saved_pos = 0;
    g_free(ed->path);
    ed->path = g_strdup(saved_path);
    ed->fit = TRUE;
    if (ed->tool == T_CROP) ed->tool = ed->prev_tool == T_CROP ? T_PEN : ed->prev_tool;

    gtk_widget_set_visible(g_object_get_data(G_OBJECT(win), "opts-bar"), TRUE);
    gtk_widget_set_visible(g_object_get_data(G_OBJECT(win), "status-bar"), TRUE);
    gtk_widget_set_visible(g_object_get_data(G_OBJECT(win), "zoom-bar"), TRUE);
    gtk_stack_set_visible_child_name(GTK_STACK(ed->stack), "canvas");
    update_title(ed);
    update_actions(ed);
    select_tool(ed, ed->tool);
    update_canvas(ed);
    gtk_widget_grab_focus(ed->area);
}
