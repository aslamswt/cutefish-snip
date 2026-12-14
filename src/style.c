/* Cutefish Snip - macOS-style look: unified toolbar with capsule groups,
 * traffic-light window buttons, floating glass palettes, light and dark
 * appearance that follows the desktop (org.freedesktop.appearance). */
#include "snip.h"

static GtkCssProvider *provider;
static gboolean dark;
static GSList *listeners;

static const char *light_colors =
    "@define-color snip_canvas #ececf0;"
    "@define-color snip_bar #f6f6f8;"
    "@define-color snip_glass rgba(255,255,255,0.86);"
    "@define-color snip_border rgba(0,0,0,0.09);"
    "@define-color snip_fg #1d1d1f;"
    "@define-color snip_secondary #6e6e73;"
    "@define-color snip_accent #007aff;"
    "@define-color snip_capsule rgba(0,0,0,0.05);"
    "@define-color snip_chip #ffffff;"
    "@define-color snip_chip_shadow rgba(0,0,0,0.10);"
    "@define-color snip_hover rgba(0,0,0,0.07);"
    "@define-color snip_press rgba(0,0,0,0.12);"
    "@define-color snip_tile_hover #ffffff;"
    "@define-color snip_light_off #d4d4d8;";

static const char *dark_colors =
    "@define-color snip_canvas #161618;"
    "@define-color snip_bar #2a2a2d;"
    "@define-color snip_glass rgba(48,48,52,0.88);"
    "@define-color snip_border rgba(255,255,255,0.10);"
    "@define-color snip_fg #f5f5f7;"
    "@define-color snip_secondary #98989d;"
    "@define-color snip_accent #0a84ff;"
    "@define-color snip_capsule rgba(255,255,255,0.07);"
    "@define-color snip_chip rgba(255,255,255,0.08);"
    "@define-color snip_chip_shadow rgba(0,0,0,0.35);"
    "@define-color snip_hover rgba(255,255,255,0.10);"
    "@define-color snip_press rgba(255,255,255,0.16);"
    "@define-color snip_tile_hover #3a3a3e;"
    "@define-color snip_light_off #4a4a4e;";

