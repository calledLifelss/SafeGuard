#include "guard.h"
#include "ui.h"
#include "theme.h"
#include <gtk/gtk.h>
#include <glib-unix.h>
#include <glib/gstdio.h>
#include <libayatana-appindicator/app-indicator.h>
#include <systemd/sd-daemon.h>
#include <math.h>

enum { SAMPLES = 120 };
static struct {
    GtkWidget *window, *dialog, *badge, *title, *intro, *value, *usage, *chart, *swap;
    GtkWidget *root, *stats, *ring, *swap_bar, *limit, *shortcut, *scale;
    GtkWidget *rows, *table_title, *notice, *action, *prefs, *tools, *preview, *tray_label;
    AppIndicator *tray;
    gboolean demo, recovery, defer_monitor, compact;
    guint resuming, sample, count;
    guint history[SAMPLES];
    GPtrArray *groups;
    Memory m;
    Settings settings;
    Policy policy;
} ui;

static void show_window(void);
static void resume_all(void);
static void render_rows(void);
static void update_labels(void);

static void style(GtkWidget *w, const char *name, gboolean enabled) {
    GtkStyleContext *ctx = gtk_widget_get_style_context(w);
    if (enabled) gtk_style_context_add_class(ctx, name);
    else gtk_style_context_remove_class(ctx, name);
}

static GtkWidget *box(GtkOrientation orientation, int gap) {
    return gtk_box_new(orientation, gap);
}

static GtkWidget *add(GtkWidget *parent, GtkWidget *child, gboolean expand) {
    gtk_box_pack_start(GTK_BOX(parent), child, expand, TRUE, 0);
    return child;
}

static GtkWidget *label(GtkWidget *parent, const char *text, const char *klass, gboolean expand) {
    GtkWidget *w = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(w), 0);
    if (klass) style(w, klass, TRUE);
    return add(parent, w, expand);
}

static void set(GtkWidget *w, const char *text) {
    if (g_strcmp0(gtk_label_get_text(GTK_LABEL(w)), text)) gtk_label_set_text(GTK_LABEL(w), text);
}

static GtkWidget *button(GtkWidget *parent, const char *text, GCallback callback, gpointer data) {
    GtkWidget *w = gtk_button_new_with_label(text);
    gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
    g_signal_connect(w, "clicked", callback, data);
    return add(parent, w, FALSE);
}

static void button_icon(GtkWidget *w, const char *icon) {
    GtkWidget *image = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_MENU);
    gtk_widget_set_margin_end(image, 5);
    gtk_button_set_image(GTK_BUTTON(w), image);
    gtk_button_set_always_show_image(GTK_BUTTON(w), TRUE);
}

static GtkWidget *rule(GtkWidget *parent, GtkOrientation orientation) {
    GtkWidget *w = add(parent, gtk_separator_new(orientation), FALSE);
    style(w, "rule", TRUE);
    return w;
}

static char *size_text(guint mib) {
    return mib >= 1024 ? g_strdup_printf("%.1f GiB", mib / 1024.) : g_strdup_printf("%u MiB", mib);
}

static void draw_text(cairo_t *cr, const char *text, double x, double y, const char *font) {
    g_autoptr(PangoLayout) layout = pango_cairo_create_layout(cr);
    g_autoptr(PangoFontDescription) desc = pango_font_description_from_string(font);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, text, -1);
    int w, h;
    pango_layout_get_pixel_size(layout, &w, &h);
    cairo_move_to(cr, (int)(x - w / 2.), (int)(y - h / 2.));
    pango_cairo_show_layout(cr, layout);
}

static gboolean ring_draw(GtkWidget *widget, cairo_t *cr, gpointer unused) {
    if (!ui.m.total) return FALSE;
    double center = gtk_widget_get_allocated_width(widget) / 2.;
    double used = 1. - (double)ui.m.available / ui.m.total;
    gboolean low = ui.m.available < (guint)ui.settings.trigger;
    cairo_translate(cr, center, gtk_widget_get_allocated_height(widget) / 2.);
    cairo_set_line_width(cr, 8);
    cairo_set_source_rgb(cr, .22, .27, .31);
    cairo_arc(cr, 0, 0, center - 5, 0, 2 * G_PI);
    cairo_stroke(cr);
    cairo_pattern_t *fill = cairo_pattern_create_linear(-center, center, center, -center);
    if (low) {
        cairo_pattern_add_color_stop_rgb(fill, 0, .98, .46, .33);
        cairo_pattern_add_color_stop_rgb(fill, 1, 1, .81, .52);
    } else {
        cairo_pattern_add_color_stop_rgb(fill, 0, .09, .65, .66);
        cairo_pattern_add_color_stop_rgb(fill, 1, .55, 1, .81);
    }
    cairo_set_source(cr, fill);
    cairo_pattern_destroy(fill);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_arc(cr, 0, 0, center - 5, -G_PI_2, 2 * G_PI * used - G_PI_2);
    cairo_stroke(cr);
    g_autofree char *percent = g_strdup_printf("%.0f%%", used * 100);
    cairo_set_source_rgb(cr, .96, .98, 1);
    draw_text(cr, percent, 0, -7, "Adwaita Sans Bold 22px");
    cairo_set_source_rgb(cr, .69, .75, .81);
    draw_text(cr, "used", 0, 12, "Adwaita Sans Medium 12px");
    return FALSE;
}

