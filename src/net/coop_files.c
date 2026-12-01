#include "coop_files.h"

#include "core/dir.h"
#include "core/encoding.h"
#include "core/file.h"
#include "core/log.h"
#include "empire/empire.h"
#include "game/campaign.h"
#include "game/campaign/file.h"
#include "platform/file_manager.h"
#include "platform/prefs.h"
#include "scenario/custom_messages.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CAMPAIGNS_PREFIX "campaigns/"
#define COMMUNITY_PREFIX "community/"
// where a campaign gathers until all of it has arrived: hidden, so the game does not list it
#define RECEIVING_FOLDER ".receiving"
// what a community file is called until it and the rest have arrived
#define RECEIVING_SUFFIX ".coop-part"
#define MAX_DEPTH 8 // folders and file name in a path
#define HASH_START UINT64_C(14695981039346656037) // FNV-1a
#define HASH_PRIME UINT64_C(1099511628211)

static const char *CAMPAIGN_EXTENSIONS[] = {
    "xml", "map", "mapx", "sav", "svx", "png", "mp3", "wav", "ogg", "webm", "mpg", "smk", 0
};
static const char *IMAGE_EXTENSIONS[] = { "png", 0 };
static const char *AUDIO_EXTENSIONS[] = { "mp3", "wav", "ogg", 0 };
static const char *VIDEO_EXTENSIONS[] = { "webm", "mpg", "smk", 0 };

static struct {
    const coop_file_list *list;
    uint8_t *wanted;
    int index;
    uint32_t offset;
    uint32_t sent;
    uint32_t total;
    FILE *stream;
} sending;

static struct {
    const coop_file_list *list;
    uint8_t *wanted;
    int index;
    uint32_t offset;
    uint64_t hash;
    uint32_t received;
    uint32_t total;
    FILE *stream;
} receiving;

static uint64_t add_to_hash(uint64_t hash, const uint8_t *data, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        hash = (hash ^ data[i]) * HASH_PRIME;
    }
    return hash;
}

static int starts_with(const char *text, const char *start)
{
    return strncmp(text, start, strlen(start)) == 0;
}

static int has_one_of_extensions(const char *filename, const char **extensions)
{
    for (int i = 0; extensions[i]; i++) {
        if (file_has_extension(filename, extensions[i])) {
            return 1;
        }
    }
    return 0;
}

// Windows keeps these names for devices, whatever follows the first dot
static int is_device_name(const char *name)
{
    static const char *DEVICES[] = { "con", "prn", "aux", "nul", "conin$", "conout$", 0 };
    size_t length = strcspn(name, ".");
    while (length && name[length - 1] == ' ') {
        length--;
    }
    for (int i = 0; DEVICES[i]; i++) {
        if (length == strlen(DEVICES[i]) &&
            platform_file_manager_compare_filename_prefix(name, DEVICES[i], (int) length) == 0) {
            return 1;
        }
    }
    if (length < 4 || (platform_file_manager_compare_filename_prefix(name, "com", 3) != 0 &&
        platform_file_manager_compare_filename_prefix(name, "lpt", 3) != 0)) {
        return 0;
    }
    if (length == 4) {
        return name[3] >= '0' && name[3] <= '9';
    }
    // the digits one to three also count when written raised
    const uint8_t *digit = (const uint8_t *) &name[3];
    return length == 5 && digit[0] == 0xc2 && (digit[1] == 0xb9 || digit[1] == 0xb2 || digit[1] == 0xb3);
}

static int is_allowed_name(const char *name)
{
    size_t length = strlen(name);
    if (!length || name[0] == '.' || name[length - 1] == '.' || name[length - 1] == ' ') {
        return 0;
    }
    for (size_t i = 0; i < length; i++) {
        uint8_t c = (uint8_t) name[i];
        if (c < 0x20 || c == 0x7f || strchr("\\:*?\"<>|", c)) {
            return 0;
        }
    }
    return !is_device_name(name);
}

