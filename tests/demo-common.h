/* Shared by the screenshot demos: a neutral wallpaper window and a fictional
 * sample dashboard, so README screenshots never show a real desktop. */
#pragma once
#include <gtk/gtk.h>
#include <json-glib/json-glib.h>
#include <math.h>

static void rrect(cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

static void text(cairo_t *cr, double x, double y, const char *font, double r, double g, double b, const char *s)
{
    PangoLayout *l = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_from_string(font);
    pango_layout_set_font_description(l, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(l, s, -1);
    cairo_set_source_rgb(cr, r, g, b);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
}

static void draw_wallpaper(cairo_t *cr, double W, double H)
{
    cairo_pattern_t *p = cairo_pattern_create_linear(0, 0, W, H);
    cairo_pattern_add_color_stop_rgb(p, 0, 0.13, 0.20, 0.52);
    cairo_pattern_add_color_stop_rgb(p, 0.5, 0.36, 0.25, 0.66);
    cairo_pattern_add_color_stop_rgb(p, 1, 0.93, 0.47, 0.55);
    cairo_set_source(cr, p);
    cairo_paint(cr);
    cairo_pattern_destroy(p);
    double bx[] = {0.18, 0.78, 0.55}, by[] = {0.25, 0.2, 0.85}, br[] = {0.35, 0.3, 0.4};
    for (int i = 0; i < 3; i++) {
        cairo_pattern_t *g = cairo_pattern_create_radial(bx[i] * W, by[i] * H, 0, bx[i] * W, by[i] * H, br[i] * W);
        cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.16);
        cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0);
        cairo_set_source(cr, g);
        cairo_paint(cr);
        cairo_pattern_destroy(g);
    }
}

static gboolean wall_draw(GtkWidget *w, cairo_t *cr, gpointer d)
{
    draw_wallpaper(cr, gtk_widget_get_allocated_width(w), gtk_widget_get_allocated_height(w));
    return TRUE;
}

static GtkWidget *make_backdrop(GtkApplication *app)
{
    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    GtkWidget *da = gtk_drawing_area_new();
    g_signal_connect(da, "draw", G_CALLBACK(wall_draw), NULL);
    gtk_container_add(GTK_CONTAINER(win), da);
    gtk_widget_show_all(win);
    gtk_window_fullscreen(GTK_WINDOW(win));
    return win;
}

#define SAMPLE_W 1200
#define SAMPLE_H 760

static void card(cairo_t *cr, double x, double y, double w, double h)
{
    rrect(cr, x, y, w, h, 14);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.07);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

