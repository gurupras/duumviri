#include "coop.h"

#include "assets/assets.h"
#include "building/construction.h"
#include "city/message.h"
#include "city/mission.h"
#include "city/population.h"
#include "city/view.h"
#include "city/warning.h"
#include "core/buffer.h"
#include "core/config.h"
#include "core/dir.h"
#include "core/log.h"
#include "core/random.h"
#include "core/time.h"
#include "map/data.h"
#include "map/grid.h"
#include "empire/empire.h"
#include "game/orientation.h"
#include "game/command.h"
#include "game/file.h"
#include "game/file_io.h"
#include "game/rules.h"
#include "game/settings.h"
#include "game/speed.h"
#include "game/state.h"
#include "game/system.h"
#include "game/tick.h"
#include "game/undo.h"
#include "graphics/video.h"
#include "graphics/window.h"
#include "map/bookmark.h"
#include "net/coop_files.h"
#include "net/coop_name.h"
#include "net/coop_wire.h"
#include "net/link.h"
#include "net/net_settings.h"
#include "net/recording_file.h"
#include "net/split_replay.h"
#include "platform/file_manager.h"
#include "sound/speech.h"
#include "translation/translation.h"
#include "window/city.h"
#include "window/mission_briefing.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PROTOCOL_MAGIC 0x43475541u // "AUGC"
#define PROTOCOL_VERSION 13
// before the saved game: random seed, hash interval, whether it repairs, pause, speed, the host's rules
#define SNAPSHOT_HEADER_SIZE (24 + GAME_RULES_SIZE)
#define BUILD_ID_LENGTH 64
// magic, protocol, code fingerprint, picture numbering, the guest's name
#define HELLO_SIZE (8 + BUILD_ID_LENGTH + 8 + COOP_NAME_WIRE_SIZE)
// the widest a message over the city may be
#define MESSAGE_WIDTH 440
#define HEADER_SIZE 5 // payload size and message type
// the number of an offer of files and the answer to it, before one byte for each file offered
#define FILES_ANSWER_HEADER_SIZE 5
#define MAX_PAYLOAD_FROM_GUEST (FILES_ANSWER_HEADER_SIZE + COOP_FILES_MAX_COUNT)
#define MAX_FILE_BYTES_WAITING (512 * 1024) // how much of the files waits to be sent at a time
#define REASON_SIZE (COOP_FILES_MAX_PATH + 80) // room to name a file in why a connection ended
#define MAX_PAYLOAD_FROM_HOST (32 * 1024 * 1024)
// far more than a player can give while the guest is behind; if it ever fills, the guest is parted with
#define MAX_QUEUED_COMMANDS 16384
#define MAX_COMMANDS_PER_STEP SPLIT_REPLAY_MAX_STEP_COMMANDS // the rest wait for the next step
#define MAX_STEPS_AHEAD 128 // how far the host may run before the guest has caught up
#define MAX_STEPS_PER_FRAME 40
#define DEFAULT_HASH_INTERVAL 25
#define SILENCE_TIMEOUT_MILLIS 30000
#define PING_MILLIS 1000 // how long an end may be quiet before it says it is still there
#define REPLACE_QUIET_MILLIS 4000 // a guest quiet this long makes way for a new connection
// give up when this many differences in a row each follow a new city by fewer than SETTLED_STEPS
#define MAX_QUICK_REPAIRS 3
#define SETTLED_STEPS 2000
// step, hash, number of parts
#define CHECK_HEADER_SIZE 14
// a recording tells the parts of the city apart in every so manyth comparison, as that takes room
#define CHECKS_PER_PARTS 10
#define VIEW_VALUES 5 // camera x and y, scale, width and height in tiles
// steps enough for any commands still waiting when a recorded city is left
#define MAX_LAST_STEPS 8
#define CURSOR_SIZE 4 // x and y, 16 bits each
#define CURSOR_NONE 0xffff
#define CURSOR_SEND_MILLIS 100 // how often a moving cursor is sent
#define CURSOR_REPEAT_MILLIS 1000
#define CURSOR_STALE_MILLIS 3000 // a cursor not heard of for this long is not shown

typedef enum {
    MESSAGE_HELLO = 1, // guest: magic, protocol, game version, picture numbering, name
    MESSAGE_REFUSE, // host: reason
    MESSAGE_SNAPSHOT, // host: header as above, saved game
    MESSAGE_READY, // guest: state hash after loading the snapshot
    MESSAGE_COMMAND, // guest: command
    MESSAGE_STEP, // host: step number, whether a tick runs, commands to apply first
    MESSAGE_DONE, // guest: step number, whether there is a hash, state hash
    MESSAGE_PING, // either: still there
    MESSAGE_HOLD, // host: the city stands still until the next one
    MESSAGE_WELCOME, // host: its name, in answer to a hello it accepts
    MESSAGE_REPLAY, // guest, after its hello: which recording it is playing again with the host
    MESSAGE_REPLAY_OVER, // host: all of the recording has been played, state hash
    MESSAGE_FILES, // host: number of the offer, the files the next city uses
    MESSAGE_FILES_ANSWER, // guest: number of the offer, an answer, then what that answer takes
    MESSAGE_FILE_DATA, // host: which of the files, a piece of it
    MESSAGE_CURSOR // either: the tile its player points at (x, y), or none
} message_type;

typedef enum {
    FILES_TAKEN, // then one byte for each file offered, set for those to send
    FILES_DECLINED, // lacking some and not accepting any: then which is the first
    FILES_DIFFER // another campaign of the same name is in the way: then which file shows it
} files_answer;

typedef enum {
    FILES_NOT_OFFERED, // the guest has yet to hear what the city uses
    FILES_OFFERED, // waiting for its answer
    FILES_SENDING,
    FILES_SETTLED // the guest has them
} files_state;

typedef enum {
    STATE_OFF,
    STATE_CONNECTING, // guest: the link to the host is not open yet
    STATE_LISTENING, // host: no guest
    STATE_GREETING, // host: guest connected; guest: waiting for the snapshot
    STATE_LOADING, // host: snapshot sent, waiting for the guest to have loaded it
    STATE_PLAYING
} session_state;

typedef struct {
    uint8_t *data;
    size_t size;
    size_t capacity;
} byte_queue;

// outlives the connection, unlike what follows
static int city_borrowed;

// the transport that play with a code goes through, if it is built in
#define ONLINE_TRANSPORT "online"

// the transport that addresses are for, and its "faults" setting, both of which tests change
static struct {
    char id[16];
    char faults[NET_TARGET_MAX];
} chosen = { "tcp", "" };

static struct {
    session_state state;
    int is_host;
    net_listener *listener; // host: by address
    net_listener *online; // host: with a code
    net_end online_error; // host: why there is no such listener, or NET_END_NONE
    int online_wanted; // host: whether play with a code was asked for
    net_link *peer; // the other game, or 0
    // guest: where and how to join again
    const net_transport *transport;
    char target[NET_TARGET_MAX];
    net_link *lost; // the link that was lost, if its transport can connect again from it
    // how the last link ended
    net_link_status ended;
    int has_ended;
    int lost_city; // both had had a city over it
    byte_queue in;
    byte_queue out;
    time_millis last_received;
    time_millis last_sent;

    game_command commands[MAX_QUEUED_COMMANDS];
    int num_commands;

    int hash_interval;
    uint32_t step; // steps run since the snapshot
    uint32_t done; // host: last step the guest reported
    uint64_t hashes[MAX_STEPS_AHEAD + 1]; // host: own hashes of steps not yet reported
    uint64_t snapshot_hash;
    uint32_t matched;
    int differ; // the cities differ and there is no repairing them
    int repairing; // host: a new city is due because the two differed
    int replaced; // host: the guest does not have the city that replaced the shared one yet
    int unanswered_cities; // host: cities sent that the guest has not reported loading
    int loading_snapshot;
    int has_rules; // host: this guest has been given rules
    int quick_repairs;
    uint32_t repairs;
    char end_reason[REASON_SIZE]; // why the last connection ended
    int closing; // this player is ending co-op
    int shared; // both players have had a city over this connection
    uint8_t other_name[COOP_NAME_LENGTH]; // empty until the other player has said, and if they have none
    int cursor_sent; // the tile last sent, or -1 for none sent yet
    time_millis cursor_sent_at;
    int other_cursor; // the grid offset the other player points at, or 0
    time_millis other_cursor_at;
    // host only; the first three last as long as the game is hosted
    int wait_for_guest; // the host's choice to keep time stopped until a guest has joined
    int had_guest; // a guest has had a city since hosting began
    int holding; // time is stopped by that choice, and nobody has started it again
    int arrived; // the host has been told about joining for the current city
    int hold_due; // time is to be stopped, if chosen, when the host is next on the map
    int map_seen; // the host has been on the map of the current city
    int guest_kept_out; // a guest waits for the host to go back to the map
    uint8_t rules[GAME_RULES_SIZE]; // host: the rules this guest plays by
    // what a city uses that did not come with the game
    struct {
        files_state state; // host
        coop_file_list list; // as offered by the host, for the city at hand
        coop_file_list confirmed; // host: what this guest is known to have
        uint32_t offer; // the number of the last one
        int receiving; // guest
        char refusal[REASON_SIZE]; // why the guest cannot have the city
    } files;
    int recording; // a host with a file in the guest's place
    int replaying; // a guest with a file in the host's place
    char recording_path[FILE_NAME_MAX + 64]; // a folder and a name in it
    const char *recording_problem;
    int view[VIEW_VALUES]; // what was last recorded of the player's view
    coop_replay_totals replayed;
    // two players playing a recording again between them
    struct {
        coop_split_status status;
        coop_split_totals totals;
        int hurry; // how many times shorter the recorded waits are
        int realistic; // host: each command goes when its player gets there, not into its recorded step
        int ready; // host: the guest has the same recording
        int city; // the recorded city in play, -1 before the first
        int next_command; // of that city, the next this player may have to give
        int received; // host: commands from the guest for that city
        int ticks; // run in that city
        time_millis tick_time; // when the last of them ran, or the city was arrived at
    } split;
} data = { .hash_interval = DEFAULT_HASH_INTERVAL };

static int queue_append(byte_queue *queue, const void *bytes, size_t size)
{
    if (queue->size + size > queue->capacity) {
        size_t capacity = queue->capacity ? queue->capacity : 4096;
        while (capacity < queue->size + size) {
            capacity *= 2;
        }
        uint8_t *grown = realloc(queue->data, capacity);
        if (!grown) {
            return 0;
        }
        queue->data = grown;
        queue->capacity = capacity;
    }
    memcpy(queue->data + queue->size, bytes, size);
    queue->size += size;
    return 1;
}

static void queue_remove(byte_queue *queue, size_t size)
{
    queue->size -= size;
    memmove(queue->data, queue->data + size, queue->size);
}

static void queue_free(byte_queue *queue)
{
    free(queue->data);
    memset(queue, 0, sizeof(byte_queue));
}

static void tell_player(translation_key message)
{
    city_warning_show_custom(translation_for(message), NEW_WARNING_SLOT);
}

