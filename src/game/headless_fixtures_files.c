#include "headless_fixtures_files.h"

#include "core/buffer.h"
#include "core/file.h"
#include "core/string.h"
#include "empire/empire.h"
#include "game/campaign.h"
#include "net/coop_files.h"
#include "platform/file_manager.h"
#include "platform/prefs.h"
#include "scenario/custom_media.h"
#include "scenario/custom_messages.h"
#include "scenario/message_media_text_blob.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CAMPAIGN_NAME "coop-fixture"
#define CAMPAIGN_FOLDER "campaigns/" CAMPAIGN_NAME
#define MAX_PIECES 8
#define VIDEO_SIZE (2 * COOP_FILES_CHUNK_SIZE + 100) // more than fits in two pieces
#define PICTURE_SIZE 100

typedef struct {
    const char *path;
    const uint8_t *data;
    size_t size;
} test_file;

static uint8_t video[VIDEO_SIZE];
static uint8_t picture[PICTURE_SIZE];

static const char SETTINGS[] =
    "<?xml version=\"1.0\"?>\n<!DOCTYPE campaign>\n<campaign version=\"1\">\n"
    "<description title=\"Fixture\" author=\"fixture\">Fixture</description>\n"
    "<missions starting_rank=\"citizen\"><mission file=\"a.mapx\" name=\"a\"/></missions>\n</campaign>\n";

// in the order a city lists them
static test_file community[] = {
    { "community/video/coop-fixture.mpg", video, VIDEO_SIZE },
    { "community/audio/coop-fixture.mp3", picture, 0 },
    { "community/image/coop-fixture.png", picture, PICTURE_SIZE }
};
static test_file campaign[] = {
    { CAMPAIGN_FOLDER "/settings.xml", (const uint8_t *) SETTINGS, sizeof(SETTINGS) - 1 },
    { CAMPAIGN_FOLDER "/scenario/a.mapx", picture, PICTURE_SIZE },
    { CAMPAIGN_FOLDER "/video/coop-fixture.mpg", video, VIDEO_SIZE }
};

#define COMMUNITY_FILES ((int) (sizeof(community) / sizeof(community[0])))
#define CAMPAIGN_FILES ((int) (sizeof(campaign) / sizeof(campaign[0])))

static struct {
    int index;
    size_t size;
    uint8_t data[COOP_FILES_CHUNK_SIZE];
} pieces[MAX_PIECES];

static int failed;

static void require(const char *what, int condition)
{
    if (!condition) {
        fprintf(stderr, "headless: fixture failed: %s\n", what);
        failed = 1;
    }
}

static const char *on_disk(const char *path, const char *suffix)
{
    static char full_path[FILE_NAME_MAX];
    int location = strncmp(path, "campaigns/", 10) == 0 ? PATH_LOCATION_CAMPAIGN : PATH_LOCATION_COMMUNITY;
    snprintf(full_path, FILE_NAME_MAX, "%s%s%s",
        platform_file_manager_get_directory_for_location(location, 0), strchr(path, '/') + 1, suffix);
    return full_path;
}

static int exists(const char *path, const char *suffix)
{
    FILE *fp = file_open(on_disk(path, suffix), "rb");
    if (fp) {
        file_close(fp);
    }
    return fp != 0;
}

static int see_nothing(const char *name, long unused)
{
    return LIST_CONTINUE;
}

static int folder_exists(const char *path)
{
    return platform_file_manager_list_directory_contents(on_disk(path, ""), TYPE_ANY, 0, see_nothing) != LIST_ERROR;
}

static void write_file(const char *path, const uint8_t *data, size_t size)
{
    char folder[FILE_NAME_MAX];
    snprintf(folder, FILE_NAME_MAX, "%s", on_disk(path, ""));
    *strrchr(folder, '/') = 0;
    platform_file_manager_create_directory(folder, pref_user_dir(), 1);
    FILE *fp = file_open(on_disk(path, ""), "wb");
    int written = fp && fwrite(data, 1, size, fp) == size;
    require(path, fp && file_close(fp) && written);
}

