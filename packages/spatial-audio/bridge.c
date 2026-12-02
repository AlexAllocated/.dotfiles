/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "bridge.h"
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define BLOCKS 32
#define DELAY_RING (SP_BRIDGE_DELAY + SP_MAX_FRAMES)
struct reference_block
{
    uint64_t frame;
    unsigned frames;
    float samples[SP_MAX_FRAMES * SP_CHANNELS];
};
struct rendered_block
{
    uint64_t frame;
    unsigned frames;
    float samples[SP_MAX_FRAMES * 2];
};
struct sp_bridge
{
    struct sp_alignment *alignment;
    struct reference_block reference[BLOCKS];
    struct rendered_block rendered[BLOCKS];
    _Atomic uint64_t reference_write, reference_read, rendered_write, rendered_read;
    _Atomic uint64_t captured;
    _Atomic int matched;
    float dry[DELAY_RING][2];
    uint64_t frame;
    float wet;
};
struct sp_bridge *sp_bridge_create(void)
{
    struct sp_bridge *b = calloc(1, sizeof(*b));
    if (!b)
        return NULL;
    b->alignment = sp_alignment_create();
    if (!b->alignment)
    {
        free(b);
        return NULL;
    }
    atomic_init(&b->reference_write, 0);
    atomic_init(&b->reference_read, 0);
    atomic_init(&b->rendered_write, 0);
    atomic_init(&b->rendered_read, 0);
    atomic_init(&b->captured, 0);
    atomic_init(&b->matched, 0);
    return b;
}
void sp_bridge_destroy(struct sp_bridge *b)
{
    if (!b)
        return;
    sp_alignment_destroy(b->alignment);
    free(b);
}
int sp_bridge_submit(struct sp_bridge *b, const struct sp_packet *p, uint64_t now)
{
    return sp_alignment_submit(b->alignment, p, now);
}
int sp_bridge_pose(struct sp_bridge *b, const struct sp_pose *pose)
{
    return sp_alignment_pose(b->alignment, pose);
}
void sp_bridge_recenter(struct sp_bridge *b)
{
    sp_alignment_recenter(b->alignment);
}
int sp_bridge_service(struct sp_bridge *b)
{
    uint64_t read = atomic_load_explicit(&b->reference_read, memory_order_relaxed);
    uint64_t write = atomic_load_explicit(&b->reference_write, memory_order_acquire);
    uint64_t output = atomic_load_explicit(&b->rendered_write, memory_order_relaxed);
    uint64_t consumed = atomic_load_explicit(&b->rendered_read, memory_order_acquire);
    struct reference_block *ref;
    struct rendered_block *out;
    enum sp_alignment_result result;
    if (read == write || output - consumed == BLOCKS)
        return 0;
    ref = &b->reference[read % BLOCKS];
    out = &b->rendered[output % BLOCKS];
    result = sp_alignment_render(b->alignment, ref->samples, ref->frames, out->samples);
    /* The scene and conventional stream travel independently. Give a late
     * scene until this reference block reaches its listening deadline. */
    if (result != SP_ALIGNMENT_MATCHED
        && atomic_load_explicit(&b->captured, memory_order_acquire) < ref->frame + SP_BRIDGE_DELAY)
        return 0;
    if (result == SP_ALIGNMENT_MATCHED)
    {
        out->frame = ref->frame;
        out->frames = ref->frames;
        atomic_store_explicit(&b->rendered_write, output + 1, memory_order_release);
    }
    atomic_store_explicit(&b->reference_read, read + 1, memory_order_release);
    return 1;
}
static float finite_sample(float value)
{
    return isfinite(value) ? value : 0;
}
static float bounded(double value)
{
    return value > 1 ? 1 : value < -1 ? -1 : (float)value;
}
static void process_block(struct sp_bridge *b, const float *const input[SP_CHANNELS], float *const output[2],
    unsigned offset, unsigned frames, int enabled)
{
    uint64_t write = atomic_load_explicit(&b->reference_write, memory_order_relaxed);
    uint64_t read = atomic_load_explicit(&b->reference_read, memory_order_acquire);
    struct reference_block *ref = write - read < BLOCKS ? &b->reference[write % BLOCKS] : NULL;
    unsigned matched = 0;
    if (ref)
    {
        ref->frame = b->frame;
        ref->frames = frames;
    }
    for (unsigned i = 0; i < frames; ++i)
    {
        float channels[SP_CHANNELS];
        for (unsigned c = 0; c < SP_CHANNELS; ++c)
        {
            channels[c] = input[c] ? finite_sample(input[c][offset + i]) : 0;
            if (ref)
                ref->samples[i * SP_CHANNELS + c] = channels[c];
        }
        for (unsigned ear = 0; ear < 2; ++ear)
            b->dry[(b->frame + i) % DELAY_RING][ear] = bounded((double)channels[ear]
                + .7071067811865476 * ((double)channels[2] + channels[4 + ear] + channels[6 + ear])
                + .5 * channels[3]);
    }
    if (ref)
        atomic_store_explicit(&b->reference_write, write + 1, memory_order_release);
    for (unsigned i = 0; i < frames; ++i)
    {
        uint64_t current = b->frame + i;
        float wet[2] = { 0 }, dry[2] = { 0 };
        int available = 0;
        if (current >= SP_BRIDGE_DELAY)
        {
            uint64_t target = current - SP_BRIDGE_DELAY;
            uint64_t rendered = atomic_load_explicit(&b->rendered_read, memory_order_relaxed);
            uint64_t ready = atomic_load_explicit(&b->rendered_write, memory_order_acquire);
            dry[0] = b->dry[target % DELAY_RING][0];
            dry[1] = b->dry[target % DELAY_RING][1];
            while (rendered != ready)
            {
                const struct rendered_block *block = &b->rendered[rendered % BLOCKS];
                if (target < block->frame)
                    break;
                if (target < block->frame + block->frames)
                {
                    unsigned index = (unsigned)(target - block->frame) * 2;
                    wet[0] = block->samples[index];
                    wet[1] = block->samples[index + 1];
                    available = 1;
                    break;
                }
                atomic_store_explicit(&b->rendered_read, ++rendered, memory_order_release);
            }
        }
        /* Only blend samples from the same measured timeline. A missed worker
         * deadline uses the retained conventional sample, never stale objects. */
        if (!available || !enabled)
            b->wet = 0;
        else
        {
            b->wet = fminf(1, b->wet + 1.f / 256);
            ++matched;
        }
        for (unsigned ear = 0; ear < 2; ++ear)
            if (output[ear])
                output[ear][offset + i] = bounded(dry[ear] * (1 - b->wet) + wet[ear] * b->wet);
    }
    b->frame += frames;
    atomic_store_explicit(&b->captured, b->frame, memory_order_release);
    atomic_store_explicit(&b->matched, matched == frames, memory_order_relaxed);
}
void sp_bridge_process(struct sp_bridge *b, const float *const input[SP_CHANNELS], float *const output[2],
    unsigned frames, int enabled)
{
    for (unsigned offset = 0; offset < frames;)
    {
        unsigned count = frames - offset;
        if (count > SP_MAX_FRAMES)
            count = SP_MAX_FRAMES;
        process_block(b, input, output, offset, count, enabled);
        offset += count;
    }
}
int sp_bridge_matched(const struct sp_bridge *b)
{
    return atomic_load_explicit(&b->matched, memory_order_relaxed);
}
