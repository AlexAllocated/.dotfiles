/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "alignment.h"
#include "spatial.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(void)
{
    struct sp_alignment *alignment = sp_alignment_create();
    struct sp_renderer *reference = sp_create(48000);
    struct sp_packet *packet = calloc(1, sizeof(*packet));
    float raw[480 * 8], ears[480 * 2], scaled[128 * 8], actual[128 * 2];
    assert(alignment && reference && packet);
    packet->generation = 123;
    packet->frames = 480;
    packet->count = 1;
    packet->objects[0]
        = (struct sp_record) { .id = 1, .frames = 480, .bed = -1, .gain = 1, .position = { -1, 0, 0 } };
    unsigned random = 17;
    for (unsigned i = 0; i < 480; ++i)
    {
        random = random * 1664525 + 1013904223;
        packet->objects[0].samples[i] = ((float)(random >> 8) / 16777216 - .5f) * .01f;
    }
    struct sp_object object = { .id = 1,
        .samples = packet->objects[0].samples,
        .frames = 480,
        .bed = -1,
        .gain = 1,
        .position = { -1, 0, 0 } };
    assert(!sp_render(reference, &object, 1, 480, 0, raw, ears));
    assert(!sp_alignment_submit(alignment, packet, 0));
    for (unsigned i = 0; i < 128 * 8; ++i)
        scaled[i] = raw[93 * 8 + i] * .3f;
    assert(sp_alignment_render(alignment, scaled, 128, actual) == SP_ALIGNMENT_MATCHED);
    assert(sp_alignment_frame(alignment) == 93);
    for (unsigned i = 0; i < 128 * 2; ++i)
        assert(fabsf(actual[i] - ears[93 * 2 + i] * .3f) < 1e-7f);
    for (unsigned i = 0; i < 128 * 8; ++i)
        scaled[i] = raw[221 * 8 + i] * .7f;
    assert(sp_alignment_render(alignment, scaled, 128, actual) == SP_ALIGNMENT_MATCHED);
    assert(sp_alignment_frame(alignment) == 221);
    {
        float last_raw[131 * 8], last_ears[131 * 2], tail_raw[480 * 8], tail_ears[480 * 2];
        for (unsigned i = 0; i < 131 * 8; ++i)
            last_raw[i] = raw[349 * 8 + i] * .7f;
        assert(sp_alignment_render(alignment, last_raw, 131, last_ears) == SP_ALIGNMENT_MATCHED);
        packet->frame = 480;
        packet->count = 0;
        assert(!sp_alignment_submit(alignment, packet, 0));
        assert(!sp_render(reference, NULL, 0, 480, 0, tail_raw, tail_ears));
        memset(scaled, 0, sizeof(scaled));
        assert(sp_alignment_render(alignment, scaled, 128, actual) == SP_ALIGNMENT_MATCHED);
        float energy = 0;
        for (unsigned i = 0; i < 128 * 2; ++i)
        {
            assert(fabsf(actual[i] - tail_ears[i] * .7f) < 1e-7f);
            energy += actual[i] * actual[i];
        }
        assert(energy > 1e-9f);
    }
    scaled[20] = .9f;
    assert(sp_alignment_render(alignment, scaled, 128, actual) == SP_ALIGNMENT_MISMATCH);
    memset(scaled, 0, sizeof(scaled));
    assert(sp_alignment_render(alignment, scaled, 128, actual) == SP_ALIGNMENT_AMBIGUOUS);
    packet->frame = 1440;
    assert(sp_alignment_submit(alignment, packet, 0) == -1);
    packet->frame = 480;
    packet->generation = 124;
    assert(sp_alignment_submit(alignment, packet, 0) == -1);
    sp_alignment_reset(alignment);
    assert(!sp_alignment_submit(alignment, packet, 0));
    sp_alignment_destroy(alignment);
    sp_destroy(reference);
    free(packet);
    puts("PASS: measured frame alignment, source-volume changes, unrelated PCM, silence, discontinuity and "
         "generations");
    return 0;
}