static int holds(const test_file *file)
{
    FILE *fp = file_open(on_disk(file->path, ""), "rb");
    if (!fp) {
        return 0;
    }
    uint8_t *data = malloc(file->size + 1);
    int result = data && fread(data, 1, file->size + 1, fp) == file->size && memcmp(data, file->data, file->size) == 0;
    free(data);
    file_close(fp);
    return result;
}

static void write_all(const test_file *files, int count)
{
    for (int i = 0; i < count; i++) {
        write_file(files[i].path, files[i].data, files[i].size);
    }
}

static void remove_community(void)
{
    for (int i = 0; i < COMMUNITY_FILES; i++) {
        if (exists(community[i].path, "")) {
            file_remove(on_disk(community[i].path, ""));
        }
    }
}

static void remove_campaign(void)
{
    if (folder_exists(CAMPAIGN_FOLDER)) {
        platform_file_manager_remove_directory(on_disk(CAMPAIGN_FOLDER, ""));
    }
}

static void check_paths(void)
{
    static const char *ALLOWED[] = {
        "campaigns/a.campaign", "campaigns/a/settings.xml", "campaigns/a/video/v.mpg",
        "community/image/p.png", "community/audio/more/s.mp3", "community/video/v.smk", 0
    };
    static const char *REFUSED[] = {
        "", "campaigns", "campaigns/a", "campaigns/a.exe", "campaigns/a/run.exe", "campaigns/a/run.sh",
        "campaigns/../a.campaign", "campaigns/a/../../b.png", "campaigns//a.png", "campaigns/a.campaign/b.png",
        "/etc/passwd", "c:/a.png", "other/image/p.png", "community/p.png", "community/image/p.exe",
        "community/audio/p.png", "community/image/.p.png", "community/image/p.png.", "community/image/p.png ",
        "community\\image\\p.png", "community/image/a:b.png", "community/image/a\n.png",
        "community/image/con.png", "community/image/Com1.png", "community/image/nul/p.png",
        "campaigns/a/b/c/d/e/f/g/h.png", "augustus.ini", 0
    };
    for (int i = 0; ALLOWED[i]; i++) {
        require(ALLOWED[i], coop_files_path_is_allowed(ALLOWED[i]));
    }
    for (int i = 0; REFUSED[i]; i++) {
        require(REFUSED[i], !coop_files_path_is_allowed(REFUSED[i]));
    }
    char long_path[2 * COOP_FILES_MAX_PATH];
    memset(long_path, 'a', sizeof(long_path));
    memcpy(long_path, "community/image/", 16);
    strcpy(&long_path[sizeof(long_path) - 5], ".png");
    require("path too long", !coop_files_path_is_allowed(long_path));
}

// Whether a list of these files is taken from the other player. The size may be off by some bytes,
// and one byte may be changed on the way
static int list_is_read(const char *first, const char *second, uint32_t size, int extra_bytes, int zero_at)
{
    coop_file files[2];
    memset(files, 0, sizeof(files));
    snprintf(files[0].path, COOP_FILES_MAX_PATH, "%s", first);
    snprintf(files[1].path, COOP_FILES_MAX_PATH, "%s", second ? second : "");
    files[0].size = files[1].size = size;
    coop_file_list sent = { files, second ? 2 : 1, 0 };
    uint8_t data[2 * (COOP_FILES_MAX_PATH + 16)];
    memset(data, 0, sizeof(data));
    buffer buf;
    buffer_init(&buf, data, (int) coop_files_list_size(&sent));
    coop_files_write_list(&buf, &sent);
    if (zero_at >= 0) {
        data[zero_at] = 0;
    }
    buffer_init(&buf, data, (int) coop_files_list_size(&sent) + extra_bytes);
    coop_file_list received = { 0 };
    int result = coop_files_read_list(&buf, &received);
    require("refused list not left empty", result || !received.count);
    coop_files_clear(&received);
    return result;
}

