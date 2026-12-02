/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPATIAL_ALIGNMENT_H
#define SPATIAL_ALIGNMENT_H
#include "scene.h"

struct sp_alignment;
enum sp_alignment_result
{
    SP_ALIGNMENT_WAITING,
    SP_ALIGNMENT_MATCHED,
    SP_ALIGNMENT_AMBIGUOUS,
    SP_ALIGNMENT_MISMATCH,
};
/* Background worker only. A match certifies that conventional PCM corresponds
 * to the returned headphone frames; unrelated or ambiguous audio stays dry. */
struct sp_alignment *sp_alignment_create(void);
void sp_alignment_destroy(struct sp_alignment *alignment);
void sp_alignment_reset(struct sp_alignment *alignment);
int sp_alignment_pose(struct sp_alignment *alignment, const struct sp_pose *pose);
void sp_alignment_recenter(struct sp_alignment *alignment);
int sp_alignment_submit(struct sp_alignment *alignment, const struct sp_packet *packet, uint64_t now_ns);
enum sp_alignment_result sp_alignment_render(
    struct sp_alignment *alignment, const float *conventional, unsigned frames, float *headphones);
uint64_t sp_alignment_frame(const struct sp_alignment *alignment);
#endif
