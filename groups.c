#define _GNU_SOURCE
#include "guard.h"
#include <fcntl.h>
#include <gio/gdesktopappinfo.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <stdio.h>
#include <sys/pidfd.h>
#include <sys/stat.h>
#include <unistd.h>

const char *app_slice(void) {
    static char *dir;
    if (!dir) dir = g_strdup_printf("/sys/fs/cgroup/user.slice/user-%u.slice/user@%u.service/app.slice",
                                    getuid(), getuid());
    return dir;
}

static gboolean valid_unit(const char *unit) {
    if (!unit || strpbrk(unit, "/\n\r\t") || !g_utf8_validate(unit, -1, NULL)) return FALSE;
    if (g_str_has_prefix(unit, "app-"))
        return g_str_has_suffix(unit, ".scope") || g_str_has_suffix(unit, ".service");
    return g_str_has_prefix(unit, "dbus-:") && g_str_has_suffix(unit, ".service");
}

static char *desktop_id(const char *unit) {
    const char *start = unit + 4;
    if (g_str_has_prefix(unit, "dbus-:")) {
        start = strchr(unit + strlen("dbus-:"), '-');
        if (!start) return NULL;
        start++;
    } else if (g_str_has_prefix(start, "flatpak-")) start += 8;
    const char *end = strchr(start, '@');
    if (!end && g_str_has_suffix(unit, ".scope")) end = strrchr(start, '-');
    if (!end) end = strrchr(start, '.');
    if (!end || end <= start) return NULL;
    g_autofree char *raw = g_strndup(start, end - start);
    g_auto(GStrv) parts = g_strsplit(raw, "\\x2d", -1);
    g_autofree char *id = g_strjoinv("-", parts);
    return g_str_has_suffix(id, ".desktop") ? g_strdup(id) : g_strconcat(id, ".desktop", NULL);
}

gboolean eligible(const char *unit, const char *exclude) {
    if (!valid_unit(unit)) return FALSE;
    static const char *protected[] = {
        "@autostart", "safeguard", "plasma", "systemmonitor", "system-monitor", "ksysguard",
        "kwin", "kded", "kscreen", "ksmserver", "kglobalaccel", "kwallet", "kactivity",
        "kaccess", "polkit", "portal", "dbus-daemon", "pipewire", "wireplumber", "pulseau",
        "networkmanager", "connective", "vpn", "proxy", "sing-box", "clash", "hiddify",
        "ssh-agent", "xwayland", "fcitx", "ibus-", "atspi", "org.a11y", "kdeconnect",
        "org.kde.krunner", "powerdevil", "xdg-desktop", "gpg-agent", "keyring", NULL
    };
    g_autofree char *lower = g_ascii_strdown(unit, -1);
    for (int i = 0; protected[i]; i++) if (strstr(lower, protected[i])) return FALSE;
    if (g_str_has_prefix(unit, "dbus-:")) {
        g_autofree char *id = desktop_id(unit);
        g_autoptr(GDesktopAppInfo) app = id ? g_desktop_app_info_new(id) : NULL;
        if (!app || !g_app_info_should_show(G_APP_INFO(app))) return FALSE;
    }
    if (exclude && *exclude) {
        g_autofree char *patterns = g_ascii_strdown(exclude, -1);
        g_auto(GStrv) items = g_strsplit(patterns, ",", -1);
        for (int i = 0; items[i]; i++) {
            char *word = g_strstrip(items[i]);
            if (*word && strstr(lower, word)) return FALSE;
        }
    }
    return TRUE;
}

/* Operate relative to an open cgroup directory. A replacement with the same
 * unit name must never inherit the actions or journal of its predecessor. */