static const char *common_css =
    /* ---- editor window ---- */
    "window.snip-window { background: @snip_canvas; color: @snip_fg; font-family: 'Inter', sans-serif; }"
    "window.snip-window decoration { border-radius: 12px; box-shadow: 0 14px 44px rgba(0,0,0,0.30), 0 0 0 1px @snip_border; }"
    "window.snip-window.maximized decoration, window.snip-window.tiled decoration { border-radius: 0; }"
    "headerbar.snip-titlebar { background: @snip_bar; background-image: none; border: none;"
    "  border-bottom: 1px solid @snip_border; box-shadow: none; min-height: 52px; padding: 0 14px;"
    "  border-radius: 12px 12px 0 0; color: @snip_fg; }"
    "window.snip-window.maximized headerbar.snip-titlebar { border-radius: 0; }"
    "headerbar.snip-titlebar:backdrop { background: @snip_bar; }"

    /* traffic lights */
    "headerbar.snip-titlebar button.titlebutton { min-width: 13px; min-height: 13px; padding: 0; margin: 0 4px;"
    "  border-radius: 50%; border: none; background-image: none; color: transparent; -gtk-icon-shadow: none;"
    "  box-shadow: inset 0 0 0 1px rgba(0,0,0,0.14); }"
    "headerbar.snip-titlebar button.titlebutton image { margin: -2px; -gtk-icon-transform: scale(0.55); }"
    "headerbar.snip-titlebar box.left { margin-right: 6px; }"
    "headerbar.snip-titlebar button.titlebutton.close { background-color: #ff5f57; }"
    "headerbar.snip-titlebar button.titlebutton.minimize { background-color: #febc2e; }"
    "headerbar.snip-titlebar button.titlebutton.maximize { background-color: #28c840; }"
    "headerbar.snip-titlebar button.titlebutton:hover { color: rgba(0,0,0,0.6); }"
    "headerbar.snip-titlebar button.titlebutton:backdrop { background-color: @snip_light_off; box-shadow: none; }"
    "headerbar.snip-titlebar button.titlebutton:backdrop:hover { color: transparent; }"

    /* capsule button groups */
    ".snip-capsule { background: @snip_capsule; border-radius: 999px; padding: 3px; }"
    "headerbar.snip-titlebar .snip-capsule { background: @snip_chip; border: 1px solid @snip_border;"
    "  box-shadow: 0 1px 3px @snip_chip_shadow; }"
    ".snip-capsule button, button.snip-round { background: transparent; background-image: none; border: none;"
    "  box-shadow: none; border-radius: 999px; min-height: 28px; min-width: 28px; padding: 2px 8px;"
    "  color: @snip_fg; -gtk-icon-shadow: none; text-shadow: none; outline: none; transition: background 120ms ease; }"
    ".snip-capsule button:hover, button.snip-round:hover { background: @snip_hover; }"
    ".snip-capsule button:active, button.snip-round:active { background: @snip_press; }"
    ".snip-capsule button:checked { background: @snip_accent; color: #ffffff; box-shadow: 0 1px 3px alpha(@snip_accent, 0.45); }"
    ".snip-capsule button:disabled, button.snip-round:disabled { color: alpha(@snip_fg, 0.28); background: transparent; }"
    ".snip-capsule button label { font-weight: 500; }"
    ".snip-capsule separator { background: @snip_border; min-width: 1px; margin: 6px 3px; }"

    "button.snip-primary { background: @snip_accent; background-image: none; color: #ffffff; border: none;"
    "  border-radius: 999px; padding: 6px 18px; font-weight: 600; box-shadow: 0 1px 3px alpha(@snip_accent, 0.5);"
    "  text-shadow: none; -gtk-icon-shadow: none; }"
    "button.snip-primary:hover { background: shade(@snip_accent, 1.08); }"
    "button.snip-primary:active { background: shade(@snip_accent, 0.92); }"
    "button.snip-plain { background: @snip_capsule; background-image: none; border: none; box-shadow: none;"
    "  border-radius: 999px; padding: 5px 14px; color: @snip_fg; text-shadow: none; }"
    "button.snip-plain:hover { background: @snip_hover; }"

    /* canvas */
    "scrolledwindow.snip-canvas, scrolledwindow.snip-canvas viewport, .snip-canvas-bg { background: @snip_canvas; border: none; }"
    "scrolledwindow.snip-canvas undershoot, scrolledwindow.snip-canvas overshoot { background: none; }"

    /* floating glass palette and pills */
    ".snip-palette { background: @snip_glass; border-radius: 18px; padding: 7px 14px; border: 1px solid @snip_border;"
    "  box-shadow: 0 10px 30px rgba(0,0,0,0.16), 0 1px 3px rgba(0,0,0,0.10); color: @snip_fg; }"
    ".snip-palette separator { background: @snip_border; min-width: 1px; margin: 4px 2px; }"
    ".snip-pill { background: @snip_glass; border-radius: 999px; padding: 2px 6px; border: 1px solid @snip_border;"
    "  box-shadow: 0 6px 18px rgba(0,0,0,0.12); color: @snip_secondary; }"
    ".snip-pill label { font-size: 12px; font-feature-settings: 'tnum'; }"
    ".snip-pill.snip-dims { padding: 5px 12px; }"
    ".snip-pill button { min-height: 24px; min-width: 24px; padding: 0 4px; }"
    ".snip-toast { background: rgba(28,28,30,0.90); color: #ffffff; border-radius: 999px; padding: 8px 18px;"
    "  font-weight: 600; box-shadow: 0 8px 24px rgba(0,0,0,0.25); }"
    ".snip-hint { color: @snip_secondary; font-size: 12px; }"
    ".snip-palette label.snip-caption { color: @snip_secondary; font-size: 12px; }"

    /* swatches, slider, colour button, check */
    "button.snip-swatch { padding: 0; min-width: 24px; min-height: 24px; border: none; background: none;"
    "  background-image: none; box-shadow: none; border-radius: 999px; }"
    "button.snip-swatch:hover { background: @snip_hover; }"
    ".snip-palette scale { padding: 0 4px; }"
    ".snip-palette scale trough { min-height: 4px; border-radius: 999px; background: @snip_capsule; border: none; }"
    ".snip-palette scale highlight { background: @snip_accent; border-radius: 999px; border: none; }"
    ".snip-palette scale slider { min-width: 16px; min-height: 16px; margin: -7px; background: #ffffff; background-image: none;"
    "  border-radius: 50%; border: 1px solid rgba(0,0,0,0.12); box-shadow: 0 1px 4px rgba(0,0,0,0.28); }"
    ".snip-palette scale value { color: @snip_secondary; font-size: 12px; font-feature-settings: 'tnum'; min-width: 22px; }"
    ".snip-palette colorbutton button, .snip-palette button.color { border-radius: 999px; padding: 3px; min-width: 24px; min-height: 24px;"
    "  background: @snip_capsule; background-image: none; border: none; box-shadow: none; }"
    ".snip-palette colorswatch { border-radius: 999px; }"
    ".snip-palette checkbutton { color: @snip_fg; }"

    /* popovers */
    "popover { border-radius: 12px; padding: 4px; }"
    "popover modelbutton { border-radius: 7px; padding: 5px 10px; min-height: 22px; }"

    /* start page */
    ".snip-empty-title { font-size: 26px; font-weight: 700; color: @snip_fg; letter-spacing: -0.3px; }"
    ".snip-empty-sub { color: @snip_secondary; font-size: 14px; }"
    ".snip-kbd { background: @snip_glass; border: 1px solid @snip_border; border-radius: 6px; padding: 1px 7px;"
    "  font-weight: 600; font-size: 12px; color: @snip_fg; box-shadow: 0 1px 0 @snip_border; }"
    "button.snip-tile { background: @snip_glass; background-image: none; border: 1px solid @snip_border; border-radius: 16px;"
    "  padding: 16px 10px 12px 10px; min-width: 112px; box-shadow: 0 1px 3px rgba(0,0,0,0.06); color: @snip_fg;"
    "  text-shadow: none; -gtk-icon-shadow: none; transition: all 150ms ease; }"
    "button.snip-tile:hover { background: @snip_tile_hover; border-color: alpha(@snip_accent, 0.55);"
    "  box-shadow: 0 6px 18px rgba(0,0,0,0.10); }"
    "button.snip-tile label { font-size: 12px; font-weight: 500; }"
    "button.snip-tile image { color: @snip_accent; }"
    "button.snip-link { background: none; background-image: none; border: none; box-shadow: none; color: @snip_accent; }"
    "button.snip-link:hover { background: @snip_hover; border-radius: 999px; }"

    /* ---- capture overlay (always a dark HUD, like macOS) ---- */
    "window.snip-overlay { background: #000000; }"
    ".snip-hud { background: rgba(30,30,32,0.84); border-radius: 16px; padding: 6px;"
    "  border: 1px solid rgba(255,255,255,0.14); box-shadow: 0 12px 36px rgba(0,0,0,0.5); font-family: 'Inter', sans-serif; }"
    ".snip-hud button { color: #f5f5f7; background: transparent; background-image: none; border: none; box-shadow: none;"
    "  border-radius: 10px; padding: 6px 12px 4px 12px; -gtk-icon-shadow: none; text-shadow: none; outline: none;"
    "  transition: background 120ms ease; }"
    ".snip-hud button:hover { background: rgba(255,255,255,0.12); }"
    ".snip-hud button:checked { background: #0a84ff; }"
    ".snip-hud-brand { margin: 0 8px 0 2px; }"
    ".snip-hud-brand label { color: #ffffff; font-weight: 600; font-size: 13px; }"
    ".snip-hud button label { font-size: 11px; color: rgba(255,255,255,0.78); }"
    ".snip-hud button:checked label { color: #ffffff; font-weight: 600; }"
    ".snip-hud button.snip-hud-close { border-radius: 50%; min-width: 22px; min-height: 22px; padding: 4px; margin: 0 6px;"
    "  background: rgba(255,255,255,0.16); }"
    ".snip-hud button.snip-hud-close:hover { background: rgba(255,255,255,0.28); }"
    ".snip-hud separator { background: rgba(255,255,255,0.18); min-width: 1px; margin: 8px 6px; }"
    ".snip-hud-hint { background: rgba(30,30,32,0.78); color: #f5f5f7; border-radius: 999px; padding: 7px 16px;"
    "  font-family: 'Inter', sans-serif; font-size: 13px; font-weight: 500; box-shadow: 0 6px 20px rgba(0,0,0,0.4); }";

