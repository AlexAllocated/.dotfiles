/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPATIAL_TRACKING_H
#define SPATIAL_TRACKING_H
#include "spatial.h"
#ifdef __cplusplus
extern "C"
{
#endif
    struct sp_tracker;
    enum sp_tracking_state
    {
        SP_TRACKING_UNAVAILABLE,
        SP_TRACKING_LOST,
        SP_TRACKING_ACTIVE
    };
    /* Control/render worker threads only; these functions must not run in a device
     * callback. Background OpenVR does not launch or replace the user's VR app. */
    struct sp_tracker *sp_tracker_start(void);
    void sp_tracker_stop(struct sp_tracker *tracker);
    enum sp_tracking_state sp_tracker_snapshot(struct sp_tracker *tracker, struct sp_pose *pose);
    /* Row-major rigid 3x4 matrix, using OpenVR's right/up/back coordinate system. */
    int sp_pose_from_matrix(const float matrix[12], uint64_t time_ns, struct sp_pose *pose);
#ifdef __cplusplus
}
#endif
#endif
