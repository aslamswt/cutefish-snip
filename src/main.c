/* Cutefish Snip - application, command line, settings and snip flow. */
#include "snip.h"
#include <string.h>

static GtkApplication *app;
static GtkWidget *editor;
static SnipSettings settings;
static gboolean resident;
static gboolean editor_this_snip = TRUE;   /* FALSE for --no-editor */
static gboolean editor_was_visible;
static cairo_surface_t *last_snip;
static char *last_snip_path;

static const char *mode_ids[] = {"rect", "window", "freeform", "full"};

/* ---------- settings ---------- */

SnipSettings *snip_settings(void) { return &settings; }

static char *settings_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "cutefish-snip", "settings.ini", NULL);
}

static int mode_from_id(const char *id)
{
    for (int i = 0; id && i < SNIP_N_MODES; i++)
        if (g_ascii_strcasecmp(id, mode_ids[i]) == 0)
            return i;
    if (id && (!g_ascii_strcasecmp(id, "rectangle") || !g_ascii_strcasecmp(id, "region")))
        return SNIP_RECT;
    if (id && (!g_ascii_strcasecmp(id, "fullscreen") || !g_ascii_strcasecmp(id, "screen")))
        return SNIP_FULL;
    return -1;
}

static void settings_load(void)
{
    const char *pics = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    settings.auto_copy = TRUE;
    settings.auto_save = TRUE;
    settings.open_editor = TRUE;
    settings.mode = SNIP_RECT;
    settings.delay = 0;
    settings.save_dir = g_build_filename(pics ? pics : g_get_home_dir(), "Screenshots", NULL);

    g_autofree char *path = settings_path();
    g_autoptr(GKeyFile) kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL))
        return;
    GError *e = NULL;
    gboolean b;
#define LOADB(key, field) \
    b = g_key_file_get_boolean(kf, "Snip", key, &e); \
    if (!e) settings.field = b; else g_clear_error(&e);
    LOADB("AutoCopy", auto_copy);
    LOADB("AutoSave", auto_save);
    LOADB("OpenEditor", open_editor);
    g_autofree char *m = g_key_file_get_string(kf, "Snip", "Mode", NULL);
    if (mode_from_id(m) >= 0) settings.mode = mode_from_id(m);
    int d = g_key_file_get_integer(kf, "Snip", "Delay", &e);
    if (!e) settings.delay = CLAMP(d, 0, 60); else g_clear_error(&e);
    char *dir = g_key_file_get_string(kf, "Snip", "SaveDir", NULL);
    if (dir && *dir) { g_free(settings.save_dir); settings.save_dir = dir; } else g_free(dir);
}

void snip_settings_save(void)
{
    g_autofree char *path = settings_path();
    g_autofree char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    g_autoptr(GKeyFile) kf = g_key_file_new();
    g_key_file_set_boolean(kf, "Snip", "AutoCopy", settings.auto_copy);
    g_key_file_set_boolean(kf, "Snip", "AutoSave", settings.auto_save);
    g_key_file_set_boolean(kf, "Snip", "OpenEditor", settings.open_editor);
    g_key_file_set_string(kf, "Snip", "Mode", mode_ids[settings.mode]);
    g_key_file_set_integer(kf, "Snip", "Delay", settings.delay);
    g_key_file_set_string(kf, "Snip", "SaveDir", settings.save_dir);
    g_key_file_save_to_file(kf, path, NULL);
}

const char *snip_mode_name(SnipMode mode)
{
    static const char *names[] = {"Rectangle", "Window", "Freeform", "Full screen"};
    return names[mode];
}

const char *snip_mode_icon(SnipMode mode)
{
    static const char *icons[] = {"snip-mode-rect-symbolic", "snip-mode-window-symbolic",
                                  "snip-mode-freeform-symbolic", "snip-mode-full-symbolic"};
    return icons[mode];
}

/* ---------- image helpers ---------- */

GdkPixbuf *snip_pixbuf_from_surface(cairo_surface_t *s)
{
    return gdk_pixbuf_get_from_surface(s, 0, 0, cairo_image_surface_get_width(s),
                                       cairo_image_surface_get_height(s));
}

