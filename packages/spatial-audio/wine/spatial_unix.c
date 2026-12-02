/* SPDX-License-Identifier: LGPL-2.1-or-later */
#if 0
#pragma makedep unix
#endif
#include "config.h"
#include <stdint.h>
#include <stdlib.h>
#include "windef.h"
#include "winternl.h"
#include "wine/unixlib.h"
#include "spatial_unix.h"
#ifdef __linux__
#include "export.h"
#endif

static NTSTATUS scene_open(void *args)
{
    struct spatial_open_params *params = args;
#ifdef __linux__
    const char *path = getenv("WINE_SPATIAL_SOCKET");
    struct sp_export *exporter;
#endif
    params->handle = params->generation = 0;
#ifdef __linux__
    if (path && (exporter = sp_export_create(path)))
    {
        params->handle = (uintptr_t)exporter;
        params->generation = sp_export_id(exporter);
    }
#endif
    return 0;
}
static NTSTATUS scene_publish(void *args)
{
    struct spatial_publish_params *params = args;
    params->result = -1;
#ifdef __linux__
    if (params->handle)
        params->result
            = sp_export_publish((void *)(uintptr_t)params->handle, (const void *)(uintptr_t)params->packet);
#endif
    return 0;
}
static NTSTATUS scene_close(void *args)
{
#ifdef __linux__
    struct spatial_close_params *params = args;
    sp_export_destroy((void *)(uintptr_t)params->handle);
#endif
    return 0;
}
static NTSTATUS scene_reset(void *args)
{
#ifdef __linux__
    struct spatial_reset_params *params = args;
    sp_export_reset((void *)(uintptr_t)params->handle, params->next_frame);
#endif
    return 0;
}
const unixlib_entry_t __wine_unix_call_funcs[] = { scene_open, scene_publish, scene_close, scene_reset };
#ifdef _WIN64
const unixlib_entry_t __wine_unix_call_wow64_funcs[]
    = { scene_open, scene_publish, scene_close, scene_reset };
#endif
