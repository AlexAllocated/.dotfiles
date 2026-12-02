/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "spatial.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static float mono[480], raw[480 * 8], ears[480 * 2], reference[480 * 8];
static float sample(struct sp_renderer *r, struct sp_object *o)
{
    sp_reset(r);
    assert(!sp_render(r, o, 1, 480, 0, raw, ears));
    return raw[2];
}
int main(void)
{
    struct sp_renderer *r = sp_create(48000);
    struct sp_object o
        = { .id = 1, .samples = mono, .frames = 480, .bed = -1, .position = { 0, 0, -1 }, .gain = 1 };
    float unit;
    unsigned i;
    mono[0] = .1f;
    assert(r);
    unit = sample(r, &o);
    o.position[2] = -4;
    assert(sample(r, &o) == unit); /* Ordinary game gain must not be attenuated again. */
    o.emitter = sp_emitter_default();
    o.emitter.environment = SP_OUTDOORS;
    assert(fabsf(sample(r, &o) - unit / 4) < 1e-6f);
    o.position[2] = -1;
    assert(sample(r, &o) == unit);
    o.emitter.cutoff_distance = 1;
    assert(sample(r, &o) == 0);
    o.emitter.decay = SP_CUSTOM;
    o.emitter.gain_db = -6.02059991f;
    assert(fabsf(sample(r, &o) - unit / 2) < 1e-6f);
    o.emitter.gain_db = 0;
    o.emitter.directivity = SP_CARDIOID;
    o.emitter.scaling = 1;
    assert(sample(r, &o) == 0); /* Identity emitter in front faces away from listener. */
    o.emitter.orientation[0] = o.emitter.orientation[8] = -1;
    assert(sample(r, &o) == unit); /* 180-degree Y rotation faces the listener. */
    o.emitter.directivity = SP_CONE;
    o.emitter.inner_angle = .2f;
    o.emitter.outer_angle = .8f;
    assert(sample(r, &o) == unit);
    o.emitter.orientation[0] = o.emitter.orientation[8] = 1;
    o.emitter.scaling = .5f;
    assert(fabsf(sample(r, &o) - unit / 2) < 1e-6f);
    o.emitter.orientation[0] = 2;
    assert(sp_render(r, &o, 1, 480, 0, raw, ears) == -1);
    o.emitter = sp_emitter_default();
    o.emitter.environment = SP_LARGE;
    sample(r, &o);
    memcpy(reference, raw, sizeof(raw));
    sp_reset(r);
    struct sp_pose pose = { .orientation = { 0, .70710678f, 0, .70710678f }, .time_ns = 1, .valid = 1 };
    assert(!sp_set_pose(r, &pose));
    assert(!sp_render(r, &o, 1, 480, 1, raw, ears));
    assert(!memcmp(reference, raw, sizeof(raw))); /* Intrinsic source model is pose independent. */
    double tail = 0;
    for (i = 0; i < 30; ++i)
    {
        assert(!sp_render(r, NULL, 0, 480, 0, raw, ears));
        for (unsigned j = 0; j < 960; ++j)
            tail += ears[j] * ears[j];
    }
    assert(tail > 1e-6); /* Room reflections survive release, with bounded ownership. */
    for (i = 0; i < 1500; ++i)
        assert(!sp_render(r, NULL, 0, 480, 0, raw, ears));
    for (i = 0; i < 960; ++i)
        assert(ears[i] == 0);
    sp_destroy(r);
    puts("PASS: ordinary gain, natural/custom decay, source orientation, cardioid/cone, room tails, capture "
         "isolation");
}