// Names the other player in the message, if they have a name
static void tell_player_about_other(translation_key named, translation_key unnamed)
{
    city_warning_show_custom(coop_name_text(named, unnamed, data.other_name, MESSAGE_WIDTH), NEW_WARNING_SLOT);
}

// What a command has to tell, such as why nothing was built, is only for the player who gave it
static void apply_command(const game_command *command)
{
    if (command->from_guest != data.is_host) { // this machine's player gave it
        game_command_execute(command);
    } else {
        game_command_execute_for_other(command);
    }
}

// The city is about to be replaced: a drag in progress cannot continue on the new one
static void prepare_to_load(void)
{
    building_construction_set_shared(1);
    if (data.recording) {
        // alone, what the player is looking at or doing stops time as ever
        game_speed_set_shared(0);
    }
    if (building_construction_in_progress()) {
        building_construction_cancel();
    }
    building_construction_lift_preview();
}

// From now on commands apply as they are given; on the host, those still waiting apply first
static void apply_commands_at_once(void)
{
    game_command_set_handler(0);
    if (data.is_host) {
        if (data.num_commands) {
            building_construction_lift_preview();
        }
        for (int i = 0; i < data.num_commands; i++) {
            apply_command(&data.commands[i]);
        }
    }
    data.num_commands = 0;
}

// Back to playing alone: commands apply as they are given again, and this player's own rules count
static void play_alone(void)
{
    apply_commands_at_once();
    data.repairing = 0;
    data.replaced = 0;
    data.shared = 0;
    data.unanswered_cities = 0;
    data.has_rules = 0;
    data.quick_repairs = 0;
    building_construction_set_shared(0);
    game_rules_restore();
}

static void end_recording(const char *problem)
{
    data.recording = 0;
    int finished = recording_file_finish();
    if (!problem && !finished) {
        problem = "unable to finish writing the recording";
    }
    if (problem) {
        log_error("Recording stopped:", problem, (int) data.step);
    } else {
        log_info("Recording saved:", data.recording_path, 0);
    }
    data.recording_problem = problem;
    data.state = STATE_OFF;
    play_alone();
    tell_player(problem ? TR_COOP_RECORDING_FAILED : TR_COOP_RECORDING_SAVED);
    window_invalidate();
}

// Adds to the recording, which ends if that fails
static int record(recording_entry_type type, const void *payload, size_t size)
{
    const char *problem = recording_file_write(type, payload, size);
    if (problem) {
        end_recording(problem);
    }
    return !problem;
}

static int is_splitting(void)
{
    return data.split.status == COOP_SPLIT_GOING;
}

static void end_split(coop_split_status status)
{
    log_info(status == COOP_SPLIT_DONE ? "Co-op: the recorded game is over, commands given here:" :
        "Co-op: unable to play the recording to its end, commands given here:", 0, (int) data.split.totals.given);
    data.split.status = status;
    data.split.totals.cut_short = split_replay_is_cut_short();
    split_replay_close();
}

static void forget_files(void)
{
    // both read the list, so they end first
    coop_files_send_stop();
    coop_files_receive_stop();
    coop_files_clear(&data.files.list);
    coop_files_clear(&data.files.confirmed);
    data.files.state = FILES_NOT_OFFERED;
    data.files.receiving = 0;
    data.files.refusal[0] = 0;
}

static const char *end_text(net_end end)
{
    switch (end) {
        case NET_END_HERE:
            return "co-op closed";
        case NET_END_PEER:
            return "closed by the other side";
        case NET_END_SILENT:
            return "the connection was lost";
        case NET_END_BAD_INPUT:
            return "that is not an address";
        case NET_END_NOT_FOUND:
            return "no computer has that name";
        case NET_END_REFUSED:
            return "nobody is hosting at that address";
        case NET_END_UNREACHABLE:
            return "no answer from that address";
        case NET_END_SERVER_UNSET:
            return "no play server is set";
        case NET_END_SERVER_SILENT:
            return "the play server does not answer";
        case NET_END_SERVER_REFUSED:
            return "the play server refused";
        case NET_END_NO_HOST:
            return "nobody is hosting with that code";
        case NET_END_WRONG_CODE:
            return "the code does not match";
        case NET_END_CODE_USED_UP:
            return "that code had too many wrong tries";
        case NET_END_BLOCKED:
            return "too many tries on that game from here";
        case NET_END_VERSION:
            return "the versions differ";
        default:
            return "this computer could not open the connection";
    }
}

static void forget_lost_link(void)
{
    net_link_close(data.lost);
    data.lost = 0;
}

// Ends the connection. The end is how a transport would put it, or NET_END_NONE if the game ends it.
static void drop_peer_ended(const char *reason, net_end end)
{
    if (!data.peer) {
        return;
    }
    // however the connection then ends, files that could not be had are why
    int lacks_files = data.files.refusal[0] != 0;
    if (lacks_files) {
        reason = data.files.refusal;
    }
    log_info("Co-op: connection ended:", reason, (int) data.step);
    snprintf(data.end_reason, sizeof(data.end_reason), "%s", reason);
    net_link_get_status(data.peer, &data.ended);
    data.ended.state = NET_CLOSED;
    data.ended.end = lacks_files ? NET_END_NONE : end;
    data.has_ended = 1;
    data.lost_city = data.shared;
    if (data.ended.end != NET_END_NONE && !data.is_host && !data.closing && data.state != STATE_CONNECTING &&
        data.peer->transport->reconnect) {
        net_link_close(data.lost);
        data.lost = data.peer;
    } else {
        net_link_close(data.peer);
        // the host no longer knows the guest the lost link was
        if (end == NET_END_WRONG_CODE || end == NET_END_CODE_USED_UP || end == NET_END_BLOCKED ||
            end == NET_END_VERSION) {
            forget_lost_link();
        }
    }
    data.peer = 0;
    // otherwise only someone who was sharing the city needs to hear that it ended
    if (!data.closing && lacks_files) {
        tell_player(data.is_host ? TR_COOP_GUEST_LACKS_FILES : TR_COOP_FILES_NEEDED);
    } else if (!data.closing && data.shared) {
        if (data.is_host) {
            tell_player_about_other(TR_COOP_NAMED_LEFT, TR_COOP_GUEST_LEFT);
        } else {
            tell_player_about_other(TR_COOP_NAMED_HOST_LOST, TR_COOP_HOST_LOST);
        }
    }
    data.other_name[0] = 0;
    data.other_cursor = 0;
    data.cursor_sent = -1;
    forget_files();
    queue_free(&data.in);
    queue_free(&data.out);
    data.state = data.is_host ? STATE_LISTENING : STATE_OFF;
    // there is no taking a replay up again half way, but a host still waits for the right player
    if (is_splitting() && (!data.is_host || data.split.ready)) {
        end_split(COOP_SPLIT_FAILED);
    }
    play_alone();
}

static void drop_peer(const char *reason)
{
    drop_peer_ended(reason, NET_END_NONE);
}

// For a loss that sending or receiving came upon, called what it was if the transport knows no better
static void drop_lost_peer(const char *otherwise)
{
    net_link_status status;
    net_link_get_status(data.peer, &status);
    net_end end = status.end == NET_END_NONE ? NET_END_PEER : status.end;
    drop_peer_ended(end == NET_END_PEER ? otherwise : end_text(end), end);
}

static void flush_output(void)
{
    while (data.peer && data.out.size) {
        int sent = net_link_send(data.peer, data.out.data, data.out.size);
        if (sent < 0) {
            drop_lost_peer("unable to send");
        } else if (sent == 0) {
            return;
        } else {
            queue_remove(&data.out, sent);
            data.last_sent = time_get_millis();
        }
    }
}

static void send_message(message_type type, const void *payload, size_t size)
{
    if (!data.peer) {
        return;
    }
    uint8_t header[HEADER_SIZE];
    buffer buf;
    buffer_init(&buf, header, HEADER_SIZE);
    buffer_write_u32(&buf, (uint32_t) size);
    buffer_write_u8(&buf, type);
    if (!queue_append(&data.out, header, HEADER_SIZE) || (size && !queue_append(&data.out, payload, size))) {
        drop_peer("out of memory");
    }
}

static void write_hash(buffer *buf, uint64_t hash)
{
    buffer_write_u32(buf, (uint32_t) hash);
    buffer_write_u32(buf, (uint32_t) (hash >> 32));
}

static uint64_t read_hash(buffer *buf)
{
    uint64_t low = buffer_read_u32(buf);
    uint64_t high = buffer_read_u32(buf);
    return low | high << 32;
}

// Fills in a hash for each part of the city, and returns one for the whole
static uint64_t hash_city(uint64_t *piece, int *line, int *num_pieces)
{
    *num_pieces = game_file_io_hash_state(piece, line);
    uint64_t hash = UINT64_C(14695981039346656037);
    for (int i = 0; i < *num_pieces; i++) {
        hash = (hash ^ piece[i]) * UINT64_C(1099511628211);
    }
    // both screens must also agree on whether and how fast time passes
    hash = (hash ^ game_state_is_paused()) * UINT64_C(1099511628211);
    hash = (hash ^ setting_game_speed()) * UINT64_C(1099511628211);
    return hash;
}

uint64_t coop_state_hash(void)
{
    static uint64_t piece[SAVEGAME_MAX_HASHED_PIECES];
    static int line[SAVEGAME_MAX_HASHED_PIECES];
    int num_pieces;
    return hash_city(piece, line, &num_pieces);
}

// What a replay is compared with. The parts tell where it differs.
static void record_check(int with_parts)
{
    static uint64_t piece[SAVEGAME_MAX_HASHED_PIECES];
    static int line[SAVEGAME_MAX_HASHED_PIECES];
    static uint8_t payload[CHECK_HEADER_SIZE + 8 * SAVEGAME_MAX_HASHED_PIECES];
    int num_pieces;
    uint64_t hash = hash_city(piece, line, &num_pieces);
    if (!with_parts) {
        num_pieces = 0;
    }
    buffer buf;
    buffer_init(&buf, payload, sizeof(payload));
    buffer_write_u32(&buf, data.step);
    write_hash(&buf, hash);
    buffer_write_u16(&buf, num_pieces);
    for (int i = 0; i < num_pieces; i++) {
        write_hash(&buf, piece[i]);
    }
    record(RECORDING_CHECK, payload, CHECK_HEADER_SIZE + 8 * (size_t) num_pieces);
}

// Where the player looks, so that a replay can show the same
static void record_view(void)
{
    int view[VIEW_VALUES];
    city_view_get_camera_in_pixels(&view[0], &view[1]);
    view[2] = city_view_get_scale();
    city_view_get_viewport_size_tiles(&view[3], &view[4]);
    if (memcmp(view, data.view, sizeof(view)) == 0) {
        return;
    }
    memcpy(data.view, view, sizeof(view));
    uint8_t payload[4 + 4 * VIEW_VALUES];
    buffer buf;
    buffer_init(&buf, payload, sizeof(payload));
    buffer_write_u32(&buf, data.step);
    for (int i = 0; i < VIEW_VALUES; i++) {
        buffer_write_i32(&buf, view[i]);
    }
    record(RECORDING_VIEW, payload, sizeof(payload));
}

