#include "data_transfer.h"

#include "building/industry.h"
#include "building/roadblock.h"
#include "building/storage.h"
#include "city/warning.h"

#include <string.h>

#define WORD_BITS 32
#define TYPE_BITS 4
#define EXCEPTION_BITS 16
#define PERMISSION_BITS 16
#define STATE_BITS 2
#define QUANTITY_BITS 4
#define ORDER_ID_BITS 32
#define CONDITION_BITS 2
#define THRESHOLD_BITS 7

typedef struct {
    building_data_type data_type;
    unsigned char resource[RESOURCE_MAX];
    building_storage storage;
    order depot_order;
    char i8;
    short i16;
    int i32;
    signed char mothball;
} transfer_data;

static transfer_data data;
static transfer_data backup_data;

// a warehouse takes the most room
typedef char storage_settings_fit[TYPE_BITS + 2 + PERMISSION_BITS + EXCEPTION_BITS +
    RESOURCE_MAX * (STATE_BITS + QUANTITY_BITS) <= BUILDING_DATA_TRANSFER_WORDS * WORD_BITS ? 1 : -1];

void building_data_transfer_clear(int backup)
{
    if (backup) {
        memset(&backup_data, 0, sizeof(backup_data));
    } else {
        memset(&data, 0, sizeof(data));
    }
}
void building_data_transfer_backup(void)
{
    backup_data = data;
}

void building_data_transfer_restore(void)
{
    data = backup_data;
}

void building_data_transfer_restore_and_clear_backup(void)
{
    data = backup_data;
    memset(&backup_data, 0, sizeof(backup_data));
}

int building_data_transfer_possible(building *b, int supress_warnings)
{
    building_data_type data_type = building_data_transfer_data_type_from_building_type(b->type);
    if (data.data_type == DATA_TYPE_NOT_SUPPORTED || data_type == DATA_TYPE_NOT_SUPPORTED) {
        if (!supress_warnings) {
            city_warning_show(WARNING_DATA_PASTE_FAILURE, NEW_WARNING_SLOT);
        }
        return 0;
    }
    if (data.data_type != data_type) {
        if (!supress_warnings) {
            city_warning_show(WARNING_DATA_PASTE_FAILURE, NEW_WARNING_SLOT);
        }

        return 0;
    }
    return 1;
}

int building_data_transfer_copy(building *b, int supress_warnings)
{
    building_type copy_type = b->type == BUILDING_BURNING_RUIN ? b->data.rubble.og_type : b->type;
    building_data_type data_type = building_data_transfer_data_type_from_building_type(copy_type);
    if (data_type == DATA_TYPE_NOT_SUPPORTED) {

        if (!supress_warnings) {
            city_warning_show(WARNING_DATA_COPY_NOT_SUPPORTED, NEW_WARNING_SLOT);
        }
        return 0;
    } else {
        memset(&data, 0, sizeof(data));
        data.data_type = data_type;
    }

    const building_storage *storage;
    data.mothball = b->state == BUILDING_STATE_MOTHBALLED ? 1 : 0;
    switch (data_type) {
        case DATA_TYPE_ROADBLOCK:
            data.i16 = b->data.roadblock.exceptions;
            break;
        case DATA_TYPE_MARKET:
            memcpy(data.resource, b->accepted_goods, sizeof(unsigned char) * RESOURCE_MAX);
            break;
        case DATA_TYPE_TAVERN:
            memcpy(data.resource, b->accepted_goods, sizeof(unsigned char) * RESOURCE_MAX);
            break;
        case DATA_TYPE_GRANARY:
            storage = building_storage_get(b->storage_id);
            data.storage = *storage;
            data.i16 = b->data.roadblock.exceptions;
            break;
        case DATA_TYPE_WAREHOUSE:
            storage = building_storage_get(b->storage_id);
            data.storage = *storage;
            break;
        case DATA_TYPE_DOCK:
            memcpy(data.resource, b->accepted_goods, sizeof(unsigned char) * RESOURCE_MAX);
            data.i8 = b->data.dock.has_accepted_route_ids;
            data.i32 = b->data.dock.accepted_route_ids;
            break;
        case DATA_TYPE_DEPOT:
            data.depot_order = b->data.depot.current_order;
            break;
        case DATA_TYPE_RAW_RESOURCE_PRODUCER:
            data.i8 = b->data.industry.is_stockpiling;
            break;
        default:
            return 0;

    }
    if (!supress_warnings) {
        city_warning_show(WARNING_DATA_COPY_SUCCESS, NEW_WARNING_SLOT);
    }
    return 1;
}