int coop_files_path_is_allowed(const char *path)
{
    char parts_text[COOP_FILES_MAX_PATH];
    if (!path || strlen(path) >= sizeof(parts_text)) {
        return 0;
    }
    strcpy(parts_text, path);
    const char *parts[MAX_DEPTH + 1];
    int num_parts = 0;
    char *part = parts_text;
    while (part) {
        if (num_parts > MAX_DEPTH) {
            return 0;
        }
        char *slash = strchr(part, '/');
        if (slash) {
            *slash = 0;
        }
        if (!is_allowed_name(part)) {
            return 0;
        }
        parts[num_parts++] = part;
        part = slash ? slash + 1 : 0;
    }
    if (num_parts < 2 || num_parts > MAX_DEPTH) {
        return 0;
    }
    const char *name = parts[num_parts - 1];
    if (strcmp(parts[0], "campaigns") == 0) {
        // a campaign is one packed file, or a folder, which must not look like the former
        if (num_parts == 2) {
            return file_has_extension(name, "campaign");
        }
        return !file_has_extension(parts[1], "campaign") && has_one_of_extensions(name, CAMPAIGN_EXTENSIONS);
    }
    if (strcmp(parts[0], "community") != 0 || num_parts < 3) {
        return 0;
    }
    if (strcmp(parts[1], "image") == 0) {
        return has_one_of_extensions(name, IMAGE_EXTENSIONS);
    }
    if (strcmp(parts[1], "audio") == 0) {
        return has_one_of_extensions(name, AUDIO_EXTENSIONS);
    }
    if (strcmp(parts[1], "video") == 0) {
        return has_one_of_extensions(name, VIDEO_EXTENSIONS);
    }
    return 0;
}

static struct {
    const char *wanted;
    char found[FILE_NAME_MAX];
    int exact;
} search;

static int match_name(const char *name, long unused)
{
    if (strcmp(name, search.wanted) == 0) {
        snprintf(search.found, FILE_NAME_MAX, "%s", name);
        search.exact = 1;
        return LIST_MATCH;
    }
    if (!search.found[0] && platform_file_manager_compare_filename(name, search.wanted) == 0) {
        snprintf(search.found, FILE_NAME_MAX, "%s", name);
    }
    return LIST_CONTINUE;
}

// The name something in a folder goes by on disk, preferring the exact one over one in another case
static const char *find_in_folder(const char *folder, const char *name, int type)
{
    search.wanted = name;
    search.found[0] = 0;
    search.exact = 0;
    platform_file_manager_list_directory_contents(folder, type, 0, match_name);
    return search.found[0] ? search.found : 0;
}

/**
 * Where a file of an allowed path belongs on this computer. Folders and files that exist keep
 * the case they have there.
 * @return Whether the whole path exists already, or -1 if it is too long
 */
static int resolve_path(char *full_path, const char *path)
{
    int location = starts_with(path, CAMPAIGNS_PREFIX) ? PATH_LOCATION_CAMPAIGN : PATH_LOCATION_COMMUNITY;
    int length = snprintf(full_path, FILE_NAME_MAX, "%s",
        platform_file_manager_get_directory_for_location(location, 0));
    int exists = 1;
    char name[COOP_FILES_MAX_PATH];
    const char *part = strchr(path, '/');
    while (part && length < FILE_NAME_MAX) {
        part++;
        const char *next = strchr(part, '/');
        snprintf(name, sizeof(name), "%.*s", next ? (int) (next - part) : (int) strlen(part), part);
        const char *on_disk = exists ? find_in_folder(full_path, name, next ? TYPE_DIR : TYPE_FILE) : 0;
        exists = on_disk != 0;
        int has_slash = length && full_path[length - 1] == '/';
        length += snprintf(&full_path[length], FILE_NAME_MAX - length, "%s%s",
            has_slash || !length ? "" : "/", on_disk ? on_disk : name);
        part = next;
    }
    return length < FILE_NAME_MAX ? exists : -1;
}

static int hash_file(const char *filename, uint32_t max_size, uint32_t *size, uint64_t *hash)
{
    FILE *fp = file_open(filename, "rb");
    if (!fp) {
        return 0;
    }
    static uint8_t chunk[COOP_FILES_CHUNK_SIZE];
    uint64_t total = 0;
    uint64_t result = HASH_START;
    size_t length;
    while (total <= max_size && (length = fread(chunk, 1, sizeof(chunk), fp)) > 0) {
        total += length;
        result = add_to_hash(result, chunk, length);
    }
    int failed = ferror(fp) || total > max_size;
    file_close(fp);
    if (failed) {
        return 0;
    }
    *size = (uint32_t) total;
    *hash = result;
    return 1;
}

