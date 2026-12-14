/* Cutefish Snip - screen capture and the selection overlay.
 *
 * The screen is grabbed first with the shell's cutefish-screenshot command
 * (one PNG per output), then a fullscreen window per monitor shows the frozen
 * image so the user can pick a rectangle, a window, a freeform shape or the
 * whole screen. Window geometry comes from org.cutefish.WindowDebug1. */
#include "snip.h"
#include <json-glib/json-glib.h>
#include <math.h>
#include <string.h>

typedef struct {
    char *name;
    cairo_surface_t *img;
    GdkRectangle geo;      /* logical, global */
    double scale;          /* image pixels per logical pixel */
    int monitor;
    GtkWidget *win, *area, *toolbar, *hint;
} Output;

typedef struct { GdkRectangle r; char *title; } WinInfo;

static struct {
    gboolean active;
    GtkApplication *app;
    SnipMode mode;
    SnipDoneFunc done;
    gpointer data;
    GPtrArray *outputs;
    GArray *windows;           /* WinInfo, topmost first */
    Output *drag_out;
    gboolean dragging;
    double x0, y0, x1, y1;     /* logical, relative to drag_out */
    GArray *path;              /* freeform points (double pairs), relative */
    Output *hover_out;
    double mx, my;             /* pointer, relative to hover_out */
    GSList *mode_buttons;      /* all GtkToggleButtons for modes */
    gboolean syncing;
} C;

gboolean snip_capture_active(void) { return C.active; }

/* ---------- grabbing ---------- */

static char **list_outputs(void)
{
    g_autofree char *out = NULL;
    const char *argv[] = {"cutefish-screenshot", "--list", NULL};
    if (!g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, &out, NULL, NULL, NULL) || !out)
        return NULL;
    g_strstrip(out);
    if (!*out) return NULL;
    return g_strsplit(out, "\n", -1);
}

static cairo_surface_t *grab_output(const char *name, GError **error)
{
    g_autofree char *dir = g_build_filename(g_get_user_runtime_dir(), "cutefish-snip", NULL);
    g_mkdir_with_parents(dir, 0700);
    g_autofree char *file = g_strdup_printf("grab-%s.png", name ? name : "screen");
    g_autofree char *path = g_build_filename(dir, file, NULL);
    const char *argv[6];
    int n = 0;
    argv[n++] = "cutefish-screenshot";
    if (name) { argv[n++] = "--output"; argv[n++] = name; }
    argv[n++] = path;
    argv[n] = NULL;
    int status = 0;
    g_autofree char *err_out = NULL;
    if (!g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL,
                      &err_out, &status, error))
        return NULL;
    if (!g_spawn_check_wait_status(status, error)) {
        g_prefix_error(error, "%s", err_out ? err_out : "");
        return NULL;
    }
    cairo_surface_t *s = cairo_image_surface_create_from_png(path);
    g_unlink(path);
    if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(s);
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Could not read the screen capture");
        return NULL;
    }
    /* Make sure we own a plain ARGB32 image. */
    cairo_surface_t *copy = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
        cairo_image_surface_get_width(s), cairo_image_surface_get_height(s));
    cairo_t *cr = cairo_create(copy);
    cairo_set_source_surface(cr, s, 0, 0);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    return copy;
}