cairo_surface_t *snip_surface_from_pixbuf(GdkPixbuf *pb)
{
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    cairo_t *cr = cairo_create(s);
    gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_paint(cr);
    cairo_destroy(cr);
    return s;
}

void snip_copy_surface(cairo_surface_t *surface)
{
    if (!surface) return;
    g_autoptr(GdkPixbuf) pb = snip_pixbuf_from_surface(surface);
    GtkClipboard *cb = gtk_clipboard_get_for_display(gdk_display_get_default(), GDK_SELECTION_CLIPBOARD);
    gtk_clipboard_set_image(cb, pb);
    gtk_clipboard_store(cb);
}

gboolean snip_save_surface(cairo_surface_t *surface, const char *path, GError **error)
{
    g_autofree char *lower = g_ascii_strdown(path, -1);
    const char *type = "png";
    if (g_str_has_suffix(lower, ".jpg") || g_str_has_suffix(lower, ".jpeg")) type = "jpeg";
    else if (g_str_has_suffix(lower, ".bmp")) type = "bmp";
    else if (g_str_has_suffix(lower, ".tif") || g_str_has_suffix(lower, ".tiff")) type = "tiff";

    g_autofree char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);

    if (strcmp(type, "png") == 0 || strcmp(type, "tiff") == 0) {
        g_autoptr(GdkPixbuf) pb = snip_pixbuf_from_surface(surface);
        return gdk_pixbuf_save(pb, path, type, error, NULL);
    }
    /* Formats without alpha: flatten onto white. */
    int w = cairo_image_surface_get_width(surface), h = cairo_image_surface_get_height(surface);
    cairo_surface_t *flat = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    cairo_t *cr = cairo_create(flat);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    cairo_set_source_surface(cr, surface, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    g_autoptr(GdkPixbuf) pb = gdk_pixbuf_get_from_surface(flat, 0, 0, w, h);
    cairo_surface_destroy(flat);
    if (strcmp(type, "jpeg") == 0)
        return gdk_pixbuf_save(pb, path, type, error, "quality", "92", NULL);
    return gdk_pixbuf_save(pb, path, type, error, NULL);
}

char *snip_default_filename(void)
{
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    g_autofree char *stamp = g_date_time_format(now, "%Y-%m-%d %H-%M-%S");
    return g_strdup_printf("Screenshot %s.png", stamp);
}

static char *unique_path(const char *dir, const char *name)
{
    char *path = g_build_filename(dir, name, NULL);
    for (int i = 2; g_file_test(path, G_FILE_TEST_EXISTS) && i < 1000; i++) {
        g_free(path);
        g_autofree char *base = g_strndup(name, strlen(name) - 4);
        g_autofree char *n = g_strdup_printf("%s (%d).png", base, i);
        path = g_build_filename(dir, n, NULL);
    }
    return path;
}

/* ---------- editor ---------- */

static GtkWidget *ensure_editor(void)
{
    if (!editor) {
        editor = snip_editor_new(app);
        g_object_add_weak_pointer(G_OBJECT(editor), (gpointer *)&editor);
    }
    return editor;
}

static void show_editor(cairo_surface_t *img, const char *path)
{
    GtkWidget *ed = ensure_editor();
    if (img) snip_editor_set_image(ed, img, path);
    gtk_window_present(GTK_WINDOW(ed));
}

/* ---------- snip flow ---------- */

static void notify_snip(const char *path)
{
    g_autoptr(GNotification) n = g_notification_new("Snip copied to clipboard");
    g_autofree char *body = path ? g_strdup_printf("Saved to %s", path)
                                 : g_strdup("Select Edit to annotate it.");
    g_notification_set_body(n, body);
    g_notification_set_default_action(n, "app.edit-last");
    g_notification_add_button(n, "Edit", "app.edit-last");
    g_application_send_notification(G_APPLICATION(app), "snip", n);
}