void coop_files_clear(coop_file_list *list)
{
    free(list->files);
    memset(list, 0, sizeof(*list));
}

static int contains(const coop_file_list *list, const char *path)
{
    for (int i = 0; i < list->count; i++) {
        if (platform_file_manager_compare_filename(list->files[i].path, path) == 0) {
            return 1;
        }
    }
    return 0;
}

static coop_file *new_file(coop_file_list *list)
{
    // grows in doubling steps
    if (!(list->count & (list->count - 1))) {
        int capacity = list->count ? list->count * 2 : 1;
        coop_file *files = realloc(list->files, capacity * sizeof(coop_file));
        if (!files) {
            return 0;
        }
        list->files = files;
    }
    coop_file *file = &list->files[list->count];
    memset(file, 0, sizeof(*file));
    return file;
}

static int add_file(coop_file_list *list, const char *full_path, const char *path)
{
    if (!coop_files_path_is_allowed(path)) {
        log_info("Co-op: not a file that can be sent:", path, 0);
        return 1;
    }
    if (contains(list, path)) {
        return 1;
    }
    coop_file *file = list->count < COOP_FILES_MAX_COUNT ? new_file(list) : 0;
    if (!file || !hash_file(full_path, COOP_FILES_MAX_TOTAL_SIZE - list->total_size, &file->size, &file->hash)) {
        log_error("Co-op: too much to send, or unable to read", path, 0);
        return 0;
    }
    snprintf(file->path, sizeof(file->path), "%s", path);
    list->total_size += file->size;
    list->count++;
    return 1;
}

typedef struct {
    char **names;
    int count;
} name_list;

static name_list *listing;

static int collect_name(const char *name, long unused)
{
    char **names = realloc(listing->names, (listing->count + 1) * sizeof(char *));
    if (!names) {
        return LIST_CONTINUE;
    }
    listing->names = names;
    size_t length = strlen(name) + 1;
    names[listing->count] = malloc(length);
    if (names[listing->count]) {
        memcpy(names[listing->count], name, length);
        listing->count++;
    }
    return LIST_CONTINUE;
}

static int compare_names(const void *a, const void *b)
{
    return strcmp(*(char * const *) a, *(char * const *) b);
}

static void list_folder(const char *folder, int type, name_list *result)
{
    result->names = 0;
    result->count = 0;
    listing = result;
    platform_file_manager_list_directory_contents(folder, type, 0, collect_name);
    // the same files give the same list every time
    if (result->count) {
        qsort(result->names, result->count, sizeof(char *), compare_names);
    }
}

static void free_names(name_list *list)
{
    for (int i = 0; i < list->count; i++) {
        free(list->names[i]);
    }
    free(list->names);
}

static int add_folder(coop_file_list *list, const char *folder, const char *path, int depth)
{
    static const int TYPES[] = { TYPE_FILE, TYPE_DIR };
    int result = 1;
    for (int t = 0; t < 2 && result; t++) {
        int type = TYPES[t];
        name_list names;
        list_folder(folder, type, &names);
        for (int i = 0; i < names.count && result; i++) {
            char full_path[FILE_NAME_MAX];
            char file_path[COOP_FILES_MAX_PATH];
            if (snprintf(full_path, sizeof(full_path), "%s/%s", folder, names.names[i]) >= (int) sizeof(full_path) ||
                snprintf(file_path, sizeof(file_path), "%s/%s", path, names.names[i]) >= (int) sizeof(file_path)) {
                log_info("Co-op: name too long to send:", names.names[i], 0);
                continue;
            }
            if (type == TYPE_FILE) {
                result = add_file(list, full_path, file_path);
            } else if (depth + 1 < MAX_DEPTH) {
                result = add_folder(list, full_path, file_path, depth + 1);
            }
        }
        free_names(&names);
    }
    return result;
}