static gboolean chart_draw(GtkWidget *widget, cairo_t *cr, gpointer unused) {
    int width = gtk_widget_get_allocated_width(widget), height = gtk_widget_get_allocated_height(widget);
    if (!ui.m.total || !ui.count) return FALSE;
    guint peak = ui.settings.trigger;
    for (guint i = 0; i < ui.count; i++) peak = MAX(peak, ui.history[i]);
    double scale = MIN(ui.m.total, ((peak + 1023) / 1024 + 1) * 1024);
    const double plot = height - 12., bottom = height - 6.;
    cairo_set_line_width(cr, 1);
    cairo_set_source_rgba(cr, .55, .72, .76, .13);
    for (int i = 0; i <= 3; i++) {
        double y = 6 + i * plot / 3.;
        cairo_move_to(cr, 0, y); cairo_line_to(cr, width - 7, y);
    }
    for (int i = 0; i < 5; i++) {
        double x = 1 + i * (width - 8) / 4.;
        cairo_move_to(cr, x, 6); cairo_line_to(cr, x, bottom);
    }
    cairo_stroke(cr);
    double threshold = bottom - plot * MIN(1., ui.settings.trigger / scale);
    cairo_set_source_rgba(cr, 1, .65, .36, .7);
    cairo_set_dash(cr, (double[]){4, 4}, 2, 0);
    cairo_move_to(cr, 0, threshold); cairo_line_to(cr, width, threshold); cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0);
    gboolean low = ui.m.available < (guint)ui.settings.trigger;
    double r = low ? 1 : .41, g = low ? .72 : .9, b = low ? .42 : .78;
    double x = 0, y = 0, start = 0;
    for (guint i = 0; i < ui.count; i++) {
        guint index = (ui.sample + SAMPLES - ui.count + i) % SAMPLES;
        x = 1 + (width - 8.) * (SAMPLES - ui.count + i) / (SAMPLES - 1);
        y = bottom - plot * ui.history[index] / scale;
        if (i == 0) { start = x; cairo_move_to(cr, x, y); }
        else cairo_line_to(cr, x, y);
    }
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_source_rgb(cr, r, g, b);
    cairo_set_line_width(cr, 2); cairo_stroke_preserve(cr);
    cairo_line_to(cr, x, bottom); cairo_line_to(cr, start, bottom); cairo_close_path(cr);
    cairo_pattern_t *area = cairo_pattern_create_linear(0, 0, 0, bottom);
    cairo_pattern_add_color_stop_rgba(area, 0, r, g, b, .38);
    cairo_pattern_add_color_stop_rgba(area, 1, r, g, b, .02);
    cairo_set_source(cr, area); cairo_fill(cr);
    cairo_pattern_destroy(area);
    cairo_set_source_rgba(cr, r, g, b, .22); cairo_arc(cr, x, y, 7, 0, 2 * G_PI); cairo_fill(cr);
    cairo_set_source_rgb(cr, r, g, b); cairo_arc(cr, x, y, 3.5, 0, 2 * G_PI); cairo_fill(cr);
    return FALSE;
}

static void notify_low(void) {
    g_autofree char *text = g_strdup_printf("%u MiB available. SafeGuard will pause apps below %d MiB.",
                                          ui.m.available, ui.settings.trigger);
    char *argv[] = {"notify-send", "-a", "SafeGuard", "-i", "safeguard", "Low memory", text, NULL};
    g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
}

static void open_monitor(void) {
    if (ui.demo) return;
    ui.defer_monitor = FALSE;
    char *argv[] = {"systemd-run", "--user", "--collect", "--quiet", "--slice=background.slice",
                    "--", "/usr/bin/plasma-systemmonitor", "--page-id", "processes.page", NULL};
    if (!g_file_test(argv[6], G_FILE_TEST_IS_EXECUTABLE) ||
        !g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL))
        set(ui.notice, "System Monitor could not launch. Use the app list above.");
}

static void preview(void) {
    char *argv[] = {"/proc/self/exe", "--demo", NULL};
    if (!g_spawn_async(NULL, argv, NULL, 0, NULL, NULL, NULL, NULL))
        set(ui.notice, "Could not start preview.");
}

static void resume_one(GtkButton *button, gpointer data) {
    Group *g = data;
    if (ui.demo) g->owned = g->frozen = FALSE;
    else if (!resume_group(g)) set(ui.notice, "Could not resume this app. Try Resume everything again.");
    render_rows();
}

