/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "tracking.h"
#include <openvr.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <new>
#include <thread>

struct sp_tracker
{
    std::atomic<bool> stop { false };
    std::mutex mutex;
    std::condition_variable wake;
    std::thread thread;
    sp_pose pose {};
    sp_tracking_state state = SP_TRACKING_UNAVAILABLE;
};
static std::atomic<bool> claimed { false }; // OpenVR initialization is process-global.
static void track(sp_tracker *tracker)
{
    vr::IVRSystem *system = nullptr;
    while (!tracker->stop.load())
    {
        if (!system)
        {
            vr::EVRInitError error;
            system = vr::VR_Init(&error, vr::VRApplication_Background);
        }
        sp_pose pose {};
        sp_tracking_state state = SP_TRACKING_UNAVAILABLE;
        if (system)
        {
            vr::TrackedDevicePose_t head {};
            system->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseStanding, 0, &head, 1);
            state = SP_TRACKING_LOST;
            auto now = std::chrono::steady_clock::now().time_since_epoch();
            if (head.bDeviceIsConnected && head.bPoseIsValid
                && head.eTrackingResult == vr::TrackingResult_Running_OK
                && !sp_pose_from_matrix(&head.mDeviceToAbsoluteTracking.m[0][0],
                    std::chrono::duration_cast<std::chrono::nanoseconds>(now).count(), &pose))
                state = SP_TRACKING_ACTIVE;
            vr::VREvent_t event {};
            while (system->PollNextEvent(&event, sizeof(event)))
                if (event.eventType == vr::VREvent_Quit)
                {
                    vr::VR_Shutdown();
                    system = nullptr;
                    state = SP_TRACKING_UNAVAILABLE;
                    break;
                }
        }
        std::unique_lock<std::mutex> lock(tracker->mutex);
        tracker->state = state;
        if (state == SP_TRACKING_ACTIVE)
            tracker->pose = pose;
        else
            tracker->pose.valid = 0;
        tracker->wake.wait_for(lock, system ? std::chrono::milliseconds(8) : std::chrono::milliseconds(1000),
            [&] { return tracker->stop.load(); });
    }
    if (system)
        vr::VR_Shutdown();
}
extern "C" sp_tracker *sp_tracker_start(void)
{
    bool expected = false;
    if (!claimed.compare_exchange_strong(expected, true))
        return nullptr;
    auto *tracker = new (std::nothrow) sp_tracker;
    if (!tracker)
    {
        claimed = false;
        return nullptr;
    }
    try
    {
        tracker->thread = std::thread(track, tracker);
    }
    catch (...)
    {
        delete tracker;
        claimed = false;
        return nullptr;
    }
    return tracker;
}
extern "C" void sp_tracker_stop(sp_tracker *tracker)
{
    if (!tracker)
        return;
    tracker->stop = true;
    tracker->wake.notify_one();
    tracker->thread.join();
    delete tracker;
    claimed = false;
}
extern "C" sp_tracking_state sp_tracker_snapshot(sp_tracker *tracker, sp_pose *pose)
{
    if (!tracker || !pose)
        return SP_TRACKING_UNAVAILABLE;
    std::lock_guard<std::mutex> lock(tracker->mutex);
    *pose = tracker->pose;
    return tracker->state;
}