static void paste(building *b, const transfer_data *settings)
{
    switch (settings->data_type) {
        case DATA_TYPE_ROADBLOCK:
            b->data.roadblock.exceptions = settings->i16;
            break;
        case DATA_TYPE_MARKET:
        case DATA_TYPE_TAVERN:
            memcpy(b->accepted_goods, settings->resource, sizeof(unsigned char) * RESOURCE_MAX);
            break;
        case DATA_TYPE_GRANARY:
        case DATA_TYPE_WAREHOUSE:
            building_storage_set_data(b->storage_id, settings->storage);
            b->data.roadblock.exceptions = settings->i16;
            break;
        case DATA_TYPE_DOCK:
            memcpy(b->accepted_goods, settings->resource, sizeof(unsigned char) * RESOURCE_MAX);
            b->data.dock.has_accepted_route_ids = settings->i8;
            b->data.dock.accepted_route_ids = settings->i32;
            break;
        case DATA_TYPE_DEPOT:
            b->data.depot.current_order = settings->depot_order;
            break;
        case DATA_TYPE_RAW_RESOURCE_PRODUCER:
            b->data.industry.is_stockpiling = settings->i8;
            break;
        default:
            return;
    }
    building_mothball_set(b, settings->mothball);
}

int building_data_transfer_paste(building *b, int supress_warnings)
{
    if (!building_data_transfer_possible(b, supress_warnings)) {
        return 0;
    }
    paste(b, &data);
    if (!supress_warnings) {
        city_warning_show(WARNING_DATA_PASTE_SUCCESS, NEW_WARNING_SLOT);
    }
    return 1;
}

typedef struct {
    int32_t *words;
    int position;
    int packing;
} bit_stream;

// Packs the value, or unpacks one, so that both directions share one description of the layout
static uint32_t pass_bits(bit_stream *stream, uint32_t value, int bits)
{
    uint32_t result = 0;
    for (int i = 0; i < bits; i++, stream->position++) {
        int word = stream->position / WORD_BITS;
        uint32_t mask = UINT32_C(1) << (stream->position % WORD_BITS);
        if (stream->packing) {
            if (value & (UINT32_C(1) << i)) {
                stream->words[word] = (int32_t) ((uint32_t) stream->words[word] | mask);
            }
        } else if ((uint32_t) stream->words[word] & mask) {
            result |= UINT32_C(1) << i;
        }
    }
    return stream->packing ? value : result;
}

// Of the goods only whether they are accepted is passed on, as 1
static void pass_goods(bit_stream *stream, transfer_data *settings)
{
    for (int r = 0; r < RESOURCE_MAX; r++) {
        settings->resource[r] = (unsigned char) pass_bits(stream, settings->resource[r] != 0, 1);
    }
}

static void pass_settings(bit_stream *stream, transfer_data *settings)
{
    settings->data_type = (building_data_type) pass_bits(stream, settings->data_type, TYPE_BITS);
    settings->mothball = (signed char) pass_bits(stream, settings->mothball != 0, 1);
    switch (settings->data_type) {
        case DATA_TYPE_ROADBLOCK:
            settings->i16 = (short) pass_bits(stream, (uint16_t) settings->i16, EXCEPTION_BITS);
            break;
        case DATA_TYPE_MARKET:
        case DATA_TYPE_TAVERN:
            pass_goods(stream, settings);
            break;
        case DATA_TYPE_GRANARY:
        case DATA_TYPE_WAREHOUSE:
            settings->i16 = (short) pass_bits(stream, (uint16_t) settings->i16, EXCEPTION_BITS);
            settings->storage.empty_all = (int) pass_bits(stream, settings->storage.empty_all != 0, 1);
            settings->storage.permissions =
                (int) pass_bits(stream, settings->storage.permissions, PERMISSION_BITS);
            for (int r = 0; r < RESOURCE_MAX; r++) {
                resource_storage_entry *entry = &settings->storage.resource_state[r];
                entry->state = (building_storage_state) pass_bits(stream, entry->state, STATE_BITS);
                entry->quantity = (building_storage_quantity) (BUILDING_STORAGE_QUANTITY_4 *
                    pass_bits(stream, entry->quantity / BUILDING_STORAGE_QUANTITY_4, QUANTITY_BITS));
            }
            break;
        case DATA_TYPE_DOCK:
            pass_goods(stream, settings);
            settings->i8 = (char) pass_bits(stream, settings->i8 != 0, 1);
            settings->i32 = (int) pass_bits(stream, (uint32_t) settings->i32, ORDER_ID_BITS);
            break;
        case DATA_TYPE_DEPOT: {
            order *o = &settings->depot_order;
            o->resource_type = (resource_type) pass_bits(stream, o->resource_type, 8);
            o->src_storage_id = pass_bits(stream, o->src_storage_id, ORDER_ID_BITS);
            o->dst_storage_id = pass_bits(stream, o->dst_storage_id, ORDER_ID_BITS);
            o->condition.condition_type =
                (order_condition_type) pass_bits(stream, o->condition.condition_type, CONDITION_BITS);
            o->condition.threshold = (int) pass_bits(stream, o->condition.threshold, THRESHOLD_BITS);
            break;
        }
        case DATA_TYPE_RAW_RESOURCE_PRODUCER:
            settings->i8 = (char) pass_bits(stream, settings->i8 != 0, 1);
            break;
        default:
            break;
    }
}