static void check_lists(void)
{
    const char *a = "community/image/a.png";
    require("list refused", list_is_read(a, "community/image/b.png", 10, 0, -1));
    require("list of one campaign refused", list_is_read("campaigns/a/x.png", "campaigns/a/y.png", 10, 0, -1));
    require("forbidden path listed", !list_is_read("campaigns/../x.png", 0, 10, 0, -1));
    require("file listed twice", !list_is_read(a, "community/image/A.png", 10, 0, -1));
    require("two campaigns listed", !list_is_read("campaigns/a/x.png", "campaigns/b/x.png", 10, 0, -1));
    require("campaigns with a shared start listed", !list_is_read("campaigns/ab/x.png", "campaigns/a/x.png", 10, 0, -1));
    require("two packed campaigns listed",
        !list_is_read("campaigns/a.campaign", "campaigns/b.campaign", 10, 0, -1));
    require("too much listed",
        !list_is_read(a, "community/image/b.png", COOP_FILES_MAX_TOTAL_SIZE / 2 + 1, 0, -1));
    require("list with more behind it read", !list_is_read(a, 0, 10, 1, -1));
    require("cut off list read", !list_is_read(a, 0, 10, -1, -1));
    // byte 16 lies within the first path, which follows four bytes of count and two of length
    require("path with a zero byte read", !list_is_read(a, 0, 10, 0, 16));
    uint8_t count[4];
    buffer buf;
    buffer_init(&buf, count, sizeof(count));
    buffer_write_u32(&buf, UINT32_MAX);
    buffer_reset(&buf);
    coop_file_list received = { 0 };
    require("endless list read", !coop_files_read_list(&buf, &received));
}

// Takes the wanted files as the host hands them out
static int take_pieces(const coop_file_list *list, const uint8_t *wanted)
{
    require("sending not started", coop_files_send_start(list, wanted));
    int count = 0;
    coop_files_send_result result = COOP_FILES_SEND_PIECE;
    while (count < MAX_PIECES && (result = coop_files_send_next(&pieces[count].index, pieces[count].data,
        &pieces[count].size)) == COOP_FILES_SEND_PIECE) {
        count++;
    }
    require("sending not finished", result == COOP_FILES_SEND_DONE && coop_files_send_percent() == 100);
    coop_files_send_stop();
    return count;
}

// Hands the first pieces to the receiving side
static coop_files_receive_result give_pieces(const coop_file_list *list, const uint8_t *wanted, int count)
{
    require("receiving not started", coop_files_receive_start(list, wanted));
    coop_files_receive_result result = COOP_FILES_RECEIVE_MORE;
    for (int i = 0; i < count && result == COOP_FILES_RECEIVE_MORE; i++) {
        result = coop_files_receive(pieces[i].index, pieces[i].data, pieces[i].size);
    }
    return result;
}

static void require_no_community_files(const char *what)
{
    for (int i = 0; i < COMMUNITY_FILES; i++) {
        require(what, !exists(community[i].path, "") && !exists(community[i].path, ".coop-part"));
    }
}

static void use_community_files(void)
{
    custom_message_t *message = custom_messages_create_blank();
    if (!message) {
        require("no message created", 0);
        return;
    }
    message->display_text = message_media_text_blob_add(string_from_ascii("@G[coop-fixture.png]"));
    message->linked_media[CUSTOM_MEDIA_VIDEO] = custom_media_create(CUSTOM_MEDIA_VIDEO,
        string_from_ascii("coop-fixture.mpg"), CUSTOM_MEDIA_LINK_TYPE_CUSTOM_MESSAGE_AS_MAIN, message->id);
    message->linked_media[CUSTOM_MEDIA_SOUND] = custom_media_create(CUSTOM_MEDIA_SOUND,
        string_from_ascii("coop-fixture.mp3"), CUSTOM_MEDIA_LINK_TYPE_CUSTOM_MESSAGE_AS_MAIN, message->id);
}

// A city without messages of its own gets back to having none, as the next load of an older save
// counts on. Any other load replaces the lot
static void forget_message(int had_messages)
{
    if (!had_messages) {
        custom_messages_clear_all();
        message_media_text_blob_clear();
    }
}