/* A fictional analytics dashboard. */
static cairo_surface_t *make_sample(void)
{
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, SAMPLE_W, SAMPLE_H);
    cairo_t *cr = cairo_create(s);
    cairo_set_source_rgb(cr, 0.96, 0.965, 0.975);
    cairo_paint(cr);
    /* top bar */
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, 0, 0, SAMPLE_W, 60);
    cairo_fill(cr);
    cairo_arc(cr, 34, 30, 14, 0, 2 * G_PI);
    cairo_set_source_rgb(cr, 0.31, 0.27, 0.90);
    cairo_fill(cr);
    text(cr, 58, 18, "Inter Bold 13", 0.1, 0.1, 0.15, "Northwind Analytics");
    text(cr, SAMPLE_W - 190, 20, "Inter 11", 0.45, 0.45, 0.5, "Q3 2026 · Report");
    /* sidebar */
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, 0, 60, 210, SAMPLE_H - 60);
    cairo_fill(cr);
    const char *items[] = {"Overview", "Revenue", "Customers", "Products", "Campaigns", "Settings"};
    for (int i = 0; i < 6; i++) {
        if (i == 0) { rrect(cr, 14, 84, 182, 36, 9); cairo_set_source_rgb(cr, 0.93, 0.93, 1.0); cairo_fill(cr); }
        text(cr, 34, 92 + i * 46, i == 0 ? "Inter SemiBold 11" : "Inter 11",
             i == 0 ? 0.31 : 0.35, i == 0 ? 0.27 : 0.35, i == 0 ? 0.9 : 0.4, items[i]);
    }
    /* KPI cards */
    const char *lab[] = {"Revenue", "New customers", "Churn"};
    const char *val[] = {"$1.24M", "3,482", "2.1%"};
    const char *dlt[] = {"+24%", "+12%", "−0.4%"};
    for (int i = 0; i < 3; i++) {
        double x = 240 + i * 312;
        card(cr, x, 88, 288, 128);
        text(cr, x + 22, 108, "Inter 11", 0.45, 0.45, 0.5, lab[i]);
        text(cr, x + 22, 134, "Inter Bold 28", 0.1, 0.1, 0.15, val[i]);
        rrect(cr, x + 200, 146, 64, 26, 13);
        cairo_set_source_rgb(cr, 0.88, 0.97, 0.90);
        cairo_fill(cr);
        text(cr, x + 212, 150, "Inter SemiBold 10", 0.1, 0.55, 0.25, dlt[i]);
    }
    /* bar chart */
    card(cr, 240, 240, 600, 490);
    text(cr, 262, 262, "Inter SemiBold 13", 0.1, 0.1, 0.15, "Monthly revenue");
    text(cr, 262, 286, "Inter 10", 0.45, 0.45, 0.5, "Thousands of USD");
    const char *mon[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep"};
    double v[] = {82, 95, 90, 118, 126, 141, 152, 168, 205};
    for (int i = 0; i < 9; i++) {
        double bh = v[i] * 1.7, x = 276 + i * 62, y = 690 - bh;
        rrect(cr, x, y, 38, bh, 7);
        if (i == 8) cairo_set_source_rgb(cr, 0.31, 0.27, 0.90);
        else cairo_set_source_rgb(cr, 0.75, 0.74, 0.98);
        cairo_fill(cr);
        text(cr, x + 6, 698, "Inter 9", 0.45, 0.45, 0.5, mon[i]);
    }
    /* recent orders */
    card(cr, 864, 240, 312, 490);
    text(cr, 886, 262, "Inter SemiBold 13", 0.1, 0.1, 0.15, "Recent orders");
    const char *who[] = {"Alex Morgan", "Priya Shah", "Tom Becker", "Lena Ortiz", "Sam Lee", "Noah Kim"};
    const char *mail[] = {"alex.morgan@example.com", "priya.shah@example.com", "tom.becker@example.com",
                          "lena.ortiz@example.com", "sam.lee@example.com", "noah.kim@example.com"};
    const char *amt[] = {"$1,280", "$940", "$2,315", "$610", "$1,795", "$480"};
    for (int i = 0; i < 6; i++) {
        double y = 304 + i * 70;
        cairo_arc(cr, 904, y + 18, 16, 0, 2 * G_PI);
        cairo_set_source_rgb(cr, 0.85 - i * 0.05, 0.88, 0.98 - i * 0.04);
        cairo_fill(cr);
        text(cr, 930, y + 2, "Inter SemiBold 11", 0.12, 0.12, 0.16, who[i]);
        text(cr, 930, y + 22, "Inter 9", 0.45, 0.45, 0.5, mail[i]);
        text(cr, 1110, y + 8, "Inter SemiBold 11", 0.12, 0.12, 0.16, amt[i]);
    }
    cairo_destroy(cr);
    return s;
}

/* Screen grab helpers */
static cairo_surface_t *grab_screen(void)
{
    char *path = g_build_filename(g_get_tmp_dir(), "snip-demo-grab.png", NULL);
    const char *argv[] = {"cutefish-screenshot", path, NULL};
    g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, NULL, NULL);
    cairo_surface_t *s = cairo_image_surface_create_from_png(path);
    g_unlink(path);
    g_free(path);
    return s;
}

