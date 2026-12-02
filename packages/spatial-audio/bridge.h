/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPATIAL_BRIDGE_H
#define SPATIAL_BRIDGE_H
#include "alignment.h"

/* Both listening choices use this delay. Capture must branch before the bridge. */
#define SP_BRIDGE_DELAY 2048
struct sp_bridge;
struct sp_bridge *sp_bridge_create(void);
void sp_bridge_destroy(struct sp_bridge *bridge);
/* These two calls belong to a single background worker. */
int sp_bridge_submit(struct sp_bridge *bridge, const struct sp_packet *packet, uint64_t now_ns);
int sp_bridge_service(struct sp_bridge *bridge);
int sp_bridge_pose(struct sp_bridge *bridge, const struct sp_pose *pose);
void sp_bridge_recenter(struct sp_bridge *bridge);
/* Single real-time caller. Missing input channels are silent. No allocation,
 * waits, rendering or alignment searches; buffers may contain any frame count. */
void sp_bridge_process(struct sp_bridge *bridge, const float *const input[SP_CHANNELS],
    float *const output[2], unsigned frames, int enabled);
int sp_bridge_matched(const struct sp_bridge *bridge);
#endif
