/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "tracking.h"
#include <math.h>
#include <string.h>

int sp_pose_from_matrix(const float m[12], uint64_t time_ns, struct sp_pose *pose)
{
    float q[4], norm = 0, trace;
    if (!m || !pose)
        return -1;
    for (unsigned i = 0; i < 12; ++i)
        if (!isfinite(m[i]))
            return -1;
    for (unsigned i = 0; i < 3; ++i)
        for (unsigned j = 0; j < 3; ++j)
        {
            float dot = 0;
            for (unsigned k = 0; k < 3; ++k)
                dot += m[i * 4 + k] * m[j * 4 + k];
            if (fabsf(dot - (i == j ? 1 : 0)) > .01f)
                return -1;
        }
    float determinant = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8])
        + m[2] * (m[4] * m[9] - m[5] * m[8]);
    if (determinant < .99f || determinant > 1.01f)
        return -1;
    trace = m[0] + m[5] + m[10];
    if (trace > 0)
    {
        float scale = 2 * sqrtf(trace + 1);
        q[3] = scale / 4;
        q[0] = (m[9] - m[6]) / scale;
        q[1] = (m[2] - m[8]) / scale;
        q[2] = (m[4] - m[1]) / scale;
    }
    else
    {
        unsigned i = m[0] > m[5] ? 0 : 1;
        if (m[10] > m[i * 4 + i])
            i = 2;
        unsigned j = (i + 1) % 3, k = (i + 2) % 3;
        float scale = 2 * sqrtf(1 + m[i * 4 + i] - m[j * 4 + j] - m[k * 4 + k]);
        q[i] = scale / 4;
        q[j] = (m[i * 4 + j] + m[j * 4 + i]) / scale;
        q[k] = (m[i * 4 + k] + m[k * 4 + i]) / scale;
        q[3] = (m[k * 4 + j] - m[j * 4 + k]) / scale;
    }
    for (unsigned i = 0; i < 4; ++i)
        norm += q[i] * q[i];
    norm = sqrtf(norm);
    if (!isfinite(norm) || norm < .5f)
        return -1;
    for (unsigned i = 0; i < 4; ++i)
        pose->orientation[i] = q[i] / norm;
    pose->time_ns = time_ns;
    pose->valid = 1;
    return 0;
}