/* Bounds of our window with the given title, from the compositor. */
static gboolean window_bounds(const char *title, GdkRectangle *r)
{
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    GVariant *ret = g_dbus_connection_call_sync(bus, "org.cutefish.WindowDebug1", "/org/cutefish/WindowDebug1",
        "org.cutefish.WindowDebug1", "ListWindows", NULL, G_VARIANT_TYPE("(s)"), 0, 2000, NULL, NULL);
    if (!ret) return FALSE;
    const char *json;
    g_variant_get(ret, "(&s)", &json);
    JsonParser *p = json_parser_new();
    gboolean ok = FALSE;
    if (json_parser_load_from_data(p, json, -1, NULL)) {
        JsonArray *a = json_node_get_array(json_parser_get_root(p));
        for (guint i = 0; i < json_array_get_length(a); i++) {
            JsonObject *o = json_array_get_object_element(a, i);
            if (g_strcmp0(json_object_get_string_member(o, "title"), title) != 0) continue;
            if (!json_object_get_boolean_member(o, "visible")) continue;
            JsonArray *b = json_object_get_array_member(o, "bounds");
            r->x = json_array_get_int_element(b, 0); r->y = json_array_get_int_element(b, 1);
            r->width = json_array_get_int_element(b, 2); r->height = json_array_get_int_element(b, 3);
            ok = TRUE;
        }
    }
    g_object_unref(p);
    g_variant_unref(ret);
    return ok;
}

/* Replace the real desktop's panels (top bar, dock, notifications) with the
 * neutral wallpaper so nothing of the machine's own setup is visible.
 * `keep` stays untouched; `dim` darkens the patch like the capture overlay. */
static void clean_screen(cairo_surface_t *shot, GdkRectangle keep, double dim)
{
    int W = cairo_image_surface_get_width(shot), H = cairo_image_surface_get_height(shot);
    cairo_surface_t *saved = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H);
    cairo_t *cr = cairo_create(saved);
    cairo_set_source_surface(cr, shot, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    cr = cairo_create(shot);
    cairo_rectangle(cr, 0, 0, W, 34);                 /* top bar */
    cairo_rectangle(cr, W - 400, 34, 400, 200);       /* notifications */
    cairo_rectangle(cr, 0, H - 78, W, 78);            /* dock */
    cairo_clip(cr);
    draw_wallpaper(cr, W, H);
    if (dim > 0) { cairo_set_source_rgba(cr, 0, 0, 0, dim); cairo_paint(cr); }
    cairo_reset_clip(cr);
    cairo_rectangle(cr, keep.x, keep.y, keep.width, keep.height);
    cairo_set_source_surface(cr, saved, 0, 0);
    cairo_fill(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(saved);
    cairo_surface_mark_dirty(shot);
}

/* TRUE if a window that isn't ours sits above the window titled `ours`. */
static gboolean foreign_on_top(const char *ours)
{
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    GVariant *ret = g_dbus_connection_call_sync(bus, "org.cutefish.WindowDebug1", "/org/cutefish/WindowDebug1",
        "org.cutefish.WindowDebug1", "ListWindows", NULL, G_VARIANT_TYPE("(s)"), 0, 2000, NULL, NULL);
    if (!ret) return TRUE;
    const char *json;
    g_variant_get(ret, "(&s)", &json);
    JsonParser *p = json_parser_new();
    gboolean seen = FALSE, foreign = FALSE;
    if (json_parser_load_from_data(p, json, -1, NULL)) {
        JsonArray *a = json_node_get_array(json_parser_get_root(p));
        for (guint i = 0; i < json_array_get_length(a); i++) {   /* bottom to top */
            JsonObject *o = json_array_get_object_element(a, i);
            if (!json_object_get_boolean_member(o, "visible")) continue;
            const char *app = json_object_get_string_member(o, "appId");
            const char *title = json_object_get_string_member(o, "title");
            if (g_strcmp0(title, ours) == 0) { seen = TRUE; foreign = FALSE; continue; }
            if (!app || !*app || g_str_has_prefix(app, "demo-") || g_str_has_prefix(app, "org.cutefish.Snip")) continue;
            if (seen) foreign = TRUE;
        }
    }
    g_object_unref(p);
    g_variant_unref(ret);
    return !seen || foreign;
}

static void save_crop(cairo_surface_t *shot, GdkRectangle r, int margin, const char *out)
{
    int W = cairo_image_surface_get_width(shot), H = cairo_image_surface_get_height(shot);
    int x = MAX(0, r.x - margin), y = MAX(0, r.y - margin);
    int w = MIN(W - x, r.width + 2 * margin), h = MIN(H - y, r.height + 2 * margin);
    cairo_surface_t *c = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    cairo_t *cr = cairo_create(c);
    cairo_set_source_surface(cr, shot, -x, -y);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_write_to_png(c, out);
    cairo_surface_destroy(c);
    g_print("wrote %s (%dx%d)\n", out, w, h);
}