static void collect_campaign(coop_file_list *list)
{
    if (!game_campaign_is_active() || !game_campaign_is_custom()) {
        return;
    }
    const char *name = game_campaign_get_name();
    char path[COOP_FILES_MAX_PATH];
    char full_path[FILE_NAME_MAX];
    if (strchr(name, '/') || snprintf(path, sizeof(path), CAMPAIGNS_PREFIX "%s", name) >= (int) sizeof(path)) {
        log_info("Co-op: not a campaign that can be sent:", name, 0);
        return;
    }
    int is_packed = file_has_extension(name, "campaign");
    int complete;
    if (is_packed) {
        complete = resolve_path(full_path, path) == 1 && add_file(list, full_path, path);
    } else {
        const char *directory = platform_file_manager_get_directory_for_location(PATH_LOCATION_CAMPAIGN, 0);
        char campaigns[FILE_NAME_MAX];
        snprintf(campaigns, sizeof(campaigns), "%s", directory);
        const char *on_disk = find_in_folder(campaigns, name, TYPE_DIR);
        complete = on_disk &&
            snprintf(full_path, sizeof(full_path), "%s%s", campaigns, on_disk) < (int) sizeof(full_path) &&
            add_folder(list, full_path, path, 2);
    }
    // half a campaign is no use to anyone
    if (!complete) {
        log_error("Co-op: unable to offer the campaign", name, 0);
        coop_files_clear(list);
    }
}

static void add_community_file(coop_file_list *list, const char *kind, const char *name)
{
    char within_campaign[FILE_NAME_MAX];
    snprintf(within_campaign, sizeof(within_campaign), CAMPAIGNS_DIRECTORY "/%s/%s", kind, name);
    // the campaign's own file wins, and travels with the campaign
    if (game_campaign_has_file(within_campaign)) {
        return;
    }
    char path[COOP_FILES_MAX_PATH];
    char full_path[FILE_NAME_MAX];
    // checked before looking, as the name comes from a map that may be anyone's
    if (snprintf(path, sizeof(path), COMMUNITY_PREFIX "%s/%s", kind, name) >= (int) sizeof(path) ||
        !coop_files_path_is_allowed(path) || resolve_path(full_path, path) != 1) {
        return;
    }
    add_file(list, full_path, path);
}

// A file a map names, in the game's characters
static void add_named_file(coop_file_list *list, const char *kind, const uint8_t *game_name)
{
    for (int decomposed = 0; decomposed <= encoding_system_uses_decomposed(); decomposed++) {
        char name[FILE_NAME_MAX];
        encoding_to_utf8(game_name, name, sizeof(name), decomposed);
        for (char *c = name; *c; c++) {
            if (*c == '\\') {
                *c = '/';
            }
        }
        add_community_file(list, kind, name);
        // a video may be played from a file of the same name in another format
        char *dot = strrchr(name, '.');
        if (dot && strcmp(kind, "video") == 0) {
            for (int i = 0; VIDEO_EXTENSIONS[i]; i++) {
                char other[FILE_NAME_MAX];
                snprintf(other, sizeof(other), "%.*s.%s", (int) (dot - name), name, VIDEO_EXTENSIONS[i]);
                add_community_file(list, kind, other);
            }
        }
    }
}

static void add_linked_file(coop_file_list *list, const char *kind, const custom_media_t *media)
{
    if (media && media->filename && media->filename->text) {
        add_named_file(list, kind, media->filename->text);
    }
}

// A picture named by a map. "group:image" is one that comes with the game
static void add_picture(coop_file_list *list, const uint8_t *text, size_t length)
{
    uint8_t name[FILE_NAME_MAX];
    if (length < sizeof(name) && !memchr(text, ':', length)) {
        memcpy(name, text, length);
        name[length] = 0;
        add_named_file(list, "image", name);
    }
}

// Pictures a message's text shows, as in "@G[name.png]"
static void add_pictures_in_text(coop_file_list *list, const uint8_t *text)
{
    const char *cursor = (const char *) text;
    while (cursor && (cursor = strstr(cursor, "@G[")) != 0) {
        cursor += 3;
        const char *end = strchr(cursor, ']');
        if (!end) {
            return;
        }
        add_picture(list, (const uint8_t *) cursor, end - cursor);
        cursor = end;
    }
}

