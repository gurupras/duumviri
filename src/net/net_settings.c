#include "net_settings.h"

#include "core/dir.h"
#include "core/file.h"
#include "core/log.h"

#include <stdio.h>
#include <string.h>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/stat.h>
#endif

#define FILE_NAME "augustus-net.ini"
#define MAX_SETTINGS 32
#define NAME_SIZE 48

typedef struct {
    char name[NAME_SIZE]; // "<transport id>.<key>"
    char value[NET_TARGET_MAX];
} setting;

typedef struct {
    setting entries[MAX_SETTINGS];
    int count;
} setting_list;

static struct {
    setting_list saved;
    setting_list overrides;
    int loaded;
    const char *path;
} data;

static setting *find(setting_list *list, const char *name)
{
    for (int i = 0; i < list->count; i++) {
        if (!strcmp(list->entries[i].name, name)) {
            return &list->entries[i];
        }
    }
    return 0;
}

static void put(setting_list *list, const char *name, const char *value)
{
    setting *s = find(list, name);
    if (!s) {
        if (list->count == MAX_SETTINGS) {
            return;
        }
        s = &list->entries[list->count++];
        snprintf(s->name, sizeof(s->name), "%s", name);
    }
    snprintf(s->value, sizeof(s->value), "%.*s", (int) strcspn(value, "\r\n"), value);
}

static void load(void)
{
    if (data.loaded) {
        return;
    }
    data.loaded = 1;
    const char *path = data.path ? data.path : dir_get_file_at_location(FILE_NAME, PATH_LOCATION_CONFIG);
    FILE *fp = path ? file_open(path, "rt") : 0;
    if (!fp) {
        return;
    }
    char line[NAME_SIZE + NET_TARGET_MAX + 2];
    while (fgets(line, sizeof(line), fp)) {
        char *equals = strchr(line, '=');
        if (equals) {
            *equals = 0;
            put(&data.saved, line, equals + 1);
        }
    }
    file_close(fp);
}

static int save(void)
{
    const char *path = data.path ? data.path : dir_append_location(FILE_NAME, PATH_LOCATION_CONFIG);
    FILE *fp = path ? file_open(path, "wt") : 0;
    if (!fp) {
        log_error("Unable to write the network settings", FILE_NAME, 0);
        return 0;
    }
#if defined(__unix__) || defined(__APPLE__)
    chmod(path, S_IRUSR | S_IWUSR); // before anything secret is in it
#endif
    for (int i = 0; i < data.saved.count; i++) {
        fprintf(fp, "%s=%s\n", data.saved.entries[i].name, data.saved.entries[i].value);
    }
    file_close(fp);
    return 1;
}

static void full_name(const char *transport_id, const char *key, char name[NAME_SIZE])
{
    snprintf(name, NAME_SIZE, "%s.%s", transport_id, key);
}

const char *net_settings_get(const net_transport *transport, const char *key)
{
    char name[NAME_SIZE];
    full_name(transport->id, key, name);
    setting *s = find(&data.overrides, name);
    if (!s) {
        load();
        s = find(&data.saved, name);
    }
    if (s) {
        return s->value;
    }
    for (int i = 0; i < transport->num_fields; i++) {
        if (!strcmp(transport->fields[i].key, key)) {
            return transport->fields[i].initial;
        }
    }
    return "";
}

int net_settings_set(const net_transport *transport, const char *key, const char *value)
{
    char name[NAME_SIZE];
    full_name(transport->id, key, name);
    load();
    put(&data.saved, name, value);
    // what the player just typed counts, whatever the command line said
    setting *s = find(&data.overrides, name);
    if (s) {
        *s = data.overrides.entries[--data.overrides.count];
    }
    return save();
}

void net_settings_override(const char *transport_id, const char *key, const char *value)
{
    char name[NAME_SIZE];
    full_name(transport_id, key, name);
    put(&data.overrides, name, value);
}

void net_settings_use_file(const char *path)
{
    data.path = path;
    data.loaded = 0;
    data.saved.count = 0;
}

int net_settings_apply_arguments(const char *file, const char *server, const char *password_file, int relay_only)
{
    if (file) {
        net_settings_use_file(file);
    }
    if (server) {
        net_settings_override("online", "server", server);
    }
    if (relay_only) {
        net_settings_override("online", "relay", "1");
    }
    if (password_file) {
        FILE *fp = file_open(password_file, "rt");
        char password[NET_TARGET_MAX];
        int read = fp && fgets(password, sizeof(password), fp) != 0;
        if (fp) {
            file_close(fp);
        }
        if (!read) {
            return 0;
        }
        net_settings_override("online", "password", password);
    }
    return 1;
}