// The host applies its own commands at the next step, like the guest's
static void queue_command(const game_command *command)
{
    if (data.num_commands < MAX_QUEUED_COMMANDS) {
        data.commands[data.num_commands++] = *command;
        return;
    }
    // no command is lost: parting applies the waiting ones and tells the player, and this one follows
    if (data.recording) {
        end_recording("too many commands waiting");
    } else {
        drop_peer("too many commands waiting");
    }
    apply_command(command);
}

static void send_command(const game_command *command)
{
    uint8_t payload[COOP_COMMAND_SIZE];
    buffer buf;
    buffer_init(&buf, payload, sizeof(payload));
    coop_write_command(&buf, command);
    send_message(MESSAGE_COMMAND, payload, sizeof(payload));
}

// While a recording is played again, what these players do themselves changes nothing
static void ignore_command(const game_command *command)
{}

static const char *snapshot_path(void)
{
    static char path[600];
    snprintf(path, sizeof(path), "%s%s",
        platform_file_manager_get_directory_for_location(PATH_LOCATION_SAVEGAME, 0),
        data.is_host ? "coop-host.svx" : "coop-guest.svx");
    return path;
}

// Host and guest both come through here, so that they start from the very same state
static int load_snapshot(uint64_t seed, int paused, int speed)
{
    prepare_to_load();
    random_set_next_game_seed(seed);
    data.loading_snapshot = 1;
    int result = game_file_load_saved_game(snapshot_path());
    data.loading_snapshot = 0;
    // it only carries the city across: left among the saved games it would pass for one of the player's
    platform_file_manager_remove_file(snapshot_path());
    if (result != FILE_LOAD_SUCCESS) {
        return 0;
    }
    // stays set when the host loads that city again, to repair it after a recording has run out
    if (!data.is_host || is_splitting()) {
        city_borrowed = 1;
    }
    game_undo_disable();
    window_city_show();
    // loading starts the city running at the default speed
    game_command set_paused = { GAME_COMMAND_SET_PAUSED, { paused } };
    game_command set_speed = { GAME_COMMAND_SET_SPEED, { speed } };
    game_command_execute(&set_paused);
    game_command_execute(&set_speed);
    data.step = 0;
    data.done = 0;
    data.matched = 0;
    data.differ = 0;
    data.snapshot_hash = coop_state_hash();
    return 1;
}

static void snapshot_failed(const char *reason)
{
    if (data.recording) {
        end_recording(reason);
    } else {
        drop_peer(reason);
    }
}

static void send_recorded_city(void);

static void start_snapshot(void)
{
    if (is_splitting() && !data.repairing) {
        send_recorded_city();
        return;
    }
    prepare_to_load();
    if (!game_file_write_saved_game(snapshot_path())) {
        snapshot_failed("unable to save the city");
        return;
    }
    FILE *fp = file_open(snapshot_path(), "rb");
    if (!fp) {
        snapshot_failed("unable to read the snapshot");
        return;
    }
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    uint8_t *payload = size > 0 && size < MAX_PAYLOAD_FROM_HOST - SNAPSHOT_HEADER_SIZE ?
        malloc(size + SNAPSHOT_HEADER_SIZE) : 0;
    int read = payload && fread(payload + SNAPSHOT_HEADER_SIZE, 1, size, fp) == (size_t) size;
    file_close(fp);
    // A new seed for each snapshot keeps the game random; the host picks it for both
    uint64_t seed = (uint64_t) time(0) << 20 ^ (uint64_t) clock() ^ system_get_ticks();
    int paused = game_state_is_paused();
    int speed = setting_game_speed();
    buffer buf;
    if (read) {
        buffer_init(&buf, payload, SNAPSHOT_HEADER_SIZE);
        write_hash(&buf, seed);
        buffer_write_u32(&buf, data.hash_interval);
        buffer_write_u32(&buf, data.repairing);
        buffer_write_u32(&buf, paused);
        buffer_write_u32(&buf, speed);
        // later cities keep the rules; the host also keeps to them until the guest goes, even if its options change
        if (!data.has_rules) {
            buffer rules;
            buffer_init(&rules, data.rules, GAME_RULES_SIZE);
            game_rules_write(&rules);
            buffer_reset(&rules);
            game_rules_use(&rules);
            data.has_rules = 1;
        }
        buffer_write_raw(&buf, data.rules, GAME_RULES_SIZE);
    }
    if (!read || !load_snapshot(seed, paused, speed)) {
        free(payload);
        snapshot_failed("unable to prepare the snapshot");
        return;
    }
    if (data.recording) {
        // the file has the city as soon as it is written
        data.state = STATE_PLAYING;
        data.shared = 1;
        game_command_set_handler(queue_command);
        memset(data.view, 0, sizeof(data.view));
        if (record(RECORDING_CITY, payload, size + SNAPSHOT_HEADER_SIZE)) {
            record_check(1);
        }
        free(payload);
        if (data.recording) {
            tell_player(TR_COOP_RECORDING_CITY);
        }
        return;
    }
    send_message(MESSAGE_SNAPSHOT, payload, size + SNAPSHOT_HEADER_SIZE);
    free(payload);
    // the guest has had no reason to talk until now
    data.last_received = time_get_millis();
    data.state = STATE_LOADING;
    data.unanswered_cities++;
    // from now on, commands wait for a step
    game_command_set_handler(is_splitting() ? ignore_command : queue_command);
    log_info("Co-op: sent the city to the guest, bytes:", 0, (int) size);
}

static void refuse(const char *reason)
{
    send_message(MESSAGE_REFUSE, reason, strlen(reason));
    flush_output();
    drop_peer(reason);
}

static void receive_hello(buffer *buf, size_t size)
{
    char build_id[BUILD_ID_LENGTH] = { 0 };
    if (data.state != STATE_GREETING || size != HELLO_SIZE ||
        buffer_read_u32(buf) != PROTOCOL_MAGIC || buffer_read_u32(buf) != PROTOCOL_VERSION) {
        drop_peer("not a matching co-op game");
        return;
    }
    buffer_read_raw(buf, build_id, BUILD_ID_LENGTH);
    build_id[BUILD_ID_LENGTH - 1] = 0;
    if (strcmp(build_id, system_build_id()) != 0) {
        refuse("the host runs a different version of the game");
        return;
    }
    if (read_hash(buf) != assets_fingerprint()) {
        refuse("the two games have different graphics files, check the assets folder");
        return;
    }
    char name[COOP_NAME_WIRE_SIZE];
    buffer_read_raw(buf, name, COOP_NAME_WIRE_SIZE);
    coop_name_read(data.other_name, name);
    // the snapshot is taken once the host is looking at the city
    data.state = STATE_LOADING;
    data.snapshot_hash = 0;
    uint8_t own[COOP_NAME_LENGTH];
    coop_name_get_own(own);
    coop_name_write(name, own);
    send_message(MESSAGE_WELCOME, name, COOP_NAME_WIRE_SIZE);
}

// What the save holds about one player's screen
typedef struct {
    int camera_x;
    int camera_y;
    int graph_order;
    int orientation; // only kept where each player turns their own view
    uint8_t bookmarks[32];
    uint8_t empire_map[12];
} own_view;

static void keep_own_view(own_view *view)
{
    buffer buf;
    city_view_get_camera(&view->camera_x, &view->camera_y);
    view->graph_order = city_population_graph_order();
    view->orientation = city_view_orientation();
    buffer_init(&buf, view->bookmarks, sizeof(view->bookmarks));
    map_bookmark_save_state(&buf);
    buffer_init(&buf, view->empire_map, sizeof(view->empire_map));
    empire_save_state(&buf);
}

static void restore_own_view(own_view *view)
{
    buffer buf;
    if (city_view_is_own()) {
        game_orientation_face(view->orientation);
    }
    city_view_set_camera(view->camera_x, view->camera_y);
    city_population_set_graph_order(view->graph_order);
    buffer_init(&buf, view->bookmarks, sizeof(view->bookmarks));
    map_bookmark_load_state(&buf);
    buffer_init(&buf, view->empire_map, sizeof(view->empire_map));
    empire_load_state(&buf);
}

// Takes up a city laid out as the host sends it
static int load_city(const uint8_t *payload, size_t size)
{
    if (size <= SNAPSHOT_HEADER_SIZE) {
        return 0;
    }
    FILE *fp = file_open(snapshot_path(), "wb");
    size_t city_size = size - SNAPSHOT_HEADER_SIZE;
    int written = fp && fwrite(payload + SNAPSHOT_HEADER_SIZE, 1, city_size, fp) == city_size;
    if (fp) {
        written = file_close(fp) && written;
    }
    buffer buf;
    buffer_init(&buf, (void *) payload, SNAPSHOT_HEADER_SIZE);
    uint64_t seed = read_hash(&buf);
    // the player may be watching the end of a mission; the new city cuts that short
    if (window_is(WINDOW_VIDEO)) {
        video_stop();
        system_show_cursor();
    }
    sound_speech_stop();
    uint32_t interval = buffer_read_u32(&buf);
    // a repair must leave the guest's screen alone, not copy the host's
    int repair = buffer_read_u32(&buf) && data.state == STATE_PLAYING;
    int paused = buffer_read_u32(&buf);
    int speed = buffer_read_u32(&buf);
    own_view view;
    keep_own_view(&view);
    setting_keep_own_progress();
    if (!written || !interval || !game_rules_use(&buf) || !load_snapshot(seed, paused, speed)) {
        return 0;
    }
    if (repair) {
        restore_own_view(&view);
        tell_player(TR_COOP_REPAIRING);
    } else {
        // popups still waiting belong to the last city
        city_message_clear_queue();
        if (city_mission_is_starting()) {
            // what the host was shown on the way into the mission
            city_message_queue_all();
            window_mission_briefing_show_review();
        }
        if (is_splitting()) {
            if (data.split.city + 1 >= split_replay_num_cities()) {
                return 0;
            }
            data.split.city++;
            data.split.next_command = 0;
            data.split.received = 0;
            data.split.ticks = 0;
            data.split.tick_time = time_get_millis();
            data.split.totals.cities++;
            data.split.totals.commands += split_replay_city(data.split.city)->num_commands;
        }
    }
    data.hash_interval = interval;
    return 1;
}

static void receive_snapshot(const uint8_t *payload, size_t size)
{
    if (data.state != STATE_GREETING && data.state != STATE_PLAYING) {
        drop_peer("unexpected city");
        return;
    }
    // files still on their way, or lacking, were for a city that is gone
    coop_files_receive_stop();
    data.files.receiving = 0;
    data.files.refusal[0] = 0;
    if (!load_city(payload, size)) {
        drop_peer("unable to load the city");
        return;
    }
    if (!data.shared && *data.other_name) {
        // there is nothing to say on joining a host without a name
        tell_player_about_other(TR_COOP_NAMED_PLAYING_WITH, TR_COOP_NAMED_PLAYING_WITH);
    }
    data.state = STATE_PLAYING;
    data.shared = 1;
    game_command_set_handler(is_splitting() ? ignore_command : send_command);
    uint8_t reply[8];
    buffer buf;
    buffer_init(&buf, reply, sizeof(reply));
    write_hash(&buf, data.snapshot_hash);
    send_message(MESSAGE_READY, reply, sizeof(reply));
    log_info("Co-op: joined the city", 0, 0);
}

