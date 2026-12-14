/* Drives the editor's real handlers with synthetic events and writes the result. */
#define main snip_real_main
#include "../src/main.c"
#undef main
#include "../src/editor.c"

static const char *in_png, *out_png;

static void ev_btn(Ed *ed, GdkEventType t, double x, double y, guint state)
{
    GdkEventButton e = {0};
    e.type = t; e.button = 1; e.x = x; e.y = y; e.state = state;
    if (t == GDK_BUTTON_PRESS) on_press(ed->area, &e, ed); else on_release(ed->area, &e, ed);
}
static void ev_move(Ed *ed, double x, double y, guint state)
{
    GdkEventMotion e = {0};
    e.type = GDK_MOTION_NOTIFY; e.x = x; e.y = y; e.state = state;
    on_motion(ed->area, &e, ed);
}
static void drag(Ed *ed, double x0, double y0, double x1, double y1, double wob, guint state)
{
    ev_btn(ed, GDK_BUTTON_PRESS, x0, y0, state);
    for (int i = 1; i <= 20; i++)
        ev_move(ed, x0 + (x1 - x0) * i / 20.0, y0 + (y1 - y0) * i / 20.0 + wob * sin(i / 20.0 * G_PI * 2), state);
    ev_btn(ed, GDK_BUTTON_RELEASE, x1, y1, state);
}
static void key(Ed *ed, guint kv)
{
    GdkEventKey e = {0};
    e.type = GDK_KEY_PRESS; e.keyval = kv; e.window = gtk_widget_get_window(ed->win);
    on_key(ed->win, &e, ed);
}
static gboolean run(gpointer w)
{
    Ed *ed = g_object_get_data(G_OBJECT(w), "snip-ed");
    double ox, oy;
    view_origin(ed, &ox, &oy);
    double z = ed->zoom;
#define X(ix) (ox + (ix) * z)
#define Y(iy) (oy + (iy) * z)
    g_print("zoom %.3f origin %.0f,%.0f\n", z, ox, oy);
    key(ed, 'p'); drag(ed, X(100), Y(700), X(600), Y(760), 40, 0);
    key(ed, 'h'); drag(ed, X(1060), Y(860), X(1600), Y(860), 0, 0);
    key(ed, 'a'); drag(ed, X(1400), Y(500), X(1180), Y(410), 0, 0);
    key(ed, 'r'); drag(ed, X(1500), Y(200), X(1800), Y(300), 0, 0);
    key(ed, 'o'); drag(ed, X(200), Y(150), X(500), Y(260), 0, GDK_SHIFT_MASK);
    key(ed, 'l'); drag(ed, X(700), Y(950), X(900), Y(1000), 0, GDK_SHIFT_MASK);
    key(ed, 'x'); drag(ed, X(1150), Y(780), X(1480), Y(1060), 0, 0);
    key(ed, 't'); ev_btn(ed, GDK_BUTTON_PRESS, X(150), Y(560), 0);
    on_im_commit(ed->im, "Hello Snip!", ed); key(ed, GDK_KEY_Return); on_im_commit(ed->im, "سلام 2nd line", ed);
    key(ed, GDK_KEY_BackSpace); key(ed, GDK_KEY_Escape);
    /* extra stroke, erase it, undo the erase, redo it */
    key(ed, 'p'); drag(ed, X(800), Y(100), X(1000), Y(120), 0, 0);
    int before = cur_state(ed)->objs->len;
    key(ed, 'e'); drag(ed, X(900), Y(80), X(900), Y(140), 0, 0);
    int after = cur_state(ed)->objs->len;
    act_undo(NULL, NULL, ed); int undone = cur_state(ed)->objs->len;
    act_redo(NULL, NULL, ed);
    g_print("objects: before erase %d, after %d, after undo %d, after redo %d\n", before, after, undone, (int)cur_state(ed)->objs->len);
    /* crop via handles: move the nw corner and the se corner */
    key(ed, 'c'); view_origin(ed, &ox, &oy); z = ed->zoom;
    drag(ed, X(0), Y(0), X(60), Y(40), 0, 0);
    drag(ed, X(ed->W), Y(ed->H), X(ed->W - 40), Y(ed->H - 20), 0, 0);
    key(ed, GDK_KEY_Return);
    GdkRectangle c = cur_state(ed)->crop;
    g_print("crop %d,%d %dx%d tool=%d history=%d\n", c.x, c.y, c.width, c.height, ed->tool, ed->hpos);
    cairo_surface_t *s = render_final(ed);
    GError *err = NULL;
    if (!snip_save_surface(s, out_png, &err)) g_print("save failed %s\n", err->message);
    snip_save_surface(s, g_build_filename(g_get_tmp_dir(), "snip-selftest.jpg", NULL), NULL);
    cairo_surface_destroy(s);
    /* also screenshot the editor window itself */
    g_print("done\n");
    if (g_getenv("HOLD")) { key(ed, 'p'); return G_SOURCE_REMOVE; }
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_REMOVE;
}
static void act(GApplication *a, gpointer d)
{
    GtkWidget *w = ensure_editor();
    GError *e = NULL;
    GdkPixbuf *pb = gdk_pixbuf_new_from_file(in_png, &e);
    cairo_surface_t *s = snip_surface_from_pixbuf(pb);
    snip_editor_set_image(w, s, NULL);
    gtk_window_present(GTK_WINDOW(w));
    g_timeout_add(800, run, w);
}
int main(int argc, char **argv)
{
    in_png = argv[1]; out_png = argv[2];
    app = gtk_application_new("org.cutefish.SnipTest", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(act), NULL);
    return g_application_run(G_APPLICATION(app), 1, argv);
}