static void load_windows(void)
{
    C.windows = g_array_new(FALSE, TRUE, sizeof(WinInfo));
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return;
    g_autoptr(GVariant) ret = g_dbus_connection_call_sync(bus, "org.cutefish.WindowDebug1",
        "/org/cutefish/WindowDebug1", "org.cutefish.WindowDebug1", "ListWindows", NULL,
        G_VARIANT_TYPE("(s)"), G_DBUS_CALL_FLAGS_NONE, 1500, NULL, NULL);
    if (!ret) return;
    const char *json = NULL;
    g_variant_get(ret, "(&s)", &json);
    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, json, -1, NULL)) return;
    JsonNode *root = json_parser_get_root(parser);
    if (!JSON_NODE_HOLDS_ARRAY(root)) return;
    JsonArray *arr = json_node_get_array(root);
    /* The list is bottom-to-top; we want topmost first. */
    for (int i = (int)json_array_get_length(arr) - 1; i >= 0; i--) {
        JsonObject *o = json_array_get_object_element(arr, i);
        if (!o) continue;
        if (json_object_has_member(o, "visible") && !json_object_get_boolean_member(o, "visible")) continue;
        if (json_object_has_member(o, "popup") && json_object_get_boolean_member(o, "popup")) continue;
        const char *state = json_object_has_member(o, "state") ? json_object_get_string_member(o, "state") : "";
        if (state && strcmp(state, "minimized") == 0) continue;
        const char *app_id = json_object_has_member(o, "appId") ? json_object_get_string_member(o, "appId") : "";
        if (app_id && (strcmp(app_id, SNIP_APP_ID) == 0 || g_strcmp0(app_id, g_get_prgname()) == 0)) continue;
        if (json_object_has_member(o, "opacity") && json_object_get_double_member(o, "opacity") < 0.05) continue;
        JsonArray *b = json_object_has_member(o, "bounds") ? json_object_get_array_member(o, "bounds") : NULL;
        if (!b || json_array_get_length(b) < 4) continue;
        WinInfo w;
        w.r.x = json_array_get_int_element(b, 0);
        w.r.y = json_array_get_int_element(b, 1);
        w.r.width = json_array_get_int_element(b, 2);
        w.r.height = json_array_get_int_element(b, 3);
        if (w.r.width < 2 || w.r.height < 2) continue;
        const char *title = json_object_has_member(o, "title") ? json_object_get_string_member(o, "title") : "";
        w.title = g_strdup(title ? title : "");
        g_array_append_val(C.windows, w);
    }
}

/* ---------- cleanup / finishing ---------- */

static void output_free(gpointer p)
{
    Output *o = p;
    if (o->win) gtk_widget_destroy(o->win);
    g_clear_pointer(&o->img, cairo_surface_destroy);
    g_free(o->name);
    g_free(o);
}

static void teardown(void)
{
    g_clear_pointer(&C.outputs, g_ptr_array_unref);
    if (C.windows) {
        for (guint i = 0; i < C.windows->len; i++) g_free(g_array_index(C.windows, WinInfo, i).title);
        g_clear_pointer(&C.windows, g_array_unref);
    }
    g_clear_pointer(&C.path, g_array_unref);
    g_clear_pointer(&C.mode_buttons, g_slist_free);
    C.drag_out = C.hover_out = NULL;
    C.dragging = FALSE;
    C.active = FALSE;
    if (C.app) g_application_release(G_APPLICATION(C.app));
    C.app = NULL;
}

static void finish(cairo_surface_t *result)
{
    SnipDoneFunc done = C.done;
    gpointer data = C.data;
    /* Deliver while our windows still exist (the clipboard needs a live
     * surface on Wayland), then close the overlay. */
    for (guint i = 0; C.outputs && i < C.outputs->len; i++) {
        Output *o = g_ptr_array_index(C.outputs, i);
        if (o->win) gtk_widget_hide(o->win);
    }
    if (done) done(result, data);
    if (result) cairo_surface_destroy(result);
    teardown();
}

static cairo_surface_t *crop_rect(Output *o, double x, double y, double w, double h)
{
    int px = (int)floor(x * o->scale), py = (int)floor(y * o->scale);
    int pw = (int)ceil(w * o->scale), ph = (int)ceil(h * o->scale);
    int iw = cairo_image_surface_get_width(o->img), ih = cairo_image_surface_get_height(o->img);
    px = CLAMP(px, 0, iw - 1); py = CLAMP(py, 0, ih - 1);
    pw = CLAMP(pw, 1, iw - px); ph = CLAMP(ph, 1, ih - py);
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph);
    cairo_t *cr = cairo_create(s);
    cairo_set_source_surface(cr, o->img, -px, -py);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_paint(cr);
    cairo_destroy(cr);
    return s;
}