static void load(void)
{
    if (!provider) {
        provider = gtk_css_provider_new();
        gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(provider),
                                                  GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    g_autofree char *css = g_strconcat(dark ? dark_colors : light_colors, common_css, NULL);
    GError *err = NULL;
    if (!gtk_css_provider_load_from_data(provider, css, -1, &err)) {
        g_warning("css: %s", err->message);
        g_error_free(err);
    }
    g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", dark, NULL);
    for (GSList *l = listeners; l; l = l->next) gtk_widget_queue_draw(l->data);
}

static GVariant *unbox(GVariant *v)
{
    while (v && g_variant_is_of_type(v, G_VARIANT_TYPE_VARIANT)) {
        GVariant *inner = g_variant_get_variant(v);
        g_variant_unref(v);
        v = inner;
    }
    return v;
}

static void apply_scheme(GVariant *v)
{
    v = unbox(v);
    if (!v) return;
    gboolean d = g_variant_is_of_type(v, G_VARIANT_TYPE_UINT32) && g_variant_get_uint32(v) == 1;
    g_variant_unref(v);
    if (d != dark || !provider) { dark = d; load(); }
}

static void on_setting_changed(GDBusConnection *c, const char *sender, const char *path, const char *iface,
                               const char *signal, GVariant *params, gpointer data)
{
    const char *ns, *key;
    GVariant *val;
    g_variant_get(params, "(&s&sv)", &ns, &key, &val);
    if (g_strcmp0(ns, "org.freedesktop.appearance") == 0 && g_strcmp0(key, "color-scheme") == 0)
        apply_scheme(val);
    else
        g_variant_unref(val);
}

void snip_style_init(void)
{
    if (provider) return;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (bus) {
        GVariant *r = g_dbus_connection_call_sync(bus, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
            "org.freedesktop.portal.Settings", "ReadOne", g_variant_new("(ss)", "org.freedesktop.appearance", "color-scheme"),
            NULL, G_DBUS_CALL_FLAGS_NONE, 800, NULL, NULL);
        if (r) {
            GVariant *v = g_variant_get_child_value(r, 0);
            g_variant_unref(r);
            v = unbox(v);
            dark = v && g_variant_is_of_type(v, G_VARIANT_TYPE_UINT32) && g_variant_get_uint32(v) == 1;
            if (v) g_variant_unref(v);
        }
        g_dbus_connection_signal_subscribe(bus, "org.freedesktop.portal.Desktop", "org.freedesktop.portal.Settings",
            "SettingChanged", "/org/freedesktop/portal/desktop", NULL, G_DBUS_SIGNAL_FLAGS_NONE,
            on_setting_changed, NULL, NULL);
    }
    const char *force = g_getenv("SNIP_APPEARANCE");
    if (force) dark = g_ascii_strcasecmp(force, "dark") == 0;
    load();
}

gboolean snip_style_is_dark(void) { return dark; }

static void unwatch(GtkWidget *w, gpointer d)
{
    (void)d;
    listeners = g_slist_remove(listeners, w);
}

void snip_style_watch(GtkWidget *w)
{
    listeners = g_slist_prepend(listeners, w);
    g_signal_connect(w, "destroy", G_CALLBACK(unwatch), NULL);
}

/* ---- self-recolouring icons ----
 * GTK 3 only recolours fills in symbolic SVGs; our icons are stroke-drawn, so
 * we substitute the widget's current foreground colour into the SVG ourselves
 * and re-render whenever the style changes (hover, checked, light/dark). */

static char *icon_svg(const char *name)
{
    g_autofree char *file = g_strconcat(name, ".svg", NULL);
    const char *dirs[3];
    g_autofree char *user = g_build_filename(g_get_user_data_dir(), "cutefish-snip", "icons", NULL);
    int n = 0;
    dirs[n++] = user;
#ifdef SNIP_SOURCE_ICONS
    dirs[n++] = SNIP_SOURCE_ICONS;
#endif
    dirs[n] = NULL;
    for (int i = 0; dirs[i]; i++) {
        g_autofree char *path = g_build_filename(dirs[i], file, NULL);
        char *data = NULL;
        if (g_file_get_contents(path, &data, NULL, NULL)) return data;
    }
    return NULL;
}

static void icon_render(GtkWidget *img, gpointer data)
{
    (void)data;
    const char *name = g_object_get_data(G_OBJECT(img), "snip-icon");
    int px = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(img), "snip-px"));
    g_autofree char *svg = icon_svg(name);
    if (!svg) { gtk_image_set_from_icon_name(GTK_IMAGE(img), "image-missing", GTK_ICON_SIZE_BUTTON); return; }
    GdkRGBA c;
    GtkStyleContext *ctx = gtk_widget_get_style_context(img);
    gtk_style_context_get_color(ctx, gtk_style_context_get_state(ctx), &c);
    char hex[8];
    g_snprintf(hex, sizeof hex, "#%02x%02x%02x", (int)(c.red * 255 + .5), (int)(c.green * 255 + .5), (int)(c.blue * 255 + .5));
    GString *g = g_string_new(svg);
    g_string_replace(g, "#2e3436", hex, 0);
    int scale = gtk_widget_get_scale_factor(img);
    g_autoptr(GInputStream) in = g_memory_input_stream_new_from_data(g->str, g->len, NULL);
    GdkPixbuf *pb = gdk_pixbuf_new_from_stream_at_scale(in, px * scale, px * scale, TRUE, NULL, NULL);
    g_string_free(g, TRUE);
    if (!pb) return;
    if (c.alpha < 0.99) {
        GdkPixbuf *faded = gdk_pixbuf_copy(pb);
        gdk_pixbuf_fill(faded, 0);
        gdk_pixbuf_composite(pb, faded, 0, 0, gdk_pixbuf_get_width(pb), gdk_pixbuf_get_height(pb),
                             0, 0, 1, 1, GDK_INTERP_NEAREST, (int)(c.alpha * 255));
        g_object_unref(pb);
        pb = faded;
    }
    cairo_surface_t *s = gdk_cairo_surface_create_from_pixbuf(pb, scale, NULL);
    gtk_image_set_from_surface(GTK_IMAGE(img), s);
    cairo_surface_destroy(s);
    g_object_unref(pb);
}

GtkWidget *snip_icon(const char *name, int px)
{
    if (!g_str_has_prefix(name, "snip-")) {
        GtkWidget *img = gtk_image_new_from_icon_name(name, GTK_ICON_SIZE_BUTTON);
        gtk_image_set_pixel_size(GTK_IMAGE(img), px);
        return img;
    }
    GtkWidget *img = gtk_image_new();
    g_object_set_data_full(G_OBJECT(img), "snip-icon", g_strdup(name), g_free);
    g_object_set_data(G_OBJECT(img), "snip-px", GINT_TO_POINTER(px));
    gtk_widget_set_size_request(img, px, px);
    g_signal_connect(img, "style-updated", G_CALLBACK(icon_render), NULL);
    g_signal_connect(img, "realize", G_CALLBACK(icon_render), NULL);
    return img;
}

void snip_icon_set(GtkWidget *img, const char *name)
{
    g_object_set_data_full(G_OBJECT(img), "snip-icon", g_strdup(name), g_free);
    if (gtk_widget_get_realized(img)) icon_render(img, NULL);
}

void snip_style_set_dark(gboolean d)
{
    snip_style_init();
    if (d != dark) { dark = d; load(); }
}
