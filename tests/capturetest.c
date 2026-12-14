#include <execinfo.h>
#define main snip_real_main
#include "../src/main.c"
#undef main
#include "../src/capture.c"
static int step;
static void done_cb(cairo_surface_t *r, gpointer d)
{
    if (r) g_print("step %d: %s -> %dx%d\n", step, (char *)d, cairo_image_surface_get_width(r), cairo_image_surface_get_height(r));
    else g_print("step %d: %s -> cancelled\n", step, (char *)d);
    if (r && step == 1) { g_autofree char *f = g_build_filename(g_get_tmp_dir(), "snip-freeform.png", NULL); cairo_surface_write_to_png(r, f); }
}
static void btn(Output *o, GdkEventType t, double x, double y, int b)
{ GdkEventButton e = {0}; e.type = t; e.button = b; e.x = x; e.y = y; if (t == GDK_BUTTON_PRESS) on_press(o->area, &e, o); else on_release(o->area, &e, o); }
static void mv(Output *o, double x, double y) { GdkEventMotion e = {0}; e.x = x; e.y = y; on_motion(o->area, &e, o); }
static gboolean next(gpointer d)
{
    Output *o = C.outputs ? g_ptr_array_index(C.outputs, 0) : NULL;
    switch (step) {
    case 0: btn(o, GDK_BUTTON_PRESS, 100, 100, 1); mv(o, 300, 200); mv(o, 500, 400); btn(o, GDK_BUTTON_RELEASE, 500, 400, 1); break;
    case 1: btn(o, GDK_BUTTON_PRESS, 400, 300, 1);
            for (int i = 0; i <= 36; i++) mv(o, 600 + 200 * cos(i * G_PI / 18), 400 + 120 * sin(i * G_PI / 18));
            btn(o, GDK_BUTTON_RELEASE, 600, 400, 1); break;
    case 2: mv(o, 700, 500); btn(o, GDK_BUTTON_PRESS, 700, 500, 1); break;
    case 3: { GtkToggleButton *full = NULL;
              for (GSList *l = C.mode_buttons; l; l = l->next) if (GPOINTER_TO_INT(g_object_get_data(l->data, "mode")) == SNIP_FULL) full = l->data;
              gtk_toggle_button_set_active(full, TRUE); break; }
    case 4: { if (!o) { snip_capture_start(app, SNIP_RECT, done_cb, "escape"); return G_SOURCE_CONTINUE; }
              GdkEventKey k = {0}; k.keyval = GDK_KEY_Escape; on_key(o->win, &k, o); break; }
    default: g_application_quit(G_APPLICATION(app)); return G_SOURCE_REMOVE;
    }
    step++;
    static const char *names[] = {"rect 400x300", "freeform 400x240 ellipse", "window under 700,500", "full via toolbar", "escape"};
    if (step <= 3) { SnipMode m[] = {SNIP_RECT, SNIP_FREEFORM, SNIP_WINDOW, SNIP_RECT, SNIP_RECT};
        snip_capture_start(app, m[step], done_cb, (gpointer)names[step]); }
    return G_SOURCE_CONTINUE;
}
static void act(GApplication *a, gpointer d)
{
    g_application_hold(a);
    snip_capture_start(app, SNIP_RECT, done_cb, "rect 400x300");
    g_timeout_add(1200, next, NULL);
}
static void logh(const char *d, GLogLevelFlags l, const char *m, gpointer u)
{ fprintf(stderr, "LOG %s\n", m); void *b[30]; int n = backtrace(b, 30); backtrace_symbols_fd(b, n, 2); }
int main(int argc, char **argv)
{
    g_log_set_handler("Gdk", G_LOG_LEVEL_CRITICAL, logh, NULL);
    app = gtk_application_new("org.cutefish.SnipCapTest", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(act), NULL);
    return g_application_run(G_APPLICATION(app), 1, argv);
}