static cairo_surface_t *crop_path(Output *o, GArray *pts)
{
    double minx = G_MAXDOUBLE, miny = G_MAXDOUBLE, maxx = -G_MAXDOUBLE, maxy = -G_MAXDOUBLE;
    for (guint i = 0; i < pts->len; i += 2) {
        double x = g_array_index(pts, double, i), y = g_array_index(pts, double, i + 1);
        minx = MIN(minx, x); miny = MIN(miny, y); maxx = MAX(maxx, x); maxy = MAX(maxy, y);
    }
    minx = MAX(minx, 0); miny = MAX(miny, 0);
    maxx = MIN(maxx, o->geo.width); maxy = MIN(maxy, o->geo.height);
    if (maxx - minx < 2 || maxy - miny < 2) return NULL;
    int px = (int)floor(minx * o->scale), py = (int)floor(miny * o->scale);
    int pw = (int)ceil((maxx - minx) * o->scale), ph = (int)ceil((maxy - miny) * o->scale);
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, MAX(pw, 1), MAX(ph, 1));
    cairo_t *cr = cairo_create(s);
    cairo_translate(cr, -px, -py);
    cairo_scale(cr, o->scale, o->scale);
    for (guint i = 0; i < pts->len; i += 2) {
        double x = g_array_index(pts, double, i), y = g_array_index(pts, double, i + 1);
        if (i == 0) cairo_move_to(cr, x, y); else cairo_line_to(cr, x, y);
    }
    cairo_close_path(cr);
    cairo_clip(cr);
    cairo_identity_matrix(cr);
    cairo_set_source_surface(cr, o->img, -px, -py);
    cairo_paint(cr);
    cairo_destroy(cr);
    return s;
}

static const WinInfo *window_at(Output *o, double x, double y)
{
    double gx = x + o->geo.x, gy = y + o->geo.y;
    for (guint i = 0; C.windows && i < C.windows->len; i++) {
        const WinInfo *w = &g_array_index(C.windows, WinInfo, i);
        if (gx >= w->r.x && gx < w->r.x + w->r.width && gy >= w->r.y && gy < w->r.y + w->r.height)
            return w;
    }
    return NULL;
}

/* Window rectangle clipped to the output, in output-relative logical coords. */
static gboolean window_rect_on(Output *o, const WinInfo *w, GdkRectangle *out)
{
    GdkRectangle rel = {w->r.x - o->geo.x, w->r.y - o->geo.y, w->r.width, w->r.height};
    GdkRectangle bounds = {0, 0, o->geo.width, o->geo.height};
    return gdk_rectangle_intersect(&rel, &bounds, out);
}

/* ---------- drawing ---------- */

