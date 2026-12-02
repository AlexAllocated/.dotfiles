/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "alignment.h"
#include "transport.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define HISTORY 8192
#define PROBE 16
struct sp_alignment
{
    struct sp_renderer *renderer;
    float raw[HISTORY][SP_CHANNELS], ears[HISTORY][2];
    uint64_t begin, end, generation, next, matched;
    unsigned initialized, locked;
    float gain;
};
struct sp_alignment *sp_alignment_create(void)
{
    struct sp_alignment *a = calloc(1, sizeof(*a));
    if (!a)
        return NULL;
    if (!(a->renderer = sp_create(48000)))
    {
        free(a);
        return NULL;
    }
    return a;
}
void sp_alignment_destroy(struct sp_alignment *a)
{
    if (!a)
        return;
    sp_destroy(a->renderer);
    free(a);
}
void sp_alignment_reset(struct sp_alignment *a)
{
    if (!a)
        return;
    sp_reset(a->renderer);
    a->begin = a->end = a->next = a->matched = 0;
    a->initialized = a->locked = 0;
    a->gain = 0;
}
int sp_alignment_pose(struct sp_alignment *a, const struct sp_pose *pose)
{
    return sp_set_pose(a->renderer, pose);
}
void sp_alignment_recenter(struct sp_alignment *a)
{
    sp_recenter(a->renderer);
}
int sp_alignment_submit(struct sp_alignment *a, const struct sp_packet *packet, uint64_t now)
{
    struct sp_object objects[SP_MAX_OBJECTS];
    float raw[SP_MAX_FRAMES * SP_CHANNELS], ears[SP_MAX_FRAMES * 2];
    if (!a || !packet || !sp_packet_valid(packet, packet->generation))
        return -1;
    if (a->initialized && (packet->generation != a->generation || packet->frame != a->end))
        return -1;
    for (unsigned i = 0; i < packet->count; ++i)
    {
        const struct sp_record *r = &packet->objects[i];
        objects[i] = (struct sp_object) { .id = r->id,
            .samples = r->samples,
            .frames = r->frames,
            .bed = r->bed,
            .gain = r->gain,
            .emitter = r->emitter };
        memcpy(objects[i].position, r->position, sizeof(r->position));
    }
    if (sp_render(a->renderer, objects, packet->count, packet->frames, now, raw, ears))
        return -1;
    if (!a->initialized)
    {
        a->begin = packet->frame;
        a->generation = packet->generation;
        a->initialized = 1;
    }
    for (unsigned i = 0; i < packet->frames; ++i)
    {
        unsigned cursor = (packet->frame + i) % HISTORY;
        memcpy(a->raw[cursor], raw + i * SP_CHANNELS, sizeof(a->raw[cursor]));
        memcpy(a->ears[cursor], ears + i * 2, sizeof(a->ears[cursor]));
    }
    a->end = packet->frame + packet->frames;
    if (a->end - a->begin > HISTORY)
        a->begin = a->end - HISTORY;
    return 0;
}
/* Use a non-silent channel sample as a pivot, then verify every channel and
 * frame. The fitted scalar preserves application/session volume. */
static int matches(
    struct sp_alignment *a, const float *raw, unsigned frames, uint64_t start, unsigned pivot, float *scale)
{
    unsigned frame = pivot / SP_CHANNELS, channel = pivot % SP_CHANNELS;
    float reference = a->raw[(start + frame) % HISTORY][channel];
    if (fabsf(reference) < 1e-8f)
        return 0;
    float gain = raw[pivot] / reference;
    if (!isfinite(gain) || gain <= 0 || gain > 16)
        return 0;
    for (unsigned i = 0; i < frames; ++i)
        for (unsigned c = 0; c < SP_CHANNELS; ++c)
        {
            float expected = a->raw[(start + i) % HISTORY][c] * gain;
            float actual = raw[i * SP_CHANNELS + c];
            if (!isfinite(actual) || fabsf(expected - actual) > 1e-7f + fabsf(actual) * 1e-5f)
                return 0;
        }
    *scale = gain;
    return 1;
}
enum sp_alignment_result sp_alignment_render(
    struct sp_alignment *a, const float *raw, unsigned frames, float *ears)
{
    unsigned pivot = 0;
    float largest = 0, gain = 0;
    uint64_t found = 0;
    int count = 0;
    if (!a || !raw || !ears || !frames || frames > SP_MAX_FRAMES)
        return SP_ALIGNMENT_MISMATCH;
    memset(ears, 0, frames * 2 * sizeof(float));
    if (!a->initialized || a->end - a->begin < frames)
        return SP_ALIGNMENT_WAITING;
    for (unsigned i = 0; i < frames * SP_CHANNELS; ++i)
    {
        if (!isfinite(raw[i]))
        {
            a->locked = 0;
            return SP_ALIGNMENT_MISMATCH;
        }
        if (fabsf(raw[i]) > largest)
        {
            largest = fabsf(raw[i]);
            pivot = i;
        }
    }
    /* Silence cannot establish an alignment or a source-volume scale. */
    if (largest < 1e-7f)
    {
        /* Once aligned, a silent conventional block may still contain an HRTF
         * tail. Keep that known timeline, but never lock from silence alone. */
        if (a->locked && a->next >= a->begin && a->next <= a->end - frames)
        {
            int quiet = 1;
            for (unsigned i = 0; i < frames; ++i)
                for (unsigned c = 0; c < SP_CHANNELS; ++c)
                    if (fabsf(a->raw[(a->next + i) % HISTORY][c]) >= 1e-7f)
                        quiet = 0;
            if (quiet)
            {
                for (unsigned i = 0; i < frames; ++i)
                    for (unsigned c = 0; c < 2; ++c)
                        ears[i * 2 + c] = a->ears[(a->next + i) % HISTORY][c] * a->gain;
                a->matched = a->next;
                a->next += frames;
                return SP_ALIGNMENT_MATCHED;
            }
        }
        a->locked = 0;
        return SP_ALIGNMENT_AMBIGUOUS;
    }
    if (a->locked && a->next >= a->begin && a->next <= a->end - frames
        && matches(a, raw, frames, a->next, pivot, &gain))
    {
        found = a->next;
        count = 1;
    }
    else
    {
        a->locked = 0;
        for (uint64_t candidate = a->begin; candidate <= a->end - frames; ++candidate)
        {
            float scale;
            /* Reject cheap mismatches before checking the complete block. */
            unsigned probe = frames < PROBE ? frames : PROBE;
            if (!matches(a, raw, probe, candidate, pivot, &scale)
                || !matches(a, raw, frames, candidate, pivot, &scale))
                continue;
            found = candidate;
            gain = scale;
            if (++count > 1)
                return SP_ALIGNMENT_AMBIGUOUS;
        }
    }
    if (!count)
        return SP_ALIGNMENT_MISMATCH;
    for (unsigned i = 0; i < frames; ++i)
        for (unsigned c = 0; c < 2; ++c)
            ears[i * 2 + c] = a->ears[(found + i) % HISTORY][c] * gain;
    a->matched = found;
    a->next = found + frames;
    a->locked = 1;
    a->gain = gain;
    return SP_ALIGNMENT_MATCHED;
}
uint64_t sp_alignment_frame(const struct sp_alignment *a)
{
    return a->matched;
}
