/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "recording.h"
#include "transport.h"
#include <stdlib.h>
#include <float.h>
#include <string.h>

#define EMITTER_WORDS 22
#define MAX_RECORD (40 + SP_MAX_OBJECTS * (32 + EMITTER_WORDS * 4 + SP_MAX_FRAMES * 4))
_Static_assert(FLT_RADIX == 2 && FLT_MANT_DIG == 24 && FLT_MAX_EXP == 128, "IEEE binary32 required");
_Static_assert(sizeof(float) == 4 && sizeof(struct sp_emitter) == EMITTER_WORDS * 4, "Scene file ABI");
static void put32(unsigned char **cursor, uint32_t v)
{
    for (unsigned i = 0; i < 4; ++i)
        *(*cursor)++ = v >> (8 * i);
}
static uint32_t get32(const unsigned char **cursor)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i)
        v |= (uint32_t)*(*cursor)++ << (8 * i);
    return v;
}
static void put64(unsigned char **cursor, uint64_t v)
{
    put32(cursor, v);
    put32(cursor, v >> 32);
}
static uint64_t get64(const unsigned char **cursor)
{
    uint64_t low = get32(cursor), high = get32(cursor);
    return low | (high << 32);
}
static void putwords(unsigned char **cursor, const void *data, unsigned count)
{
    const unsigned char *bytes = data;
    for (unsigned i = 0; i < count; ++i)
    {
        uint32_t v;
        memcpy(&v, bytes + i * 4, 4);
        put32(cursor, v);
    }
}
static void getwords(const unsigned char **cursor, void *data, unsigned count)
{
    unsigned char *bytes = data;
    for (unsigned i = 0; i < count; ++i)
    {
        uint32_t v = get32(cursor);
        memcpy(bytes + i * 4, &v, 4);
    }
}
static uint32_t checksum(const unsigned char *data, unsigned bytes)
{
    uint32_t crc = ~0u;
    for (unsigned i = 0; i < bytes; ++i)
    {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return ~crc;
}
static const unsigned char header[16]
    = { 'A', 'M', 'P', 'S', 'C', 'N', '1', 0, 1, 0, 0, 0, 0x80, 0xbb, 0, 0 };
int sp_record_header(FILE *file)
{
    return fwrite(header, 1, sizeof(header), file) == sizeof(header) ? 0 : -1;
}
int sp_read_header(FILE *file)
{
    unsigned char actual[sizeof(header)];
    return fread(actual, 1, sizeof(actual), file) == sizeof(actual) && !memcmp(actual, header, sizeof(header))
        ? 0
        : -1;
}
int sp_record_packet(FILE *file, uint64_t time_ns, uint64_t stream_id, const struct sp_packet *p)
{
    unsigned char *data, *cursor, prefix[8], *head = prefix;
    unsigned length;
    int result = -1;
    if (!stream_id || !sp_packet_valid(p, p->generation) || !(data = malloc(MAX_RECORD)))
        return -1;
    cursor = data;
    put64(&cursor, time_ns);
    put64(&cursor, stream_id);
    put64(&cursor, p->generation);
    put64(&cursor, p->frame);
    put32(&cursor, p->frames);
    put32(&cursor, p->count);
    for (unsigned i = 0; i < p->count; ++i)
    {
        const struct sp_record *o = &p->objects[i];
        put64(&cursor, o->id);
        put32(&cursor, o->frames);
        put32(&cursor, (uint32_t)o->bed);
        putwords(&cursor, o->position, 3);
        putwords(&cursor, &o->gain, 1);
        putwords(&cursor, &o->emitter, EMITTER_WORDS);
        putwords(&cursor, o->samples, o->frames);
    }
    length = cursor - data;
    put32(&head, length);
    put32(&head, checksum(data, length));
    if (fwrite(prefix, 1, 8, file) == 8 && fwrite(data, 1, length, file) == length)
        result = 0;
    free(data);
    return result;
}
int sp_read_packet(FILE *file, uint64_t *time_ns, uint64_t *stream_id, struct sp_packet *p)
{
    unsigned char prefix[8], *data;
    const unsigned char *cursor = prefix, *end;
    size_t received = fread(prefix, 1, 8, file);
    uint32_t length, crc;
    int result = -1;
    if (!received && feof(file) && !ferror(file))
        return 0;
    if (received != 8)
        return -1;
    length = get32(&cursor);
    crc = get32(&cursor);
    if (length < 40 || length > MAX_RECORD || !(data = malloc(length)))
        return -1;
    if (fread(data, 1, length, file) != length || checksum(data, length) != crc)
        goto done;
    cursor = data;
    end = data + length;
    memset(p, 0, sizeof(*p));
    *time_ns = get64(&cursor);
    *stream_id = get64(&cursor);
    p->generation = get64(&cursor);
    p->frame = get64(&cursor);
    p->frames = get32(&cursor);
    p->count = get32(&cursor);
    if (!*stream_id || !p->frames || p->frames > SP_MAX_FRAMES || p->count > SP_MAX_OBJECTS)
        goto done;
    for (unsigned i = 0; i < p->count; ++i)
    {
        struct sp_record *o = &p->objects[i];
        uint32_t bed;
        if (end - cursor < 32 + EMITTER_WORDS * 4)
            goto done;
        o->id = get64(&cursor);
        o->frames = get32(&cursor);
        bed = get32(&cursor);
        if (bed != UINT32_MAX && bed > 16)
            goto done;
        o->bed = bed == UINT32_MAX ? -1 : (int32_t)bed;
        getwords(&cursor, o->position, 3);
        getwords(&cursor, &o->gain, 1);
        getwords(&cursor, &o->emitter, EMITTER_WORDS);
        if (o->frames > p->frames || (size_t)(end - cursor) < o->frames * 4)
            goto done;
        getwords(&cursor, o->samples, o->frames);
    }
    if (cursor == end && sp_packet_valid(p, p->generation))
        result = 1;
done:
    free(data);
    return result;
}