static void end_one(GtkButton *button, gpointer data) {
    Group *g = data;
    if (!g->owned || ui.resuming || ui.dialog) return;
    GtkWidget *dialog = gtk_dialog_new_with_buttons("End app group", GTK_WINDOW(ui.window), GTK_DIALOG_MODAL,
        "Cancel", GTK_RESPONSE_CANCEL, "End group", GTK_RESPONSE_ACCEPT, NULL);
    gtk_widget_set_name(dialog, "guard");
    gtk_window_set_default_size(GTK_WINDOW(dialog), 440, -1);
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(content), 22);
    gtk_box_set_spacing(GTK_BOX(content), 12);
    g_autofree char *title = g_strdup_printf("End %s?", g->name);
    GtkWidget *heading = label(content, title, "section", FALSE);
    gtk_label_set_line_wrap(GTK_LABEL(heading), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(heading), PANGO_WRAP_WORD_CHAR);
    g_autofree char *detail = g_strdup_printf("%u process%s  ·  %s", g->processes,
        g->processes == 1 ? "" : "es", g->unit);
    GtkWidget *unit = label(content, detail, "muted", FALSE);
    gtk_label_set_line_wrap(GTK_LABEL(unit), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(unit), PANGO_WRAP_WORD_CHAR);
    rule(content, GTK_ORIENTATION_HORIZONTAL);
    label(content, ui.demo ? "This is a preview." : "Unsaved work may be lost.", "amber", FALSE);
    GtkWidget *warning = label(content, ui.demo ? "Only the sample group will be removed." :
        "This asks every direct process in the group to quit. To save your work, cancel and resume the app first.", NULL, FALSE);
    gtk_label_set_line_wrap(GTK_LABEL(warning), TRUE);
    gtk_widget_show_all(content);
    style(gtk_dialog_get_widget_for_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT), "destructive", TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    ui.dialog = dialog;
    int result = gtk_dialog_run(GTK_DIALOG(dialog));
    ui.dialog = NULL;
    gtk_widget_destroy(dialog);
    if (result != GTK_RESPONSE_ACCEPT || !ui.recovery || ui.resuming) return;
    if (ui.demo) {
        ui.m.available += g->bytes / MIB;
        g->gone = TRUE;
        g->owned = FALSE;
    } else if (!end_group(g)) set(ui.notice, "Could not end this group. Try System Monitor.");
    render_rows();
}

static void clear_rows(void) {
    GList *children = gtk_container_get_children(GTK_CONTAINER(ui.rows));
    for (GList *item = children; item; item = item->next) gtk_widget_destroy(item->data);
    g_list_free(children);
}

static void render_rows(void) {
    clear_rows();
    guint shown = 0, paused = 0;
    guint64 largest = 1;
    for (guint i = 0; i < ui.groups->len; i++) {
        Group *g = g_ptr_array_index(ui.groups, i);
        if (!g->gone) largest = MAX(largest, g->bytes);
    }
    for (guint i = 0; i < ui.groups->len; i++) {
        Group *g = g_ptr_array_index(ui.groups, i);
        if (g->gone) continue;
        shown++;
        if (g->owned) paused++;
        GtkWidget *row = add(ui.rows, box(GTK_ORIENTATION_HORIZONTAL, 12), FALSE);
        style(row, "row", TRUE);
        GtkIconTheme *theme = gtk_icon_theme_get_default();
        if (g->icon && gtk_icon_theme_has_icon(theme, g->icon)) {
            GtkWidget *image = add(row, gtk_image_new_from_icon_name(g->icon, GTK_ICON_SIZE_LARGE_TOOLBAR), FALSE);
            gtk_image_set_pixel_size(GTK_IMAGE(image), 30);
            gtk_widget_set_size_request(image, 34, 34);
        } else {
            const char *name = *g->name ? g->name : "?";
            g_autofree char *initial = g_utf8_strup(name, g_utf8_next_char(name) - name);
            GtkWidget *tile = label(row, initial, "monogram", FALSE);
            gtk_label_set_xalign(GTK_LABEL(tile), .5);
            gtk_widget_set_valign(tile, GTK_ALIGN_CENTER);
            const char *tones[] = {"tone0", "tone1", "tone2", "tone3"};
            style(tile, tones[g_str_hash(g->name) % 4], TRUE);
        }
        GtkWidget *info = add(row, box(GTK_ORIENTATION_VERTICAL, 2), TRUE);
        GtkWidget *name = label(info, g->name, "strong", FALSE);
        gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
        gtk_widget_set_tooltip_text(info, g->unit);
        g_autofree char *count = g_strdup_printf("%u process%s", g->processes, g->processes == 1 ? "" : "es");
        label(info, count, "subtle", FALSE);
        if (!ui.compact) {
            GtkWidget *bar = add(row, gtk_progress_bar_new(), FALSE);
            gtk_widget_set_valign(bar, GTK_ALIGN_CENTER);
            gtk_widget_set_size_request(bar, ui.recovery ? 105 : 150, -1);
            gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), (double)g->bytes / largest);
            gtk_widget_set_tooltip_text(bar, "Memory use relative to the largest group shown");
            style(bar, "paused", g->owned);
        }
        g_autofree char *used = size_text(g->bytes / MIB);
        GtkWidget *amount = label(row, used, "numeric", FALSE);
        gtk_label_set_xalign(GTK_LABEL(amount), 1);
        gtk_widget_set_size_request(amount, 76, -1);
        const char *state = g->excluded ? "Excluded" : g->owned ? (g->frozen ? "Ⅱ  Paused" : "Pausing…") :
                            g->frozen ? "External pause" : "●  Running";
        GtkWidget *slot = add(row, box(GTK_ORIENTATION_VERTICAL, 0), FALSE);
        gtk_widget_set_size_request(slot, 104, -1);
        gtk_widget_set_valign(slot, GTK_ALIGN_CENTER);
        GtkWidget *status = label(slot, state, "status", FALSE);
        gtk_widget_set_halign(status, GTK_ALIGN_CENTER);
        style(status, g->owned ? "low" : (g->excluded || g->frozen) ? "inactive" : "normal", TRUE);
        if (ui.recovery) {
            GtkWidget *actions = add(row, box(GTK_ORIENTATION_HORIZONTAL, 4), FALSE);
            GtkWidget *resume = button(actions, "Resume", G_CALLBACK(resume_one), g);
            if (!ui.compact) button_icon(resume, "media-playback-start-symbolic");
            GtkWidget *end = button(actions, "End…", G_CALLBACK(end_one), g);
            style(end, "danger", TRUE);
            gtk_widget_set_sensitive(resume, g->owned && !ui.resuming);
            gtk_widget_set_sensitive(end, g->owned && g->frozen && !ui.resuming);
        }
    }
    if (!shown) {
        GtkWidget *empty = label(ui.rows, "No eligible app groups found.", "muted", FALSE);
        style(empty, "row", TRUE);
    }
    g_autofree char *title = ui.recovery ? g_strdup_printf("%u paused", paused) : g_strdup_printf("%u", shown);
    set(ui.table_title, title);
    gtk_widget_show_all(ui.rows);
}

