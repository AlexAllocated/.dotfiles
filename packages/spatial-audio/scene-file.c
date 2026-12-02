/* SPDX-License-Identifier: LGPL-2.1-or-later */
#define _POSIX_C_SOURCE 200809L
#include "recording.h"
#include "transport.h"
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define STREAMS 16
static volatile sig_atomic_t stopped;
static void stop(int value)
{
    (void)value;
    stopped = 1;
}
static uint64_t now(void)
{
    struct timespec value;
    clock_gettime(CLOCK_MONOTONIC, &value);
    return (uint64_t)value.tv_sec * 1000000000 + value.tv_nsec;
}
static void pause_ns(uint64_t interval)
{
    struct timespec value = { .tv_sec = interval / 1000000000, .tv_nsec = interval % 1000000000 };
    nanosleep(&value, NULL);
}
static int capture(const char *socket, FILE *file, unsigned seconds)
{
    struct sp_connection *peers[STREAMS] = { 0 };
    struct sp_packet *packet = malloc(sizeof(*packet));
    uint64_t origin = now();
    int listener = sp_listen(socket), result = 0;
    if (listener < 0 || !packet || sp_record_header(file))
    {
        result = 1;
        goto done;
    }
    while (!stopped && now() - origin < (uint64_t)seconds * 1000000000)
    {
        struct sp_connection *peer = sp_accept(listener);
        if (peer)
        {
            unsigned slot;
            for (slot = 0; slot < STREAMS && peers[slot]; ++slot)
            {
            }
            if (slot == STREAMS)
                sp_disconnect(peer);
            else
                peers[slot] = peer;
        }
        for (unsigned slot = 0; slot < STREAMS; ++slot)
        {
            if (!peers[slot])
                continue;
            for (unsigned block = 0; block < SP_RING_CAPACITY; ++block)
            {
                int available = sp_consume(peers[slot], packet);
                if (available < 0)
                {
                    result = 1;
                    goto done;
                }
                if (!available)
                    break;
                if (sp_record_packet(file, now() - origin, sp_stream_id(peers[slot]), packet))
                {
                    result = 1;
                    goto done;
                }
            }
            if (!sp_connection_alive(peers[slot]))
            {
                sp_disconnect(peers[slot]);
                peers[slot] = NULL;
            }
        }
        pause_ns(1000000);
    }
done:
    for (unsigned i = 0; i < STREAMS; ++i)
        sp_disconnect(peers[i]);
    if (listener >= 0)
    {
        close(listener);
        unlink(socket);
    }
    free(packet);
    return result;
}
static int replay(const char *socket, FILE *file)
{
    struct
    {
        uint64_t stream, generation, next_frame;
        struct sp_connection *peer;
    } peers[STREAMS] = { 0 };
    struct sp_packet *packet = malloc(sizeof(*packet));
    uint64_t stamp, stream, origin = 0, first = 0, previous = 0;
    int read, result = 1;
    if (!packet || sp_read_header(file))
        goto done;
    while (!stopped && (read = sp_read_packet(file, &stamp, &stream, packet)) == 1)
    {
        unsigned slot;
        if (origin && stamp < previous)
            goto done;
        previous = stamp;
        for (slot = 0; slot < STREAMS && peers[slot].stream && peers[slot].stream != stream; ++slot)
        {
        }
        if (slot == STREAMS)
            goto done;
        if (peers[slot].generation != packet->generation)
        {
            sp_disconnect(peers[slot].peer);
            peers[slot].peer = sp_connect_stream(socket, stream);
            if (!peers[slot].peer)
                goto done;
            peers[slot].stream = stream;
            peers[slot].generation = packet->generation;
        }
        else if (packet->frame != peers[slot].next_frame)
            goto done;
        peers[slot].next_frame = packet->frame + packet->frames;
        if (!origin)
        {
            origin = now();
            first = stamp;
        }
        if (UINT64_MAX - origin < stamp - first)
            goto done;
        uint64_t target = origin + stamp - first;
        while (!stopped)
        {
            uint64_t current = now();
            if (current >= target)
                break;
            pause_ns(target - current < 1000000 ? target - current : 1000000);
        }
        if (stopped)
            break;
        if (now() - target > 250000000)
            goto done;
        packet->generation = sp_generation(peers[slot].peer);
        if (sp_publish(peers[slot].peer, packet) != 1)
            goto done;
    }
    if (!stopped && read < 0)
        goto done;
    pause_ns(100000000); /* Allow the final queued block and short FIR tail to drain. */
    result = 0;
done:
    for (unsigned i = 0; i < STREAMS; ++i)
        sp_disconnect(peers[i].peer);
    free(packet);
    return result;
}
int main(int argc, char **argv)
{
    FILE *file;
    int record, result;
    unsigned seconds = 0;
    if (argc == 3 && !strcmp(argv[1], "inspect"))
    {
        if (!(file = fopen(argv[2], "rb")))
        {
            perror(argv[2]);
            return 1;
        }
        result = sp_inspect_recording(file, stdout);
        fclose(file);
        if (result)
            fprintf(stderr, "Malformed scene file or more than sixteen distinct streams\n");
        return result ? 1 : 0;
    }
    if (argc < 4 || (strcmp(argv[1], "capture") && strcmp(argv[1], "replay")))
        goto usage;
    record = !strcmp(argv[1], "capture");
    if (record)
    {
        char *end;
        unsigned long parsed;
        if (argc != 5)
            goto usage;
        errno = 0;
        parsed = strtoul(argv[4], &end, 10);
        if (errno || *end || !parsed || parsed > 86400)
            goto usage;
        seconds = parsed;
    }
    else if (argc != 4)
        goto usage;
    file = fopen(argv[3], record ? "wbx" : "rb");
    if (!file)
    {
        perror(argv[3]);
        return 1;
    }
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    result = record ? capture(argv[2], file, seconds) : replay(argv[2], file);
    if (fclose(file))
        result = 1;
    if (result)
        fprintf(stderr,
            "Scene file operation failed: malformed data, unavailable peer or missed replay deadline\n");
    return result;
usage:
    fprintf(stderr, "Usage: spatial-scene capture SOCKET FILE SECONDS | replay SOCKET FILE | inspect FILE\n");
    return 2;
}
