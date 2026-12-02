/* SPDX-License-Identifier: LGPL-2.1-or-later */
#define _POSIX_C_SOURCE 200809L
#include "transport.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int main(int argc, char **argv)
{
    int reference = argc == 4 && !strcmp(argv[3], "--reference");
    if (argc != 3 && !reference)
    {
        fprintf(stderr, "Usage: send-scene socket left|right [--reference]\n");
        return 2;
    }
    struct sp_connection *connection = sp_connect(argv[1]);
    if (!connection)
    {
        perror("connect scene");
        return 1;
    }
    struct sp_packet *packet = calloc(1, sizeof(*packet));
    if (!packet)
    {
        sp_disconnect(connection);
        return 1;
    }
    packet->generation = sp_generation(connection);
    packet->frames = 480;
    packet->count = 1;
    packet->objects[0] = (struct sp_record) {
        .id = 1, .frames = 480, .bed = -1, .gain = 1, .position = { argv[2][0] == 'l' ? -1 : 1, 0, 0 }
    };
    struct timespec deadline;
    struct sp_renderer *renderer = reference ? sp_create(48000) : NULL;
    unsigned random = 17;
    float raw[480 * SP_CHANNELS], ears[480 * 2];
    if (reference && !renderer)
        return 1;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_sec += 2;
    for (unsigned block = 0; block < (reference ? 2000u : 500u); ++block)
    {
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, NULL);
        packet->frame = block * 480;
        for (unsigned i = 0; i < 480; ++i)
        {
            random = random * 1664525 + 1013904223;
            packet->objects[0].samples[i] = reference ? ((float)(random >> 8) / 16777216 - .5f) * .03f
                                                      : .03f * sinf((packet->frame + i) * .057595865f);
        }
        int published = sp_publish(connection, packet);
        /* The conventional test source needs an initial device buffer. This
         * is a non-real-time test producer; wait for scene slots during that
         * prefill instead of overflowing the bounded transport. */
        for (unsigned retry = 0; reference && !published && retry < 1000; ++retry)
        {
            struct timespec pause = { .tv_nsec = 100000 };
            nanosleep(&pause, NULL);
            published = sp_publish(connection, packet);
        }
        if (published != 1)
        {
            fprintf(stderr, "Scene queue overrun\n");
            free(packet);
            sp_disconnect(connection);
            return 1;
        }
        if (reference)
        {
            struct sp_object object
                = { .id = 1, .samples = packet->objects[0].samples, .frames = 480, .bed = -1, .gain = 1 };
            memcpy(object.position, packet->objects[0].position, sizeof(object.position));
            if (sp_render(renderer, &object, 1, 480, 0, raw, ears) || fwrite(raw, sizeof(raw), 1, stdout) != 1
                || fflush(stdout))
                return 1;
        }
        if (!reference || block >= 9)
            deadline.tv_nsec += 10000000;
        if (deadline.tv_nsec >= 1000000000)
        {
            deadline.tv_nsec -= 1000000000;
            ++deadline.tv_sec;
        }
    }
    free(packet);
    sp_destroy(renderer);
    sp_disconnect(connection);
    return 0;
}
