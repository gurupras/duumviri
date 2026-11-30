#include "recording_file.h"

#include "core/buffer.h"
#include "core/file.h"
#include "core/time.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC "AUGR"
#define FORMAT_VERSION 1
// magic, format, protocol, build, picture numbering
#define HEADER_SIZE (4 + 4 + 4 + RECORDING_BUILD_ID_LENGTH + 8)
#define ENTRY_HEADER_SIZE 9 // payload size, type, milliseconds
#define MAX_ENTRY_SIZE (32 * 1024 * 1024)

static struct {
    FILE *fp;
    size_t size;
    time_millis start;
} writer;

static struct {
    FILE *fp;
    uint8_t *payload;
    size_t capacity;
} reader;

static int write_bytes(const void *bytes, size_t size)
{
    if (size && fwrite(bytes, 1, size, writer.fp) != size) {
        return 0;
    }
    writer.size += size;
    return 1;
}

static int write_entry(recording_entry_type type, const void *payload, size_t size)
{
    uint8_t header[ENTRY_HEADER_SIZE];
    buffer buf;
    buffer_init(&buf, header, ENTRY_HEADER_SIZE);
    buffer_write_u32(&buf, (uint32_t) size);
    buffer_write_u8(&buf, type);
    buffer_write_u32(&buf, time_get_millis() - writer.start);
    return write_bytes(header, ENTRY_HEADER_SIZE) && write_bytes(payload, size);
}

int recording_file_create(const char *path, const recording_origin *origin)
{
    recording_file_finish();
    writer.fp = file_open(path, "wb");
    if (!writer.fp) {
        return 0;
    }
    writer.size = 0;
    writer.start = time_get_millis();
    uint8_t header[HEADER_SIZE];
    buffer buf;
    buffer_init(&buf, header, HEADER_SIZE);
    buffer_write_raw(&buf, MAGIC, 4);
    buffer_write_u32(&buf, FORMAT_VERSION);
    buffer_write_u32(&buf, origin->protocol);
    buffer_write_raw(&buf, origin->build_id, RECORDING_BUILD_ID_LENGTH);
    buffer_write_u32(&buf, (uint32_t) origin->assets);
    buffer_write_u32(&buf, (uint32_t) (origin->assets >> 32));
    if (!write_bytes(header, HEADER_SIZE) || fflush(writer.fp)) {
        file_close(writer.fp);
        writer.fp = 0;
        return 0;
    }
    return 1;
}

const char *recording_file_write(recording_entry_type type, const void *payload, size_t size)
{
    if (!writer.fp) {
        return "no recording file";
    }
    if (size > MAX_ENTRY_SIZE || writer.size + ENTRY_HEADER_SIZE + size > RECORDING_MAX_BYTES) {
        return "the recording is as large as it may get";
    }
    if (!write_entry(type, payload, size)) {
        // part of an entry may be in the file, so it ends there
        file_close(writer.fp);
        writer.fp = 0;
        return "unable to write the recording, is the disk full?";
    }
    return 0;
}

const char *recording_file_flush(void)
{
    return writer.fp && fflush(writer.fp) ? "unable to write the recording, is the disk full?" : 0;
}

int recording_file_finish(void)
{
    if (!writer.fp) {
        return 0;
    }
    // so small that it goes past the size limit rather than leave a full file looking cut short
    int result = write_entry(RECORDING_END, 0, 0);
    result = !fflush(writer.fp) && result;
    result = file_close(writer.fp) && result;
    writer.fp = 0;
    return result;
}

int recording_file_open(const char *path, recording_origin *origin)
{
    recording_file_close();
    reader.fp = file_open(path, "rb");
    if (!reader.fp) {
        return 0;
    }
    uint8_t header[HEADER_SIZE];
    char magic[4];
    buffer buf;
    buffer_init(&buf, header, HEADER_SIZE);
    if (fread(header, 1, HEADER_SIZE, reader.fp) != HEADER_SIZE) {
        recording_file_close();
        return 0;
    }
    buffer_read_raw(&buf, magic, 4);
    if (memcmp(magic, MAGIC, 4) != 0 || buffer_read_u32(&buf) != FORMAT_VERSION) {
        recording_file_close();
        return 0;
    }
    origin->protocol = buffer_read_u32(&buf);
    buffer_read_raw(&buf, origin->build_id, RECORDING_BUILD_ID_LENGTH);
    origin->build_id[RECORDING_BUILD_ID_LENGTH - 1] = 0;
    uint64_t low = buffer_read_u32(&buf);
    uint64_t high = buffer_read_u32(&buf);
    origin->assets = low | high << 32;
    return 1;
}

int recording_file_read(recording_entry *entry)
{
    if (!reader.fp) {
        return -1;
    }
    uint8_t header[ENTRY_HEADER_SIZE];
    if (fread(header, 1, ENTRY_HEADER_SIZE, reader.fp) != ENTRY_HEADER_SIZE) {
        return 0;
    }
    buffer buf;
    buffer_init(&buf, header, ENTRY_HEADER_SIZE);
    size_t size = buffer_read_u32(&buf);
    int type = buffer_read_u8(&buf);
    uint32_t millis = buffer_read_u32(&buf);
    if (size > MAX_ENTRY_SIZE || type < RECORDING_CITY || type > RECORDING_END) {
        return -1;
    }
    if (size > reader.capacity) {
        uint8_t *grown = realloc(reader.payload, size);
        if (!grown) {
            return -1;
        }
        reader.payload = grown;
        reader.capacity = size;
    }
    if (size && fread(reader.payload, 1, size, reader.fp) != size) {
        return 0;
    }
    entry->type = type;
    entry->millis = millis;
    entry->payload = reader.payload;
    entry->size = size;
    return 1;
}

void recording_file_close(void)
{
    if (reader.fp) {
        file_close(reader.fp);
        reader.fp = 0;
    }
    free(reader.payload);
    reader.payload = 0;
    reader.capacity = 0;
}