static int open_group(Group *g) {
    if (!valid_unit(g->unit)) return -1;
    g_autofree char *path = g_build_filename(app_slice(), g->unit, NULL);
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW);
    struct stat st;
    if (fd < 0) {
        if (errno == ENOENT) g->gone = TRUE;
        return -1;
    }
    if (fstat(fd, &st) < 0) { close(fd); return -1; }
    if (g->inode && g->inode != st.st_ino) {
        g->gone = TRUE;
        close(fd);
        return -1;
    }
    g->inode = st.st_ino;
    return fd;
}

static gboolean read_at(int dir, const char *file, char *buf, size_t size) {
    int fd = openat(dir, file, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return FALSE;
    ssize_t len = read(fd, buf, size - 1);
    close(fd);
    if (len <= 0) return FALSE;
    buf[len] = 0;
    return TRUE;
}

static gboolean set_freeze(int dir, const char *value) {
    int fd = openat(dir, "cgroup.freeze", O_WRONLY | O_CLOEXEC);
    if (fd < 0) return FALSE;
    gboolean ok = write(fd, value, 1) == 1;
    close(fd);
    return ok;
}

static gboolean update(Group *g, int dir) {
    char buf[256];
    if (!read_at(dir, "cgroup.events", buf, sizeof buf)) return FALSE;
    g->frozen = strstr(buf, "frozen 1") != NULL;
    if (!strstr(buf, "populated 1")) return FALSE;
    if (!read_at(dir, "memory.current", buf, sizeof buf)) return FALSE;
    g->bytes = g_ascii_strtoull(buf, NULL, 10);
    g->processes = 0;
    int fd = openat(dir, "cgroup.procs", O_RDONLY | O_CLOEXEC);
    FILE *pids = fd < 0 ? NULL : fdopen(fd, "r");
    if (pids) {
        while (fgets(buf, sizeof buf, pids)) g->processes++;
        fclose(pids);
    } else if (fd >= 0) close(fd);
    return TRUE;
}

gboolean refresh_group(Group *g) {
    int dir = open_group(g);
    if (dir < 0) return FALSE;
    gboolean ok = update(g, dir);
    close(dir);
    return ok;
}

Group *read_group(const char *unit) {
    Group *g = g_new0(Group, 1);
    g->unit = g_strdup(unit);
    if (!refresh_group(g)) { free_group(g); return NULL; }
    g_autofree char *id = desktop_id(unit);
    g_autoptr(GDesktopAppInfo) app = id ? g_desktop_app_info_new(id) : NULL;
    if (app) {
        g->name = g_strdup(g_app_info_get_display_name(G_APP_INFO(app)));
        g->icon = g_desktop_app_info_get_string(app, "Icon");
    } else {
        g->name = id ? g_strndup(id, strlen(id) - strlen(".desktop")) : g_strdup(unit);
        if (!g_strcmp0(g->name, "ai.opencode")) {
            g_free(g->name);
            g->name = g_strdup("OpenCode");
        }
    }
    return g;
}

void free_group(gpointer data) {
    Group *g = data;
    g_free(g->unit);
    g_free(g->name);
    g_free(g->icon);
    g_free(g);
}

static gint by_memory(gconstpointer a, gconstpointer b) {
    const Group *x = *(Group * const *)a, *y = *(Group * const *)b;
    return (x->bytes < y->bytes) - (x->bytes > y->bytes);
}

GPtrArray *list_groups(const char *exclude) {
    GPtrArray *groups = g_ptr_array_new_with_free_func(free_group);
    g_autoptr(GDir) dir = g_dir_open(app_slice(), 0, NULL);
    if (!dir) return groups;
    const char *unit;
    while ((unit = g_dir_read_name(dir))) {
        if (!eligible(unit, NULL)) continue;
        Group *g = read_group(unit);
        if (!g) continue;
        g->excluded = !eligible(unit, exclude);
        g_ptr_array_add(groups, g);
    }
    g_ptr_array_sort(groups, by_memory);
    return groups;
}

static char *journal_path(guint64 inode) {
    return g_strdup_printf("%s/safeguard/%" G_GUINT64_FORMAT, g_get_user_runtime_dir(), inode);
}

gboolean pause_group(Group *g) {
    if (g->owned || g->excluded || !eligible(g->unit, NULL)) return FALSE;
    g_autofree char *self = NULL;
    if (!g_file_get_contents("/proc/self/cgroup", &self, NULL, NULL) || strstr(self, g->unit)) return FALSE;
    int dir = open_group(g);
    if (dir < 0) return FALSE;
    char state[8];
    gboolean ok = update(g, dir) && !g->frozen &&
                  read_at(dir, "cgroup.freeze", state, sizeof state) && state[0] == '0';
    if (ok) {
        g_autofree char *marker = journal_path(g->inode);
        g_autofree char *parent = g_path_get_dirname(marker);
        ok = g_mkdir_with_parents(parent, 0700) == 0 &&
             g_file_set_contents(marker, g->unit, -1, NULL);
        if (ok && !set_freeze(dir, "1")) {
            g_unlink(marker);
            ok = FALSE;
        }
    }
    close(dir);
    g->owned = ok;
    return ok;
}

gboolean resume_group(Group *g) {
    if (!g->owned) return TRUE;
    int dir = open_group(g);
    gboolean ok = dir < 0 ? g->gone : set_freeze(dir, "0");
    if (dir >= 0) close(dir);
    if (ok) {
        g_autofree char *marker = journal_path(g->inode);
        g_unlink(marker);
        g->owned = g->frozen = FALSE;
    }
    return ok;
}

gboolean restore_groups(void) {
    g_autofree char *base = g_build_filename(g_get_user_runtime_dir(), "safeguard", NULL);
    g_autoptr(GDir) dir = g_dir_open(base, 0, NULL);
    if (!dir) return !g_file_test(base, G_FILE_TEST_EXISTS);
    const char *entry;
    gboolean ok = TRUE;
    while ((entry = g_dir_read_name(dir))) {
        guint64 inode;
        if (!g_ascii_string_to_unsigned(entry, 10, 1, G_MAXUINT64, &inode, NULL)) continue;
        g_autofree char *path = g_build_filename(base, entry, NULL);
        g_autofree char *unit = NULL;
        if (!g_file_get_contents(path, &unit, NULL, NULL) || !valid_unit(unit)) { ok = FALSE; continue; }
        Group g = {.unit = unit, .inode = inode, .owned = TRUE};
        if (!resume_group(&g)) { g_warning("Could not resume %s", unit); ok = FALSE; }
    }
    return ok;
}

/* Only explicitly confirmed, still-paused groups can receive SIGTERM. Pin
 * each PID before checking membership so PID reuse cannot redirect a signal. */
gboolean end_group(Group *g) {
    if (!g->owned || !refresh_group(g) || !g->frozen) return FALSE;
    int dir = open_group(g);
    if (dir < 0) return FALSE;
    int fd = openat(dir, "cgroup.procs", O_RDONLY | O_CLOEXEC);
    close(dir);
    if (fd < 0) return FALSE;
    FILE *pids = fdopen(fd, "r");
    if (!pids) { close(fd); return FALSE; }
    g_autofree char *expected = g_strdup_printf("0::%s/%s\n", app_slice() + strlen("/sys/fs/cgroup"), g->unit);
    int pid;
    gboolean sent = FALSE;
    while (fscanf(pids, "%d", &pid) == 1) {
        int handle = pidfd_open(pid, 0);
        if (handle < 0) continue;
        g_autofree char *path = g_strdup_printf("/proc/%d/cgroup", pid);
        g_autofree char *membership = NULL;
        if (g_file_get_contents(path, &membership, NULL, NULL) && !strcmp(membership, expected) &&
            pidfd_send_signal(handle, SIGTERM, NULL, 0) == 0) sent = TRUE;
        close(handle);
    }
    fclose(pids);
    return resume_group(g) && sent;
}
