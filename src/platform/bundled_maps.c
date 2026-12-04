#include "bundled_maps.h"

#include "core/dir.h"
#include "core/file.h"
#include "core/log.h"
#include "platform/file_manager.h"
#include "platform/platform.h"
#include "platform/prefs.h"

#include <stdio.h>
#include <string.h>

#define MAPS_DIR_NAME "duumviri-maps"
#define RECORD_FILE "duumviri-maps.txt" // in the player's configuration folder, one name a line
#define RECORD_SIZE 8192

static char record[RECORD_SIZE];

static int is_slash(char c)
{
    return c == '/' || c == '\\';
}

static const dir_listing *find_maps(const char *source)
{
    dir_find_files_with_extension(source, "map");
    return dir_append_files_with_extension("mapx");
}

static int has_maps(const char *source)
{
    return find_maps(source)->num_files > 0;
}

// beside the assets in use, or else where they are installed relative to the program: the
// assets may be ones the player keeps in the Caesar III folder
static int find_source(char *source)
{
    const char *assets = platform_file_manager_get_directory_for_location(PATH_LOCATION_ASSET, 0);
    size_t length = strlen(assets);
    while (length && is_slash(assets[length - 1])) {
        length--;
    }
    size_t name = strlen(ASSETS_DIR_NAME);
    if (length > name && strncmp(assets + length - name, ASSETS_DIR_NAME, name) == 0 &&
        is_slash(assets[length - name - 1]) &&
        snprintf(source, FILE_NAME_MAX, "%.*s%s/", (int) (length - name), assets, MAPS_DIR_NAME) < FILE_NAME_MAX &&
        has_maps(source)) {
        return 1;
    }
#if !defined(DUUMVIRI_BUNDLE) && !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
    static const char *const installed[] = {
        "", // macOS: the resources of the application
        "../share/augustus-game/" // Linux: beside the folder the program is in
    };
    const char *base = platform_get_base_path();
    for (int i = 0; base && i < 2; i++) {
        if (snprintf(source, FILE_NAME_MAX, "%s%s%s/", base, installed[i], MAPS_DIR_NAME) < FILE_NAME_MAX &&
            has_maps(source)) {
            return 1;
        }
    }
#endif
    return 0;
}

static void create_location(int location)
{
    const char *directory = platform_file_manager_get_directory_for_location(location, 0);
    if (*directory) {
        platform_file_manager_create_directory(directory, pref_user_dir(), 0);
    }
}

static void read_record(const char *path)
{
    size_t length = 0;
    FILE *fp = file_open(path, "rb");
    if (fp) {
        length = fread(record, 1, RECORD_SIZE - 1, fp);
        file_close(fp);
    }
    record[length] = 0;
}

static int is_recorded(const char *name)
{
    size_t length = strlen(name);
    for (const char *line = record; *line;) {
        size_t line_length = strcspn(line, "\r\n");
        if (line_length == length && strncmp(line, name, length) == 0) {
            return 1;
        }
        line += line_length;
        line += strspn(line, "\r\n");
    }
    return 0;
}

static void add_to_record(const char *path, const char *name)
{
    FILE *fp = file_open(path, "ab");
    if (fp) {
        fprintf(fp, "%s\n", name);
        file_close(fp);
    }
}

static void install(const char *source, const dir_listing *listing, int location, const char *record_path)
{
    for (int i = 0; i < listing->num_files; i++) {
        const char *name = listing->files[i].name;
        if (is_recorded(name)) {
            continue;
        }
        if (!dir_get_file_at_location(name, location)) {
            char from[FILE_NAME_MAX];
            char to[FILE_NAME_MAX];
            snprintf(from, FILE_NAME_MAX, "%s%s", source, name);
            snprintf(to, FILE_NAME_MAX, "%s", dir_append_location(name, location));
            if (!platform_file_manager_copy_file(from, to)) {
                log_error("Unable to copy a map that comes with the game to", to, 0);
                continue;
            }
            log_info("Added a map that comes with the game:", to, 0);
        }
        add_to_record(record_path, name);
    }
}

void platform_bundled_maps_install(void)
{
    static int done;
    if (done) {
        return;
    }
    done = 1;
    char source[FILE_NAME_MAX];
    if (!find_source(source)) {
        return; // no maps come with this copy of the game
    }
    create_location(PATH_LOCATION_CONFIG);
    create_location(PATH_LOCATION_SCENARIO);
    create_location(PATH_LOCATION_SAVEGAME);
    char record_path[FILE_NAME_MAX];
    snprintf(record_path, FILE_NAME_MAX, "%s", dir_append_location(RECORD_FILE, PATH_LOCATION_CONFIG));
    read_record(record_path);

    install(source, find_maps(source), PATH_LOCATION_SCENARIO, record_path);
    install(source, dir_find_files_with_extension(source, "svx"), PATH_LOCATION_SAVEGAME, record_path);
}