static void states_differ(void)
{
    data.differ = 1;
    log_error("Co-op: the two cities differ at step", 0, (int) data.done);
    drop_peer("the cities differ");
}

// The host's city counts: the guest gets it again, the same way as when joining
static void repair_guest(void)
{
    if (data.done >= SETTLED_STEPS) {
        data.quick_repairs = 0;
    }
    // a city played step by step as recorded has no excuse to differ
    if (data.quick_repairs == MAX_QUICK_REPAIRS || (is_splitting() && !data.split.realistic)) {
        states_differ();
        return;
    }
    log_error("Co-op: sending the city again, the two differ at step", 0, (int) data.done);
    data.quick_repairs++;
    data.repairs++;
    data.repairing = 1;
    data.state = STATE_LOADING;
    data.snapshot_hash = 0;
    // reports still on their way are about the old city and nothing more is due
    data.done = data.step;
}

static void receive_replay(buffer *buf)
{
    if (read_hash(buf) != split_replay_fingerprint()) {
        refuse("the two have different recordings");
        return;
    }
    data.split.ready = 1;
}

static void run_step(int run_tick, const game_command *commands, int num_commands)
{
    // what this player is previewing must be off the map until coop_run() is done
    building_construction_lift_preview();
    for (int i = 0; i < num_commands; i++) {
        apply_command(&commands[i]);
    }
    if (run_tick) {
        game_tick_run();
        // both do this: saving the start of a mission is noted in the city itself
        game_file_write_mission_saved_game();
        data.split.ticks++;
        data.split.tick_time = time_get_millis();
    }
    data.step++;
}

// Whether the recorded game had got this far: so many ticks in this city, then so long a wait
static int split_is_due(int ticks, uint32_t wait_millis)
{
    return data.split.ticks > ticks || (data.split.ticks == ticks &&
        time_get_millis() - data.split.tick_time >= wait_millis / data.split.hurry);
}

// Gives this player's recorded commands that are due, in the recorded order
static void give_due_commands(void)
{
    const split_city *city = split_replay_city(data.split.city);
    while (is_splitting() && data.split.next_command < city->num_commands) {
        const split_command *recorded = split_replay_command(city->first_command + data.split.next_command);
        if (recorded->by_guest == !data.is_host) {
            if (!split_is_due(recorded->ticks_before, recorded->wait_millis)) {
                return;
            }
            // as recorded, and so past game_command_issue, which has already had its say
            if (data.is_host) {
                game_command own = recorded->command;
                own.from_guest = 0; // as the host marks the guest's when they arrive
                queue_command(&own);
            } else {
                send_command(&recorded->command);
            }
            data.split.totals.given++;
        }
        data.split.next_command++;
    }
}

static void receive_step(buffer *buf, size_t size)
{
    if (data.state != STATE_PLAYING || size < 7) {
        drop_peer("unexpected step");
        return;
    }
    uint32_t step = buffer_read_u32(buf);
    int run_tick = buffer_read_u8(buf);
    int count = buffer_read_u16(buf);
    if (step != data.step + 1 || count > MAX_COMMANDS_PER_STEP || size != 7 + (size_t) count * COOP_COMMAND_SIZE) {
        drop_peer("broken step");
        return;
    }
    static game_command commands[MAX_COMMANDS_PER_STEP];
    for (int i = 0; i < count; i++) {
        coop_read_command(buf, &commands[i]);
    }
    run_step(run_tick, commands, count);
    if (!data.peer) {
        return; // a replay reports to nobody
    }

    uint8_t reply[13];
    buffer out;
    buffer_init(&out, reply, sizeof(reply));
    buffer_write_u32(&out, data.step);
    int with_hash = data.step % data.hash_interval == 0;
    buffer_write_u8(&out, with_hash);
    write_hash(&out, with_hash ? coop_state_hash() : 0);
    send_message(MESSAGE_DONE, reply, sizeof(reply));
}

static void receive_done(buffer *buf, size_t size)
{
    if (data.state != STATE_PLAYING || size != 13) {
        drop_peer("unexpected report");
        return;
    }
    uint32_t step = buffer_read_u32(buf);
    int with_hash = buffer_read_u8(buf);
    uint64_t hash = read_hash(buf);
    if (step != data.done + 1 || step > data.step) {
        drop_peer("broken report");
        return;
    }
    data.done = step;
    if (step % data.hash_interval == 0) {
        if (!with_hash || hash != data.hashes[step % (MAX_STEPS_AHEAD + 1)]) {
            repair_guest();
            return;
        }
        data.matched++;
        if (is_splitting()) {
            data.split.totals.matched++;
        }
    }
}

static void receive_ready(buffer *buf)
{
    uint64_t hash = read_hash(buf);
    // only the report on the last city sent counts, and only if it has not been replaced since
    if (--data.unanswered_cities || !data.snapshot_hash) {
        return;
    }
    if (hash != data.snapshot_hash) {
        states_differ();
        return;
    }
    if (data.repairing) {
        tell_player(TR_COOP_REPAIRING);
    } else if (!data.shared) {
        tell_player_about_other(TR_COOP_NAMED_JOINED, TR_COOP_GUEST_JOINED);
    }
    data.shared = 1;
    data.state = STATE_PLAYING;
    data.repairing = 0;
    data.replaced = 0;
    data.had_guest = 1;
    if (data.holding) {
        // a command like any other, so that both start at the same step
        data.holding = 0;
        game_command_issue(GAME_COMMAND_SET_PAUSED, 0, 0);
    }
    log_info("Co-op: the guest has the city", 0, 0);
}

static void receive_command(buffer *buf)
{
    game_command command;
    coop_read_command(buf, &command);
    if (data.replaced) {
        return; // it was given in the city that is gone
    }
    if (game_command_is_host_only(command.type)) {
        log_error("Co-op: the guest may not give this command:", 0, command.type);
        return;
    }
    command.from_guest = 1;
    if (is_splitting()) {
        data.split.received++;
    }
    queue_command(&command);
}

static void receive_replay_over(buffer *buf)
{
    building_construction_lift_preview();
    uint64_t hash = coop_state_hash();
    give_due_commands(); // passes over the host's that are left
    if (!is_splitting()) {
        return;
    }
    if (read_hash(buf) != hash) {
        data.differ = 1;
        drop_peer("the cities differ at the end of the replay");
    } else if (data.split.city + 1 != split_replay_num_cities() ||
        data.split.next_command != split_replay_city(data.split.city)->num_commands) {
        drop_peer("the replay ended early");
    } else {
        data.split.totals.hash = hash;
        end_split(COOP_SPLIT_DONE);
        game_command_set_handler(send_command);
        tell_player(TR_COOP_REPLAY_OVER);
    }
}

// What a city uses has all reached the guest
static void settle_files(void)
{
    coop_files_send_stop();
    coop_files_clear(&data.files.confirmed);
    data.files.confirmed = data.files.list;
    memset(&data.files.list, 0, sizeof(data.files.list));
    data.files.state = FILES_SETTLED;
}

static void receive_files_answer(buffer *buf, size_t size)
{
    uint32_t offer = buffer_read_u32(buf);
    int answer = buffer_read_u8(buf);
    if (data.files.state != FILES_OFFERED || offer != data.files.offer) {
        return; // about a city that has since been replaced
    }
    uint32_t count = data.files.list.count;
    if (answer == FILES_TAKEN && size == FILES_ANSWER_HEADER_SIZE + (size_t) count) {
        const uint8_t *wanted = buf->data + FILES_ANSWER_HEADER_SIZE;
        if (!memchr(wanted, 1, count)) {
            settle_files();
        } else if (coop_files_send_start(&data.files.list, wanted)) {
            data.files.state = FILES_SENDING;
            tell_player(TR_COOP_SENDING_FILES);
        } else {
            drop_peer("out of memory");
        }
        return;
    }
    uint32_t index = size == FILES_ANSWER_HEADER_SIZE + 4 ? buffer_read_u32(buf) : count;
    if ((answer != FILES_DECLINED && answer != FILES_DIFFER) || index >= count) {
        drop_peer("broken answer about files");
        return;
    }
    // named from the host's own list: the guest's words are not shown
    char name[COOP_FILES_MAX_PATH];
    coop_files_get_name(&data.files.list, (int) index, name);
    snprintf(data.files.refusal, sizeof(data.files.refusal), answer == FILES_DECLINED ?
        "the other player does not have: %s" : "the other player has a different: %s", name);
    drop_peer(data.files.refusal);
}

static void answer_files(files_answer answer, const void *rest, size_t size)
{
    static uint8_t payload[MAX_PAYLOAD_FROM_GUEST];
    buffer buf;
    buffer_init(&buf, payload, sizeof(payload));
    buffer_write_u32(&buf, data.files.offer);
    buffer_write_u8(&buf, answer);
    buffer_write_raw(&buf, rest, size);
    send_message(MESSAGE_FILES_ANSWER, payload, FILES_ANSWER_HEADER_SIZE + size);
}

// The guest cannot have the city. It says so, and the host then ends the connection
static void refuse_files(files_answer answer, int first, int others)
{
    char name[COOP_FILES_MAX_PATH];
    coop_files_get_name(&data.files.list, first, name);
    if (answer == FILES_DIFFER) {
        snprintf(data.files.refusal, sizeof(data.files.refusal),
            "yours differs from the host's, move it away first: %s", name);
    } else if (others) {
        snprintf(data.files.refusal, sizeof(data.files.refusal),
            "first get these from the host: %s and %d more", name, others);
    } else {
        snprintf(data.files.refusal, sizeof(data.files.refusal), "first get this from the host: %s", name);
    }
    log_info("Co-op: unable to take the city:", data.files.refusal, 0);
    uint8_t index[4];
    buffer buf;
    buffer_init(&buf, index, sizeof(index));
    buffer_write_u32(&buf, first);
    answer_files(answer, index, sizeof(index));
}

// What the host's next city uses: this player takes what is lacking, if they allow that
static void receive_files(const uint8_t *payload, size_t size)
{
    if ((data.state != STATE_GREETING && data.state != STATE_PLAYING) || data.files.refusal[0] || size < 4) {
        drop_peer("unexpected files");
        return;
    }
    // whatever was still arriving was for a city that is gone
    coop_files_receive_stop();
    data.files.receiving = 0;
    buffer buf;
    buffer_init(&buf, (void *) payload, 4);
    data.files.offer = buffer_read_u32(&buf);
    buffer_init(&buf, (void *) (payload + 4), size - 4);
    if (!coop_files_read_list(&buf, &data.files.list)) {
        drop_peer("the host offered files that cannot be accepted");
        return;
    }
    int count = data.files.list.count;
    uint8_t *wanted = calloc(count + 1, 1);
    if (!wanted) {
        drop_peer("out of memory");
        return;
    }
    int first;
    int others;
    coop_files_state found = coop_files_check(&data.files.list, wanted, &first, &others);
    if (found == COOP_FILES_DIFFERENT) {
        refuse_files(FILES_DIFFER, first, others);
    } else if (found == COOP_FILES_MISSING && !config_get(CONFIG_COOP_ACCEPT_FILES)) {
        refuse_files(FILES_DECLINED, first, others);
    } else if (found == COOP_FILES_MISSING && !coop_files_receive_start(&data.files.list, wanted)) {
        drop_peer("unable to receive the host's files");
    } else {
        if (found == COOP_FILES_MISSING) {
            data.files.receiving = 1;
            tell_player(TR_COOP_RECEIVING_FILES);
        }
        answer_files(FILES_TAKEN, wanted, count);
    }
    free(wanted);
}

