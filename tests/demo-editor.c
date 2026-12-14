/* Renders README screenshots of the editor on a neutral wallpaper with a
 * fictional sample image. Usage: demo-editor OUTDIR */
#define main snip_real_main
#include "../src/main.c"
#undef main
#include "../src/editor.c"
#include "demo-common.h"

static const char *outdir;
static GtkWidget *backdrop, *ed_win;
static int step;

static void ev_btn(Ed *ed, GdkEventType t, double x, double y, guint state)
{
    GdkEventButton e = {0};
    e.type = t; e.button = 1; e.x = x; e.y = y; e.state = state;
    if (t == GDK_BUTTON_PRESS) on_press(ed->area, &e, ed); else on_release(ed->area, &e, ed);
}
static void ev_move(Ed *ed, double x, double y)
{
    GdkEventMotion e = {0};
    e.x = x; e.y = y;
    on_motion(ed->area, &e, ed);
}
static void drag(Ed *ed, double x0, double y0, double x1, double y1, guint st)
{
    ev_btn(ed, GDK_BUTTON_PRESS, x0, y0, st);
    for (int i = 1; i <= 24; i++) ev_move(ed, x0 + (x1 - x0) * i / 24.0, y0 + (y1 - y0) * i / 24.0);
    ev_btn(ed, GDK_BUTTON_RELEASE, x1, y1, st);
}
static void tool(Ed *ed, Tool t, const char *hex, double size)
{
    select_tool(ed, t);
    if (hex) { GdkRGBA c; gdk_rgba_parse(&c, hex); ed->color[t] = c; }
    if (size > 0) ed->size[t] = size;
    update_options(ed);
}

static void markup(Ed *ed)
{
    double ox, oy;
    view_origin(ed, &ox, &oy);
    double z = ed->zoom;
#define X(v) (ox + (v) * z)
#define Y(v) (oy + (v) * z)
    tool(ed, T_HIGHLIGHT, "#FFD800", 30);
    drag(ed, X(262), Y(152), X(392), Y(152), 0);
    tool(ed, T_PIXELATE, NULL, 10);
    drag(ed, X(926), Y(320), X(1100), Y(720), 0);
    tool(ed, T_RECT, "#E81123", 5);
    drag(ed, X(752), Y(326), X(826), Y(712), 0);
    tool(ed, T_ARROW, "#E81123", 5);
    drag(ed, X(640), Y(330), X(742), Y(372), 0);
    tool(ed, T_TEXT, "#E81123", 30);
    ev_btn(ed, GDK_BUTTON_PRESS, X(470), Y(330), 0);
    on_im_commit(ed->im, "Best month yet!", ed);
    text_commit(ed);
    tool(ed, T_ELLIPSE, "#0078D4", 4);
    drag(ed, X(538), Y(136), X(672), Y(196), 0);
    tool(ed, T_PEN, "#16C60C", 5);
    ev_btn(ed, GDK_BUTTON_PRESS, X(856), Y(160), 0);
    for (int i = 0; i <= 30; i++) ev_move(ed, X(856 + i * 3.2), Y(186 + 6 * sin(i / 3.0)));
    ev_btn(ed, GDK_BUTTON_RELEASE, X(952), Y(186), 0);
    select_tool(ed, T_PEN);
}

static void shot(const char *name)
{
    GdkRectangle r;
    cairo_surface_t *s = grab_screen();
    g_autofree char *out = g_build_filename(outdir, name, NULL);
    if (window_bounds("Snip", &r)) { clean_screen(s, r, 0); save_crop(s, r, 56, out); }
    else g_print("window not found for %s\n", name);
    cairo_surface_destroy(s);
}

static gboolean next(gpointer d)
{
    Ed *ed = g_object_get_data(G_OBJECT(ed_win), "snip-ed");
    switch (step++) {
    case 0: shot("start-page.png"); {
                cairo_surface_t *s = make_sample();
                snip_editor_set_image(ed_win, s, NULL);
                cairo_surface_destroy(s);
            } break;
    case 1: markup(ed); break;
    case 2: shot("editor-light.png"); snip_style_set_dark(TRUE); gtk_widget_queue_draw(ed_win); break;
    case 3: shot("editor-dark.png"); snip_style_set_dark(FALSE);
            { cairo_surface_t *r = render_final(ed);
              g_autofree char *out = g_build_filename(outdir, "result.png", NULL);
              cairo_surface_write_to_png(r, out); cairo_surface_destroy(r); g_print("wrote %s\n", out); }
            /* crop tool view */
            select_tool(ed, T_CROP);
            ed->crop_tmp = (GdkRectangle){230, 70, 960, 670};
            update_status(ed);
            gtk_widget_queue_draw(ed->area);
            break;
    case 4: shot("crop.png"); crop_cancel(ed); break;
    default:
        ed->saved_pos = ed->hpos;   /* no save prompt */
        g_application_quit(G_APPLICATION(app));
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void act(GApplication *a, gpointer d)
{
    snip_style_set_dark(FALSE);
    backdrop = make_backdrop(app);
    ed_win = ensure_editor();
    gtk_window_set_default_size(GTK_WINDOW(ed_win), 1120, 720);
    gtk_window_present(GTK_WINDOW(ed_win));
    g_timeout_add(2600, next, NULL);
}

int main(int argc, char **argv)
{
    outdir = argc > 1 ? argv[1] : ".";
    app = gtk_application_new("org.cutefish.SnipDemo", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(act), NULL);
    return g_application_run(G_APPLICATION(app), 1, argv);
}