static void sel_rect(double *x, double *y, double *w, double *h)
{
    *x = MIN(C.x0, C.x1); *y = MIN(C.y0, C.y1);
    *w = fabs(C.x1 - C.x0); *h = fabs(C.y1 - C.y0);
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r)
{
    r = MIN(r, MIN(w, h) / 2);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

/* Dark rounded HUD label, kept on screen. */
static void draw_label(cairo_t *cr, GtkWidget *widget, double x, double y, const char *text, double maxw, double maxh)
{
    PangoLayout *layout = gtk_widget_create_pango_layout(widget, text);
    PangoFontDescription *fd = pango_font_description_from_string("Inter Medium 9");
    pango_layout_set_font_description(layout, fd);
    pango_font_description_free(fd);
    pango_layout_set_width(layout, 420 * PANGO_SCALE);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    int tw, th;
    pango_layout_get_pixel_size(layout, &tw, &th);
    double w = tw + 20, h = th + 10;
    double bx = CLAMP(x, 6, maxw - w - 6), by = CLAMP(y, 6, maxh - h - 6);
    rounded(cr, bx, by, w, h, h / 2);
    cairo_set_source_rgba(cr, 0.12, 0.12, 0.13, 0.86);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_move_to(cr, bx + 10, by + 5);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}

static void draw_handle(cairo_t *cr, double x, double y)
{
    cairo_arc(cr, x, y, 4.5, 0, 2 * G_PI);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
    cairo_set_line_width(cr, 2);
    cairo_stroke_preserve(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_fill(cr);
}

static gboolean on_draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    Output *o = data;
    double W = o->geo.width, H = o->geo.height;

    cairo_save(cr);
    cairo_scale(cr, 1.0 / o->scale, 1.0 / o->scale);
    cairo_set_source_surface(cr, o->img, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
    cairo_paint(cr);
    cairo_restore(cr);

    /* Dim everything except the current selection. */
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_rectangle(cr, 0, 0, W, H);
    gboolean have_sel = FALSE;
    GdkRectangle wr;
    const WinInfo *hover_win = NULL;

    if (C.mode == SNIP_RECT && C.dragging && C.drag_out == o) {
        double x, y, w, h;
        sel_rect(&x, &y, &w, &h);
        cairo_rectangle(cr, x, y, w, h);
        have_sel = TRUE;
    } else if (C.mode == SNIP_FREEFORM && C.dragging && C.drag_out == o && C.path && C.path->len >= 4) {
        for (guint i = 0; i < C.path->len; i += 2) {
            double x = g_array_index(C.path, double, i), y = g_array_index(C.path, double, i + 1);
            if (i == 0) cairo_move_to(cr, x, y); else cairo_line_to(cr, x, y);
        }
        cairo_close_path(cr);
        have_sel = TRUE;
    } else if (C.mode == SNIP_WINDOW && C.hover_out == o) {
        hover_win = window_at(o, C.mx, C.my);
        if (hover_win && window_rect_on(o, hover_win, &wr)) {
            cairo_rectangle(cr, wr.x, wr.y, wr.width, wr.height);
            have_sel = TRUE;
        } else hover_win = NULL;
    }
    cairo_set_source_rgba(cr, 0, 0, 0, C.mode == SNIP_FULL ? 0.12 : C.mode == SNIP_WINDOW ? 0.22 : 0.38);
    cairo_fill(cr);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);

    if (!have_sel) return FALSE;

    if (C.mode == SNIP_RECT) {
        double x, y, w, h;
        sel_rect(&x, &y, &w, &h);
        /* white outline with a faint dark halo so it shows on any background */
        cairo_set_line_width(cr, 3);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.25);
        cairo_rectangle(cr, x, y, w, h);
        cairo_stroke(cr);
        cairo_set_line_width(cr, 1.2);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_rectangle(cr, x, y, w, h);
        cairo_stroke(cr);
        double hx[] = {x, x + w / 2, x + w, x + w, x + w, x + w / 2, x, x};
        double hy[] = {y, y, y, y + h / 2, y + h, y + h, y + h, y + h / 2};
        for (int i = 0; i < 8; i++) draw_handle(cr, hx[i], hy[i]);
        g_autofree char *lbl = g_strdup_printf("%d × %d", (int)round(w * o->scale), (int)round(h * o->scale));
        draw_label(cr, widget, x + w + 10, y + h + 10, lbl, W, H);
    } else if (C.mode == SNIP_FREEFORM) {
        for (int pass = 0; pass < 2; pass++) {
            for (guint i = 0; i < C.path->len; i += 2) {
                double x = g_array_index(C.path, double, i), y = g_array_index(C.path, double, i + 1);
                if (i == 0) cairo_move_to(cr, x, y); else cairo_line_to(cr, x, y);
            }
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            cairo_set_line_width(cr, pass ? 1.5 : 4);
            if (pass) cairo_set_source_rgb(cr, 1, 1, 1); else cairo_set_source_rgba(cr, 0, 0, 0, 0.25);
            cairo_stroke(cr);
        }
    } else if (hover_win) {
        /* macOS-style: tint the window you are about to capture */
        cairo_rectangle(cr, wr.x, wr.y, wr.width, wr.height);
        cairo_set_source_rgba(cr, 0.04, 0.52, 1.0, 0.22);
        cairo_fill(cr);
        cairo_set_line_width(cr, 2);
        cairo_set_source_rgba(cr, 0.04, 0.52, 1.0, 0.9);
        cairo_rectangle(cr, wr.x + 1, wr.y + 1, wr.width - 2, wr.height - 2);
        cairo_stroke(cr);
        if (hover_win->title && *hover_win->title)
            draw_label(cr, widget, wr.x + wr.width / 2 - 60, wr.y + wr.height / 2 - 14, hover_win->title, W, H);
    }
    return FALSE;
}