static void receive_file_data(buffer *buf, size_t size)
{
    if (!data.files.receiving || size < 4) {
        drop_peer("unexpected file");
        return;
    }
    uint32_t index = buffer_read_u32(buf);
    coop_files_receive_result result = coop_files_receive((int) index, buf->data + 4, size - 4);
    if (result == COOP_FILES_RECEIVE_FAILED) {
        drop_peer("unable to receive the host's files");
    } else if (result == COOP_FILES_RECEIVE_DONE) {
        data.files.receiving = 0;
        log_info("Co-op: received the files", 0, 0);
    }
}

// Only a place on the map counts; whatever else is sent is taken as no cursor
static void receive_cursor(buffer *buf)
{
    unsigned int x = buffer_read_u16(buf);
    unsigned int y = buffer_read_u16(buf);
    data.other_cursor = 0;
    if (x < (unsigned int) map_data.width && y < (unsigned int) map_data.height) {
        data.other_cursor = map_grid_offset(x, y);
        data.other_cursor_at = time_get_millis();
    }
}

static void handle_message(int type, const uint8_t *payload, size_t size)
{
    buffer buf;
    buffer_init(&buf, (void *) payload, size);
    if (type == MESSAGE_PING && !size) {
        // one who plays a recording along says so right after the hello, before any ping
        if (data.is_host && is_splitting() && !data.split.ready && data.state == STATE_LOADING) {
            refuse("the one joining is not playing the recording");
        }
        return; // receiving it was enough to show the other end is there
    }
    if (type == MESSAGE_CURSOR && size == CURSOR_SIZE) {
        // one sent just before a city is replaced arrives while this end is not playing, and is of no use
        if (data.state == STATE_PLAYING && !data.repairing && !data.replaced) {
            receive_cursor(&buf);
        }
        return;
    }
    if (data.is_host) {
        if (type == MESSAGE_HELLO) {
            receive_hello(&buf, size);
        } else if (type == MESSAGE_FILES_ANSWER && size >= FILES_ANSWER_HEADER_SIZE) {
            receive_files_answer(&buf, size);
        } else if (type == MESSAGE_REPLAY && is_splitting() && !data.split.ready &&
            data.state == STATE_LOADING && size == 8) {
            receive_replay(&buf);
        } else if (type == MESSAGE_READY && data.unanswered_cities && size == 8) {
            receive_ready(&buf);
        } else if (type == MESSAGE_COMMAND && size == COOP_COMMAND_SIZE &&
            (data.state == STATE_PLAYING || data.repairing || data.replaced)) {
            receive_command(&buf);
        } else if (type == MESSAGE_DONE) {
            // reports still on their way may be about a city that is being replaced
            if (!data.repairing && !data.replaced) {
                receive_done(&buf, size);
            }
        } else {
            drop_peer("unexpected message");
        }
    } else {
        if (type == MESSAGE_SNAPSHOT) {
            receive_snapshot(payload, size);
        } else if (type == MESSAGE_STEP) {
            receive_step(&buf, size);
        } else if (type == MESSAGE_FILES) {
            receive_files(payload, size);
        } else if (type == MESSAGE_FILE_DATA) {
            receive_file_data(&buf, size);
        } else if (type == MESSAGE_WELCOME && data.state == STATE_GREETING && size == COOP_NAME_WIRE_SIZE) {
            coop_name_read(data.other_name, (const char *) payload);
        } else if (type == MESSAGE_HOLD && data.state == STATE_PLAYING && !size) {
            tell_player_about_other(TR_COOP_NAMED_WAITING_FOR_HOST, TR_COOP_WAITING_FOR_HOST);
        } else if (type == MESSAGE_REPLAY_OVER && is_splitting() && data.state == STATE_PLAYING && size == 8) {
            receive_replay_over(&buf);
        } else if (type == MESSAGE_REFUSE) {
            char reason[160];
            snprintf(reason, sizeof(reason), "the host refused: %.*s", size < 120 ? (int) size : 120,
                (const char *) payload);
            drop_peer(reason);
        } else {
            drop_peer("unexpected message");
        }
    }
}

// Handles at most max_steps steps, so that a guest that is behind keeps drawing while catching up
static void handle_input(int max_steps)
{
    size_t max_payload = data.is_host ? MAX_PAYLOAD_FROM_GUEST : MAX_PAYLOAD_FROM_HOST;
    uint8_t chunk[16384];
    int closed = 0;
    // read no more than one largest message ahead of what has been handled
    while (data.in.size < max_payload + HEADER_SIZE) {
        int received = net_link_receive(data.peer, chunk, sizeof(chunk));
        if (received <= 0) {
            closed = received < 0;
            break;
        }
        data.last_received = time_get_millis();
        if (!queue_append(&data.in, chunk, received)) {
            drop_peer("out of memory");
            return;
        }
    }
    int steps = 0;
    size_t handled = 0;
    while (data.peer && data.in.size - handled >= HEADER_SIZE && steps < max_steps) {
        buffer header;
        buffer_init(&header, data.in.data + handled, HEADER_SIZE);
        size_t size = buffer_read_u32(&header);
        int type = buffer_read_u8(&header);
        if (size > max_payload) {
            drop_peer("message too large");
            return;
        }
        if (data.in.size - handled - HEADER_SIZE < size) {
            break;
        }
        handle_message(type, data.in.data + handled + HEADER_SIZE, size);
        handled += HEADER_SIZE + size;
        if (type == MESSAGE_STEP) {
            steps++;
        }
    }
    if (!data.peer) {
        return;
    }
    if (handled) {
        queue_remove(&data.in, handled);
    }
    if (closed && !steps) {
        drop_lost_peer("closed by the other side");
    }
}

// Tells the guest, or the recording, what the next step is made of. Returns whether it did.
static int share_step(int run_tick, const game_command *commands, int count)
{
    static uint8_t payload[7 + MAX_COMMANDS_PER_STEP * COOP_COMMAND_SIZE];
    buffer buf;
    buffer_init(&buf, payload, sizeof(payload));
    buffer_write_u32(&buf, data.step + 1);
    buffer_write_u8(&buf, run_tick);
    buffer_write_u16(&buf, count);
    for (int i = 0; i < count; i++) {
        coop_write_command(&buf, &commands[i]);
    }
    size_t size = 7 + (size_t) count * COOP_COMMAND_SIZE;
    if (data.recording) {
        return record(RECORDING_STEP, payload, size);
    }
    send_message(MESSAGE_STEP, payload, size);
    return data.peer != 0;
}

// Runs a step that has been shared, and notes what the city is after it
static void run_shared_step(int run_tick, const game_command *commands, int count)
{
    run_step(run_tick, commands, count);
    if (data.recording) {
        data.done = data.step; // there is nobody to wait for
        if (data.step % data.hash_interval == 0) {
            record_check(data.step % (data.hash_interval * CHECKS_PER_PARTS) == 0);
        }
    } else if (data.step % data.hash_interval == 0) {
        data.hashes[data.step % (MAX_STEPS_AHEAD + 1)] = coop_state_hash();
    }
}

static void remove_waiting_commands(int count)
{
    data.num_commands -= count;
    memmove(data.commands, data.commands + count, data.num_commands * sizeof(game_command));
}

static void send_step(int run_tick)
{
    int count = data.num_commands < MAX_COMMANDS_PER_STEP ? data.num_commands : MAX_COMMANDS_PER_STEP;
    if (!share_step(run_tick, data.commands, count)) {
        return;
    }
    // running the step can issue further commands, which wait for the next one
    static game_command commands[MAX_COMMANDS_PER_STEP];
    memcpy(commands, data.commands, count * sizeof(game_command));
    remove_waiting_commands(count);
    run_shared_step(run_tick, commands, count);
}

// Records what is still waiting to be applied, and the city as it is left
static void record_city_end(void)
{
    for (int i = 0; i < MAX_LAST_STEPS && data.recording && data.num_commands; i++) {
        send_step(0);
    }
    if (data.recording) {
        building_construction_lift_preview();
        record_check(1);
    }
}

static int is_timed_out(void)
{
    time_millis now = time_get_millis();
    // each end says something now and then, even in a paused game, so silence means the other one is gone
    return now - data.last_received > SILENCE_TIMEOUT_MILLIS ||
        (data.out.size && now - data.last_sent > SILENCE_TIMEOUT_MILLIS);
}

static void accept_guest(void)
{
    net_link *link = data.listener ? net_listener_accept(data.listener) : 0;
    if (!link && data.online) {
        link = net_listener_accept(data.online);
    }
    if (!link) {
        return;
    }
    if (data.peer) {
        // A guest that left and is coming back: its last messages may have been read in this frame
        // with the end of its connection still behind them, which another read finds.
        handle_input(MAX_STEPS_PER_FRAME);
    }
    if (data.peer) {
        // a guest whose connection died looks the same as a quiet one until it times out
        if (time_get_millis() - data.last_received <= REPLACE_QUIET_MILLIS) {
            net_link_close(link);
            return;
        }
        drop_peer("replaced by a new connection");
    }
    data.peer = link;
    data.state = STATE_GREETING;
    data.last_received = data.last_sent = time_get_millis();
}

// Stops time on the host's map if chosen, while nobody has joined. Returns whether it did.
static int hold_time(void)
{
    // a city the host paused stays the host's to start
    if (!data.wait_for_guest || game_state_is_paused()) {
        return 0;
    }
    game_state_pause();
    data.holding = 1;
    tell_player(TR_COOP_TIME_HELD);
    return 1;
}

static int files_are_under_way(void)
{
    return data.files.state == FILES_OFFERED || data.files.state == FILES_SENDING;
}

// Tells the guest what the city in front of the host uses, unless that is nothing new
static void offer_files(void)
{
    coop_files_collect(&data.files.list);
    if (!data.files.list.count || coop_files_are_same(&data.files.list, &data.files.confirmed)) {
        data.files.state = FILES_SETTLED;
        return;
    }
    size_t size = 4 + coop_files_list_size(&data.files.list);
    uint8_t *payload = malloc(size);
    if (!payload) {
        drop_peer("out of memory");
        return;
    }
    buffer buf;
    buffer_init(&buf, payload, size);
    buffer_write_u32(&buf, ++data.files.offer);
    coop_files_write_list(&buf, &data.files.list);
    data.files.state = FILES_OFFERED;
    send_message(MESSAGE_FILES, payload, size);
    free(payload);
}