static void check_community_files(void)
{
    write_all(community, COMMUNITY_FILES);
    int had_messages = custom_messages_count() > 0;
    use_community_files();
    coop_file_list list = { 0 };
    coop_files_collect(&list);
    require("files of the city not listed", list.count == COMMUNITY_FILES);
    for (int i = 0; i < list.count && i < COMMUNITY_FILES; i++) {
        require("wrong file listed",
            strcmp(list.files[i].path, community[i].path) == 0 && list.files[i].size == community[i].size);
    }
    if (list.count != COMMUNITY_FILES) {
        coop_files_clear(&list);
        forget_message(had_messages);
        remove_community();
        return;
    }
    coop_file_list again = { 0 };
    coop_files_collect(&again);
    require("same files listed differently", coop_files_are_same(&list, &again));
    coop_files_clear(&again);

    uint8_t wanted[COMMUNITY_FILES];
    int first;
    int others;
    require("files at hand wanted",
        coop_files_check(&list, wanted, &first, &others) == COOP_FILES_COMPLETE && first == -1);
    memset(wanted, 1, sizeof(wanted));
    int count = take_pieces(&list, wanted);

    remove_community();
    require("missing files not wanted", coop_files_check(&list, wanted, &first, &others) == COOP_FILES_MISSING &&
        first == 0 && others == COMMUNITY_FILES - 1 && wanted[0] && wanted[1] && wanted[2]);
    char name[COOP_FILES_MAX_PATH];
    coop_files_get_name(&list, 0, name);
    require("missing file misnamed", strcmp(name, community[0].path) == 0);

    require("files not received", give_pieces(&list, wanted, count) == COOP_FILES_RECEIVE_DONE);
    for (int i = 0; i < COMMUNITY_FILES; i++) {
        require("file not received whole", holds(&community[i]) && !exists(community[i].path, ".coop-part"));
    }
    remove_community();

    require("half the files taken for all", give_pieces(&list, wanted, count - 1) == COOP_FILES_RECEIVE_MORE);
    coop_files_receive_stop();
    require_no_community_files("files left behind by receiving that stopped");

    pieces[count - 1].data[0] ^= 1;
    require("changed file received", give_pieces(&list, wanted, count) == COOP_FILES_RECEIVE_FAILED);
    require_no_community_files("files left behind by a changed one");
    pieces[count - 1].data[0] ^= 1;

    require("receiving not started", coop_files_receive_start(&list, wanted));
    require("file out of turn received",
        coop_files_receive(pieces[count - 1].index, pieces[count - 1].data, pieces[count - 1].size) ==
        COOP_FILES_RECEIVE_FAILED);
    require("receiving not started", coop_files_receive_start(&list, wanted));
    coop_files_receive_result result = COOP_FILES_RECEIVE_MORE;
    for (int i = 0; i < 3 && result == COOP_FILES_RECEIVE_MORE; i++) {
        result = coop_files_receive(pieces[0].index, pieces[0].data, pieces[0].size);
    }
    require("file longer than listed received", result == COOP_FILES_RECEIVE_FAILED);
    require_no_community_files("files left behind by wrong pieces");

    // one that appears meanwhile is the player's own, and stays
    test_file own = { community[2].path, video, 10 };
    write_file(own.path, own.data, own.size);
    require("files not received", give_pieces(&list, wanted, count) == COOP_FILES_RECEIVE_DONE);
    require("player's file replaced", holds(&own) && !exists(own.path, ".coop-part"));
    require("player's file wanted",
        coop_files_check(&list, wanted, &first, &others) == COOP_FILES_COMPLETE);
    coop_files_clear(&list);
    forget_message(had_messages);
    remove_community();
}

