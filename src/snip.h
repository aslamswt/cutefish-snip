/* Cutefish Snip - screen snipping and annotation tool for Cutefish OS. */
#pragma once
#include <gtk/gtk.h>
#include <glib/gstdio.h>

#define SNIP_APP_ID "org.cutefish.Snip"

typedef enum {
    SNIP_RECT = 0,
    SNIP_WINDOW,
    SNIP_FREEFORM,
    SNIP_FULL,
    SNIP_N_MODES
} SnipMode;

typedef struct {
    gboolean auto_copy;     /* copy every snip (and later edits) to the clipboard */
    gboolean auto_save;     /* save every snip to save_dir */
    gboolean open_editor;   /* open the editor after a snip */
    SnipMode mode;          /* last used capture mode */
    int delay;              /* seconds */
    char *save_dir;
} SnipSettings;

/* main.c */
SnipSettings *snip_settings(void);
void snip_settings_save(void);
const char *snip_mode_name(SnipMode mode);
const char *snip_mode_icon(SnipMode mode);
void snip_app_new_snip(SnipMode mode, int delay);
void snip_copy_surface(cairo_surface_t *surface);
gboolean snip_save_surface(cairo_surface_t *surface, const char *path, GError **error);
char *snip_default_filename(void);
void snip_start_recording(void);

/* capture.c: grabs the screen, lets the user pick an area, calls done with the
 * result (NULL when cancelled). */
typedef void (*SnipDoneFunc)(cairo_surface_t *result, gpointer data);
void snip_capture_start(GtkApplication *app, SnipMode mode, SnipDoneFunc done, gpointer data);
gboolean snip_capture_active(void);

/* editor.c */
GtkWidget *snip_editor_new(GtkApplication *app);
void snip_editor_set_image(GtkWidget *editor, cairo_surface_t *image, const char *saved_path);
gboolean snip_editor_has_image(GtkWidget *editor);
/* Called before the editor is hidden for a new snip: saves edits into the
 * auto-saved file when there is one. */
void snip_editor_flush(GtkWidget *editor);

/* style.c */
void snip_style_init(void);
gboolean snip_style_is_dark(void);
void snip_style_set_dark(gboolean dark);
void snip_style_watch(GtkWidget *widget);   /* redraw on light/dark switch */
GtkWidget *snip_icon(const char *name, int px); /* icon that follows the text colour */
void snip_icon_set(GtkWidget *image, const char *name);

/* Utility */
cairo_surface_t *snip_surface_from_pixbuf(GdkPixbuf *pixbuf);
GdkPixbuf *snip_pixbuf_from_surface(cairo_surface_t *surface);