// Files can take long, so the host plays on meanwhile, and the city goes out as it is by then.
// Returns whether time was stopped to wait for a first guest.
static int play_on_while_sending(void)
{
    // a drag begun in a shared city cannot be finished as one begun alone
    if (building_construction_is_shared() && building_construction_in_progress()) {
        building_construction_cancel();
    }
    apply_commands_at_once();
    building_construction_set_shared(0);
    // a guest who was there before the map was is waited for like one yet to come
    if (data.had_guest || data.arrived) {
        return 0;
    }
    data.arrived = 1;
    return hold_time();
}

// Passes on more of the files, as fast as the connection takes them
static void send_files(void)
{
    static uint8_t payload[4 + COOP_FILES_CHUNK_SIZE];
    while (data.peer && data.out.size < MAX_FILE_BYTES_WAITING) {
        int index;
        size_t size;
        coop_files_send_result result = coop_files_send_next(&index, payload + 4, &size);
        if (result == COOP_FILES_SEND_FAILED) {
            drop_peer("unable to read a file to send");
            return;
        }
        if (result == COOP_FILES_SEND_DONE) {
            log_info("Co-op: sent the files", 0, 0);
            settle_files();
            return;
        }
        buffer buf;
        buffer_init(&buf, payload, 4);
        buffer_write_u32(&buf, index);
        send_message(MESSAGE_FILE_DATA, payload, 4 + size);
    }
}

// A guest gets the city only while the host is on the map, so a host looking at something else is told
static void watch_for_kept_out_guest(void)
{
    int kept_out = data.state == STATE_LOADING && !data.snapshot_hash && data.map_seen &&
        !files_are_under_way() && !window_is(WINDOW_CITY);
    if (kept_out != data.guest_kept_out) {
        data.guest_kept_out = kept_out;
        window_invalidate();
    }
}

static coop_replay_status replay_check(const uint8_t *payload, size_t size)
{
    static uint64_t piece[SAVEGAME_MAX_HASHED_PIECES];
    static int line[SAVEGAME_MAX_HASHED_PIECES];
    if (size < CHECK_HEADER_SIZE) {
        return COOP_REPLAY_BROKEN;
    }
    buffer buf;
    buffer_init(&buf, (void *) payload, size);
    uint32_t step = buffer_read_u32(&buf);
    uint64_t recorded = read_hash(&buf);
    int num_recorded = buffer_read_u16(&buf);
    if (step != data.step || size != CHECK_HEADER_SIZE + 8 * (size_t) num_recorded) {
        return COOP_REPLAY_BROKEN;
    }
    int num_pieces;
    if (hash_city(piece, line, &num_pieces) == recorded) {
        data.replayed.checks++;
        return COOP_REPLAY_GOING;
    }
    log_error("Replay: the city differs from the recorded one at step", 0, (int) step);
    for (int i = 0; i < num_recorded && i < num_pieces; i++) {
        if (read_hash(&buf) != piece[i]) {
            log_error("Replay: it differs in the part saved at this line of file_io.c:", 0, line[i]);
        }
    }
    data.differ = 1;
    return COOP_REPLAY_DIFFERS;
}

// Compares the city with the recording. Returns whether it is still the recorded one.
static int matches_recording(int first_check, int num_checks)
{
    if (game_rules_own_view_is_forced()) {
        return 1; // the recording was hashed as played, with the view in it
    }
    for (int i = 0; i < num_checks; i++) {
        const split_bytes *check = split_replay_check(first_check + i);
        if (replay_check(split_replay_bytes(check), check->size) != COOP_REPLAY_GOING) {
            drop_peer("the city is not the one that was recorded");
            return 0;
        }
        data.split.totals.checks++;
    }
    return 1;
}

static void send_recorded_city(void)
{
    const split_city *city = split_replay_city(data.split.city + 1);
    const uint8_t *payload = split_replay_bytes(&city->city);
    if (!load_city(payload, city->city.size)) {
        drop_peer("unable to load the recorded city");
        return;
    }
    // what a repair, and any city after the replay, goes by
    memcpy(data.rules, payload + SNAPSHOT_HEADER_SIZE - GAME_RULES_SIZE, GAME_RULES_SIZE);
    data.has_rules = 1;
    send_message(MESSAGE_SNAPSHOT, payload, city->city.size);
    if (!data.peer) {
        return;
    }
    data.last_received = time_get_millis();
    data.state = STATE_LOADING;
    data.unanswered_cities++;
    game_command_set_handler(ignore_command);
    log_info("Co-op: sent the recorded city to the guest, number:", 0, data.split.city + 1);
    matches_recording(city->first_check, city->num_checks);
}

static int is_same_command(const game_command *a, const game_command *b)
{
    return a->type == b->type && memcmp(a->args, b->args, sizeof(a->args)) == 0;
}

// Steps made as they were recorded, each once the guest's commands for it are here
static void run_recorded_steps(int ticks)
{
    const split_city *city = split_replay_city(data.split.city);
    while (data.state == STATE_PLAYING && data.step < (uint32_t) city->num_steps &&
        data.step - data.done < MAX_STEPS_AHEAD) {
        const split_step *step = split_replay_step(city->first_step + data.step);
        // A recorded tick takes one that is due; a step without one waits as long as it did. Time
        // can be stopped with recorded ticks still to come, those left of the frame that stopped it.
        if (step->run_tick ?
            ticks <= 0 && !game_state_is_paused() : !split_is_due(data.split.ticks, step->wait_millis)) {
            return;
        }
        static game_command commands[MAX_COMMANDS_PER_STEP];
        int from_guest = 0;
        for (int i = 0; i < step->num_commands; i++) {
            const split_command *recorded = split_replay_command(step->first_command + i);
            commands[i] = recorded->command;
            if (!recorded->by_guest) {
                continue;
            }
            if (from_guest == data.num_commands) {
                return; // not here yet
            }
            if (!is_same_command(&data.commands[from_guest], &commands[i])) {
                drop_peer("the guest gave another command than the recorded one");
                return;
            }
            from_guest++;
        }
        if (!share_step(step->run_tick, commands, step->num_commands)) {
            return;
        }
        remove_waiting_commands(from_guest);
        data.split.totals.given += step->num_commands - from_guest;
        run_shared_step(step->run_tick, commands, step->num_commands);
        if (!matches_recording(step->first_check, step->num_checks)) {
            return;
        }
        if (step->run_tick) {
            ticks--;
            if (window_is_invalid()) {
                return;
            }
        }
    }
}

// The host's time runs as in any co-op game, and commands join it when their players get to them
static void run_split_ticks(int ticks)
{
    const split_city *city = split_replay_city(data.split.city);
    while (data.state == STATE_PLAYING && data.step - data.done < MAX_STEPS_AHEAD) {
        give_due_commands();
        if (!is_splitting()) {
            return;
        }
        if (data.num_commands) {
            send_step(0);
            continue;
        }
        // time also waits for a command of the host's own that is nearly due
        int waiting = data.split.next_command < city->num_commands &&
            split_replay_command(city->first_command + data.split.next_command)->ticks_before <= data.split.ticks;
        // With time stopped and nothing to wait for, what the host does next came after more ticks:
        // those left of the frame that stopped it
        if ((ticks <= 0 && !game_state_is_paused()) || waiting || data.split.ticks >= city->num_ticks) {
            return;
        }
        send_step(1);
        ticks--;
        if (window_is_invalid()) {
            return;
        }
    }
}

// Goes on to the next recorded city, or ends, once the one in play has been played to its end
static void leave_recorded_city(void)
{
    const split_city *city = split_replay_city(data.split.city);
    int played = data.split.realistic ?
        data.split.ticks >= city->num_ticks && data.split.next_command == city->num_commands &&
            data.split.received >= city->num_guest_commands && !data.num_commands :
        data.step == (uint32_t) city->num_steps;
    if (!played || data.done != data.step) {
        return;
    }
    if (data.split.city + 1 < split_replay_num_cities()) {
        if (split_is_due(city->num_ticks, split_replay_city(data.split.city + 1)->wait_millis)) {
            data.state = STATE_LOADING;
            data.snapshot_hash = 0;
        }
        return;
    }
    building_construction_lift_preview();
    uint8_t payload[8];
    buffer buf;
    buffer_init(&buf, payload, sizeof(payload));
    data.split.totals.hash = coop_state_hash();
    write_hash(&buf, data.split.totals.hash);
    send_message(MESSAGE_REPLAY_OVER, payload, sizeof(payload));
    if (!data.peer) {
        return;
    }
    // the city is the players' own from here
    end_split(COOP_SPLIT_DONE);
    game_command_set_handler(queue_command);
    tell_player(TR_COOP_REPLAY_OVER);
}

static void run_split_host(int ticks)
{
    if (data.split.realistic) {
        run_split_ticks(ticks);
    } else {
        run_recorded_steps(ticks);
    }
    // a replay that has just failed leaves nothing to go on with
    if (is_splitting() && data.state == STATE_PLAYING) {
        leave_recorded_city();
    }
}

// A guest that is to play a recording again says which
static void send_replay_fingerprint(void)
{
    uint8_t payload[8];
    buffer buf;
    buffer_init(&buf, payload, sizeof(payload));
    write_hash(&buf, split_replay_fingerprint());
    send_message(MESSAGE_REPLAY, payload, sizeof(payload));
}

static void send_hello(void)
{
    uint8_t payload[HELLO_SIZE] = { 0 };
    buffer buf;
    buffer_init(&buf, payload, sizeof(payload));
    buffer_write_u32(&buf, PROTOCOL_MAGIC);
    buffer_write_u32(&buf, PROTOCOL_VERSION);
    snprintf((char *) payload + 8, BUILD_ID_LENGTH, "%s", system_build_id());
    buffer_set(&buf, 8 + BUILD_ID_LENGTH);
    write_hash(&buf, assets_fingerprint());
    uint8_t name[COOP_NAME_LENGTH];
    coop_name_get_own(name);
    coop_name_write((char *) payload + HELLO_SIZE - COOP_NAME_WIRE_SIZE, name);
    send_message(MESSAGE_HELLO, payload, sizeof(payload));
    if (is_splitting()) {
        send_replay_fingerprint();
    }
    flush_output();
}

// Sees whether the link to the host has opened, and greets the host once it has
static void follow_connecting(void)
{
    net_link_status status;
    net_link_get_status(data.peer, &status);
    if (status.state == NET_CLOSED) {
        drop_peer_ended(end_text(status.end), status.end);
    } else if (status.state == NET_OPEN) {
        forget_lost_link(); // this one takes its place
        data.state = STATE_GREETING;
        data.last_received = data.last_sent = time_get_millis();
        send_hello();
    }
}

