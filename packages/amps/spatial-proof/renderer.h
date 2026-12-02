/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Bounded proof renderer: mono objects to headphone stereo, 48 kHz only.
 * Not a Dolby/DTS implementation. No distance attenuation: the game owns gain.
 */
#ifndef AMPS_PROOF_RENDERER_H
#define AMPS_PROOF_RENDERER_H
#include <math.h>
#include <string.h>
#include "hrtf_data.h"

struct amps_voice {
    float history[HRTF_TAPS * 2];
    float current[2][HRTF_TAPS], target[2][HRTF_TAPS];
    unsigned cursor;
    int initialized;
};

static void amps_position(struct amps_voice *v, float x, float y, float z)
{
    float n = sqrtf(x*x+y*y+z*z), best = 1e30f;
    unsigned i, nearest = 0;
    if (n < 1e-10f) { x = 0; y = 0; z = -1; n = 1; }
    x /= n; y /= n; z /= n;
    for (i = 0; i < HRTF_DIRECTIONS; i++) {
        const float *p = hrtf_table[i].p;
        float d = (p[0]-x)*(p[0]-x)+(p[1]-y)*(p[1]-y)+(p[2]-z)*(p[2]-z);
        if (d < best) { best = d; nearest = i; }
    }
    memcpy(v->target, hrtf_table[nearest].ir, sizeof(v->target));
    if (!v->initialized) {
        memcpy(v->current, v->target, sizeof(v->current));
        v->initialized = 1;
    }
}

static void amps_render(struct amps_voice *v, const float *mono, float *stereo,
                        unsigned frames, unsigned valid, float gain)
{
    unsigned i, j, ear;
    if (!v->initialized) amps_position(v, 0, 0, -1);
    for (i = 0; i < frames; i++) {
        float blend = (float)(i+1) / frames;
        float sample = i < valid && isfinite(mono[i]) ? mono[i] * gain : 0;
        v->cursor = v->cursor ? v->cursor-1 : HRTF_TAPS-1;
        v->history[v->cursor] = v->history[v->cursor + HRTF_TAPS] = sample;
        for (ear = 0; ear < 2; ear++) {
            float a = 0, b = 0;
            for (j = 0; j < HRTF_TAPS; j++) {
                float s = v->history[v->cursor+j];
                a += s*v->current[ear][j];
                b += s*v->target[ear][j];
            }
            stereo[i*2+ear] += a+(b-a)*blend;
        }
    }
    memcpy(v->current, v->target, sizeof(v->current));
}
#endif