// A background picture is named with or without brackets
static void add_background_picture(coop_file_list *list, const custom_media_t *media)
{
    if (!media || !media->filename || !media->filename->text) {
        return;
    }
    const char *name = (const char *) media->filename->text;
    const char *end = name[0] == '[' ? strchr(name, ']') : 0;
    if (end) {
        name++;
    } else {
        end = name + strlen(name);
    }
    add_picture(list, (const uint8_t *) name, end - name);
}

void coop_files_collect(coop_file_list *list)
{
    coop_files_clear(list);
    collect_campaign(list);
    for (int id = 1; id <= custom_messages_count(); id++) {
        custom_message_t *message = custom_messages_get(id);
        if (!message) {
            continue;
        }
        add_linked_file(list, "video", message->linked_media[CUSTOM_MEDIA_VIDEO]);
        add_linked_file(list, "audio", message->linked_media[CUSTOM_MEDIA_SOUND]);
        add_linked_file(list, "audio", message->linked_media[CUSTOM_MEDIA_SPEECH]);
        add_linked_file(list, "audio", message->linked_background_music);
        add_background_picture(list, message->linked_media[CUSTOM_MEDIA_BACKGROUND_IMAGE]);
        add_pictures_in_text(list, custom_messages_get_text(message));
    }
    const char *empire_picture = empire_get_image_path();
    if (empire_picture && *empire_picture) {
        add_community_file(list, "image", empire_picture);
    }
}

int coop_files_are_same(const coop_file_list *a, const coop_file_list *b)
{
    if (a->count != b->count) {
        return 0;
    }
    for (int i = 0; i < a->count; i++) {
        if (a->files[i].size != b->files[i].size || a->files[i].hash != b->files[i].hash ||
            strcmp(a->files[i].path, b->files[i].path) != 0) {
            return 0;
        }
    }
    return 1;
}

size_t coop_files_list_size(const coop_file_list *list)
{
    size_t size = 4;
    for (int i = 0; i < list->count; i++) {
        size += 2 + strlen(list->files[i].path) + 4 + 8;
    }
    return size;
}

void coop_files_write_list(buffer *buf, const coop_file_list *list)
{
    buffer_write_u32(buf, list->count);
    for (int i = 0; i < list->count; i++) {
        const coop_file *file = &list->files[i];
        uint16_t length = (uint16_t) strlen(file->path);
        buffer_write_u16(buf, length);
        buffer_write_raw(buf, file->path, length);
        buffer_write_u32(buf, file->size);
        buffer_write_u32(buf, (uint32_t) file->hash);
        buffer_write_u32(buf, (uint32_t) (file->hash >> 32));
    }
}

// All the campaign files of a list have to belong to one campaign
static int is_same_campaign(const char *path, const char *other)
{
    size_t prefix = strlen(CAMPAIGNS_PREFIX);
    size_t length = strcspn(path + prefix, "/") + prefix;
    return strncmp(path, other, length) == 0 && path[length] == other[length];
}

static int read_file_entry(buffer *buf, coop_file_list *list)
{
    uint16_t length = buffer_read_u16(buf);
    coop_file *file = length && length < COOP_FILES_MAX_PATH ? new_file(list) : 0;
    if (!file || buffer_read_raw(buf, file->path, length) != length || strlen(file->path) != length) {
        return 0;
    }
    file->size = buffer_read_u32(buf);
    file->hash = buffer_read_u32(buf);
    file->hash |= (uint64_t) buffer_read_u32(buf) << 32;
    if (buf->overflow || !coop_files_path_is_allowed(file->path) || contains(list, file->path) ||
        file->size > COOP_FILES_MAX_TOTAL_SIZE - list->total_size) {
        return 0;
    }
    if (starts_with(file->path, CAMPAIGNS_PREFIX)) {
        // the list may have moved as it grew
        int first = 0;
        while (first < list->count && !starts_with(list->files[first].path, CAMPAIGNS_PREFIX)) {
            first++;
        }
        if (first < list->count && !is_same_campaign(list->files[first].path, file->path)) {
            return 0;
        }
    }
    list->total_size += file->size;
    list->count++;
    return 1;
}

