/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPATIAL_EMITTER_H
#define SPATIAL_EMITTER_H
#include <math.h>
#include <stdint.h>
#include <string.h>

/* Renderer contract, independent of any COM ABI. Limits and custom gain are
 * explicitly in dB; adapters must convert their own API's units. Zero model
 * leaves ordinary objects untouched, including distance and environment. */
enum sp_model
{
    SP_ORDINARY,
    SP_HRTF
};
enum sp_directivity
{
    SP_OMNI,
    SP_CARDIOID,
    SP_CONE
};
enum sp_decay
{
    SP_NATURAL,
    SP_CUSTOM
};
enum sp_environment
{
    SP_SMALL,
    SP_MEDIUM,
    SP_LARGE,
    SP_OUTDOORS,
    SP_AVERAGE
};
struct sp_emitter
{
    uint32_t model, directivity, decay, environment;
    float orientation[9]; /* row-major local-to-world rotation, forward is -Z */
    float scaling, order, inner_angle, outer_angle; /* full cone angles, radians */
    float min_gain_db, max_gain_db, gain_db, unity_distance, cutoff_distance;
};

static inline struct sp_emitter sp_emitter_default(void)
{
    struct sp_emitter e;
    memset(&e, 0, sizeof(e));
    e.model = SP_HRTF;
    e.orientation[0] = e.orientation[4] = e.orientation[8] = 1;
    e.environment = SP_AVERAGE;
    e.order = 1;
    e.min_gain_db = -96;
    e.max_gain_db = 12;
    e.unity_distance = 1;
    e.cutoff_distance = 0x1.fffffep127f;
    return e;
}

static inline int sp_emitter_valid(const struct sp_emitter *e)
{
    unsigned i, j, k;
    float determinant;
    if (e->model == SP_ORDINARY)
        return 1;
    if (e->model != SP_HRTF || e->directivity > SP_CONE || e->decay > SP_CUSTOM
        || e->environment > SP_AVERAGE)
        return 0;
    if (!isfinite(e->scaling) || e->scaling < 0 || e->scaling > 1 || !isfinite(e->order) || e->order < 0
        || e->order > 32 || !isfinite(e->inner_angle) || e->inner_angle < 0 || e->inner_angle > 6.28318531f
        || !isfinite(e->outer_angle) || e->outer_angle < e->inner_angle || e->outer_angle > 6.28318531f
        || !isfinite(e->min_gain_db) || !isfinite(e->max_gain_db) || e->min_gain_db < -96
        || e->max_gain_db > 12 || e->min_gain_db > e->max_gain_db || !isfinite(e->gain_db) || e->gain_db < -96
        || e->gain_db > 12 || !isfinite(e->unity_distance) || e->unity_distance < .05f
        || !isfinite(e->cutoff_distance) || e->cutoff_distance <= 0)
        return 0;
    for (i = 0; i < 9; ++i)
        if (!isfinite(e->orientation[i]) || fabsf(e->orientation[i]) > 1.001f)
            return 0;
    for (i = 0; i < 3; ++i)
        for (j = i; j < 3; ++j)
        {
            float dot = 0;
            for (k = 0; k < 3; ++k)
                dot += e->orientation[3 * i + k] * e->orientation[3 * j + k];
            if (fabsf(dot - (i == j ? 1 : 0)) > .002f)
                return 0;
        }
    determinant
        = e->orientation[0] * (e->orientation[4] * e->orientation[8] - e->orientation[5] * e->orientation[7])
        - e->orientation[1] * (e->orientation[3] * e->orientation[8] - e->orientation[5] * e->orientation[6])
        + e->orientation[2] * (e->orientation[3] * e->orientation[7] - e->orientation[4] * e->orientation[6]);
    return fabsf(determinant - 1) < .003f;
}
#endif
