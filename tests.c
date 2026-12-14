#include "guard.h"
#include <glib/gstdio.h>
#include <unistd.h>

static void thresholds(void) {
    Settings s = {.trigger = 1024, .warning = 2048};
    Policy p = {0};
    g_assert_cmpint(evaluate(&p, &s, 2048, 0), ==, QUIET);
    g_assert_cmpint(evaluate(&p, &s, 1800, 0), ==, WARN);
    g_assert_cmpint(evaluate(&p, &s, 1024, 0), ==, QUIET);
    g_assert_cmpint(evaluate(&p, &s, 1023, 0), ==, RECOVER);
    disarm(&p, 0);
    g_assert_cmpint(evaluate(&p, &s, 2500, SECOND), ==, QUIET);
    g_assert_cmpint(evaluate(&p, &s, 300, 20 * SECOND), ==, QUIET);
    g_assert_cmpint(evaluate(&p, &s, 1279, 30 * SECOND), ==, QUIET);
    g_assert_true(p.disarmed);
    g_assert_cmpint(evaluate(&p, &s, 2400, 31 * SECOND), ==, QUIET);
    g_assert_false(p.disarmed);
    g_assert_cmpint(evaluate(&p, &s, 499, 32 * SECOND), ==, EMERGENCY);
}

static void selection(void) {
    const char *denied[] = {"app.slice", "app-../system.slice.service", "app-safeguard-1.scope",
        "plasma-kwin_wayland.service", "app-org.kde.plasma-systemmonitor@xyz.service",
        "app-dev.connective.connective@id.service", "app-foo@autostart.service", "ssh-agent.service",
        "dbus-:1.33-org.kde.kwalletd6@0.service", "app-org.kde.polkit@id.service"};
    for (guint i = 0; i < G_N_ELEMENTS(denied); i++) g_assert_false(eligible(denied[i], ""));
    g_assert_true(eligible("app-flatpak-org.mozilla.firefox-12.scope", ""));
    g_assert_false(eligible("app-flatpak-org.mozilla.firefox-12.scope", "test, Firefox ,foo"));
    g_assert_true(eligible("app-ai.opencode.desktop@xyz.service", "foo,bar"));
}

static void freezer(void) {
    /* Integration tests only ever target a freshly created, short-lived unit. */
    g_autofree char *id = g_uuid_string_random();
    g_autofree char *unit = g_strdup_printf("app-guardtest-%s.service", id);
    g_autofree char *runtime = g_strdup_printf("XDG_RUNTIME_DIR=/run/user/%u", getuid());
    char *argv[] = {"env", runtime, "systemd-run", "--user", "--quiet", "--collect", "--slice=app.slice",
                    "--property=RuntimeMaxSec=30s", "--unit", unit, "/usr/bin/sleep", "29", NULL};
    int result;
    g_assert_true(g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, &result, NULL));
    g_assert_true(g_spawn_check_wait_status(result, NULL));
    Group *g = read_group(unit);
    g_assert_nonnull(g);
    g_assert_false(g->frozen);
    g_assert_true(pause_group(g));
    for (int i = 0; i < 50 && !g->frozen; i++) { g_usleep(10000); refresh_group(g); }
    g_assert_true(g->frozen);
    Group *external = read_group(unit);
    g_assert_false(pause_group(external));
    g_assert_true(resume_group(external));
    g_assert_true(refresh_group(g));
    g_assert_true(g->frozen);
    free_group(external);
    g_assert_true(resume_group(g));
    g_assert_true(refresh_group(g));
    g_assert_false(g->frozen);
    g_assert_true(pause_group(g));
    free_group(g);
    /* No in-memory record survives a crash. Exercise the actual cleanup binary. */
    g_assert_true(g_spawn_command_line_sync("./safeguard --restore", NULL, NULL, &result, NULL));
    g_assert_true(g_spawn_check_wait_status(result, NULL));
    g = read_group(unit);
    g_assert_nonnull(g);
    g_assert_false(g->frozen);
    g_assert_true(pause_group(g));
    for (int i = 0; i < 50 && !g->frozen; i++) { g_usleep(10000); refresh_group(g); }
    g_assert_true(end_group(g));
    free_group(g);
}

int main(int argc, char **argv) {
    g_autofree char *tmp = g_dir_make_tmp("guardtest-XXXXXX", NULL);
    g_assert_nonnull(tmp);
    if (!g_getenv("DBUS_SESSION_BUS_ADDRESS")) {
        g_autofree char *address = g_strdup_printf("unix:path=/run/user/%u/bus", getuid());
        g_setenv("DBUS_SESSION_BUS_ADDRESS", address, TRUE);
    }
    g_setenv("XDG_RUNTIME_DIR", tmp, TRUE);
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/memory/thresholds", thresholds);
    g_test_add_func("/groups/selection", selection);
    g_test_add_func("/groups/freezer", freezer);
    int result = g_test_run();
    g_autofree char *journal = g_build_filename(tmp, "safeguard", NULL);
    g_rmdir(journal);
    g_rmdir(tmp);
    return result;
}