int coop_files_read_list(buffer *buf, coop_file_list *list)
{
    coop_files_clear(list);
    uint32_t count = buffer_read_u32(buf);
    int valid = !buf->overflow && count <= COOP_FILES_MAX_COUNT;
    for (uint32_t i = 0; valid && i < count; i++) {
        valid = read_file_entry(buf, list);
    }
    if (!valid || buf->index != buf->size) {
        coop_files_clear(list);
        return 0;
    }
    return 1;
}

// "campaigns/<name>/..." gives "<name>"
static void get_campaign_name(char *name, const char *path)
{
    path += strlen(CAMPAIGNS_PREFIX);
    snprintf(name, COOP_FILES_MAX_PATH, "%.*s", (int) strcspn(path, "/"), path);
}

static int campaign_exists(const char *name)
{
    char directory[FILE_NAME_MAX];
    snprintf(directory, sizeof(directory), "%s",
        platform_file_manager_get_directory_for_location(PATH_LOCATION_CAMPAIGN, 0));
    return find_in_folder(directory, name, TYPE_ANY) != 0;
}

void coop_files_get_name(const coop_file_list *list, int index, char *name)
{
    const char *path = list->files[index].path;
    if (starts_with(path, CAMPAIGNS_PREFIX)) {
        get_campaign_name(name, path);
    } else {
        snprintf(name, COOP_FILES_MAX_PATH, "%s", path);
    }
}

coop_files_state coop_files_check(const coop_file_list *list, uint8_t *wanted, int *first, int *others)
{
    memset(wanted, 0, list->count);
    *first = -1;
    *others = 0;
    int has_campaign = -1;
    for (int i = 0; i < list->count; i++) {
        const coop_file *file = &list->files[i];
        char full_path[FILE_NAME_MAX];
        if (!starts_with(file->path, CAMPAIGNS_PREFIX)) {
            if (resolve_path(full_path, file->path) != 1) {
                wanted[i] = 1;
                if (*first < 0) {
                    *first = i;
                } else {
                    (*others)++;
                }
            }
            continue;
        }
        char campaign[COOP_FILES_MAX_PATH];
        get_campaign_name(campaign, file->path);
        if (has_campaign < 0) {
            has_campaign = campaign_exists(campaign);
        }
        if (!has_campaign) {
            wanted[i] = 1;
            if (*first < 0) {
                *first = i;
            } else if (!starts_with(list->files[*first].path, CAMPAIGNS_PREFIX)) {
                // named instead of the file found first, which then counts among the others
                *first = i;
                (*others)++;
            }
            continue;
        }
        uint32_t size;
        uint64_t hash;
        if (resolve_path(full_path, file->path) != 1 ||
            !hash_file(full_path, COOP_FILES_MAX_TOTAL_SIZE, &size, &hash) ||
            size != file->size || hash != file->hash) {
            *first = i;
            return COOP_FILES_DIFFERENT;
        }
    }
    return *first < 0 ? COOP_FILES_COMPLETE : COOP_FILES_MISSING;
}

static uint8_t *copy_wanted(const coop_file_list *list, const uint8_t *wanted, uint32_t *total)
{
    uint8_t *copy = list->count ? malloc(list->count) : 0;
    *total = 0;
    if (copy) {
        memcpy(copy, wanted, list->count);
        for (int i = 0; i < list->count; i++) {
            if (copy[i]) {
                *total += list->files[i].size;
            }
        }
    }
    return copy;
}

static int next_wanted(const coop_file_list *list, const uint8_t *wanted, int index)
{
    while (index < list->count && !wanted[index]) {
        index++;
    }
    return index;
}

static int percent(uint32_t part, uint32_t total)
{
    return total ? (int) ((uint64_t) part * 100 / total) : 0;
}

int coop_files_send_start(const coop_file_list *list, const uint8_t *wanted)
{
    coop_files_send_stop();
    sending.wanted = copy_wanted(list, wanted, &sending.total);
    if (!sending.wanted) {
        return 0;
    }
    sending.list = list;
    sending.index = next_wanted(list, sending.wanted, 0);
    return 1;
}

