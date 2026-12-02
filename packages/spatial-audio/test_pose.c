/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "tracking.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
int main(void)
{
    struct sp_pose pose;
    float m[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
    assert(!sp_pose_from_matrix(m, 123, &pose));
    assert(pose.valid && pose.time_ns == 123 && pose.orientation[3] == 1);
    m[0] = m[10] = 0;
    m[2] = 1;
    m[8] = -1;
    assert(!sp_pose_from_matrix(m, 124, &pose));
    assert(fabsf(pose.orientation[1] - .70710678f) < .00001f);
    assert(fabsf(pose.orientation[3] - .70710678f) < .00001f);
    for (unsigned axis = 0; axis < 3; ++axis)
    {
        for (unsigned i = 0; i < 12; ++i)
            m[i] = 0;
        for (unsigned i = 0; i < 3; ++i)
            m[i * 4 + i] = i == axis ? 1 : -1;
        assert(!sp_pose_from_matrix(m, 125, &pose));
        assert(fabsf(pose.orientation[axis]) == 1 && pose.orientation[3] == 0);
    }
    m[0] = NAN;
    assert(sp_pose_from_matrix(m, 126, &pose) == -1);
    m[0] = m[5] = m[10] = -1;
    assert(sp_pose_from_matrix(m, 126, &pose) == -1);
    m[0] = 2;
    assert(sp_pose_from_matrix(m, 126, &pose) == -1);
    puts("PASS: rigid-pose validation and quaternion conversion including 180-degree rotations");
    return 0;
}