static void update_labels(void) {
    gboolean low = ui.m.available < (guint)ui.settings.trigger;
    g_autofree char *value = size_text(ui.m.available);
    g_autofree char *total = size_text(ui.m.total);
    g_autofree char *swap = size_text(ui.m.swap - ui.m.swap_free);
    g_autofree char *swap_total = size_text(ui.m.swap);
    g_autofree char *used = g_strdup_printf("of %s total", total);
    g_autofree char *detail = g_strdup_printf("%s / %s", swap, swap_total);
    g_autofree char *limit = g_strdup_printf("Pause at %d MiB", ui.settings.trigger);
    set(ui.limit, limit);
    set(ui.value, value);
    set(ui.usage, used);
    set(ui.swap, detail);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(ui.swap_bar), ui.m.swap ? 1. - (double)ui.m.swap_free / ui.m.swap : 0);
    style(ui.stats, "warning", low);
    style(ui.value, "amber", low);
    style(ui.value, "mint", !low);
    set(ui.badge, ui.demo ? "Preview mode" : ui.recovery ? (ui.m.available < 500 ? "●  Critical memory" : "Ⅱ  Recovery") :
        ui.policy.disarmed ? "Rearming" : "●  Monitoring");
    style(ui.badge, "sample", ui.demo);
    style(ui.badge, "low", !ui.demo && (ui.recovery || ui.policy.disarmed));
    style(ui.badge, "normal", !ui.demo && !ui.recovery && !ui.policy.disarmed);
    if (!ui.recovery) {
        g_autofree char *description = ui.policy.disarmed ?
            g_strdup_printf("Monitoring will rearm after 15 seconds once %d MiB is available.", ui.settings.trigger + 256) :
            g_strdup_printf("SafeGuard warns you below %d MiB and pauses eligible apps below %d MiB.", ui.settings.warning, ui.settings.trigger);
        set(ui.intro, description);
    }
    gtk_widget_queue_draw(ui.chart);
    gtk_widget_queue_draw(ui.ring);
}

static void show_window(void) {
    if (!ui.recovery) {
        g_clear_pointer(&ui.groups, g_ptr_array_unref);
        ui.groups = list_groups(ui.settings.exclude);
        set(ui.notice, "Monitoring continues in the tray.");
    }
    set(ui.title, ui.recovery ? "Memory recovery" : "Memory overview");
    if (ui.recovery) set(ui.intro, ui.demo ? "Try the controls with sample apps. Your work stays running." :
        "Paused apps still use RAM. Resume an app to save your work, then close it to free memory.");
    gtk_button_set_label(GTK_BUTTON(ui.action), ui.recovery ? "Resume everything" : "Hide to tray");
    button_icon(ui.action, ui.recovery ? "media-playback-start-symbolic" : "go-down-symbolic");
    gtk_widget_set_visible(ui.shortcut, ui.recovery && !ui.compact);
    gtk_widget_set_visible(ui.prefs, !ui.recovery);
    gtk_widget_set_visible(ui.preview, !ui.recovery);
    gtk_widget_set_visible(ui.tools, !ui.demo);
    update_labels();
    render_rows();
    if (ui.recovery && !ui.demo) gtk_window_fullscreen(GTK_WINDOW(ui.window));
    gtk_window_present(GTK_WINDOW(ui.window));
    gtk_widget_grab_focus(ui.action);
}

static void recover(Decision reason) {
    if (ui.dialog) gtk_dialog_response(GTK_DIALOG(ui.dialog), GTK_RESPONSE_CANCEL);
    ui.recovery = TRUE;
    g_clear_pointer(&ui.groups, g_ptr_array_unref);
    ui.groups = list_groups(ui.settings.exclude);
    guint failed = 0;
    for (guint i = 0; i < ui.groups->len; i++) {
        Group *g = g_ptr_array_index(ui.groups, i);
        if (!g->excluded && !g->frozen && !pause_group(g)) failed++;
    }
    g_message("Memory recovery at %u MiB, %u pause failures", ui.m.available, failed);
    set(ui.notice, failed ? "Some apps could not pause. Check System Monitor." : "Apps will resume in stages.");
    show_window();
    if (ui.settings.system_monitor && reason != EMERGENCY) open_monitor();
    ui.defer_monitor = ui.settings.system_monitor && reason == EMERGENCY;
    if (ui.defer_monitor) set(ui.notice, "System Monitor will open at 500 MiB available.");
}