static void redraw_all(void)
{
    for (guint i = 0; C.outputs && i < C.outputs->len; i++)
        gtk_widget_queue_draw(((Output *)g_ptr_array_index(C.outputs, i))->area);
}

/* ---------- input ---------- */

static gboolean on_press(GtkWidget *w, GdkEventButton *ev, gpointer data)
{
    (void)w;
    Output *o = data;
    if (ev->type != GDK_BUTTON_PRESS) return TRUE;
    if (ev->button == 3) { finish(NULL); return TRUE; }
    if (ev->button != 1) return TRUE;

    switch (C.mode) {
    case SNIP_FULL:
        finish(crop_rect(o, 0, 0, o->geo.width, o->geo.height));
        return TRUE;
    case SNIP_WINDOW: {
        const WinInfo *win = window_at(o, ev->x, ev->y);
        GdkRectangle r;
        if (win && window_rect_on(o, win, &r))
            finish(crop_rect(o, r.x, r.y, r.width, r.height));
        return TRUE;
    }
    case SNIP_RECT:
    case SNIP_FREEFORM:
        C.dragging = TRUE;
        C.drag_out = o;
        C.x0 = C.x1 = ev->x;
        C.y0 = C.y1 = ev->y;
        g_clear_pointer(&C.path, g_array_unref);
        C.path = g_array_new(FALSE, FALSE, sizeof(double));
        g_array_append_val(C.path, ev->x);
        g_array_append_val(C.path, ev->y);
        redraw_all();
        return TRUE;
    default:
        return TRUE;
    }
}

static gboolean on_motion(GtkWidget *w, GdkEventMotion *ev, gpointer data)
{
    (void)w;
    Output *o = data;
    Output *prev = C.hover_out;
    C.hover_out = o;
    C.mx = ev->x;
    C.my = ev->y;
    if (C.dragging && C.drag_out == o) {
        C.x1 = CLAMP(ev->x, 0, o->geo.width);
        C.y1 = CLAMP(ev->y, 0, o->geo.height);
        if (C.mode == SNIP_FREEFORM) {
            g_array_append_val(C.path, C.x1);
            g_array_append_val(C.path, C.y1);
        }
        gtk_widget_queue_draw(o->area);
    } else if (C.mode == SNIP_WINDOW) {
        gtk_widget_queue_draw(o->area);
        if (prev && prev != o) gtk_widget_queue_draw(prev->area);
    }
    return TRUE;
}

static gboolean on_release(GtkWidget *w, GdkEventButton *ev, gpointer data)
{
    (void)w;
    Output *o = data;
    if (ev->button != 1 || !C.dragging || C.drag_out != o) return TRUE;
    C.dragging = FALSE;
    if (C.mode == SNIP_RECT) {
        double x, y, ww, hh;
        sel_rect(&x, &y, &ww, &hh);
        if (ww >= 3 && hh >= 3) { finish(crop_rect(o, x, y, ww, hh)); return TRUE; }
    } else if (C.mode == SNIP_FREEFORM && C.path && C.path->len >= 6) {
        cairo_surface_t *s = crop_path(o, C.path);
        if (s) { finish(s); return TRUE; }
    }
    redraw_all();
    return TRUE;
}

