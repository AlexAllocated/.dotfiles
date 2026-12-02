/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "bridge.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TOTAL 32768
int main(void)
{
    struct sp_bridge *b = sp_bridge_create();
    struct sp_renderer *renderer = sp_create(48000);
    struct sp_packet *packet = calloc(1, sizeof(*packet));
    float (*raw)[8] = calloc(TOTAL, sizeof(*raw)), (*ears)[2] = calloc(TOTAL, sizeof(*ears));
    float planar[8][SP_MAX_FRAMES], out[2][SP_MAX_FRAMES];
    const float *inputs[8];
    float *outputs[2] = { out[0], out[1] };
    unsigned random = 7, frame = 0, wet_checks = 0, dry_checks = 0;
    assert(b && renderer && packet && raw && ears);
    for (unsigned c = 0; c < 8; ++c)
        inputs[c] = planar[c];
    while (frame < TOTAL)
    {
        unsigned frames = frame < 8192 ? 128 : frame < 16384 ? 512 : 256;
        packet->generation = 7;
        packet->frame = frame;
        packet->frames = frames;
        packet->count = 1;
        packet->objects[0] = (struct sp_record) {
            .id = 1, .frames = frames, .bed = -1, .gain = 1, .position = { -1, 0, 0 }
        };
        for (unsigned i = 0; i < frames; ++i)
        {
            random = random * 1664525 + 1013904223;
            packet->objects[0].samples[i] = ((float)(random >> 8) / 16777216 - .5f) * .02f;
        }
        struct sp_object object = { .id = 1,
            .samples = packet->objects[0].samples,
            .frames = frames,
            .bed = -1,
            .gain = 1,
            .position = { -1, 0, 0 } };
        assert(!sp_render(renderer, &object, 1, frames, 0, raw[frame], ears[frame]));
        assert(!sp_bridge_submit(b, packet, 0));
        for (unsigned i = 0; i < frames; ++i)
            for (unsigned c = 0; c < 8; ++c)
                planar[c][i] = raw[frame + i][c];
        /* A worker stall must leave conventional audio on exactly the same
         * delayed timeline, including when device quantum changes. */
        int stalled = frame >= 16384 && frame < 24576;
        int enabled = frame < 28672;
        if (!stalled)
            while (sp_bridge_service(b))
            {
            }
        sp_bridge_process(b, inputs, outputs, frames, enabled);
        for (unsigned i = 0; i < frames; ++i)
        {
            for (unsigned c = 0; c < 8; ++c)
                assert(planar[c][i] == raw[frame + i][c]);
            unsigned current = frame + i;
            if (current < SP_BRIDGE_DELAY)
            {
                assert(!out[0][i] && !out[1][i]);
                continue;
            }
            unsigned target = current - SP_BRIDGE_DELAY;
            for (unsigned ear = 0; ear < 2; ++ear)
            {
                float dry = raw[target][ear]
                    + .7071067811865476 * (raw[target][2] + raw[target][4 + ear] + raw[target][6 + ear])
                    + .5 * raw[target][3];
                assert(isfinite(out[ear][i]));
                if (current >= 4096 && current < 16384)
                {
                    assert(fabsf(out[ear][i] - ears[target][ear]) < 1e-7f);
                    ++wet_checks;
                }
                if ((current >= 20480 && current < 24576) || current >= 28672)
                {
                    assert(fabsf(out[ear][i] - dry) < 1e-7f);
                    ++dry_checks;
                }
            }
        }
        frame += frames;
    }
    assert(wet_checks && dry_checks);
    sp_bridge_destroy(b);
    sp_destroy(renderer);
    free(packet);
    free(raw);
    free(ears);
    puts("PASS: aligned substitution, unchanged capture input, worker-stall fallback, bypass and variable "
         "quantum");
}
