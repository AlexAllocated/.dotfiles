/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "tracking.h"
#include <chrono>
#include <cstdio>
#include <thread>
int main()
{
    sp_tracker *tracker = sp_tracker_start();
    if (!tracker)
        return 1;
    for (unsigned i = 0; i < 20; ++i)
    {
        sp_pose pose {};
        auto state = sp_tracker_snapshot(tracker, &pose);
        printf("{\"tracking\":%d,\"timestamp_ns\":%llu,\"orientation\":[%g,%g,%g,%g],\"alvr_latency_ms\":"
               "null}\n",
            state, (unsigned long long)pose.time_ns, pose.orientation[0], pose.orientation[1],
            pose.orientation[2], pose.orientation[3]);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    sp_tracker_stop(tracker);
    return 0;
}
