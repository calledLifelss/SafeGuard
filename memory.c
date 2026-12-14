#include "guard.h"
#include <stdio.h>
#include <glib/gstdio.h>

gboolean read_memory(Memory *m) {
    FILE *file = fopen("/proc/meminfo", "re");
    if (!file) return FALSE;
    char line[160];
    unsigned long total = 0, available = G_MAXULONG, swap = 0, free_swap = 0;
    while (fgets(line, sizeof line, file)) {
        if (sscanf(line, "MemTotal: %lu", &total) == 1) continue;
        if (sscanf(line, "MemAvailable: %lu", &available) == 1) continue;
        if (sscanf(line, "SwapTotal: %lu", &swap) == 1) continue;
        if (sscanf(line, "SwapFree: %lu", &free_swap) == 1) break;
    }
    fclose(file);
    if (!total || available > total || free_swap > swap) return FALSE;
    *m = (Memory){total / 1024, available / 1024, swap / 1024, free_swap / 1024};
    return TRUE;
}

void disarm(Policy *p, gint64 now) {
    p->disarmed = TRUE;
    p->resume_time = now;
}

Decision evaluate(Policy *p, Settings *s, guint available, gint64 now) {
    if (p->disarmed) {
        if (now - p->resume_time < 15 * SECOND || available < (guint)s->trigger + 256)
            return QUIET;
        p->disarmed = FALSE;
    }
    if (available >= (guint)s->warning + 256) p->warned = FALSE;
    if (available < (guint)s->trigger) {
        p->warned = TRUE;
        return available < 500 ? EMERGENCY : RECOVER;
    }
    if (!p->warned && available < (guint)s->warning) {
        p->warned = TRUE;
        return WARN;
    }
    return QUIET;
}

static char *config_path(void) {
    return g_build_filename(g_get_user_config_dir(), "safeguard", "settings.ini", NULL);
}

void load_settings(Settings *s) {
    g_autofree char *path = config_path();
    g_autoptr(GKeyFile) f = g_key_file_new();
    g_key_file_load_from_file(f, path, G_KEY_FILE_NONE, NULL);
    int trigger = g_key_file_get_integer(f, "guard", "trigger", NULL);
    int warning = g_key_file_get_integer(f, "guard", "warning", NULL);
    s->trigger = trigger >= 256 && trigger <= 16384 ? trigger : 1024;
    s->warning = warning >= s->trigger && warning <= 32768 ? warning : MAX(2048, s->trigger);
    s->exclude = g_key_file_get_string(f, "guard", "exclude", NULL);
    if (!s->exclude) s->exclude = g_strdup("");
    s->system_monitor = !g_key_file_has_key(f, "guard", "system_monitor", NULL) ||
                        g_key_file_get_boolean(f, "guard", "system_monitor", NULL);
}

gboolean save_settings(Settings *s, GError **error) {
    g_autofree char *path = config_path();
    g_autofree char *dir = g_path_get_dirname(path);
    if (g_mkdir_with_parents(dir, 0700) < 0) {
        g_set_error_literal(error, G_FILE_ERROR, g_file_error_from_errno(errno), g_strerror(errno));
        return FALSE;
    }
    g_autoptr(GKeyFile) f = g_key_file_new();
    g_key_file_set_integer(f, "guard", "trigger", s->trigger);
    g_key_file_set_integer(f, "guard", "warning", s->warning);
    g_key_file_set_string(f, "guard", "exclude", s->exclude);
    g_key_file_set_boolean(f, "guard", "system_monitor", s->system_monitor);
    return g_key_file_save_to_file(f, path, error);
}
