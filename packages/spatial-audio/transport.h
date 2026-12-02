/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPATIAL_TRANSPORT_H
#define SPATIAL_TRANSPORT_H
#include "spatial.h"
#include <stdatomic.h>

#include "scene.h"

struct sp_ring
{
    uint32_t magic, version, bytes, sample_rate;
    uint64_t generation;
    _Atomic uint64_t written, read, rejected;
    struct sp_packet packets[SP_RING_CAPACITY];
};
struct sp_connection;
/* Connection setup/teardown only on a control thread. Paths must be in an
 * existing private directory owned by this uid. No directory is created here. */
int sp_listen(const char *path);
struct sp_connection *sp_accept(int listener);
struct sp_connection *sp_connect(const char *path);
/* Stable stream identity, fresh generation and memory on every negotiation. */
struct sp_connection *sp_connect_stream(const char *path, uint64_t stream_id);
uint64_t sp_stream_id(const struct sp_connection *connection);
void sp_disconnect(struct sp_connection *connection);
uint64_t sp_generation(const struct sp_connection *connection);
int sp_peer_pid(const struct sp_connection *connection);
int sp_connection_alive(const struct sp_connection *connection);
int sp_publish(struct sp_connection *connection, const struct sp_packet *packet);
int sp_consume(struct sp_connection *connection, struct sp_packet *packet);

/* Single producer / single consumer, bounded and nonblocking. Return 1 for a
 * transfer, 0 for full/empty, -1 for a malformed record or corrupted cursor.
 * A full queue leaves existing audio intact. Generation mismatch is rejected. */
int sp_ring_init(struct sp_ring *ring, uint64_t generation);
int sp_ring_push(struct sp_ring *ring, const struct sp_packet *packet);
int sp_ring_pop(struct sp_ring *ring, struct sp_packet *packet);
int sp_packet_valid(const struct sp_packet *packet, uint64_t generation);
#endif
