#include "headless_coop_saves.h"

#include "building/building.h"
#include "building/construction.h"
#include "city/emperor.h"
#include "city/finance.h"
#include "city/population.h"
#include "city/ratings.h"
#include "core/config.h"
#include "core/dir.h"
#include "core/file.h"
#include "game/campaign.h"
#include "game/file.h"
#include "game/time.h"
#include "map/grid.h"
#include "platform/file_manager.h"
#include "scenario/property.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define DRAG_LENGTH 6
#define REFERENCE_NAME "drag-reference.svx"
#define MAX_BACKUPS 20

static struct {
    uint64_t files[MAX_BACKUPS + 2];
    int next_slot;
} own;

// 0 for a file that is not there
static uint64_t hash_saved_game(const char *name)
{
    FILE *fp = file_open(dir_append_location(name, PATH_LOCATION_SAVEGAME), "rb");
    if (!fp) {
        return 0;
    }
    uint64_t hash = UINT64_C(14695981039346656037);
    for (int c = fgetc(fp); c != EOF; c = fgetc(fp)) {
        hash = (hash ^ c) * UINT64_C(1099511628211);
    }
    file_close(fp);
    return hash;
}

static void hash_own(uint64_t *files)
{
    files[0] = hash_saved_game("autosave.svx");
    files[1] = hash_saved_game("autosave-year.svx");
    for (int i = 0; i < MAX_BACKUPS; i++) {
        char name[FILE_NAME_MAX];
        snprintf(name, sizeof(name), "autosave-year-bak-%d.svx", i);
        files[i + 2] = hash_saved_game(name);
    }
}

void game_headless_coop_saves_note_own(void)
{
    hash_own(own.files);
    own.next_slot = config_get(CONFIG_GENERAL_NEXT_AUTOSAVE_SLOT);
}

int game_headless_coop_saves_check_own(void)
{
    uint64_t files[MAX_BACKUPS + 2];
    hash_own(files);
    if (memcmp(files, own.files, sizeof(files)) || own.next_slot != config_get(CONFIG_GENERAL_NEXT_AUTOSAVE_SLOT)) {
        printf("SAVES guest: FAILED, an autosave of the player's own changed\n");
        return 0;
    }
    return 1;
}

void game_headless_coop_saves_print(const char *label)
{
    int buildings = 0;
    for (int i = 1; i < building_count(); i++) {
        buildings += building_get(i)->state == BUILDING_STATE_IN_USE;
    }
    printf("CITY %s: campaign '%s' mission %d rank %d governor %d savings %d starting %d favor %d "
        "date %d-%d-%d treasury %d population %d buildings %d scenario '%s' player '%s'\n", label,
        game_campaign_is_active() ? (const char *) game_campaign_get_info()->name : "-",
        scenario_campaign_mission(), scenario_campaign_rank(), city_emperor_rank(),
        city_emperor_personal_savings(), scenario_starting_personal_savings(), city_rating_favor(),
        game_time_year(), game_time_month(), game_time_day(),
        city_finance_treasury(), city_population(), buildings,
        (const char *) scenario_name(), (const char *) scenario_player_name());
    fflush(stdout);
}

// Draws a road somewhere there is room for one, as a player about to build it sees it
static int start_drag(void)
{
    building_construction_set_type(BUILDING_ROAD, 0);
    for (int y = 0; y < GRID_SIZE; y++) {
        for (int x = 0; x < GRID_SIZE - DRAG_LENGTH; x++) {
            if (!map_grid_is_inside(x, y, 1) || !map_grid_is_inside(x + DRAG_LENGTH, y, 1)) {
                continue;
            }
            building_construction_start(x, y, map_grid_offset(x, y));
            if (building_construction_in_progress()) {
                building_construction_update(x + DRAG_LENGTH, y, map_grid_offset(x + DRAG_LENGTH, y));
                if (building_construction_cost() > 0) {
                    return 1;
                }
                building_construction_cancel();
                building_construction_set_type(BUILDING_ROAD, 0);
            }
        }
    }
    return 0;
}

static int same_contents(const char *first, const char *second)
{
    FILE *a = file_open(first, "rb");
    FILE *b = file_open(second, "rb");
    int same = a && b;
    while (same) {
        int c = fgetc(a);
        same = c == fgetc(b);
        if (c == EOF) {
            break;
        }
    }
    if (a) {
        file_close(a);
    }
    if (b) {
        file_close(b);
    }
    return same;
}

int game_headless_coop_saves_write(const char *name)
{
    if (building_construction_in_progress()) {
        building_construction_cancel();
    }
    // a city in debt may have no room to drag anything, which leaves only the saving to check
    int dragging = start_drag();
    if (!dragging) {
        printf("SAVES %s: no road could be dragged, so saving during a drag is not checked\n", name);
    }
    char path[FILE_NAME_MAX];
    snprintf(path, sizeof(path), "%s", dir_append_location(name, PATH_LOCATION_SAVEGAME));
    int saved = game_file_write_saved_game(path) && game_file_quicksave();
    // the same city saved with the drag put away
    char reference[FILE_NAME_MAX];
    snprintf(reference, sizeof(reference), "%s", dir_append_location(REFERENCE_NAME, PATH_LOCATION_SAVEGAME));
    building_construction_lift_preview();
    saved &= game_file_write_saved_game(reference);
    building_construction_redraw_preview();
    int kept = !dragging || building_construction_in_progress();
    building_construction_cancel();
    int clean = saved && same_contents(path, reference);
    platform_file_manager_remove_file(reference);
    char label[FILE_NAME_MAX + 16];
    snprintf(label, sizeof(label), "saved %s", name);
    game_headless_coop_saves_print(label);
    if (!saved) {
        printf("SAVES %s: saving failed\n", name);
    } else if (!clean) {
        printf("SAVES %s: FAILED, the drag was saved with the city\n", name);
    } else if (!kept) {
        printf("SAVES %s: FAILED, saving ended the drag\n", name);
    }
    return saved && clean && kept;
}