static gboolean resume_step(gpointer unused) {
    for (guint i = ui.groups->len; i > 0; i--) {
        Group *g = g_ptr_array_index(ui.groups, i - 1);
        if (!g->owned) continue;
        if (ui.demo) g->owned = g->frozen = FALSE;
        else if (!resume_group(g)) {
            ui.resuming = 0;
            set(ui.notice, "A group is still paused. Retry Resume everything.");
            gtk_widget_set_sensitive(ui.action, TRUE);
            gtk_button_set_label(GTK_BUTTON(ui.action), "Resume everything");
            render_rows();
            return G_SOURCE_REMOVE;
        }
        render_rows();
        return G_SOURCE_CONTINUE;
    }
    ui.resuming = 0;
    ui.recovery = FALSE;
    ui.defer_monitor = FALSE;
    gtk_widget_set_sensitive(ui.action, TRUE);
    gtk_widget_hide(ui.window);
    gtk_window_unfullscreen(GTK_WINDOW(ui.window));
    clear_rows();
    g_clear_pointer(&ui.groups, g_ptr_array_unref);
    disarm(&ui.policy, g_get_monotonic_time());
    if (ui.demo) gtk_main_quit();
    return G_SOURCE_REMOVE;
}

static void resume_all(void) {
    if (!ui.recovery || ui.resuming) return;
    if (ui.dialog) gtk_dialog_response(GTK_DIALOG(ui.dialog), GTK_RESPONSE_CANCEL);
    gtk_button_set_label(GTK_BUTTON(ui.action), "Resuming…");
    gtk_widget_set_sensitive(ui.action, FALSE);
    ui.resuming = g_timeout_add(220, resume_step, NULL);
    render_rows();
}

static void dismiss(void) {
    if (ui.recovery) resume_all();
    else gtk_widget_hide(ui.window);
}

static gboolean on_close(GtkWidget *widget, GdkEvent *event, gpointer data) {
    dismiss();
    return TRUE;
}

static gboolean on_key(GtkWidget *widget, GdkEventKey *event, gpointer data) {
    if ((event->state & GDK_CONTROL_MASK) && (event->state & GDK_SHIFT_MASK) &&
        gdk_keyval_to_lower(event->keyval) == GDK_KEY_r) { resume_all(); return TRUE; }
    if (event->keyval == GDK_KEY_Escape && !ui.recovery) { dismiss(); return TRUE; }
    return FALSE;
}

static void preferences(void) {
    if (ui.recovery || ui.dialog) return;
    GtkWidget *d = gtk_dialog_new_with_buttons("SafeGuard settings", GTK_WINDOW(ui.window), GTK_DIALOG_MODAL,
                                              "Cancel", GTK_RESPONSE_CANCEL, "Save changes", GTK_RESPONSE_ACCEPT, NULL);
    ui.dialog = d;
    gtk_widget_set_name(d, "guard");
    gtk_window_set_resizable(GTK_WINDOW(d), FALSE);
    style(gtk_dialog_get_widget_for_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT), "primary", TRUE);
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(content), 24);
    gtk_box_set_spacing(GTK_BOX(content), 14);
    label(content, "Memory protection", "heading", FALSE);
    GtkWidget *panel = add(content, box(GTK_ORIENTATION_VERTICAL, 14), FALSE);
    style(panel, "panel", TRUE);
    style(panel, "form", TRUE);
    GtkWidget *line = add(panel, box(GTK_ORIENTATION_HORIZONTAL, 12), FALSE);
    label(line, "Pause apps below", "strong", TRUE);
    GtkWidget *trigger = add(line, gtk_spin_button_new_with_range(256, MIN(16384, ui.m.total - 256), 64), FALSE);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(trigger), ui.settings.trigger);
    label(line, "MiB", "muted", FALSE);
    rule(panel, GTK_ORIENTATION_HORIZONTAL);
    line = add(panel, box(GTK_ORIENTATION_HORIZONTAL, 12), FALSE);
    label(line, "Send a warning below", "strong", TRUE);
    GtkWidget *warning = add(line, gtk_spin_button_new_with_range(256, 32768, 64), FALSE);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(warning), ui.settings.warning);
    label(line, "MiB", "muted", FALSE);
    rule(panel, GTK_ORIENTATION_HORIZONTAL);
    line = add(panel, box(GTK_ORIENTATION_HORIZONTAL, 24), FALSE);
    label(line, "Open System Monitor during recovery", "strong", TRUE);
    GtkWidget *monitor = add(line, gtk_switch_new(), FALSE);
    gtk_switch_set_active(GTK_SWITCH(monitor), ui.settings.system_monitor);
    GtkWidget *exceptions = add(content, box(GTK_ORIENTATION_VERTICAL, 6), FALSE);
    label(exceptions, "Never pause", "section", FALSE);
    label(exceptions, "Enter parts of app group names, separated by commas.", "muted", FALSE);
    GtkWidget *exclude = add(exceptions, gtk_entry_new(), FALSE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(exclude), "firefox, opencode, telegram");
    gtk_entry_set_text(GTK_ENTRY(exclude), ui.settings.exclude);
    GtkWidget *message = label(content, "", "error", FALSE);
    gtk_widget_set_no_show_all(message, TRUE);
    gtk_widget_show_all(d);
    while (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        Settings next = {gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(trigger)),
                         gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(warning)),
                         g_strdup(gtk_entry_get_text(GTK_ENTRY(exclude))),
                         gtk_switch_get_active(GTK_SWITCH(monitor))};
        g_autoptr(GError) error = NULL;
        if (next.warning < next.trigger) set(message, "Set the warning at or above the pause threshold.");
        else if (!save_settings(&next, &error)) set(message, error->message);
        else {
            g_free(ui.settings.exclude);
            ui.settings = next;
            ui.policy = (Policy){0};
            show_window();
            break;
        }
        g_free(next.exclude);
        gtk_widget_show(message);
    }
    gtk_widget_destroy(d);
    ui.dialog = NULL;
}