coop_files_send_result coop_files_send_next(int *index, uint8_t *data, size_t *size)
{
    if (!sending.list) {
        return COOP_FILES_SEND_FAILED;
    }
    if (sending.index >= sending.list->count) {
        return COOP_FILES_SEND_DONE;
    }
    const coop_file *file = &sending.list->files[sending.index];
    if (!sending.stream) {
        char full_path[FILE_NAME_MAX];
        if (resolve_path(full_path, file->path) != 1 || !(sending.stream = file_open(full_path, "rb"))) {
            log_error("Co-op: unable to read", file->path, 0);
            return COOP_FILES_SEND_FAILED;
        }
        sending.offset = 0;
    }
    uint32_t length = file->size - sending.offset;
    if (length > COOP_FILES_CHUNK_SIZE) {
        length = COOP_FILES_CHUNK_SIZE;
    }
    if (fread(data, 1, length, sending.stream) != length) {
        log_error("Co-op: a file changed while being sent", file->path, 0);
        return COOP_FILES_SEND_FAILED;
    }
    *index = sending.index;
    *size = length;
    sending.offset += length;
    sending.sent += length;
    if (sending.offset == file->size) {
        file_close(sending.stream);
        sending.stream = 0;
        sending.index = next_wanted(sending.list, sending.wanted, sending.index + 1);
    }
    return COOP_FILES_SEND_PIECE;
}

void coop_files_send_stop(void)
{
    if (sending.stream) {
        file_close(sending.stream);
    }
    free(sending.wanted);
    memset(&sending, 0, sizeof(sending));
}

int coop_files_send_percent(void)
{
    return percent(sending.sent, sending.total);
}

// The folder a campaign gathers in. The campaigns folder's path ends with a slash
static int get_receiving_path(char *full_path, const char *rest)
{
    return snprintf(full_path, FILE_NAME_MAX, "%s%s%s",
        platform_file_manager_get_directory_for_location(PATH_LOCATION_CAMPAIGN, 0),
        RECEIVING_FOLDER, rest) < FILE_NAME_MAX;
}

// Where a file gathers until everything has arrived
static int get_temporary_path(char *full_path, const char *path)
{
    if (starts_with(path, CAMPAIGNS_PREFIX)) {
        return get_receiving_path(full_path, strchr(path, '/'));
    }
    if (resolve_path(full_path, path) < 0) {
        return 0;
    }
    size_t length = strlen(full_path);
    return snprintf(&full_path[length], FILE_NAME_MAX - length, RECEIVING_SUFFIX) < (int) (FILE_NAME_MAX - length);
}

static int collect_nothing(const char *name, long unused)
{
    return LIST_CONTINUE;
}

// Only ever removes the folder this file fills
static void remove_receiving_folder(void)
{
    char folder[FILE_NAME_MAX];
    if (get_receiving_path(folder, "") &&
        platform_file_manager_list_directory_contents(folder, TYPE_ANY, 0, collect_nothing) != LIST_ERROR) {
        platform_file_manager_remove_directory(folder);
    }
}

static int create_folders_for(const char *file_path)
{
    char folder[FILE_NAME_MAX];
    snprintf(folder, sizeof(folder), "%s", file_path);
    char *slash = strrchr(folder, '/');
    if (!slash) {
        return 1;
    }
    *slash = 0;
    return platform_file_manager_create_directory(folder, pref_user_dir(), 1);
}

int coop_files_receive_start(const coop_file_list *list, const uint8_t *wanted)
{
    coop_files_receive_stop();
    remove_receiving_folder();
    receiving.wanted = copy_wanted(list, wanted, &receiving.total);
    if (!receiving.wanted) {
        return 0;
    }
    receiving.list = list;
    receiving.index = next_wanted(list, receiving.wanted, 0);
    return receiving.index < list->count;
}

static int put_in_place(const char *temporary_path, const char *final_path)
{
    FILE *existing = file_open(final_path, "rb");
    if (existing) {
        file_close(existing);
        return 0;
    }
    return platform_file_manager_rename(temporary_path, final_path);
}

