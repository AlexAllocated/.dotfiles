/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "spatial.h"
#include "hrtf_data.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef __SSE2__
#include <xmmintrin.h>
#endif

#define SP_VOICES SP_MAX_OBJECTS
_Static_assert(HRTF_DIRECTIONS == 266, "Expected the pinned 15-degree SOFA grid");
#define PI 3.14159265358979323846f

struct voice
{
    uint64_t id;
    unsigned occupied, seen, remaining, cursor;
    float history[HRTF_TAPS * 2];
    float emitter_gain;
    float current[2][HRTF_TAPS], target[2][HRTF_TAPS];
};
/* Four diffuse presets share bounded delay storage, independent of object
 * lifetimes. These are our renderer's room approximations, not a reproduction
 * of Microsoft's HRTF environment. Outdoors has no reflected contribution. */
struct room
{
    float delay[4][4096];
    unsigned cursor[4];
};
struct sp_renderer
{
    struct voice voices[SP_VOICES];
    float tails[HRTF_TAPS * 2];
    unsigned tail_cursor;
    struct sp_pose pose;
    float center[4], rotation[4];
    struct sp_stats stats;
    struct room rooms[4];
};

static const float bed_positions[17][3] = { { -0.5f, 0, -0.8660254f }, { 0.5f, 0, -0.8660254f }, { 0, 0, -1 },
    { 0, 0, 0 }, { -1, 0, 0 }, { 1, 0, 0 }, { -0.5f, 0, 0.8660254f }, { 0.5f, 0, 0.8660254f },
    { -0.5f, 0.7071068f, -0.5f }, { 0.5f, 0.7071068f, -0.5f }, { -0.5f, 0.7071068f, 0.5f },
    { 0.5f, 0.7071068f, 0.5f }, { -0.5f, -0.7071068f, -0.5f }, { 0.5f, -0.7071068f, -0.5f },
    { -0.5f, -0.7071068f, 0.5f }, { 0.5f, -0.7071068f, 0.5f }, { 0, 0, 1 } };
/* PipeWire order FL FR FC LFE RL RR SL SR. */
static const unsigned bed_channels[17] = { 0, 1, 2, 3, 6, 7, 4, 5, 0, 1, 4, 5, 0, 1, 4, 5, 4 };