static void on_snip_done(cairo_surface_t *result, gpointer data)
{
    (void)data;
    gboolean use_editor = editor_this_snip;
    editor_this_snip = TRUE;

    if (!result) {
        if (editor && editor_was_visible)
            gtk_window_present(GTK_WINDOW(editor));
        return;
    }
    g_clear_pointer(&last_snip, cairo_surface_destroy);
    last_snip = cairo_surface_reference(result);
    g_clear_pointer(&last_snip_path, g_free);

    if (settings.auto_copy)
        snip_copy_surface(result);
    if (settings.auto_save) {
        g_autofree char *name = snip_default_filename();
        char *path = unique_path(settings.save_dir, name);
        GError *err = NULL;
        if (snip_save_surface(result, path, &err)) last_snip_path = path;
        else { g_warning("auto-save failed: %s", err->message); g_error_free(err); g_free(path); }
    }

    if (use_editor && settings.open_editor)
        show_editor(result, last_snip_path);
    else
        notify_snip(last_snip_path);
}

static gboolean start_capture_cb(gpointer data)
{
    snip_capture_start(app, GPOINTER_TO_INT(data), on_snip_done, NULL);
    return G_SOURCE_REMOVE;
}

void snip_app_new_snip(SnipMode mode, int delay)
{
    if (snip_capture_active()) return;
    if (!resident) {
        /* Stay running in the background so the clipboard keeps the snip and
         * the next Super+Shift+S opens instantly. */
        g_application_hold(G_APPLICATION(app));
        resident = TRUE;
    }
    int wait = 120;
    editor_was_visible = editor && gtk_widget_get_visible(editor);
    if (editor_was_visible) {
        snip_editor_flush(editor);
        gtk_widget_hide(editor);
        wait = 400; /* let the compositor finish the hide animation */
    }
    g_timeout_add(wait + delay * 1000, start_capture_cb, GINT_TO_POINTER(mode));
}

static gboolean record_cb(gpointer data)
{
    (void)data;
    GDBusConnection *bus = g_application_get_dbus_connection(G_APPLICATION(app));
    if (bus)
        g_dbus_connection_call(bus, "org.cutefish.Screenshot", "/Screenshot", "org.cutefish.Screenshot",
                               "startCaptureMode", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, -1,
                               NULL, NULL, NULL);
    return G_SOURCE_REMOVE;
}

void snip_start_recording(void)
{
    int wait = 0;
    if (editor && gtk_widget_get_visible(editor)) {
        snip_editor_flush(editor);
        gtk_widget_hide(editor);
        wait = 400;
    }
    g_timeout_add(wait, record_cb, NULL);
}

/* ---------- actions ---------- */

static void act_new_snip(GSimpleAction *a, GVariant *p, gpointer d)
{
    (void)a; (void)p; (void)d;
    snip_app_new_snip(settings.mode, settings.delay);
}

static void act_snip_mode_now(GSimpleAction *a, GVariant *p, gpointer d)
{
    (void)a; (void)d;
    SnipMode m = mode_from_id(g_variant_get_string(p, NULL));
    if ((int)m < 0) return;
    settings.mode = m;
    snip_settings_save();
    GAction *ma = g_action_map_lookup_action(G_ACTION_MAP(app), "mode");
    g_simple_action_set_state(G_SIMPLE_ACTION(ma), g_variant_new_string(mode_ids[m]));
    snip_app_new_snip(m, settings.delay);
}

static void act_mode(GSimpleAction *a, GVariant *p, gpointer d)
{
    (void)d;
    SnipMode m = mode_from_id(g_variant_get_string(p, NULL));
    if ((int)m < 0) return;
    settings.mode = m;
    g_simple_action_set_state(a, p);
    snip_settings_save();
}

static void act_delay(GSimpleAction *a, GVariant *p, gpointer d)
{
    (void)d;
    settings.delay = atoi(g_variant_get_string(p, NULL));
    g_simple_action_set_state(a, p);
    snip_settings_save();
}

static void act_toggle(GSimpleAction *a, GVariant *p, gpointer d)
{
    (void)p;
    gboolean *field = d;
    *field = !*field;
    g_simple_action_set_state(a, g_variant_new_boolean(*field));
    snip_settings_save();
}