static gboolean on_key(GtkWidget *w, GdkEventKey *ev, gpointer data)
{
    (void)w;
    Output *o = data;
    switch (ev->keyval) {
    case GDK_KEY_Escape:
        finish(NULL);
        return TRUE;
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter:
        if (C.mode == SNIP_FULL) { finish(crop_rect(o, 0, 0, o->geo.width, o->geo.height)); return TRUE; }
        if (C.mode == SNIP_WINDOW && C.hover_out) {
            const WinInfo *win = window_at(C.hover_out, C.mx, C.my);
            GdkRectangle r;
            if (win && window_rect_on(C.hover_out, win, &r)) {
                finish(crop_rect(C.hover_out, r.x, r.y, r.width, r.height));
                return TRUE;
            }
        }
        break;
    default:
        break;
    }
    return FALSE;
}

/* ---------- toolbar ---------- */

static void update_hints(void);

static void set_mode(SnipMode m)
{
    C.mode = m;
    C.dragging = FALSE;
    C.syncing = TRUE;
    for (GSList *l = C.mode_buttons; l; l = l->next) {
        SnipMode bm = GPOINTER_TO_INT(g_object_get_data(l->data, "mode"));
        gtk_toggle_button_set_active(l->data, bm == m);
    }
    C.syncing = FALSE;
    snip_settings()->mode = m;
    snip_settings_save();
    update_hints();
    redraw_all();
}

static gboolean full_idle_cb(gpointer data)
{
    Output *o = data;
    if (C.active && C.outputs && g_ptr_array_find(C.outputs, o, NULL))
        finish(crop_rect(o, 0, 0, o->geo.width, o->geo.height));
    return G_SOURCE_REMOVE;
}

static void on_mode_toggled(GtkToggleButton *b, gpointer data)
{
    if (C.syncing) return;
    Output *o = data;
    SnipMode m = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "mode"));
    if (!gtk_toggle_button_get_active(b)) {
        if (m == C.mode) { C.syncing = TRUE; gtk_toggle_button_set_active(b, TRUE); C.syncing = FALSE; }
        return;
    }
    if (m == SNIP_FULL) {
        /* Full screen: snip right away, like the Windows tool (after this
         * signal returns, since finishing destroys the button). */
        snip_settings()->mode = m;
        snip_settings_save();
        C.mode = SNIP_FULL;
        g_object_set_data(G_OBJECT(b), "out", o);
        g_idle_add(full_idle_cb, o);
        return;
    }
    set_mode(m);
}

static void on_close_clicked(GtkButton *b, gpointer d) { (void)b; (void)d; finish(NULL); }

static const char *mode_hint(SnipMode m)
{
    switch (m) {
    case SNIP_RECT: return "Drag to snip an area  ·  Esc to cancel";
    case SNIP_WINDOW: return "Click a window to snip it  ·  Esc to cancel";
    case SNIP_FREEFORM: return "Draw around what you want to snip  ·  Esc to cancel";
    default: return "Click to snip the whole screen  ·  Esc to cancel";
    }
}

static void update_hints(void)
{
    for (guint i = 0; C.outputs && i < C.outputs->len; i++) {
        Output *o = g_ptr_array_index(C.outputs, i);
        if (o->hint) gtk_label_set_text(GTK_LABEL(o->hint), mode_hint(C.mode));
    }
}

