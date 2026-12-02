/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPATIAL_EXPORT_H
#define SPATIAL_EXPORT_H
#include "scene.h"
struct sp_export;
/* Create/destroy are control operations. Publish is single-producer, bounded,
 * allocation-free and never connects or waits for the receiver. */
struct sp_export *sp_export_create(const char *path);
void sp_export_destroy(struct sp_export *exporter);
uint64_t sp_export_id(const struct sp_export *exporter);
int sp_export_publish(struct sp_export *exporter, const struct sp_packet *packet);
void sp_export_reset(struct sp_export *exporter, uint64_t next_frame);
struct sp_export_stats
{
    uint64_t connections, dropped, discontinuities;
};
void sp_export_statistics(const struct sp_export *exporter, struct sp_export_stats *stats);
#endif
