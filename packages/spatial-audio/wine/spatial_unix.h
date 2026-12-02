/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPATIAL_UNIX_H
#define SPATIAL_UNIX_H
#include <stdint.h>
#include "scene.h"
/* Fixed-width addresses and handles have the same layout in PE32 and PE64. */
struct spatial_open_params
{
    uint64_t handle, generation;
};
struct spatial_publish_params
{
    uint64_t handle, packet;
    int32_t result;
    uint32_t reserved;
};
struct spatial_close_params
{
    uint64_t handle;
};
struct spatial_reset_params
{
    uint64_t handle, next_frame;
};
enum spatial_unix_call
{
    spatial_open,
    spatial_publish,
    spatial_close,
    spatial_reset
};
#endif