static int run_session(int ticks)
{
    if (data.state == STATE_CONNECTING) {
        // the transport gives the attempt up, so there is no silence to time out
        follow_connecting();
        return 1;
    }
    if (data.state == STATE_OFF) {
        return 0;
    }
    if (data.peer) {
        handle_input(MAX_STEPS_PER_FRAME);
    }
    // after the input, so that what a guest sent before leaving is handled first
    if (data.is_host && data.state != STATE_OFF && !data.recording) {
        accept_guest();
    }
    if (data.state == STATE_OFF) {
        return 0;
    }
    int held_now = 0;
    if (data.is_host && !data.recording && !is_splitting()) {
        if (data.holding && !game_state_is_paused()) {
            data.holding = 0; // the host started time by hand
        }
        if (window_is(WINDOW_CITY)) {
            data.map_seen = 1;
            if (!data.had_guest && (data.state == STATE_LISTENING || data.state == STATE_GREETING)) {
                if (!data.arrived) {
                    data.arrived = 1;
                    data.hold_due = 1;
                    tell_player(TR_COOP_JOIN_ANY_TIME);
                }
                if (data.hold_due) {
                    data.hold_due = 0;
                    held_now = hold_time();
                }
            }
        }
        watch_for_kept_out_guest();
    }
    int sending_files = 0;
    if (data.is_host && data.state == STATE_LOADING) {
        if (data.files.state == FILES_SENDING) {
            send_files();
        }
        // a recorded city goes out whatever the host is looking at
        if (data.state == STATE_LOADING && !data.snapshot_hash &&
            (is_splitting() && !data.repairing ? data.split.ready : window_is(WINDOW_CITY))) {
            // a recording has no guest to ask, and two who play one again each bring their own files
            if (!data.recording && !is_splitting() && data.files.state == FILES_NOT_OFFERED) {
                offer_files();
                if (files_are_under_way()) {
                    held_now |= play_on_while_sending();
                }
            }
            if (data.state == STATE_LOADING && !files_are_under_way()) {
                start_snapshot();
            }
        }
        sending_files = data.state == STATE_LOADING && files_are_under_way();
        // once the city is on its way, it stands still until both have it
        if (!sending_files) {
            ticks = 0;
        }
    } else if (data.is_host && data.state == STATE_PLAYING && is_splitting()) {
        run_split_host(ticks);
    } else if (data.is_host && data.state == STATE_PLAYING) {
        if (!ticks && data.num_commands && data.step - data.done < MAX_STEPS_AHEAD) {
            send_step(0);
        }
        for (int i = 0; i < ticks && data.state == STATE_PLAYING && data.step - data.done < MAX_STEPS_AHEAD; i++) {
            send_step(1);
            if (window_is_invalid()) {
                break;
            }
        }
    }
    if (!data.is_host && data.state == STATE_PLAYING && is_splitting()) {
        give_due_commands();
    }
    if (data.peer && !data.out.size && time_get_millis() - data.last_sent > PING_MILLIS) {
        send_message(MESSAGE_PING, 0, 0);
    }
    if (data.peer) {
        flush_output();
    }
    if (data.peer && is_timed_out()) {
        drop_peer_ended("no answer", NET_END_SILENT);
    }
    // without a guest, or before one has connected properly, the host plays as usual, though
    // ticks counted for a frame in which time was stopped are dropped
    return !data.is_host || (data.state == STATE_LOADING && !sending_files) || data.state == STATE_PLAYING ||
        held_now;
}

int coop_city_is_borrowed(void)
{
    return city_borrowed;
}

void coop_city_replaced(void)
{
    if (!data.loading_snapshot) {
        city_borrowed = 0;
        // another city, or none: what was done on arriving at the last one is to be done again
        data.arrived = 0;
        data.map_seen = 0;
        if (data.is_host) {
            // the next city may use other files
            coop_files_send_stop();
            data.files.state = FILES_NOT_OFFERED;
        }
    }
    if (!data.is_host || data.loading_snapshot || is_splitting() ||
        (data.state != STATE_LOADING && data.state != STATE_PLAYING) ||
        (!data.shared && !data.unanswered_cities)) { // the guest has no city to hold yet
        return;
    }
    if (data.recording && data.state == STATE_PLAYING) {
        record_city_end();
        if (!data.recording) {
            return;
        }
    } else if (data.state == STATE_PLAYING) {
        // tells the guest why the city stands still
        send_message(MESSAGE_HOLD, 0, 0);
        if (!data.peer) {
            return;
        }
    }
    // a drag or a command waiting for the next step belongs to the old city
    prepare_to_load();
    data.num_commands = 0;
    data.state = STATE_LOADING;
    data.snapshot_hash = 0;
    data.repairing = 0;
    data.replaced = 1;
    data.quick_repairs = 0;
    data.done = data.step;
}

int coop_is_connected(void)
{
    return data.peer && data.state != STATE_CONNECTING;
}

const uint8_t *coop_other_name(void)
{
    return data.other_name;
}

void coop_share_cursor(int grid_offset)
{
    if (!data.peer || data.state != STATE_PLAYING || data.recording || is_splitting()) {
        return;
    }
    time_millis now = time_get_millis();
    // a moving cursor is sent a few times a second, one that stays once a second so it is not taken for gone
    time_millis since = now - data.cursor_sent_at;
    if (grid_offset == data.cursor_sent ? (!grid_offset || since < CURSOR_REPEAT_MILLIS) :
        (grid_offset && since < CURSOR_SEND_MILLIS)) {
        return;
    }
    data.cursor_sent = grid_offset;
    data.cursor_sent_at = now;
    uint8_t payload[CURSOR_SIZE];
    buffer buf;
    buffer_init(&buf, payload, sizeof(payload));
    buffer_write_u16(&buf, grid_offset ? map_grid_offset_to_x(grid_offset) : CURSOR_NONE);
    buffer_write_u16(&buf, grid_offset ? map_grid_offset_to_y(grid_offset) : CURSOR_NONE);
    send_message(MESSAGE_CURSOR, payload, sizeof(payload));
}

int coop_other_cursor(void)
{
    if (data.state != STATE_PLAYING || !data.other_cursor ||
        time_get_millis() - data.other_cursor_at > CURSOR_STALE_MILLIS) {
        return 0;
    }
    return data.other_cursor;
}

const char *coop_end_reason(void)
{
    return data.end_reason[0] ? data.end_reason : 0;
}

int coop_connection(net_link_status *status)
{
    if (data.peer) {
        net_link_get_status(data.peer, status);
        return 1;
    }
    if (data.has_ended) {
        *status = data.ended;
        return 1;
    }
    memset(status, 0, sizeof(*status));
    return 0;
}

int coop_lost_city(void)
{
    return !data.peer && data.has_ended && data.lost_city;
}

int coop_hosting(net_listener_status *status)
{
    if (!data.listener && !data.online) {
        return 0;
    }
    if (data.listener) {
        data.listener->transport->listener_status(data.listener, status);
    } else {
        memset(status, 0, sizeof(*status));
        status->state = NET_CLOSED;
    }
    return 1;
}

int coop_hosting_way(int index, net_way *way)
{
    return data.listener ? data.listener->transport->listener_way(data.listener, index, way) : 0;
}

int coop_hosting_online(net_listener_status *status)
{
    if (!data.online_wanted) {
        return 0;
    }
    if (data.online) {
        data.online->transport->listener_status(data.online, status);
    } else {
        memset(status, 0, sizeof(*status));
        status->state = NET_CLOSED;
        status->end = data.online_error;
    }
    return 1;
}

int coop_hosting_code(net_way *way)
{
    return data.online ? data.online->transport->listener_way(data.online, 0, way) : 0;
}

int coop_is_preparing_city(void)
{
    return data.is_host && data.state == STATE_LOADING && !data.snapshot_hash;
}

int coop_files_progress(void)
{
    if (data.state == STATE_OFF) {
        return -1;
    }
    if (data.files.receiving) {
        return coop_files_receive_percent();
    }
    return data.is_host && data.files.state == FILES_SENDING ? coop_files_send_percent() : -1;
}

int coop_is_guest(void)
{
    return !data.is_host && data.state != STATE_OFF;
}

int coop_run(int ticks)
{
    net_transports_poll();
    int had_peer = data.peer != 0;
    int was_recording = data.recording;
    int handled = run_session(ticks);
    // These ticks were counted for a shared city. Alone, the city waits for a drag to end, and a
    // tick now would be undone on the map when the drag is. Some may have run before a recording ended.
    if ((had_peer && !data.peer) || (was_recording && !data.recording)) {
        handled = 1;
    }
    if (data.recording && data.state == STATE_PLAYING) {
        record_view();
    }
    if (data.recording) {
        const char *problem = recording_file_flush();
        if (problem) {
            end_recording(problem);
        }
    }
    building_construction_redraw_preview();
    return handled;
}

typedef struct {
    const net_transport *transport;
    const char *port; // to host on, or 0
} option_source;

static const char *option_value(void *context, const char *key)
{
    const option_source *source = context;
    if (source->port && strcmp(key, "port") == 0) {
        return source->port;
    }
    if (strcmp(key, "faults") == 0) {
        return strcmp(source->transport->id, chosen.id) == 0 ? chosen.faults : "";
    }
    return net_settings_get(source->transport, key);
}

int coop_use_transport(const char *choice)
{
    size_t length = strcspn(choice, ":");
    const char *faults = choice[length] ? choice + length + 1 : "";
    if (length >= sizeof(chosen.id) || strlen(faults) >= sizeof(chosen.faults)) {
        return 0;
    }
    char id[sizeof(chosen.id)] = { 0 };
    memcpy(id, choice, length);
    const net_transport *transport = net_transport_by_id(id);
    if (!transport || !(transport->capabilities & NET_CAP_ADDRESS)) {
        return 0;
    }
    memcpy(chosen.id, id, sizeof(chosen.id));
    snprintf(chosen.faults, sizeof(chosen.faults), "%s", faults);
    return 1;
}

static void begin_hosting(void)
{
    data.is_host = 1;
    data.state = STATE_LISTENING;
    data.step = 0;
    data.differ = 0;
    data.repairs = 0;
    data.wait_for_guest = 0;
    data.had_guest = 0;
    data.arrived = 0;
    data.hold_due = 0;
    data.map_seen = 0;
}

int coop_host(const char *address)
{
    coop_close();
    const net_transport *transport = net_transport_by_id(chosen.id);
    option_source source = { transport, address };
    net_options options = { option_value, &source };
    net_end error = NET_END_LOCAL;
    data.listener = transport ? transport->listen(&options, &error) : 0;
    if (!data.listener) {
        if (error != NET_END_BAD_INPUT) {
            log_error("Co-op: unable to listen on", address, 0);
        }
        return 0;
    }
    begin_hosting();
    log_info("Co-op: waiting for a guest on", address, 0);
    return 1;
}

int coop_has_online(void)
{
    return net_transport_by_id(ONLINE_TRANSPORT) != 0;
}

int coop_host_online(void)
{
    const net_transport *transport = net_transport_by_id(ONLINE_TRANSPORT);
    int is_hosting = data.is_host && data.state != STATE_OFF && !data.recording;
    if (!transport) {
        return 0;
    }
    if (!is_hosting) {
        coop_close();
    }
    // a guest who came in through the listener closed here stays
    net_listener_close(data.online);
    option_source source = { transport, 0 };
    net_options options = { option_value, &source };
    net_end error = NET_END_LOCAL;
    data.online = transport->listen(&options, &error);
    data.online_error = data.online ? NET_END_NONE : error;
    if (!data.online) {
        log_info("Co-op: no play with a code:", end_text(error), 0);
        data.online_wanted = is_hosting;
        return 0;
    }
    if (!is_hosting) {
        begin_hosting();
    }
    data.online_wanted = 1;
    log_info("Co-op: waiting for a guest with a code", 0, 0);
    return 1;
}

