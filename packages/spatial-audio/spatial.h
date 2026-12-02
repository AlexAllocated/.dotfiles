/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPATIAL_AUDIO_H
#define SPATIAL_AUDIO_H
#include <stdint.h>
#include "emitter.h"

#define SP_MAX_OBJECTS 64
#define SP_MAX_FRAMES 1024
#define SP_CHANNELS 8

/* Right/up/back coordinates. Quaternion order is x,y,z,w. */
struct sp_object
{
    uint64_t id;
    const float *samples;
    uint32_t frames;
    int32_t bed; /* -1 = dynamic; 0..16 = Windows static object bit index - 1 */
    float position[3];
    float gain;
    struct sp_emitter emitter;
};
struct sp_pose
{
    float orientation[4];
    uint64_t time_ns;
    int valid;
};
struct sp_stats
{
    uint64_t frames, rejected_blocks, exhausted_voices, sanitized_samples;
};
struct sp_renderer;

/* Control thread only. Dataset coefficients are compiled from a pinned SOFA.
 * No allocation or I/O occurs in render, reset, or pose updates. */
struct sp_renderer *sp_create(uint32_t sample_rate);
void sp_destroy(struct sp_renderer *renderer);
void sp_reset(struct sp_renderer *renderer);
int sp_set_pose(struct sp_renderer *renderer, const struct sp_pose *pose);
void sp_recenter(struct sp_renderer *renderer);
/* Output buffers are overwritten. Conventional 7.1 is independent of pose.
 * A rejected block produces silence and does not advance the scene. */
int sp_render(struct sp_renderer *renderer, const struct sp_object *objects, uint32_t count, uint32_t frames,
    uint64_t now_ns, float *conventional, float *headphones);
const struct sp_stats *sp_statistics(const struct sp_renderer *renderer);
#endif
