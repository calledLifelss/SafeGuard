#pragma once

#include <glib.h>
#include <stdint.h>

#define MIB (1024ULL * 1024)
#define SECOND G_TIME_SPAN_SECOND

typedef struct {
    guint total, available, swap, swap_free; /* MiB */
} Memory;

typedef struct {
    int trigger, warning;
    char *exclude;
    gboolean system_monitor;
} Settings;

typedef struct {
    gboolean warned, disarmed;
    gint64 resume_time;
} Policy;

typedef enum { QUIET, WARN, RECOVER, EMERGENCY } Decision;

typedef struct {
    char *unit, *name, *icon;
    guint64 inode, bytes;
    guint processes;
    gboolean owned, excluded, frozen, gone;
} Group;

gboolean read_memory(Memory *m);
Decision evaluate(Policy *p, Settings *s, guint available, gint64 now);
void disarm(Policy *p, gint64 now);
void load_settings(Settings *s);
gboolean save_settings(Settings *s, GError **error);

const char *app_slice(void);
gboolean eligible(const char *unit, const char *exclude);
Group *read_group(const char *unit);
void free_group(gpointer data);
GPtrArray *list_groups(const char *exclude);
gboolean refresh_group(Group *group);
gboolean pause_group(Group *group);
gboolean resume_group(Group *group);
gboolean end_group(Group *group);
gboolean restore_groups(void);