static void forget_ending(void)
{
    data.end_reason[0] = 0;
    memset(&data.ended, 0, sizeof(data.ended));
    data.has_ended = 0;
    data.lost_city = 0;
}

// Starts connecting to data.target, from the lost link if there is one
static int start_joining(void)
{
    option_source source = { data.transport, 0 };
    net_options options = { option_value, &source };
    net_end error = NET_END_LOCAL;
    net_link *link = 0;
    if (data.lost) {
        // kept until the new link opens, so that another attempt can start from it
        link = data.lost->transport->reconnect(data.lost, &options, &error);
    } else if (data.transport) {
        link = data.transport->connect(data.target, &options, &error);
    }
    data.is_host = 0;
    data.step = 0;
    data.differ = 0;
    if (!link) {
        // a code is a secret, so the log never has it
        if (coop_joins_by_code()) {
            log_error("Co-op: unable to connect with the code:", end_text(error), 0);
        } else {
            log_error(error == NET_END_BAD_INPUT ? "Co-op: expected host:port, not" : "Co-op: unable to connect to",
                data.target, 0);
        }
        snprintf(data.end_reason, sizeof(data.end_reason), "%s",
            coop_joins_by_code() && error == NET_END_BAD_INPUT ? "that is not a code" : end_text(error));
        data.ended.state = NET_CLOSED;
        data.ended.end = error;
        data.has_ended = 1;
        return 0;
    }
    data.peer = link;
    data.state = STATE_CONNECTING;
    data.last_received = data.last_sent = time_get_millis();
    follow_connecting();
    return 1;
}

static int join_through(const char *transport_id, const char *target)
{
    coop_close();
    data.transport = net_transport_by_id(transport_id);
    data.target[0] = 0;
    // one that is too long is refused rather than cut short
    if (strlen(target) >= sizeof(data.target)) {
        log_error("Co-op: that is too long to be a way in", 0, 0);
        return 0;
    }
    snprintf(data.target, sizeof(data.target), "%s", target);
    return start_joining();
}

int coop_join(const char *address)
{
    return join_through(chosen.id, address);
}

int coop_join_code(const char *code)
{
    return join_through(ONLINE_TRANSPORT, code);
}

int coop_joins_by_code(void)
{
    return data.transport && (data.transport->capabilities & NET_CAP_CODE) != 0;
}

int coop_can_rejoin(void)
{
    return data.state == STATE_OFF && !data.is_host && data.has_ended && data.target[0];
}

int coop_rejoin(void)
{
    if (!coop_can_rejoin()) {
        return 0;
    }
    net_link *lost = data.lost;
    data.lost = 0;
    coop_close();
    data.lost = lost;
    return start_joining();
}

void coop_set_hash_interval(int steps)
{
    if (steps > 0) {
        data.hash_interval = steps;
    }
}

void coop_close(void)
{
    data.recording_problem = 0;
    if (data.recording) {
        if (data.state == STATE_PLAYING) {
            record_city_end();
        }
        if (data.recording) {
            end_recording(0);
        }
    }
    if (data.replaying) {
        data.replaying = 0;
        recording_file_close();
        data.state = STATE_OFF;
        play_alone();
    }
    data.closing = 1;
    drop_peer("co-op closed");
    data.closing = 0;
    if (is_splitting()) {
        split_replay_close(); // nobody had joined
    }
    memset(&data.split, 0, sizeof(data.split));
    building_construction_redraw_preview();
    net_listener_close(data.listener);
    data.listener = 0;
    net_listener_close(data.online);
    data.online = 0;
    data.online_wanted = 0;
    data.state = STATE_OFF;
    forget_ending(); // ended on purpose
    forget_lost_link();
    if (data.holding) {
        game_state_unpause(); // nobody left to wait for
        data.holding = 0;
    }
    if (data.guest_kept_out) {
        data.guest_kept_out = 0;
        window_invalidate();
    }
}

void coop_set_wait_for_guest(int wait)
{
    data.wait_for_guest = wait;
    if (!wait && data.holding) {
        data.holding = 0;
        game_command_issue(GAME_COMMAND_SET_PAUSED, 0, 0);
    }
    data.hold_due = 1; // the choice takes effect on the city in play too
}

int coop_waits_for_guest(void)
{
    return data.wait_for_guest;
}

int coop_can_wait_for_guest(void)
{
    return data.is_host && data.state != STATE_OFF && !data.had_guest && !data.recording;
}

int coop_guest_is_kept_out(void)
{
    return data.guest_kept_out;
}

coop_status coop_get_status(void)
{
    if (data.state == STATE_OFF || data.recording) {
        return COOP_OFF;
    }
    if (data.state == STATE_PLAYING) {
        return COOP_PLAYING;
    }
    return data.repairing ? COOP_REPAIRING : COOP_WAITING;
}

unsigned int coop_repair_count(void)
{
    return data.repairs;
}

unsigned int coop_step_count(void)
{
    return data.step;
}

unsigned int coop_matched_count(void)
{
    return data.matched;
}

int coop_states_differ(void)
{
    return data.differ;
}

// A new file among the saved games, named after the time
static void choose_recording_path(void)
{
    char name[40] = "recording";
    time_t now = time(0);
    const struct tm *local = localtime(&now);
    if (local) {
        strftime(name, sizeof(name), "recording-%Y-%m-%d %H-%M-%S", local);
    }
    char directory[FILE_NAME_MAX];
    snprintf(directory, sizeof(directory), "%s",
        platform_file_manager_get_directory_for_location(PATH_LOCATION_SAVEGAME, 0));
    snprintf(data.recording_path, sizeof(data.recording_path), "%s%s.%s", directory, name, RECORDING_EXTENSION);
    // one begun in the same second must not be written over
    for (int number = 2; number < 100; number++) {
        FILE *fp = file_open(data.recording_path, "rb");
        if (!fp) {
            break;
        }
        file_close(fp);
        snprintf(data.recording_path, sizeof(data.recording_path), "%s%s (%d).%s",
            directory, name, number, RECORDING_EXTENSION);
    }
}

int coop_record(const char *path)
{
    coop_close();
    if (path) {
        snprintf(data.recording_path, sizeof(data.recording_path), "%s", path);
    } else {
        choose_recording_path();
    }
    recording_origin origin = { .protocol = PROTOCOL_VERSION, .assets = assets_fingerprint() };
    snprintf(origin.build_id, sizeof(origin.build_id), "%s", system_build_id());
    if (!recording_file_create(data.recording_path, &origin)) {
        log_error("Unable to create the recording", data.recording_path, 0);
        data.recording_path[0] = 0;
        return 0;
    }
    data.recording = 1;
    data.is_host = 1;
    // the first city is taken once the player is looking at one
    data.state = STATE_LOADING;
    data.snapshot_hash = 0;
    data.step = 0;
    data.done = 0;
    data.differ = 0;
    data.repairs = 0;
    data.wait_for_guest = 0;
    data.had_guest = 0;
    data.arrived = 0;
    data.hold_due = 0;
    data.map_seen = 0;
    log_info("Recording to", data.recording_path, 0);
    return 1;
}

int coop_is_recording(void)
{
    return data.recording;
}

const char *coop_recording_path(void)
{
    return data.recording_path;
}

const char *coop_recording_problem(void)
{
    return data.recording_problem;
}

// Whether this program lays out cities and steps as the one that made a recording did
static int can_replay(const recording_origin *origin)
{
    if (origin->protocol != PROTOCOL_VERSION) {
        data.recording_problem = "recorded by a version of the game that plays co-op differently";
        return 0;
    }
    // other differences may leave the city the same, which the comparisons will show
    if (strncmp(origin->build_id, system_build_id(), sizeof(origin->build_id) - 1) != 0) {
        log_info("Replay: recorded by another version of the game:", origin->build_id, 0);
    }
    if (origin->assets != assets_fingerprint()) {
        log_info("Replay: recorded with other graphics files", 0, 0);
    }
    return 1;
}

int coop_replay_start(const char *path)
{
    coop_close();
    recording_origin origin;
    if (!recording_file_open(path, &origin)) {
        data.recording_problem = "not a recording this version can read";
        return 0;
    }
    if (!can_replay(&origin)) {
        recording_file_close();
        return 0;
    }
    data.replaying = 1;
    data.is_host = 0;
    data.state = STATE_GREETING;
    data.step = 0;
    data.differ = 0;
    data.shared = 0;
    data.other_name[0] = 0; // nobody to announce
    memset(&data.replayed, 0, sizeof(data.replayed));
    return 1;
}

coop_replay_status coop_replay_next(void)
{
    if (!data.replaying) {
        return COOP_REPLAY_BROKEN;
    }
    recording_entry entry;
    int result = recording_file_read(&entry);
    if (result <= 0) {
        return result ? COOP_REPLAY_BROKEN : COOP_REPLAY_CUT_SHORT;
    }
    switch (entry.type) {
        case RECORDING_CITY:
            data.snapshot_hash = 0;
            receive_snapshot(entry.payload, entry.size);
            if (!data.snapshot_hash) {
                return COOP_REPLAY_BROKEN;
            }
            data.replayed.cities++;
            break;
        case RECORDING_STEP: {
            uint32_t step = data.step;
            buffer buf;
            buffer_init(&buf, (void *) entry.payload, entry.size);
            receive_step(&buf, entry.size);
            if (data.step != step + 1) {
                return COOP_REPLAY_BROKEN;
            }
            data.replayed.steps++;
            break;
        }
        case RECORDING_CHECK:
            return data.state == STATE_PLAYING ?
                replay_check(entry.payload, entry.size) : COOP_REPLAY_BROKEN;
        case RECORDING_VIEW:
            break;
        case RECORDING_END:
            return COOP_REPLAY_DONE;
    }
    return COOP_REPLAY_GOING;
}

const coop_replay_totals *coop_replay_progress(void)
{
    return &data.replayed;
}

int coop_split_replay_start(const char *path, int realistic, int hurry)
{
    if (data.state == STATE_OFF || data.recording || data.replaying) {
        return 0;
    }
    recording_origin origin;
    if (!split_replay_load(path, &origin)) {
        data.recording_problem = "not a recording this version can read";
        return 0;
    }
    if (!can_replay(&origin)) {
        split_replay_close();
        return 0;
    }
    memset(&data.split, 0, sizeof(data.split));
    data.split.status = COOP_SPLIT_GOING;
    data.split.realistic = realistic;
    data.split.hurry = hurry > 1 ? hurry : 1;
    data.split.city = -1;
    memset(&data.replayed, 0, sizeof(data.replayed));
    // before the link is open, it goes after the greeting
    if (!data.is_host && data.state != STATE_CONNECTING) {
        send_replay_fingerprint();
        flush_output();
    }
    return is_splitting();
}

coop_split_status coop_split_replay_status(void)
{
    return data.split.status;
}

const coop_split_totals *coop_split_replay_progress(void)
{
    return &data.split.totals;
}