static void normalize(float *p, unsigned count)
{
    float norm = 0;
    unsigned i;
    for (i = 0; i < count; ++i)
        norm += p[i] * p[i];
    norm = sqrtf(norm);
    if (norm < 1e-12f)
    {
        memset(p, 0, sizeof(float) * count);
        p[count - 1] = count == 4 ? 1 : -1;
    }
    else
        for (i = 0; i < count; ++i)
            p[i] /= norm;
}
static void multiply(const float *a, const float *b, float *out)
{
    float q[4] = { a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
        a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
        a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
        a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2] };
    memcpy(out, q, sizeof(q));
}
static void rotate_inverse(const float *q, float *p)
{
    float inverse[4] = { -q[0], -q[1], -q[2], q[3] }, v[4] = { p[0], p[1], p[2], 0 }, temp[4];
    multiply(inverse, v, temp);
    multiply(temp, q, v);
    memcpy(p, v, sizeof(float) * 3);
}
struct sp_renderer *sp_create(uint32_t sample_rate)
{
    struct sp_renderer *r;
    if (sample_rate != 48000)
        return NULL;
    r = calloc(1, sizeof(*r));
    if (r)
        sp_reset(r);
    return r;
}
void sp_destroy(struct sp_renderer *r)
{
    free(r);
}
void sp_reset(struct sp_renderer *r)
{
    if (!r)
        return;
    memset(r, 0, sizeof(*r));
    r->center[3] = r->rotation[3] = r->pose.orientation[3] = 1;
}
int sp_set_pose(struct sp_renderer *r, const struct sp_pose *pose)
{
    unsigned i;
    float norm = 0;
    if (!r || !pose)
        return -1;
    for (i = 0; i < 4; ++i)
    {
        if (!isfinite(pose->orientation[i]) || fabsf(pose->orientation[i]) > 2)
            return -1;
        norm += pose->orientation[i] * pose->orientation[i];
    }
    if (pose->valid && norm < 1e-12f)
        return -1;
    if (pose->time_ns < r->pose.time_ns)
        return -1;
    /* Missing tracking updates retain the last measurement for the hold period. */
    if (!pose->valid)
        return 0;
    r->pose = *pose;
    normalize(r->pose.orientation, 4);
    return 0;
}
void sp_recenter(struct sp_renderer *r)
{
    if (!r || !r->pose.valid)
        return;
    memcpy(r->center, r->pose.orientation, sizeof(r->center));
}
static void listener(struct sp_renderer *r, uint64_t now, unsigned frames)
{
    float desired[4] = { 0, 0, 0, 1 };
    float center_inverse[4] = { -r->center[0], -r->center[1], -r->center[2], r->center[3] };
    float dot = 0, blend;
    unsigned i;
    if (r->pose.valid && now >= r->pose.time_ns && now - r->pose.time_ns < 250000000)
    {
        multiply(center_inverse, r->pose.orientation, desired);
        blend = fminf(1, (float)frames / 480); /* smooth over at least one 10 ms block */
    }
    else
        blend = fminf(1, (float)frames / 12000); /* return over 250 ms */
    for (i = 0; i < 4; ++i)
        dot += r->rotation[i] * desired[i];
    for (i = 0; i < 4; ++i)
        r->rotation[i] += ((dot < 0 ? -desired[i] : desired[i]) - r->rotation[i]) * blend;
    normalize(r->rotation, 4);
}
static unsigned grid(unsigned elevation, unsigned azimuth)
{
    if (elevation == 0)
        return 0;
    if (elevation >= 12)
        return HRTF_DIRECTIONS - 1;
    return 1 + (elevation - 1) * 24 + azimuth % 24;
}
static void coefficients(struct voice *v, const float *position, int fresh)
{
    float p[3], az, el, a, e;
    unsigned ai, ei, x, y, ear, tap;
    memcpy(p, position, sizeof(p));
    normalize(p, 3);
    az = atan2f(-p[0], -p[2]) * 180 / PI;
    if (az < 0)
        az += 360;
    el = asinf(fmaxf(-1, fminf(1, p[1]))) * 180 / PI + 90;
    ai = (unsigned)(az / 15);
    ei = (unsigned)(el / 15);
    a = az / 15 - ai;
    e = el / 15 - ei;
    memset(v->target, 0, sizeof(v->target));
    for (y = 0; y < 2; ++y)
        for (x = 0; x < 2; ++x)
        {
            const unsigned index = grid(ei + y, ai + x);
            const float weight = (x ? a : 1 - a) * (y ? e : 1 - e);
            for (ear = 0; ear < 2; ++ear)
                for (tap = 0; tap < HRTF_TAPS; ++tap)
                    v->target[ear][tap] += hrtf_table[index].ir[ear][tap] * weight;
        }
    if (fresh)
        memcpy(v->current, v->target, sizeof(v->current));
}
static void convolve(
    struct voice *v, const float *mono, unsigned valid, unsigned frames, float gain, float *out)
{
    unsigned i, ear, tap;
    for (i = 0; i < frames; ++i)
    {
        float sample = mono && i < valid ? mono[i] : 0;
        float blend = (float)(i + 1) / frames;
        v->cursor = v->cursor ? v->cursor - 1 : HRTF_TAPS - 1;
        v->history[v->cursor] = v->history[v->cursor + HRTF_TAPS] = sample * gain;
        for (ear = 0; ear < 2; ++ear)
        {
            float a = 0, b = 0;
#ifdef __SSE2__
            __m128 sum_a = _mm_setzero_ps(), sum_b = _mm_setzero_ps();
            float lanes_a[4], lanes_b[4];
            for (tap = 0; tap + 4 <= HRTF_TAPS; tap += 4)
            {
                __m128 samples = _mm_loadu_ps(v->history + v->cursor + tap);
                sum_a = _mm_add_ps(sum_a, _mm_mul_ps(samples, _mm_loadu_ps(v->current[ear] + tap)));
                sum_b = _mm_add_ps(sum_b, _mm_mul_ps(samples, _mm_loadu_ps(v->target[ear] + tap)));
            }
            _mm_storeu_ps(lanes_a, sum_a);
            _mm_storeu_ps(lanes_b, sum_b);
            a = (lanes_a[0] + lanes_a[1]) + (lanes_a[2] + lanes_a[3]);
            b = (lanes_b[0] + lanes_b[1]) + (lanes_b[2] + lanes_b[3]);
#else
            tap = 0;
#endif
            for (; tap < HRTF_TAPS; ++tap)
            {
                float s = v->history[v->cursor + tap];
                a += s * v->current[ear][tap];
                b += s * v->target[ear][tap];
            }
            out[2 * i + ear] += a + (b - a) * blend;
        }
    }
    memcpy(v->current, v->target, sizeof(v->current));
}
static void conventional(const struct sp_object *o, unsigned frames, float *out)
{
    float gains[8] = { 0 };
    unsigned i, c;
    if (o->bed >= 0)
    {
        gains[bed_channels[o->bed]] = 1;
        if (o->bed == 16)
            gains[4] = gains[5] = 0.70710678f;
    }
    else
    {
        /* Continuous equal-power azimuth panning to the surrounding pair.
         * No distance attenuation: ordinary Windows objects already carry gain. */
        const float angles[] = { -180, -150, -90, -30, 0, 30, 90, 150, 180 };
        const unsigned channels[] = { 5, 4, 6, 0, 2, 1, 7, 5, 4 };
        float az = atan2f(o->position[0], -o->position[2]) * 180 / PI;
        if (az < -150 || az > 150)
        {
            float t = az < 0 ? (az + 210) / 60 : (az - 150) / 60;
            gains[5] = cosf(t * PI / 2);
            gains[4] = sinf(t * PI / 2);
        }
        else
            for (c = 1; c < 7; ++c)
                if (az <= angles[c + 1])
                {
                    float t = (az - angles[c]) / (angles[c + 1] - angles[c]);
                    gains[channels[c]] = cosf(t * PI / 2);
                    gains[channels[c + 1]] = sinf(t * PI / 2);
                    break;
                }
    }
    for (i = 0; i < frames && i < o->frames; ++i)
    {
        float sample = o->samples[i] * o->gain;
        for (c = 0; c < 8; ++c)
            out[8 * i + c] += sample * gains[c];
    }
}
static float emitter_distance(const struct sp_emitter *e, const float *p)
{
    float distance = sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
    float minimum = powf(10, e->min_gain_db / 20), maximum = powf(10, e->max_gain_db / 20);
    float gain;
    if (e->decay == SP_CUSTOM)
        gain = powf(10, e->gain_db / 20);
    else
    {
        if (distance >= e->cutoff_distance)
            return 0;
        gain = distance > 0 ? e->unity_distance / distance : maximum;
    }
    return fmaxf(minimum, fminf(maximum, gain));
}
static float emitter_direction(const struct sp_emitter *e, const float *p)
{
    float distance = sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
    float cosine, pattern = 1;
    if (e->directivity == SP_OMNI || distance < 1e-12f)
        return 1;
    /* Dot the emitter's transformed -Z with the vector toward the listener. */
    cosine = (e->orientation[2] * p[0] + e->orientation[5] * p[1] + e->orientation[8] * p[2]) / distance;
    cosine = fmaxf(-1, fminf(1, cosine));
    if (e->directivity == SP_CARDIOID)
        pattern = powf((1 + cosine) * .5f, e->order);
    else
    {
        float angle = 2 * acosf(cosine);
        if (angle > e->inner_angle)
            pattern
                = angle >= e->outer_angle ? 0 : (e->outer_angle - angle) / (e->outer_angle - e->inner_angle);
    }
    return 1 + e->scaling * (pattern - 1);
}
static void ambience(
    struct sp_renderer *r, float input[4][SP_MAX_FRAMES], unsigned frames, float *raw, float *headphones)
{
    static const unsigned lengths[4][4] = { { 557, 683, 809, 947 }, { 1151, 1327, 1559, 1789 },
        { 2381, 2683, 3251, 3881 }, { 1061, 1429, 1747, 2081 } };
    static const float feedback[4] = { .55f, .68f, .78f, .65f };
    unsigned room, i, tap, channel;
    for (room = 0; room < 4; ++room)
        for (i = 0; i < frames; ++i)
        {
            float left = 0, right = 0;
            for (tap = 0; tap < 4; ++tap)
            {
                unsigned *cursor = &r->rooms[room].cursor[tap];
                float *cell = &r->rooms[room].delay[tap][*cursor], delayed = *cell;
                float value = input[room][i] * .04f + delayed * feedback[room];
                *cell = fabsf(value) < 1e-20f ? 0 : value;
                *cursor = (*cursor + 1) % lengths[room][tap];
                if (tap & 1)
                    right += delayed;
                else
                    left += delayed;
            }
            for (channel = 0; channel < 8; ++channel)
                if (channel != 3)
                    raw[i * 8 + channel] += (left + right) * .26726124f;
            headphones[i * 2] += left;
            headphones[i * 2 + 1] += right;
        }
}
int sp_render(struct sp_renderer *r, const struct sp_object *objects, uint32_t count, uint32_t frames,
    uint64_t now, float *raw, float *headphones)
{
    unsigned i, j;
    float room_input[4][SP_MAX_FRAMES] = { { 0 } };
    if (!r || !raw || !headphones || !frames || frames > SP_MAX_FRAMES)
        return -1;
    memset(raw, 0, sizeof(float) * frames * 8);
    memset(headphones, 0, sizeof(float) * frames * 2);
    if (count > SP_MAX_OBJECTS || (count && !objects))
        goto reject;
    for (i = 0; i < count; ++i)
    {
        const struct sp_object *o = &objects[i];
        if (!o->id || o->frames > frames || (o->frames && !o->samples) || o->bed < -1 || o->bed > 16
            || !isfinite(o->gain) || o->gain < 0 || o->gain > 1 || !sp_emitter_valid(&o->emitter))
            goto reject;
        for (j = 0; j < 3; ++j)
            if (!isfinite(o->position[j]) || fabsf(o->position[j]) > 1e10f)
                goto reject;
        for (j = 0; j < i; ++j)
            if (objects[j].id == o->id)
                goto reject;
    }
    /* Render departing voices into one bounded future-output buffer. A rapid
     * release/recreate cycle cannot exhaust the live-voice pool or retain an
     * application object merely to drain its filter. */
    for (i = 0; i < SP_VOICES; ++i)
    {
        struct voice *v = &r->voices[i];
        float tail[HRTF_TAPS * 2] = { 0 };
        if (!v->occupied)
            continue;
        for (j = 0; j < count; ++j)
            if (objects[j].id == v->id)
                break;
        if (j < count)
            continue;
        if (v->remaining)
        {
            convolve(v, NULL, 0, v->remaining, 0, tail);
            for (j = 0; j < v->remaining; ++j)
            {
                unsigned cursor = (r->tail_cursor + j) % HRTF_TAPS;
                r->tails[cursor * 2] += tail[j * 2];
                r->tails[cursor * 2 + 1] += tail[j * 2 + 1];
            }
        }
        v->occupied = 0;
    }
    listener(r, now, frames);
    for (i = 0; i < SP_VOICES; ++i)
        r->voices[i].seen = 0;
    for (i = 0; i < count; ++i)
    {
        struct sp_object sanitized = objects[i];
        const struct sp_object *o = &sanitized;
        struct voice *v;
        int fresh = 0;
        float position[3], samples[SP_MAX_FRAMES];
        for (j = 0; j < o->frames; ++j)
        {
            float value = o->samples[j];
            /* Leave normal and over-range audio unchanged. This very large
             * bound prevents finite float overflow even during maximum object
             * churn with hundreds of overlapping FIR tails. */
            if (!isfinite(value) || fabsf(value) > 0x1p96f)
            {
                value = isfinite(value) ? copysignf(0x1p96f, value) : 0;
                ++r->stats.sanitized_samples;
            }
            samples[j] = value;
        }
        sanitized.samples = samples;
        for (j = 0; j < SP_VOICES; ++j)
            if (r->voices[j].occupied && r->voices[j].id == o->id)
                break;
        if (j == SP_VOICES)
        {
            for (j = 0; j < SP_VOICES && r->voices[j].occupied; ++j)
            {
            }
            memset(&r->voices[j], 0, sizeof(struct voice));
            r->voices[j].occupied = 1;
            r->voices[j].id = o->id;
            fresh = 1;
        }
        v = &r->voices[j];
        v->seen = 1;
        if (o->emitter.model == SP_HRTF)
        {
            const float *source = o->bed < 0 ? o->position : bed_positions[o->bed];
            float distance = emitter_distance(&o->emitter, source);
            float target = distance * emitter_direction(&o->emitter, source);
            unsigned environment = o->emitter.environment;
            if (fresh)
                v->emitter_gain = target;
            for (j = 0; j < o->frames; ++j)
            {
                if (environment != SP_OUTDOORS)
                    room_input[environment == SP_AVERAGE ? 3 : environment][j]
                        += samples[j] * o->gain * distance;
                samples[j] *= v->emitter_gain + (target - v->emitter_gain) * (float)(j + 1) / frames;
            }
            v->emitter_gain = target;
        }
        conventional(o, frames, raw);
        v->remaining = HRTF_TAPS > frames - o->frames ? HRTF_TAPS - (frames - o->frames) : 0;
        if (o->bed == 3)
        {
            for (j = 0; j < o->frames; ++j)
            {
                float value = o->samples[j] * o->gain * 0.5f;
                headphones[j * 2] += value;
                headphones[j * 2 + 1] += value;
            }
            v->remaining = 0;
        }
        else
        {
            memcpy(position, o->bed < 0 ? o->position : bed_positions[o->bed], sizeof(position));
            rotate_inverse(r->rotation, position);
            coefficients(v, position, fresh);
            convolve(v, o->samples, o->frames, frames, o->gain, headphones);
        }
    }
    for (i = 0; i < frames; ++i)
    {
        unsigned cursor = r->tail_cursor;
        headphones[i * 2] += r->tails[cursor * 2];
        headphones[i * 2 + 1] += r->tails[cursor * 2 + 1];
        r->tails[cursor * 2] = r->tails[cursor * 2 + 1] = 0;
        r->tail_cursor = (cursor + 1) % HRTF_TAPS;
    }
    ambience(r, room_input, frames, raw, headphones);
    /* A bounded headphone-only safety clip; conventional capture is untouched. */
    for (i = 0; i < frames * 2; ++i)
        headphones[i] = fmaxf(-1, fminf(1, headphones[i]));
    r->stats.frames += frames;
    return 0;
reject:
    ++r->stats.rejected_blocks;
    return -1;
}
const struct sp_stats *sp_statistics(const struct sp_renderer *r)
{
    return &r->stats;
}