static GtkWidget *build_toolbar(Output *o)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_style_context_add_class(gtk_widget_get_style_context(box), "snip-hud");
    gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(box, GTK_ALIGN_END);
    gtk_widget_set_margin_bottom(box, 56);

    GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_MENU);
    gtk_style_context_add_class(gtk_widget_get_style_context(close), "snip-hud-close");
    gtk_widget_set_valign(close, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(close, "Cancel (Esc)");
    gtk_widget_set_can_focus(close, FALSE);
    g_signal_connect(close, "clicked", G_CALLBACK(on_close_clicked), NULL);
    gtk_box_pack_start(GTK_BOX(box), close, FALSE, FALSE, 0);

    /* Snip's own badge, so this bar is never mistaken for the shell's capture tool */
    GtkWidget *brand = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    gtk_style_context_add_class(gtk_widget_get_style_context(brand), "snip-hud-brand");
    gtk_widget_set_valign(brand, GTK_ALIGN_CENTER);
    GtkWidget *logo = gtk_image_new_from_icon_name("cutefish-snip", GTK_ICON_SIZE_LARGE_TOOLBAR);
    gtk_image_set_pixel_size(GTK_IMAGE(logo), 26);
    gtk_box_pack_start(GTK_BOX(brand), logo, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(brand), gtk_label_new("Snip"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), brand, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);

    /* Same order as macOS: whole screen, window, selection (+ freeform). */
    static const SnipMode order[] = {SNIP_FULL, SNIP_WINDOW, SNIP_RECT, SNIP_FREEFORM};
    for (guint i = 0; i < G_N_ELEMENTS(order); i++) {
        SnipMode m = order[i];
        GtkWidget *b = gtk_toggle_button_new();
        GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
        GtkWidget *img = snip_icon(snip_mode_icon(m), 22);
        gtk_box_pack_start(GTK_BOX(inner), img, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(inner), gtk_label_new(snip_mode_name(m)), FALSE, FALSE, 0);
        gtk_container_add(GTK_CONTAINER(b), inner);
        gtk_widget_set_size_request(b, 84, -1);
        g_object_set_data(G_OBJECT(b), "mode", GINT_TO_POINTER(m));
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), m == C.mode);
        g_signal_connect(b, "toggled", G_CALLBACK(on_mode_toggled), o);
        gtk_widget_set_can_focus(b, FALSE);
        C.mode_buttons = g_slist_prepend(C.mode_buttons, b);
        gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
        if (m == SNIP_FULL)
            gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);
    }
    return box;
}

static GtkWidget *build_hint(Output *o)
{
    o->hint = gtk_label_new(mode_hint(C.mode));
    gtk_style_context_add_class(gtk_widget_get_style_context(o->hint), "snip-hud-hint");
    gtk_widget_set_halign(o->hint, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(o->hint, GTK_ALIGN_START);
    gtk_widget_set_margin_top(o->hint, 52);
    return o->hint;
}

static void install_css(void) { snip_style_init(); }

static void on_area_realize(GtkWidget *area, gpointer d)
{
    (void)d;
    GdkCursor *cur = gdk_cursor_new_from_name(gtk_widget_get_display(area), "crosshair");
    gdk_window_set_cursor(gtk_widget_get_window(area), cur);
    if (cur) g_object_unref(cur);
}

static void create_overlay(Output *o, gboolean with_toolbar)
{
    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    o->win = win;
    gtk_window_set_title(GTK_WINDOW(win), "Snip");
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win), TRUE);
    gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(win), o->geo.width, o->geo.height);
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "snip-overlay");

    GtkWidget *overlay = gtk_overlay_new();
    GtkWidget *area = gtk_drawing_area_new();
    o->area = area;
    gtk_widget_add_events(area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                                GDK_POINTER_MOTION_MASK | GDK_KEY_PRESS_MASK);
    g_signal_connect(area, "draw", G_CALLBACK(on_draw), o);
    g_signal_connect(area, "button-press-event", G_CALLBACK(on_press), o);
    g_signal_connect(area, "button-release-event", G_CALLBACK(on_release), o);
    g_signal_connect(area, "motion-notify-event", G_CALLBACK(on_motion), o);
    g_signal_connect(area, "realize", G_CALLBACK(on_area_realize), NULL);
    g_signal_connect(win, "key-press-event", G_CALLBACK(on_key), o);
    gtk_container_add(GTK_CONTAINER(overlay), area);
    if (with_toolbar) {
        o->toolbar = build_toolbar(o);
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), o->toolbar);
        GtkWidget *hint = build_hint(o);
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), hint);
        gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), hint, TRUE);
    }
    gtk_container_add(GTK_CONTAINER(win), overlay);

    GdkScreen *screen = gdk_screen_get_default();
    gtk_widget_show_all(win);
    gtk_window_fullscreen_on_monitor(GTK_WINDOW(win), screen, o->monitor);
    gtk_window_present(GTK_WINDOW(win));
}

