#include "split_replay.h"

#include "core/buffer.h"
#include "net/coop_wire.h"

#include <stdlib.h>
#include <string.h>

// step number, whether a tick runs, number of commands
#define STEP_HEADER_SIZE 7

typedef struct {
    void *items;
    int size;
    int capacity;
} list;

static struct {
    list bytes; // uint8_t: the cities and comparisons
    list cities;
    list steps;
    list commands;
    list checks;
    uint64_t fingerprint;
    int cut_short;
    // while loading
    uint32_t tick_millis; // when the last tick ran, or the city was arrived at
    unsigned int turn; // of the commands that go to the players in turn
    int builder; // who now gives the last build
} data;

// Room for more items at the end of a list, or 0 if there is none to make
static void *list_extend(list *l, int count, size_t item_size)
{
    if (l->size + count > l->capacity || !l->items) {
        int capacity = l->capacity ? l->capacity : 64;
        while (capacity < l->size + count) {
            capacity *= 2;
        }
        void *grown = realloc(l->items, capacity * item_size);
        if (!grown) {
            return 0;
        }
        l->items = grown;
        l->capacity = capacity;
    }
    void *items = (uint8_t *) l->items + l->size * item_size;
    l->size += count;
    return items;
}

static void list_free(list *l)
{
    free(l->items);
    memset(l, 0, sizeof(list));
}

static int keep_bytes(split_bytes *kept, const recording_entry *entry)
{
    // the file's own limit, which also keeps the sizes below from overflowing
    if (entry->size > (size_t) (RECORDING_MAX_BYTES - data.bytes.size)) {
        return 0;
    }
    kept->offset = data.bytes.size;
    kept->size = entry->size;
    uint8_t *bytes = list_extend(&data.bytes, (int) entry->size, 1);
    if (!bytes) {
        return 0;
    }
    memcpy(bytes, entry->payload, entry->size);
    return 1;
}

static void add_to_fingerprint(const uint8_t *bytes, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        data.fingerprint = (data.fingerprint ^ bytes[i]) * UINT64_C(1099511628211);
    }
}

static split_city *last_city(void)
{
    return data.cities.size ? (split_city *) data.cities.items + data.cities.size - 1 : 0;
}

static int load_city(const recording_entry *entry)
{
    split_city *city = list_extend(&data.cities, 1, sizeof(split_city));
    if (!city) {
        return 0;
    }
    memset(city, 0, sizeof(split_city));
    if (data.cities.size > 1) {
        city->wait_millis = entry->millis - data.tick_millis;
    }
    data.tick_millis = entry->millis;
    city->first_step = data.steps.size;
    city->first_command = data.commands.size;
    city->first_check = data.checks.size;
    return keep_bytes(&city->city, entry);
}

static int is_hosts_command(game_command_type type)
{
    // stopping time for the other player to wait on would be a matter between the two
    return game_command_is_host_only(type) ||
        type == GAME_COMMAND_SET_PAUSED || type == GAME_COMMAND_SET_SPEED;
}

static int assign_player(const game_command *command)
{
    if (is_hosts_command(command->type)) {
        return 0;
    }
    // only whoever gives a build can undo it
    if (command->type == GAME_COMMAND_UNDO) {
        return data.builder;
    }
    int by_guest = data.turn++ % 2;
    if (command->type == GAME_COMMAND_BUILD) {
        data.builder = by_guest;
    }
    return by_guest;
}

static int load_step(const recording_entry *entry)
{
    split_city *city = last_city();
    if (!city || entry->size < STEP_HEADER_SIZE) {
        return 0;
    }
    buffer buf;
    buffer_init(&buf, (void *) entry->payload, entry->size);
    uint32_t number = buffer_read_u32(&buf);
    int run_tick = buffer_read_u8(&buf);
    int count = buffer_read_u16(&buf);
    if (number != (uint32_t) city->num_steps + 1 || count > SPLIT_REPLAY_MAX_STEP_COMMANDS ||
        entry->size != STEP_HEADER_SIZE + (size_t) count * COOP_COMMAND_SIZE) {
        return 0;
    }
    split_step *step = list_extend(&data.steps, 1, sizeof(split_step));
    if (!step) {
        return 0;
    }
    step->run_tick = run_tick != 0;
    step->wait_millis = entry->millis - data.tick_millis;
    step->first_command = data.commands.size;
    step->num_commands = count;
    step->first_check = data.checks.size;
    step->num_checks = 0;
    split_command *commands = list_extend(&data.commands, count, sizeof(split_command));
    if (count && !commands) {
        return 0;
    }
    for (int i = 0; i < count; i++) {
        coop_read_command(&buf, &commands[i].command);
        commands[i].by_guest = assign_player(&commands[i].command);
        commands[i].ticks_before = city->num_ticks;
        commands[i].wait_millis = step->wait_millis;
        city->num_guest_commands += commands[i].by_guest;
    }
    city->num_commands += count;
    city->num_steps++;
    if (step->run_tick) {
        city->num_ticks++;
        data.tick_millis = entry->millis;
    }
    return 1;
}

// A comparison belongs to the step before it, or to arriving in the city
static int load_check(const recording_entry *entry)
{
    split_city *city = last_city();
    split_bytes *check = city ? list_extend(&data.checks, 1, sizeof(split_bytes)) : 0;
    if (!check || !keep_bytes(check, entry)) {
        return 0;
    }
    if (city->num_steps) {
        ((split_step *) data.steps.items)[data.steps.size - 1].num_checks++;
    } else {
        city->num_checks++;
    }
    return 1;
}

int split_replay_load(const char *path, recording_origin *origin)
{
    split_replay_close();
    if (!recording_file_open(path, origin)) {
        return 0;
    }
    data.fingerprint = UINT64_C(14695981039346656037);
    data.cut_short = 1;
    recording_entry entry;
    int result;
    int ok = 1;
    while (ok && (result = recording_file_read(&entry)) > 0) {
        uint8_t type = entry.type;
        add_to_fingerprint(&type, 1);
        add_to_fingerprint(entry.payload, entry.size);
        if (entry.type == RECORDING_CITY) {
            ok = load_city(&entry);
        } else if (entry.type == RECORDING_STEP) {
            ok = load_step(&entry);
        } else if (entry.type == RECORDING_CHECK) {
            ok = load_check(&entry);
        } else if (entry.type == RECORDING_END) {
            data.cut_short = 0;
            break;
        }
    }
    recording_file_close();
    if (!ok || result < 0 || !data.cities.size) {
        split_replay_close();
        return 0;
    }
    return 1;
}

void split_replay_close(void)
{
    list_free(&data.bytes);
    list_free(&data.cities);
    list_free(&data.steps);
    list_free(&data.commands);
    list_free(&data.checks);
    data.turn = 0;
    data.builder = 0;
}

uint64_t split_replay_fingerprint(void)
{
    return data.fingerprint;
}

int split_replay_is_cut_short(void)
{
    return data.cut_short;
}

int split_replay_num_cities(void)
{
    return data.cities.size;
}

const split_city *split_replay_city(int index)
{
    return (const split_city *) data.cities.items + index;
}

const split_step *split_replay_step(int index)
{
    return (const split_step *) data.steps.items + index;
}

const split_command *split_replay_command(int index)
{
    return (const split_command *) data.commands.items + index;
}

const split_bytes *split_replay_check(int index)
{
    return (const split_bytes *) data.checks.items + index;
}

const uint8_t *split_replay_bytes(const split_bytes *bytes)
{
    return (const uint8_t *) data.bytes.items + bytes->offset;
}
