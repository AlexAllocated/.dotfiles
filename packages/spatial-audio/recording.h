/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPATIAL_RECORDING_H
#define SPATIAL_RECORDING_H
#include "scene.h"
#include <stdio.h>
/* Diagnostic scene files retain mono PCM, positions, intrinsic HRTF controls,
 * stream identity, generation and absolute audio frames. These functions do
 * file I/O and belong exclusively on control/recording threads. */
int sp_record_header(FILE *file);
int sp_read_header(FILE *file);
int sp_record_packet(FILE *file, uint64_t time_ns, uint64_t stream_id, const struct sp_packet *packet);
/* 1 = packet, 0 = clean EOF, -1 = malformed/truncated/I/O failure. */
int sp_read_packet(FILE *file, uint64_t *time_ns, uint64_t *stream_id, struct sp_packet *packet);
/* Validate the entire file before reporting submitted PCM/object evidence.
 * At most sixteen distinct stream identities per recording are supported. */
int sp_inspect_recording(FILE *file, FILE *output);
#endif
