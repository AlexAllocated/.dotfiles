/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "export.h"
#include "transport.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <time.h>

struct sp_export
{
    uint64_t id;
    char *path;
    pthread_t worker;
    struct sp_ring queue;
    struct sp_packet packet;
    _Atomic int stop;
    _Atomic uint64_t reset, floor, connections, dropped, discontinuities;
};
static void delay(unsigned milliseconds)
{
    struct timespec interval = { .tv_sec = milliseconds / 1000, .tv_nsec = (milliseconds % 1000) * 1000000 };
    nanosleep(&interval, NULL);
}
static void discard(struct sp_export *e)
{
    atomic_store_explicit(
        &e->queue.read, atomic_load_explicit(&e->queue.written, memory_order_acquire), memory_order_release);
}
static void *export_worker(void *argument)
{
    struct sp_export *e = argument;
    struct sp_connection *connection = NULL;
    struct sp_packet *packet = &e->packet;
    uint64_t reset = 0, expected = 0;
    int have_frame = 0;
    while (!atomic_load(&e->stop))
    {
        uint64_t requested = atomic_load(&e->reset);
        int result;
        if (requested != reset || (connection && !sp_connection_alive(connection)))
        {
            sp_disconnect(connection);
            connection = NULL;
            reset = requested;
            discard(e);
        }
        if (!connection)
        {
            connection = sp_connect_stream(e->path, e->id);
            discard(e);
            have_frame = 0;
            if (!connection)
            {
                delay(100);
                continue;
            }
            atomic_fetch_add(&e->connections, 1);
        }
        result = sp_ring_pop(&e->queue, packet);
        if (!result)
        {
            delay(1);
            continue;
        }
        if (result < 0 || packet->frame < atomic_load(&e->floor))
        {
            atomic_fetch_add(&e->dropped, 1);
            continue;
        }
        if (have_frame && packet->frame != expected)
        {
            atomic_fetch_add(&e->discontinuities, 1);
            sp_disconnect(connection);
            connection = NULL;
            continue;
        }
        expected = packet->frame + packet->frames;
        have_frame = 1;
        packet->generation = sp_generation(connection);
        if (sp_publish(connection, packet) != 1)
        {
            /* A receiver that stops draining must not replay delayed scene
             * state after recovery. The next attempt gets a fresh memory/epoch. */
            atomic_fetch_add(&e->dropped, 1);
            sp_disconnect(connection);
            connection = NULL;
            delay(100);
        }
    }
    sp_disconnect(connection);
    return NULL;
}
struct sp_export *sp_export_create(const char *path)
{
    struct sp_export *e;
    if (!path || !*path || strlen(path) >= 108)
        return NULL;
    if (!(e = calloc(1, sizeof(*e))))
        return NULL;
    e->path = strdup(path);
    atomic_init(&e->stop, 0);
    atomic_init(&e->reset, 0);
    atomic_init(&e->floor, 0);
    atomic_init(&e->connections, 0);
    atomic_init(&e->dropped, 0);
    atomic_init(&e->discontinuities, 0);
    if (!e->path || getrandom(&e->id, sizeof(e->id), 0) != sizeof(e->id) || !e->id
        || sp_ring_init(&e->queue, e->id) || pthread_create(&e->worker, NULL, export_worker, e))
    {
        free(e->path);
        free(e);
        return NULL;
    }
    return e;
}
void sp_export_destroy(struct sp_export *e)
{
    if (!e)
        return;
    atomic_store(&e->stop, 1);
    pthread_join(e->worker, NULL);
    free(e->path);
    free(e);
}
uint64_t sp_export_id(const struct sp_export *e)
{
    return e->id;
}
int sp_export_publish(struct sp_export *e, const struct sp_packet *p)
{
    int result = sp_ring_push(&e->queue, p);
    if (!result)
    {
        atomic_fetch_add(&e->dropped, 1);
        atomic_fetch_add(&e->reset, 1);
    }
    return result;
}
void sp_export_reset(struct sp_export *e, uint64_t frame)
{
    atomic_store(&e->floor, frame);
    atomic_fetch_add(&e->reset, 1);
}
void sp_export_statistics(const struct sp_export *e, struct sp_export_stats *out)
{
    out->connections = atomic_load(&e->connections);
    out->dropped = atomic_load(&e->dropped);
    out->discontinuities = atomic_load(&e->discontinuities);
}
