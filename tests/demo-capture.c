/* README screenshot of the capture overlay over a fictional sample window.
 * Usage: demo-capture OUTDIR */
#define main snip_real_main
#include "../src/main.c"
#undef main
#include "../src/capture.c"
#include "demo-common.h"

static const char *outdir;
static int step;
static cairo_surface_t *sample;

static gboolean sample_draw(GtkWidget *w, cairo_t *cr, gpointer d)
{
    double sc = MIN(gtk_widget_get_allocated_width(w) / (double)SAMPLE_W, gtk_widget_get_allocated_height(w) / (double)SAMPLE_H);
    cairo_scale(cr, sc, sc);
    cairo_set_source_surface(cr, sample, 0, 0);
    cairo_paint(cr);
    return TRUE;
}

static void done_cb(cairo_surface_t *r, gpointer d) { }

static gboolean next(gpointer d)
{
    Output *o = C.outputs ? g_ptr_array_index(C.outputs, 0) : NULL;
    GdkEventButton e = {0};
    GdkEventMotion m = {0};
    switch (step++) {
    case 0: {
        /* only start when our demo windows are on top of everything else */
        if (foreign_on_top("Northwind Analytics")) {
            g_print("another window is on top; raising demo windows\n");
            for (GList *l = gtk_window_list_toplevels(); l; l = l->next) gtk_window_present(l->data);
            step--;
            return G_SOURCE_CONTINUE;
        }
        snip_settings()->mode = SNIP_RECT;
        snip_capture_start(app, SNIP_RECT, done_cb, NULL);
        break;
    }
    case 1: /* start a selection over the chart, keep the button held */
        e.type = GDK_BUTTON_PRESS; e.button = 1; e.x = 640; e.y = 420;
        on_press(o->area, &e, o);
        for (int i = 1; i <= 10; i++) { m.x = 640 + 52 * i; m.y = 420 + 34 * i; on_motion(o->area, &m, o); }
        /* ignore the real pointer from here on, so the scripted selection stays */
        for (guint k = 0; k < C.outputs->len; k++) {
            Output *oo = g_ptr_array_index(C.outputs, k);
            g_signal_handlers_block_matched(oo->area, G_SIGNAL_MATCH_FUNC, 0, 0, NULL, on_motion, NULL);
            g_signal_handlers_block_matched(oo->area, G_SIGNAL_MATCH_FUNC, 0, 0, NULL, on_release, NULL);
        }
        return G_SOURCE_CONTINUE;
    case 2: return G_SOURCE_CONTINUE;   /* let the shell's capture notice fade */
    case 3: {
        if (foreign_on_top("Northwind Analytics")) {
            g_printerr("another window covered the demo; no screenshot written\n");
            finish(NULL); step = 99; return G_SOURCE_CONTINUE;
        }
        cairo_surface_t *s = grab_screen();
        /* keep the window and the mode bar; cover the real panels */
        clean_screen(s, (GdkRectangle){0, 0, 1, 1}, 0.38);
        {   cairo_surface_t *again = grab_screen();      /* restore what we must keep */
            cairo_t *cr = cairo_create(s);
            cairo_set_source_surface(cr, again, 0, 0);
            cairo_rectangle(cr, 0, 34, 1090, 735);                  /* sample window */
            cairo_rectangle(cr, 630, 410, 540, 390);                /* selection + size pill */
            cairo_rectangle(cr, 830, 48, 260, 40);                  /* hint pill */
            cairo_rectangle(cr, 700, 960, 520, 61);                 /* mode bar */
            cairo_fill(cr); cairo_destroy(cr); cairo_surface_destroy(again); }
        g_autofree char *out = g_build_filename(outdir, "capture.png", NULL);
        save_crop(s, (GdkRectangle){0, 0, 1920, 1080}, 0, out);
        cairo_surface_destroy(s);
        finish(NULL);
        break;
    }
    default:
        g_application_quit(G_APPLICATION(app));
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void act(GApplication *a, gpointer d)
{
    g_application_hold(a);
    make_backdrop(app);
    sample = make_sample();
    GtkWidget *w = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWidget *hb = gtk_header_bar_new();
    gtk_header_bar_set_title(GTK_HEADER_BAR(hb), "Northwind Analytics");
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hb), TRUE);
    gtk_window_set_titlebar(GTK_WINDOW(w), hb);
    gtk_window_set_default_size(GTK_WINDOW(w), 1080, 684);
    GtkWidget *da = gtk_drawing_area_new();
    g_signal_connect(da, "draw", G_CALLBACK(sample_draw), NULL);
    gtk_container_add(GTK_CONTAINER(w), da);
    gtk_widget_show_all(w);
    g_timeout_add(3500, next, NULL);
}

int main(int argc, char **argv)
{
    outdir = argc > 1 ? argv[1] : ".";
    app = gtk_application_new("org.cutefish.SnipDemo2", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(act), NULL);
    return g_application_run(G_APPLICATION(app), 1, argv);
}