void building_data_transfer_pack(int32_t *words)
{
    transfer_data settings = data;
    memset(words, 0, sizeof(int32_t) * BUILDING_DATA_TRANSFER_WORDS);
    bit_stream stream = { words, 0, 1 };
    pass_settings(&stream, &settings);
}

static int are_valid(const transfer_data *settings)
{
    if (settings->data_type == DATA_TYPE_GRANARY || settings->data_type == DATA_TYPE_WAREHOUSE) {
        for (int r = 0; r < RESOURCE_MAX; r++) {
            if (settings->storage.resource_state[r].quantity > BUILDING_STORAGE_QUANTITY_MAX) {
                return 0;
            }
        }
    }
    return settings->data_type != DATA_TYPE_DEPOT || settings->depot_order.resource_type < RESOURCE_MAX;
}

int building_data_transfer_apply_packed(building *b, const int32_t *words)
{
    int32_t copy[BUILDING_DATA_TRANSFER_WORDS];
    memcpy(copy, words, sizeof(copy));
    transfer_data settings;
    memset(&settings, 0, sizeof(settings));
    bit_stream stream = { copy, 0, 0 };
    pass_settings(&stream, &settings);

    if (settings.data_type == DATA_TYPE_NOT_SUPPORTED ||
        settings.data_type != building_data_transfer_data_type_from_building_type(b->type) || !are_valid(&settings)) {
        return 0;
    }
    // storage orders belong to the main building
    if ((settings.data_type == DATA_TYPE_GRANARY || settings.data_type == DATA_TYPE_WAREHOUSE) && !b->storage_id) {
        return 0;
    }
    if (settings.data_type == DATA_TYPE_MARKET || settings.data_type == DATA_TYPE_TAVERN ||
        settings.data_type == DATA_TYPE_DOCK) {
        // a distributor keeps count of what it is short of in the goods it accepts
        for (int r = 0; r < RESOURCE_MAX; r++) {
            if (settings.resource[r] && b->accepted_goods[r]) {
                settings.resource[r] = b->accepted_goods[r];
            }
        }
    }
    paste(b, &settings);
    if (settings.data_type == DATA_TYPE_DEPOT) {
        building_storage_check_depot_order(b);
    }
    return 1;
}

building_data_type building_data_transfer_data_type_from_building_type(building_type type)
{
    if (building_type_is_roadblock(type) == ROADBLOCK_STANDARD) {
        return DATA_TYPE_ROADBLOCK;
    }

    if (building_is_primary_product_producer(type)) {
        return DATA_TYPE_RAW_RESOURCE_PRODUCER;
    }

    switch (type) {
        case BUILDING_DOCK:
            return DATA_TYPE_DOCK;
        case BUILDING_GRANARY:
            return DATA_TYPE_GRANARY;
        case BUILDING_WAREHOUSE:
        case BUILDING_WAREHOUSE_SPACE:
            return DATA_TYPE_WAREHOUSE;
        case BUILDING_MARKET:
            return DATA_TYPE_MARKET;
        case BUILDING_TAVERN:
            return DATA_TYPE_TAVERN;
        case BUILDING_DEPOT:
            return DATA_TYPE_DEPOT;
        default:
            return DATA_TYPE_NOT_SUPPORTED;
    }
}