static gboolean adapt_layout(gpointer unused) {
    int width, height;
    gtk_window_get_size(GTK_WINDOW(ui.window), &width, &height);
    gboolean compact = width < 815 || height < 665;
    int margin = compact ? 16 : 28;
    if (ui.recovery && !ui.demo) margin = MAX(margin, (width - 1080) / 2);
    gtk_widget_set_margin_start(ui.root, margin);
    gtk_widget_set_margin_end(ui.root, margin);
    gtk_widget_set_margin_top(ui.root, compact ? 14 : 22);
    gtk_widget_set_margin_bottom(ui.root, compact ? 14 : 22);
    gtk_box_set_spacing(GTK_BOX(ui.root), compact ? 12 : 18);
    gtk_widget_set_visible(ui.ring, width >= 730);
    gtk_widget_set_visible(ui.shortcut, ui.recovery && !compact);
    gtk_widget_set_visible(ui.scale, width >= 710);
    style(ui.root, "compact", compact);
    if (ui.compact != compact) {
        ui.compact = compact;
        if (ui.groups) render_rows();
    }
    return G_SOURCE_REMOVE;
}

static void resize_window(GtkWidget *window, GtkAllocation *size, gpointer data) {
    static int width, height;
    if (width == size->width && height == size->height) return;
    width = size->width;
    height = size->height;
    g_idle_add(adapt_layout, NULL);
}