static void check_campaign(void)
{
    write_all(campaign, CAMPAIGN_FILES);
    coop_file_list list = { 0 };
    // the community folder has nothing to add by now
    if (game_campaign_load(CAMPAIGN_NAME)) {
        coop_files_collect(&list);
    }
    game_campaign_clear();
    require("campaign not listed", list.count == CAMPAIGN_FILES);
    if (list.count != CAMPAIGN_FILES) {
        coop_files_clear(&list);
        return;
    }
    uint8_t wanted[CAMPAIGN_FILES];
    memset(wanted, 1, sizeof(wanted));
    int count = take_pieces(&list, wanted);
    remove_campaign();

    int first;
    int others;
    require("missing campaign not wanted", coop_files_check(&list, wanted, &first, &others) == COOP_FILES_MISSING &&
        first == 0 && others == 0 && wanted[0] && wanted[1] && wanted[2]);
    char name[COOP_FILES_MAX_PATH];
    coop_files_get_name(&list, 0, name);
    require("missing campaign misnamed", strcmp(name, CAMPAIGN_NAME) == 0);

    require("half a campaign taken for all", give_pieces(&list, wanted, count - 1) == COOP_FILES_RECEIVE_MORE);
    require("half a campaign in place", !folder_exists(CAMPAIGN_FOLDER));
    coop_files_receive_stop();
    require("campaign left behind", !folder_exists(CAMPAIGN_FOLDER) && !folder_exists("campaigns/.receiving"));

    require("campaign not received", give_pieces(&list, wanted, count) == COOP_FILES_RECEIVE_DONE);
    for (int i = 0; i < CAMPAIGN_FILES; i++) {
        require("campaign file not received whole", holds(&campaign[i]));
    }
    require("receiving folder left behind", !folder_exists("campaigns/.receiving"));
    require("received campaign wanted",
        coop_files_check(&list, wanted, &first, &others) == COOP_FILES_COMPLETE);

    write_file(campaign[2].path, picture, PICTURE_SIZE);
    require("other campaign of the name taken",
        coop_files_check(&list, wanted, &first, &others) == COOP_FILES_DIFFERENT && first == 2);
    // even if asked to, receiving leaves a campaign that is there alone
    memset(wanted, 1, sizeof(wanted));
    require("campaign received over another", give_pieces(&list, wanted, count) == COOP_FILES_RECEIVE_FAILED);
    test_file own = { campaign[2].path, picture, PICTURE_SIZE };
    require("player's campaign replaced", holds(&own) && !folder_exists("campaigns/.receiving"));
    coop_files_clear(&list);
    remove_campaign();
}

// A city whose trade map picture is not here still names it, so that it is the same city when
// saved or sent on, and a saved name cannot be longer than there is room for
static void check_trade_map_picture(void)
{
    buffer own;
    buffer asked;
    buffer again;
    empire_save_custom_map(&own);
    empire_set_custom_map("coop-fixture-absent.png", 5, 6, 100, 120);
    empire_save_custom_map(&asked);
    empire_reset_map();
    buffer_reset(&asked);
    empire_load_custom_map(&asked);
    empire_save_custom_map(&again);
    require("an absent trade map picture forgotten",
        strcmp(empire_get_image_path(), "coop-fixture-absent.png") == 0);
    require("the trade map changed by saving it again",
        asked.size == again.size && memcmp(asked.data, again.data, asked.size) == 0);

    static uint8_t damaged[20 + 2 * FILE_NAME_MAX];
    buffer buf;
    buffer_init(&buf, damaged, sizeof(damaged));
    buffer_write_i32(&buf, 1 << 30); // the length of the name
    for (int i = 0; i < 4; i++) {
        buffer_write_i32(&buf, 0);
    }
    memset(damaged + 20, 'a', sizeof(damaged) - 20);
    buffer_reset(&buf);
    empire_load_custom_map(&buf);
    require("a trade map picture name read too far", strlen(empire_get_image_path()) == FILE_NAME_MAX - 1);

    buffer_reset(&own);
    empire_reset_map();
    empire_load_custom_map(&own);
    free(own.data);
    free(asked.data);
    free(again.data);
}

int game_headless_fixtures_check_files(void)
{
    failed = 0;
    for (int i = 0; i < VIDEO_SIZE; i++) {
        video[i] = (uint8_t) (i * 31 + i / 251);
    }
    for (int i = 0; i < PICTURE_SIZE; i++) {
        picture[i] = (uint8_t) i;
    }
    check_paths();
    check_lists();
    check_trade_map_picture();
    // nothing of the player's gets overwritten or removed
    for (int i = 0; i < COMMUNITY_FILES; i++) {
        if (exists(community[i].path, "")) {
            require("coop-fixture files are in the community folder already", 0);
            return 0;
        }
    }
    if (folder_exists(CAMPAIGN_FOLDER)) {
        require("a coop-fixture campaign is there already", 0);
        return 0;
    }
    // the city's own campaign, if it has one, stays out of the lists
    game_campaign_suspend();
    check_community_files();
    check_campaign();
    game_campaign_restore();
    return !failed;
}
