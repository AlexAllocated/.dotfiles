/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "recording.h"
#include <inttypes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define INSPECT_STREAMS 16
struct previous_object
{
    uint64_t id;
    int32_t bed;
    float position[3];
};
struct summary
{
    uint64_t id, generation, next_frame, epochs, gaps, updates;
    uint64_t nonzero_dynamic_samples, nonzero_static_samples, moving_dynamic_updates;
    uint64_t moving_dynamic_pcm_updates;
    unsigned dynamic_peak, static_beds, previous_count;
    struct previous_object previous[SP_MAX_OBJECTS];
};

int sp_inspect_recording(FILE *file, FILE *output)
{
    struct summary *streams = calloc(INSPECT_STREAMS, sizeof(*streams));
    struct sp_packet *packet = malloc(sizeof(*packet));
    uint64_t stamp, identity, previous_stamp = 0;
    unsigned count = 0;
    int read, result = -1;
    if (!streams || !packet || sp_read_header(file))
        goto done;
    while ((read = sp_read_packet(file, &stamp, &identity, packet)) == 1)
    {
        unsigned slot, dynamic = 0;
        if (stamp < previous_stamp)
            goto done;
        previous_stamp = stamp;
        for (slot = 0; slot < count && streams[slot].id != identity; ++slot)
        {
        }
        if (slot == INSPECT_STREAMS)
            goto done;
        if (slot == count)
        {
            streams[slot].id = identity;
            ++count;
        }
        struct summary *s = &streams[slot];
        if (s->generation != packet->generation)
        {
            s->generation = packet->generation;
            s->previous_count = 0;
            ++s->epochs;
        }
        else if (s->next_frame != packet->frame)
        {
            ++s->gaps;
            s->previous_count = 0;
        }
        s->next_frame = packet->frame + packet->frames;
        ++s->updates;
        for (unsigned i = 0; i < packet->count; ++i)
        {
            const struct sp_record *object = &packet->objects[i];
            uint64_t nonzero = 0;
            for (unsigned frame = 0; frame < object->frames; ++frame)
                if (isfinite(object->samples[frame]) && object->samples[frame] != 0)
                    ++nonzero;
            if (object->bed >= 0)
            {
                s->static_beds |= 1u << object->bed;
                s->nonzero_static_samples += nonzero;
                continue;
            }
            ++dynamic;
            s->nonzero_dynamic_samples += nonzero;
            for (unsigned j = 0; j < s->previous_count; ++j)
                if (s->previous[j].id == object->id && s->previous[j].bed == -1)
                {
                    for (unsigned axis = 0; axis < 3; ++axis)
                        if (fabsf(s->previous[j].position[axis] - object->position[axis]) > 1e-6f)
                        {
                            ++s->moving_dynamic_updates;
                            if (nonzero)
                                ++s->moving_dynamic_pcm_updates;
                            break;
                        }
                    break;
                }
        }
        if (dynamic > s->dynamic_peak)
            s->dynamic_peak = dynamic;
        s->previous_count = packet->count;
        for (unsigned i = 0; i < packet->count; ++i)
        {
            s->previous[i].id = packet->objects[i].id;
            s->previous[i].bed = packet->objects[i].bed;
            memcpy(s->previous[i].position, packet->objects[i].position, sizeof(s->previous[i].position));
        }
    }
    if (read < 0)
        goto done;
    fprintf(output, "{\"streams\":[");
    for (unsigned i = 0; i < count; ++i)
    {
        struct summary *s = &streams[i];
        fprintf(output,
            "%s{\"identity\":\"%016" PRIx64 "\",\"updates\":%" PRIu64 ",\"generations\":%" PRIu64
            ",\"frame_gaps\":%" PRIu64
            ",\"dynamic_peak\":%u,\"static_bed_mask\":%u,\"moving_dynamic_updates\":%" PRIu64
            ",\"moving_dynamic_pcm_updates\":%" PRIu64 ",\"nonzero_dynamic_samples\":%" PRIu64
            ",\"nonzero_static_samples\":%" PRIu64 "}",
            i ? "," : "", s->id, s->updates, s->epochs, s->gaps, s->dynamic_peak, s->static_beds,
            s->moving_dynamic_updates, s->moving_dynamic_pcm_updates, s->nonzero_dynamic_samples,
            s->nonzero_static_samples);
    }
    fprintf(output, "]}\n");
    result = ferror(output) ? -1 : 0;
done:
    free(packet);
    free(streams);
    return result;
}