static void build_window(void) {
    GtkCssProvider *provider = gtk_css_provider_new();
    gtk_css_provider_load_from_data(provider, css, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(provider),
                                             GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(provider);
    ui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(ui.window), ui.demo ? "SafeGuard — Preview" : "SafeGuard");
    gtk_widget_set_name(ui.window, "guard");
    gtk_window_set_default_size(GTK_WINDOW(ui.window), 930, 760);
    gtk_window_set_icon_name(GTK_WINDOW(ui.window), "safeguard");
    g_signal_connect(ui.window, "delete-event", G_CALLBACK(on_close), NULL);
    g_signal_connect(ui.window, "key-press-event", G_CALLBACK(on_key), NULL);
    g_signal_connect(ui.window, "size-allocate", G_CALLBACK(resize_window), NULL);
    GtkWidget *root = ui.root = box(GTK_ORIENTATION_VERTICAL, 18);
    gtk_container_add(GTK_CONTAINER(ui.window), root);
    GtkWidget *bar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(bar), TRUE);
    gtk_header_bar_set_custom_title(GTK_HEADER_BAR(bar), gtk_label_new(""));
    gtk_window_set_titlebar(GTK_WINDOW(ui.window), bar);
    GtkWidget *header = box(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(bar), header);
    GtkWidget *logo = gtk_image_new_from_icon_name("safeguard", GTK_ICON_SIZE_DIALOG);
    if (!gtk_icon_theme_has_icon(gtk_icon_theme_get_default(), "safeguard")) {
        g_autoptr(GdkPixbuf) local = gdk_pixbuf_new_from_file_at_scale("safeguard.svg", 34, 34, TRUE, NULL);
        if (local) gtk_image_set_from_pixbuf(GTK_IMAGE(logo), local);
    }
    gtk_image_set_pixel_size(GTK_IMAGE(logo), 27);
    add(header, logo, FALSE);
    label(header, "SafeGuard", "brand", TRUE);
    GtkWidget *controls = box(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(bar), controls);
    ui.prefs = button(controls, "Settings", G_CALLBACK(preferences), NULL);
    button_icon(ui.prefs, "preferences-system-symbolic");
    gtk_widget_show_all(bar);
    GtkWidget *intro = add(root, box(GTK_ORIENTATION_VERTICAL, 5), FALSE);
    GtkWidget *heading = add(intro, box(GTK_ORIENTATION_HORIZONTAL, 10), FALSE);
    ui.title = label(heading, "", "heading", TRUE);
    ui.badge = label(heading, "", "badge", FALSE);
    gtk_widget_set_valign(ui.badge, GTK_ALIGN_CENTER);
    ui.intro = label(intro, "", "muted", FALSE);
    gtk_label_set_line_wrap(GTK_LABEL(ui.intro), TRUE);
    GtkWidget *stats = ui.stats = add(root, box(GTK_ORIENTATION_HORIZONTAL, 20), FALSE);
    style(stats, "panel", TRUE);
    style(stats, "stats", TRUE);
    ui.ring = add(stats, gtk_drawing_area_new(), FALSE);
    gtk_widget_set_size_request(ui.ring, 98, 98);
    g_signal_connect(ui.ring, "draw", G_CALLBACK(ring_draw), NULL);
    GtkWidget *memory = add(stats, box(GTK_ORIENTATION_VERTICAL, 1), FALSE);
    gtk_widget_set_valign(memory, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(memory, 158, -1);
    label(memory, "Available RAM", "strong", FALSE);
    ui.value = label(memory, "", "reading", FALSE);
    ui.usage = label(memory, "", "muted", FALSE);
    GtkWidget *swap = add(memory, box(GTK_ORIENTATION_HORIZONTAL, 8), FALSE);
    gtk_widget_set_margin_top(swap, 10);
    label(swap, "Swap", "legend", TRUE);
    ui.swap = label(swap, "", "legend", FALSE);
    ui.swap_bar = add(memory, gtk_progress_bar_new(), FALSE);
    gtk_widget_set_margin_top(ui.swap_bar, 5);
    style(ui.swap_bar, "swap", TRUE);
    rule(stats, GTK_ORIENTATION_VERTICAL);
    GtkWidget *graph = add(stats, box(GTK_ORIENTATION_VERTICAL, 5), TRUE);
    GtkWidget *legend = add(graph, box(GTK_ORIENTATION_HORIZONTAL, 8), FALSE);
    label(legend, "RAM history", "strong", TRUE);
    ui.scale = label(legend, "╌╌", "amber", FALSE);
    ui.limit = label(legend, "", "legend", FALSE);
    ui.chart = add(graph, gtk_drawing_area_new(), TRUE);
    gtk_widget_set_size_request(ui.chart, 180, 72);
    g_signal_connect(ui.chart, "draw", G_CALLBACK(chart_draw), NULL);
    GtkWidget *times = add(graph, box(GTK_ORIENTATION_HORIZONTAL, 6), FALSE);
    gtk_box_set_homogeneous(GTK_BOX(times), TRUE);
    label(times, "60s ago", "subtle", TRUE);
    gtk_label_set_xalign(GTK_LABEL(label(times, "30s", "subtle", TRUE)), .5);
    gtk_label_set_xalign(GTK_LABEL(label(times, "Now", "subtle", TRUE)), 1);
    GtkWidget *panel = add(root, box(GTK_ORIENTATION_VERTICAL, 0), TRUE);
    style(panel, "panel", TRUE);
    GtkWidget *caption = add(panel, box(GTK_ORIENTATION_HORIZONTAL, 10), FALSE);
    style(caption, "tablehead", TRUE);
    label(caption, "App groups", "section", FALSE);
    ui.table_title = label(caption, "", "counter", FALSE);
    gtk_widget_set_valign(ui.table_title, GTK_ALIGN_CENTER);
    add(caption, box(GTK_ORIENTATION_HORIZONTAL, 0), TRUE);
    ui.tools = button(caption, "System Monitor", G_CALLBACK(open_monitor), NULL);
    button_icon(ui.tools, "computer-symbolic");
    GtkWidget *scroll = add(panel, gtk_scrolled_window_new(NULL, NULL), TRUE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    ui.rows = box(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(scroll), ui.rows);
    GtkWidget *footer = add(root, box(GTK_ORIENTATION_HORIZONTAL, 12), FALSE);
    ui.notice = label(footer, "", "muted", TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(ui.notice), TRUE);
    ui.shortcut = add(footer, box(GTK_ORIENTATION_HORIZONTAL, 4), FALSE);
    gtk_widget_set_valign(ui.shortcut, GTK_ALIGN_CENTER);
    label(ui.shortcut, "Ctrl", "key", FALSE);
    label(ui.shortcut, "Shift", "key", FALSE);
    label(ui.shortcut, "R", "key", FALSE);
    ui.preview = button(footer, "Preview recovery", G_CALLBACK(preview), NULL);
    button_icon(ui.preview, "view-reveal-symbolic");
    ui.action = button(footer, "Hide to tray", G_CALLBACK(dismiss), NULL);
    style(ui.action, "primary", TRUE);
    gtk_widget_show_all(root);
}

static void tray_item(GtkWidget *menu, const char *text, GCallback callback) {
    GtkWidget *w = gtk_menu_item_new_with_label(text);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), w);
    g_signal_connect(w, "activate", callback, NULL);
}

static void create_tray(void) {
    ui.tray = g_object_new(APP_INDICATOR_TYPE, "id", "safeguard", "icon-name", "safeguard",
                           "category", "SystemServices", NULL);
    app_indicator_set_title(ui.tray, "SafeGuard");
    GtkWidget *menu = gtk_menu_new();
    ui.tray_label = gtk_menu_item_new_with_label("SafeGuard");
    gtk_widget_set_sensitive(ui.tray_label, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), ui.tray_label);
    tray_item(menu, "Open SafeGuard", G_CALLBACK(show_window));
    tray_item(menu, "Resume everything", G_CALLBACK(resume_all));
    tray_item(menu, "Preview recovery", G_CALLBACK(preview));
    tray_item(menu, "Stop monitoring", G_CALLBACK(gtk_main_quit));
    gtk_widget_show_all(menu);
    app_indicator_set_menu(ui.tray, GTK_MENU(menu));
    app_indicator_set_status(ui.tray, APP_INDICATOR_STATUS_ACTIVE);
}

