/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "spatial.h"
#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static float mono[SP_MAX_FRAMES], raw[SP_MAX_FRAMES * 8], ears[SP_MAX_FRAMES * 2];
static float reference[SP_MAX_FRAMES * 8];
static double energy(const float *pcm, unsigned frames, unsigned channels, unsigned channel)
{
    double sum = 0;
    unsigned i;
    for (i = 0; i < frames; ++i)
        sum += pcm[i * channels + channel] * pcm[i * channels + channel];
    return sum;
}
int main(void)
{
    struct sp_renderer *r = sp_create(48000);
    struct sp_object object
        = { .id = 1, .samples = mono, .frames = 480, .bed = -1, .position = { -1, 0, 0 }, .gain = 1 };
    struct sp_pose pose
        = { .orientation = { 0, 0.70710678f, 0, 0.70710678f }, .time_ns = 1000000000, .valid = 1 };
    unsigned i;
    assert(r && !sp_create(44100));
    {
        struct sp_object overload[SP_MAX_OBJECTS];
        for (i = 0; i < SP_MAX_OBJECTS; ++i)
        {
            overload[i] = object;
            overload[i].id = i + 1;
        }
        mono[0] = FLT_MAX;
        mono[1] = -FLT_MAX;
        for (unsigned churn = 0; churn < 3; ++churn)
        {
            for (i = 0; i < SP_MAX_OBJECTS; ++i)
                overload[i].id += SP_MAX_OBJECTS;
            assert(!sp_render(r, overload, SP_MAX_OBJECTS, 480, 0, raw, ears));
            for (i = 0; i < 480 * 8; ++i)
                assert(isfinite(raw[i]));
            for (i = 0; i < 480 * 2; ++i)
                assert(isfinite(ears[i]));
        }
        assert(sp_statistics(r)->sanitized_samples == 2 * SP_MAX_OBJECTS * 3);
        sp_reset(r);
        memset(mono, 0, sizeof(mono));
    }
    mono[0] = .1f;
    assert(!sp_render(r, &object, 1, 480, 1000000000, raw, ears));
    assert(energy(ears, 480, 2, 0) > 2 * energy(ears, 480, 2, 1));
    assert(energy(raw, 480, 8, 6) > .009);
    memcpy(reference, raw, 480 * 8 * sizeof(float));
    sp_reset(r);
    assert(!sp_set_pose(r, &pose));
    assert(!sp_render(r, &object, 1, 480, 1000000000, raw, ears));
    assert(!memcmp(reference, raw, 480 * 8 * sizeof(float)));
    sp_recenter(r);
    assert(!sp_render(r, &object, 1, 480, 1000000000, raw, ears));
    assert(!sp_render(r, &object, 1, 480, 1000000000, raw, ears));
    assert(energy(ears, 480, 2, 0) > 2 * energy(ears, 480, 2, 1));
    pose.orientation[0] = NAN;
    assert(sp_set_pose(r, &pose) == -1);
    sp_reset(r);
    memset(mono, 0, sizeof(mono));
    mono[479] = .1f;
    assert(!sp_render(r, &object, 1, 480, 0, raw, ears));
    assert(!sp_render(r, NULL, 0, 480, 0, raw, ears));
    assert(energy(ears, 480, 2, 0) > 1e-7); /* released object's delayed sound survives */
    assert(energy(raw, 480, 8, 6) == 0);
    assert(!sp_render(r, NULL, 0, 480, 0, raw, ears));
    assert(!sp_render(r, NULL, 0, 480, 0, raw, ears));
    assert(energy(ears, 480, 2, 0) == 0);
    object.gain = NAN;
    assert(sp_render(r, &object, 1, 480, 0, raw, ears) == -1);
    assert(energy(ears, 480, 2, 0) == 0);
    object.gain = 1;
    object.bed = 12; /* bottom-front-left, not back center */
    assert(!sp_render(r, &object, 1, 480, 0, raw, ears));
    assert(energy(raw, 480, 8, 0) > .009);
    object.bed = 16;
    assert(!sp_render(r, &object, 1, 480, 0, raw, ears));
    assert(energy(raw, 480, 8, 4) > .004 && energy(raw, 480, 8, 5) > .004);
    object.bed = -1;
    mono[0] = NAN;
    assert(!sp_render(r, &object, 1, 480, 0, raw, ears));
    for (i = 0; i < 480 * 2; ++i)
        assert(isfinite(ears[i]));
    assert(sp_statistics(r)->sanitized_samples > 0);
    sp_destroy(r);
    /* Motion across former nearest-neighbour boundaries has no discontinuity. */
    {
        float previous[480 * 2], delta = 0, norm = 0;
        r = sp_create(48000);
        memset(mono, 0, sizeof(mono));
        mono[0] = .1f;
        object.position[0] = sinf(7.499f * 3.14159265f / 180);
        object.position[2] = -cosf(7.499f * 3.14159265f / 180);
        assert(!sp_render(r, &object, 1, 480, 0, raw, ears));
        memcpy(previous, ears, sizeof(previous));
        sp_reset(r);
        object.position[0] = sinf(7.501f * 3.14159265f / 180);
        object.position[2] = -cosf(7.501f * 3.14159265f / 180);
        assert(!sp_render(r, &object, 1, 480, 0, raw, ears));
        for (i = 0; i < 960; ++i)
        {
            delta += fabsf(previous[i] - ears[i]);
            norm += fabsf(previous[i]);
        }
        assert(delta < norm * .001f);
        sp_destroy(r);
    }
    /* Churn at one-frame periods used to exhaust retained tail voices forever. */
    {
        struct sp_object objects[SP_MAX_OBJECTS];
        r = sp_create(48000);
        for (i = 0; i < SP_MAX_OBJECTS; ++i)
        {
            objects[i] = object;
            objects[i].frames = 1;
        }
        for (unsigned block = 0; block < 8; ++block)
        {
            for (i = 0; i < SP_MAX_OBJECTS; ++i)
                objects[i].id = block * SP_MAX_OBJECTS + i + 1;
            assert(!sp_render(r, objects, SP_MAX_OBJECTS, 1, 0, raw, ears));
        }
        sp_destroy(r);
    }
    {
        struct sp_object objects[33];
        double elapsed[200];
        struct timespec start, end;
        r = sp_create(48000);
        for (i = 0; i < 480; ++i)
            mono[i] = .003f * sinf(i * .13f);
        for (i = 0; i < 33; ++i)
        {
            objects[i] = object;
            objects[i].bed = i < 16 ? -1 : (int)i - 16;
            objects[i].id = i + 1;
        }
        for (unsigned block = 0; block < 200; ++block)
        {
            for (i = 0; i < 16; ++i)
            {
                objects[i].position[0] = sinf(block * .02f + i);
                objects[i].position[2] = cosf(block * .02f + i);
            }
            clock_gettime(CLOCK_MONOTONIC, &start);
            assert(!sp_render(r, objects, 33, 480, 0, raw, ears));
            clock_gettime(CLOCK_MONOTONIC, &end);
            elapsed[block] = (end.tv_sec - start.tv_sec) * 1000.0 + (end.tv_nsec - start.tv_nsec) / 1e6;
        }
        for (i = 0; i < 200; ++i)
            for (unsigned j = i + 1; j < 200; ++j)
                if (elapsed[j] < elapsed[i])
                {
                    double v = elapsed[j];
                    elapsed[j] = elapsed[i];
                    elapsed[i] = v;
                }
        printf("16 moving objects + 17 static objects / 10 ms block: p50 %.3f ms, p99 %.3f ms (isolated, no game load)\n",
            elapsed[100], elapsed[198]);
        sp_destroy(r);
    }
    puts("PASS: direction, pose/capture isolation, recenter, release tails, layouts, invalid input, "
         "interpolation");
    return 0;
}
