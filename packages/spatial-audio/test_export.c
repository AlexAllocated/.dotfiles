/* SPDX-License-Identifier: LGPL-2.1-or-later */
#define _GNU_SOURCE
#include "export.h"
#include "transport.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static struct sp_connection *receive(
    int listener, struct sp_export *exporter, struct sp_packet *packet, struct sp_packet *out)
{
    struct sp_connection *peer = NULL;
    for (unsigned step = 0; step < 2000; ++step)
    {
        if (peer && !sp_connection_alive(peer))
        {
            sp_disconnect(peer);
            peer = NULL;
        }
        if (!peer)
            peer = sp_accept(listener);
        if (!(step % 10))
        {
            assert(sp_export_publish(exporter, packet) >= 0);
            packet->frame += packet->frames;
        }
        if (peer && sp_consume(peer, out) == 1)
            return peer;
        usleep(1000);
    }
    assert(!"export connection or data timed out");
    return NULL;
}
int main(void)
{
    char directory[] = "/tmp/spatial-export-XXXXXX", path[108];
    struct sp_packet *packet = calloc(1, sizeof(*packet)), *out = malloc(sizeof(*out));
    struct sp_connection *peer;
    struct sp_export *exporter;
    struct sp_export_stats stats;
    uint64_t generation, identity, floor;
    int listener;
    alarm(15);
    assert(packet && out && mkdtemp(directory));
    snprintf(path, sizeof(path), "%s/scene", directory);
    /* Creation succeeds before the optional service exists. */
    exporter = sp_export_create(path);
    assert(exporter);
    identity = sp_export_id(exporter);
    packet->generation = identity;
    packet->frames = 480;
    packet->count = 1;
    packet->objects[0]
        = (struct sp_record) { .id = 1, .frames = 480, .bed = -1, .gain = 1, .position = { 0, 0, -1 } };
    for (unsigned i = 0; i < 10; ++i)
    {
        assert(sp_export_publish(exporter, packet) >= 0);
        packet->frame += 480;
    }
    listener = sp_listen(path);
    assert(listener >= 0);
    peer = receive(listener, exporter, packet, out);
    assert(sp_stream_id(peer) == identity);
    generation = sp_generation(peer);
    assert(generation == out->generation);
    sp_disconnect(peer);
    close(listener);
    unlink(path);
    usleep(20000);
    listener = sp_listen(path);
    assert(listener >= 0);
    peer = receive(listener, exporter, packet, out);
    assert(sp_stream_id(peer) == identity && sp_generation(peer) != generation);
    generation = sp_generation(peer);
    floor = packet->frame + 48000;
    sp_export_reset(exporter, floor);
    packet->frame = floor;
    /* Old consumer is explicitly disconnected on reset, even while it drains. */
    for (unsigned i = 0; i < 1000 && sp_connection_alive(peer); ++i)
        usleep(1000);
    assert(!sp_connection_alive(peer));
    sp_disconnect(peer);
    peer = receive(listener, exporter, packet, out);
    assert(sp_generation(peer) != generation && out->frame >= floor);
    /* Simulate a live but stalled receiver. Full queues require fresh state. */
    generation = sp_generation(peer);
    for (unsigned i = 0; i < 30; ++i)
    {
        assert(sp_export_publish(exporter, packet) >= 0);
        packet->frame += 480;
        usleep(10000);
    }
    assert(!sp_connection_alive(peer));
    sp_disconnect(peer);
    peer = receive(listener, exporter, packet, out);
    assert(sp_generation(peer) != generation && sp_stream_id(peer) == identity);
    sp_export_statistics(exporter, &stats);
    assert(stats.connections >= 4 && stats.dropped > 0);
    sp_disconnect(peer);
    sp_export_destroy(exporter);
    close(listener);
    unlink(path);
    rmdir(directory);
    free(packet);
    free(out);
    puts("PASS: absent service, same-stream restart, fresh generations, reset floor and stalled receiver "
         "recovery");
}