static void act_record(GSimpleAction *a, GVariant *p, gpointer d)
{
    (void)a; (void)p; (void)d;
    snip_start_recording();
}

static void act_edit_last(GSimpleAction *a, GVariant *p, gpointer d)
{
    (void)a; (void)p; (void)d;
    show_editor(last_snip, last_snip_path);
}

static void act_open_folder(GSimpleAction *a, GVariant *p, gpointer d)
{
    (void)a; (void)p; (void)d;
    g_mkdir_with_parents(settings.save_dir, 0755);
    g_autofree char *uri = g_filename_to_uri(settings.save_dir, NULL, NULL);
    if (uri) g_app_info_launch_default_for_uri(uri, NULL, NULL);
}

static void act_quit(GSimpleAction *a, GVariant *p, gpointer d)
{
    (void)a; (void)p; (void)d;
    if (editor) snip_editor_flush(editor);
    g_application_quit(G_APPLICATION(app));
}

static void setup_actions(void)
{
    char delay_buf[8];
    g_snprintf(delay_buf, sizeof delay_buf, "%d", settings.delay);
    GActionEntry entries[] = {
        {"new-snip", act_new_snip, NULL, NULL, NULL, {0}},
        {"snip-now", act_snip_mode_now, "s", NULL, NULL, {0}},
        {"mode", act_mode, "s", "'rect'", NULL, {0}},
        {"delay", act_delay, "s", "'0'", NULL, {0}},
        {"record", act_record, NULL, NULL, NULL, {0}},
        {"edit-last", act_edit_last, NULL, NULL, NULL, {0}},
        {"open-folder", act_open_folder, NULL, NULL, NULL, {0}},
        {"quit", act_quit, NULL, NULL, NULL, {0}},
    };
    g_action_map_add_action_entries(G_ACTION_MAP(app), entries, G_N_ELEMENTS(entries), NULL);
    g_simple_action_set_state(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(app), "mode")),
                              g_variant_new_string(mode_ids[settings.mode]));
    g_simple_action_set_state(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(app), "delay")),
                              g_variant_new_string(delay_buf));

    struct { const char *name; gboolean *field; } toggles[] = {
        {"auto-copy", &settings.auto_copy},
        {"auto-save", &settings.auto_save},
        {"open-editor", &settings.open_editor},
    };
    for (guint i = 0; i < G_N_ELEMENTS(toggles); i++) {
        GSimpleAction *a = g_simple_action_new_stateful(toggles[i].name, NULL,
                                                        g_variant_new_boolean(*toggles[i].field));
        g_signal_connect(a, "activate", G_CALLBACK(act_toggle), toggles[i].field);
        g_action_map_add_action(G_ACTION_MAP(app), G_ACTION(a));
        g_object_unref(a);
    }

    const char *new_accels[] = {"<Control>n", NULL};
    gtk_application_set_accels_for_action(app, "app.new-snip", new_accels);
    const char *rec_accels[] = {"<Control>r", NULL};
    gtk_application_set_accels_for_action(app, "app.record", rec_accels);
}

/* ---------- startup / command line ---------- */

static void on_startup(GApplication *a, gpointer d)
{
    (void)a; (void)d;
    settings_load();
    setup_actions();

    GtkIconTheme *theme = gtk_icon_theme_get_default();
    g_autofree char *user_icons = g_build_filename(g_get_user_data_dir(), "cutefish-snip", "icons", NULL);
    gtk_icon_theme_append_search_path(theme, user_icons);
#ifdef SNIP_SOURCE_ICONS
    gtk_icon_theme_append_search_path(theme, SNIP_SOURCE_ICONS);
#endif
    snip_style_init();
    gtk_window_set_default_icon_name("cutefish-snip");
}

static void on_activate(GApplication *a, gpointer d)
{
    (void)a; (void)d;
    show_editor(NULL, NULL);
}

