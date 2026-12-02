/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPATIAL_SCENE_H
#define SPATIAL_SCENE_H
#include "spatial.h"

#define SP_PROTOCOL_VERSION 3
#define SP_RING_CAPACITY 4
#define SP_PROTOCOL_MAGIC 0x53504131u

struct sp_record
{
    uint64_t id;
    uint32_t frames;
    int32_t bed;
    float position[3], gain;
    struct sp_emitter emitter;
    float samples[SP_MAX_FRAMES];
};
struct sp_packet
{
    uint64_t generation, frame;
    uint32_t frames, count;
    struct sp_record objects[SP_MAX_OBJECTS];
};
#endif