static void demo_data(void) {
    ui.m = (Memory){16384, 784, 8192, 690};
    ui.recovery = TRUE;
    ui.groups = g_ptr_array_new_with_free_func(free_group);
    const char *names[] = {"Android Emulator", "Firefox", "Code Editor", "Dolphin"};
    const char *icons[] = {"computer", "firefox", "text-editor", "system-file-manager"};
    const int sizes[] = {3510, 2460, 1480, 245}, counts[] = {4, 18, 7, 1};
    for (guint i = 0; i < G_N_ELEMENTS(names); i++) {
        Group *g = g_new0(Group, 1);
        g->name = g_strdup(names[i]);
        g->unit = g_strdup("Preview only");
        g->icon = g_strdup(icons[i]);
        g->bytes = sizes[i] * MIB;
        g->processes = counts[i];
        g->owned = g->frozen = TRUE;
        g_ptr_array_add(ui.groups, g);
    }
    for (int i = 0; i < SAMPLES; i++)
        ui.history[i] = i < 95 ? 9000 - 38 * i + g_random_int_range(-450, 450) : 784;
    ui.count = SAMPLES;
    set(ui.notice, "Resume everything to exit the preview.");
    show_window();
}

static gboolean tick(gpointer unused) {
    if (!ui.demo) {
        sd_notify(0, "WATCHDOG=1");
        if (!read_memory(&ui.m)) return G_SOURCE_CONTINUE;
        if (ui.defer_monitor && !ui.resuming && ui.m.available >= 500) {
            set(ui.notice, "Apps will resume in stages.");
            open_monitor();
        }
        if (!ui.recovery) {
            Decision decision = evaluate(&ui.policy, &ui.settings, ui.m.available, g_get_monotonic_time());
            if (decision == WARN) notify_low();
            if (decision == RECOVER || decision == EMERGENCY) recover(decision);
        }
    }
    ui.history[ui.sample] = ui.m.available;
    ui.sample = (ui.sample + 1) % SAMPLES;
    ui.count = MIN(ui.count + 1, SAMPLES);
    if (ui.tray_label && ui.sample % 8 == 1) {
        g_autofree char *size = size_text(ui.m.available);
        g_autofree char *text = g_strdup_printf("SafeGuard  ·  %s available", size);
        gtk_menu_item_set_label(GTK_MENU_ITEM(ui.tray_label), text);
    }
    if (gtk_widget_get_visible(ui.window)) {
        update_labels();
        if (!ui.demo && !ui.dialog && !ui.resuming && ui.sample % 2 == 0) {
            gboolean changed = FALSE;
            if (!ui.recovery && ui.sample % 6 == 0) {
                g_clear_pointer(&ui.groups, g_ptr_array_unref);
                ui.groups = list_groups(ui.settings.exclude);
                changed = TRUE;
            } else for (guint i = 0; i < ui.groups->len; i++) {
                Group *g = g_ptr_array_index(ui.groups, i);
                if (g->gone) continue;
                Group old = *g;
                refresh_group(g);
                changed |= old.frozen != g->frozen || old.gone != g->gone ||
                           old.processes != g->processes || (old.bytes / MIB != g->bytes / MIB && !g->owned);
            }
            if (changed) render_rows();
        }
    }
    return G_SOURCE_CONTINUE;
}

static gboolean signal_handler(gpointer data) {
    int sig = GPOINTER_TO_INT(data);
    if (sig == SIGUSR1) show_window();
    else if (sig == SIGUSR2) resume_all();
    else {
        if (ui.dialog) gtk_dialog_response(GTK_DIALOG(ui.dialog), GTK_RESPONSE_CANCEL);
        gtk_main_quit();
    }
    return G_SOURCE_CONTINUE;
}

int run_ui(gboolean demo) {
    ui.demo = demo;
    if (!gtk_init_check(NULL, NULL)) { g_printerr("SafeGuard needs a graphical session.\n"); return 1; }
    if (!read_memory(&ui.m)) return 1;
    load_settings(&ui.settings);
    build_window();
    if (demo) demo_data();
    else {
        g_autofree char *marker = g_build_filename(g_get_user_runtime_dir(), "safeguard-restart", NULL);
        if (g_unlink(marker) == 0) disarm(&ui.policy, g_get_monotonic_time());
        create_tray();
        const int signals[] = {SIGINT, SIGTERM, SIGUSR1, SIGUSR2};
        for (guint i = 0; i < G_N_ELEMENTS(signals); i++)
            g_unix_signal_add(signals[i], signal_handler, GINT_TO_POINTER(signals[i]));
        if (!g_file_test(app_slice(), G_FILE_TEST_IS_DIR)) return 1;
        sd_notify(0, "READY=1");
    }
    tick(NULL);
    g_timeout_add(500, tick, NULL);
    gtk_main();
    if (!demo) restore_groups();
    g_clear_pointer(&ui.groups, g_ptr_array_unref);
    g_free(ui.settings.exclude);
    return 0;
}