static gboolean open_file(const char *path)
{
    GError *err = NULL;
    g_autoptr(GdkPixbuf) pb = gdk_pixbuf_new_from_file(path, &err);
    if (!pb) {
        g_printerr("cutefish-snip: %s\n", err->message);
        g_error_free(err);
        return FALSE;
    }
    cairo_surface_t *s = snip_surface_from_pixbuf(pb);
    show_editor(s, NULL);
    cairo_surface_destroy(s);
    return TRUE;
}

static int on_command_line(GApplication *a, GApplicationCommandLine *cl, gpointer d)
{
    (void)a; (void)d;
    GVariantDict *opts = g_application_command_line_get_options_dict(cl);

    if (g_variant_dict_contains(opts, "quit")) {
        act_quit(NULL, NULL, NULL);
        return 0;
    }
    if (g_variant_dict_contains(opts, "record")) {
        snip_start_recording();
        return 0;
    }

    g_autofree char *mode_str = NULL;
    int delay = -1;
    g_variant_dict_lookup(opts, "mode", "s", &mode_str);
    g_variant_dict_lookup(opts, "delay", "i", &delay);
    gboolean snip = g_variant_dict_contains(opts, "snip") || mode_str || delay >= 0 ||
                    g_variant_dict_contains(opts, "no-editor");

    g_autofree const char **files = NULL;
    g_variant_dict_lookup(opts, G_OPTION_REMAINING, "^a&ay", &files);

    if (files && files[0]) {
        for (int i = 0; files[i]; i++) {
            g_autoptr(GFile) f = g_application_command_line_create_file_for_arg(cl, files[i]);
            g_autofree char *p = g_file_get_path(f);
            if (!p || !open_file(p))
                g_application_command_line_printerr(cl, "Could not open %s\n", files[i]);
        }
        return 0;
    }

    if (snip) {
        SnipMode mode = settings.mode;
        if (mode_str) {
            mode = mode_from_id(mode_str);
            if ((int)mode < 0) {
                g_application_command_line_printerr(cl, "Unknown mode '%s' (use rect, window, freeform or full)\n", mode_str);
                return 1;
            }
        }
        editor_this_snip = !g_variant_dict_contains(opts, "no-editor");
        snip_app_new_snip(mode, delay >= 0 ? CLAMP(delay, 0, 60) : 0);
        return 0;
    }

    g_application_activate(G_APPLICATION(app));
    return 0;
}

int main(int argc, char **argv)
{
    /* Wayland is the native session; the compositor places our fullscreen overlay. */
    /* SNIP_DEV=1 runs a separate instance, so a development build can be tried
     * next to the installed one. */
    app = gtk_application_new(g_getenv("SNIP_DEV") ? SNIP_APP_ID "Dev" : SNIP_APP_ID,
                              G_APPLICATION_HANDLES_COMMAND_LINE);
    GOptionEntry options[] = {
        {"snip", 's', 0, G_OPTION_ARG_NONE, NULL, "Start a new snip right away", NULL},
        {"mode", 'm', 0, G_OPTION_ARG_STRING, NULL, "Snip mode: rect, window, freeform or full", "MODE"},
        {"delay", 'd', 0, G_OPTION_ARG_INT, NULL, "Wait SECONDS before snipping", "SECONDS"},
        {"no-editor", 'n', 0, G_OPTION_ARG_NONE, NULL, "Copy/save the snip without opening the editor", NULL},
        {"record", 'r', 0, G_OPTION_ARG_NONE, NULL, "Start the system screen recorder", NULL},
        {"quit", 'q', 0, G_OPTION_ARG_NONE, NULL, "Quit the running instance", NULL},
        {G_OPTION_REMAINING, 0, 0, G_OPTION_ARG_FILENAME_ARRAY, NULL, "Images to open in the editor", "[FILE...]"},
        {NULL, 0, 0, 0, NULL, NULL, NULL},
    };
    g_application_add_main_option_entries(G_APPLICATION(app), options);
    g_application_set_option_context_summary(G_APPLICATION(app),
        "Snip any part of the screen, then crop, draw, highlight, add text or redact it.");
    g_signal_connect(app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(app, "command-line", G_CALLBACK(on_command_line), NULL);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