/* ---------- entry point ---------- */

static void show_error(const char *msg)
{
    GtkWidget *d = gtk_message_dialog_new(NULL, 0, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
                                          "Could not capture the screen");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", msg);
    gtk_window_set_application(GTK_WINDOW(d), C.app);
    g_signal_connect(d, "response", G_CALLBACK(gtk_widget_destroy), NULL);
    gtk_widget_show(d);
}

void snip_capture_start(GtkApplication *app, SnipMode mode, SnipDoneFunc done, gpointer data)
{
    if (C.active) return;
    memset(&C, 0, sizeof C);
    C.active = TRUE;
    C.app = app;
    g_application_hold(G_APPLICATION(app));  /* overlay windows are not app windows */
    C.mode = mode;
    C.done = done;
    C.data = data;
    C.outputs = g_ptr_array_new_with_free_func(output_free);
    install_css();

    GdkDisplay *display = gdk_display_get_default();
    int n_monitors = gdk_display_get_n_monitors(display);
    g_auto(GStrv) names = list_outputs();
    int n_names = names ? (int)g_strv_length(names) : 0;

    /* Grab every output before showing anything. */
    int count = MAX(1, MIN(n_monitors, n_names ? n_names : 1));
    for (int i = 0; i < count; i++) {
        GError *err = NULL;
        const char *name = (n_names > 1) ? names[i] : NULL;
        cairo_surface_t *img = grab_output(name, &err);
        if (!img) {
            show_error(err ? err->message : "cutefish-screenshot failed");
            g_clear_error(&err);
            done(NULL, data);
            teardown();
            return;
        }
        Output *o = g_new0(Output, 1);
        o->name = g_strdup(name ? name : (n_names ? names[0] : "screen"));
        o->img = img;
        /* Match the compositor's output name (e.g. DP-3) to a GDK monitor,
         * whose model string carries the same name on Cutefish. */
        o->monitor = i;
        for (int m = 0; name && m < n_monitors; m++) {
            const char *model = gdk_monitor_get_model(gdk_display_get_monitor(display, m));
            if (model && g_strcmp0(model, name) == 0) { o->monitor = m; break; }
        }
        GdkMonitor *mon = gdk_display_get_monitor(display, o->monitor);
        if (mon) gdk_monitor_get_geometry(mon, &o->geo);
        if (!mon || o->geo.width <= 0) {
            o->geo.x = o->geo.y = 0;
            o->geo.width = cairo_image_surface_get_width(img);
            o->geo.height = cairo_image_surface_get_height(img);
        }
        o->scale = (double)cairo_image_surface_get_width(img) / o->geo.width;
        g_ptr_array_add(C.outputs, o);
    }

    if (mode == SNIP_FULL) {
        /* Nothing to pick: take the first output (the one under the pointer
         * cannot be known before we have a surface on Wayland). */
        Output *o = g_ptr_array_index(C.outputs, 0);
        finish(crop_rect(o, 0, 0, o->geo.width, o->geo.height));
        return;
    }

    load_windows();
    for (guint i = 0; i < C.outputs->len; i++)
        create_overlay(g_ptr_array_index(C.outputs, i), i == 0);
}