static int finish_receiving(void)
{
    const coop_file_list *list = receiving.list;
    char temporary_path[FILE_NAME_MAX];
    char final_path[FILE_NAME_MAX];
    int campaign_file = -1;
    for (int i = 0; i < list->count; i++) {
        if (!receiving.wanted[i]) {
            continue;
        }
        const char *path = list->files[i].path;
        if (starts_with(path, CAMPAIGNS_PREFIX)) {
            campaign_file = i;
            continue;
        }
        int exists = resolve_path(final_path, path);
        if (exists == 1) {
            continue; // the player's own stays
        }
        if (exists < 0 || !get_temporary_path(temporary_path, path) || !put_in_place(temporary_path, final_path)) {
            log_error("Co-op: unable to keep", path, 0);
            return 0;
        }
    }
    if (campaign_file < 0) {
        return 1;
    }
    // the campaign comes last and in one step, so that there is never half of one
    char name[COOP_FILES_MAX_PATH];
    get_campaign_name(name, list->files[campaign_file].path);
    char rest[COOP_FILES_MAX_PATH + 1];
    snprintf(rest, sizeof(rest), "/%s", name);
    campaign_file_close_zip();
    if (campaign_exists(name) || !get_receiving_path(temporary_path, rest) ||
        snprintf(final_path, sizeof(final_path), "%s%s",
            platform_file_manager_get_directory_for_location(PATH_LOCATION_CAMPAIGN, 0),
            name) >= (int) sizeof(final_path) ||
        !platform_file_manager_rename(temporary_path, final_path)) {
        log_error("Co-op: unable to keep the campaign", name, 0);
        return 0;
    }
    return 1;
}

coop_files_receive_result coop_files_receive(int index, const uint8_t *data, size_t size)
{
    if (!receiving.list || index != receiving.index || index >= receiving.list->count) {
        coop_files_receive_stop();
        return COOP_FILES_RECEIVE_FAILED;
    }
    const coop_file *file = &receiving.list->files[index];
    if (!receiving.stream) {
        char full_path[FILE_NAME_MAX];
        if (!get_temporary_path(full_path, file->path) || !create_folders_for(full_path) ||
            !(receiving.stream = file_open(full_path, "wb"))) {
            log_error("Co-op: unable to write", file->path, 0);
            coop_files_receive_stop();
            return COOP_FILES_RECEIVE_FAILED;
        }
        receiving.offset = 0;
        receiving.hash = HASH_START;
    }
    if (size > file->size - receiving.offset || (!size && file->size) ||
        fwrite(data, 1, size, receiving.stream) != size) {
        log_error("Co-op: unable to receive", file->path, 0);
        coop_files_receive_stop();
        return COOP_FILES_RECEIVE_FAILED;
    }
    receiving.hash = add_to_hash(receiving.hash, data, size);
    receiving.offset += (uint32_t) size;
    receiving.received += (uint32_t) size;
    if (receiving.offset < file->size) {
        return COOP_FILES_RECEIVE_MORE;
    }
    int closed = file_close(receiving.stream);
    receiving.stream = 0;
    if (!closed || receiving.hash != file->hash) {
        log_error("Co-op: a file did not arrive intact", file->path, 0);
        coop_files_receive_stop();
        return COOP_FILES_RECEIVE_FAILED;
    }
    receiving.index = next_wanted(receiving.list, receiving.wanted, index + 1);
    if (receiving.index < receiving.list->count) {
        return COOP_FILES_RECEIVE_MORE;
    }
    int kept = finish_receiving();
    coop_files_receive_stop();
    return kept ? COOP_FILES_RECEIVE_DONE : COOP_FILES_RECEIVE_FAILED;
}

void coop_files_receive_stop(void)
{
    if (!receiving.list) {
        return;
    }
    if (receiving.stream) {
        file_close(receiving.stream);
    }
    // what is still under a temporary name was never put in place
    for (int i = 0; i < receiving.list->count && i <= receiving.index; i++) {
        char full_path[FILE_NAME_MAX];
        if (receiving.wanted[i] && !starts_with(receiving.list->files[i].path, CAMPAIGNS_PREFIX) &&
            get_temporary_path(full_path, receiving.list->files[i].path)) {
            file_remove(full_path);
        }
    }
    remove_receiving_folder();
    free(receiving.wanted);
    memset(&receiving, 0, sizeof(receiving));
}

int coop_files_receive_percent(void)
{
    return percent(receiving.received, receiving.total);
}
