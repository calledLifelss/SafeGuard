#include "guard.h"
#include "ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <systemd/sd-daemon.h>
#include <unistd.h>

static int status(void) {
    Memory m;
    Settings settings;
    load_settings(&settings);
    if (!read_memory(&m)) return 1;
    g_print("%u MiB available of %u MiB. Recovery below %d MiB.\n",
            m.available, m.total, settings.trigger);
    g_autoptr(GPtrArray) groups = list_groups(settings.exclude);
    for (guint i = 0; i < groups->len; i++) {
        Group *g = g_ptr_array_index(groups, i);
        g_print("%6lu MiB  %-10s %s  (%s)\n", (unsigned long)(g->bytes / MIB),
                g->excluded ? "excluded" : g->frozen ? "frozen" : "eligible", g->name, g->unit);
    }
    g_free(settings.exclude);
    return 0;
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "--show";
    g_set_prgname("safeguard");
    g_set_application_name("SafeGuard");
    if (!strcmp(mode, "--status")) return status();
    if (!strcmp(mode, "--demo")) return run_ui(TRUE);
    if (!strcmp(mode, "--daemon")) {
        if (!g_getenv("NOTIFY_SOCKET") || sd_watchdog_enabled(0, NULL) <= 0) {
            g_printerr("Start the monitor through safeguard.service so crash recovery is active.\n");
            return 1;
        }
        if (!restore_groups()) return 1;
        return run_ui(FALSE);
    }
    if (!strcmp(mode, "--restore")) {
        if (g_getenv("SERVICE_RESULT") && strcmp(g_getenv("SERVICE_RESULT"), "success")) {
            g_autofree char *marker = g_build_filename(g_get_user_runtime_dir(), "safeguard-restart", NULL);
            g_file_set_contents(marker, "1", 1, NULL);
        }
        return restore_groups() ? 0 : 1;
    }
    if (!strcmp(mode, "--show")) {
        if (system("systemctl --user start safeguard.service") != 0) return 1;
        execlp("systemctl", "systemctl", "--user", "kill", "--kill-whom=main", "--signal=USR1", "safeguard.service", NULL);
    } else if (!strcmp(mode, "--resume")) {
        execlp("systemctl", "systemctl", "--user", "kill", "--kill-whom=main", "--signal=USR2", "safeguard.service", NULL);
    } else {
        g_print("Usage: safeguard [--show | --demo | --status | --resume]\n");
        return strcmp(mode, "--help") != 0;
    }
    return 1;
}
