/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <time.h>
#include "renderer.h"

int main(void)
{
    struct amps_voice a = {0}, b = {0}, voices[16] = {0};
    float input[1920] = {0}, left[3840] = {0}, right[3840] = {0}, split[3840] = {0};
    double energy[2] = {0}, start, elapsed;
    unsigned i, n;
    input[0] = 1;
    amps_position(&a, -1, 0, 0);
    amps_position(&b, 1, 0, 0);
    amps_render(&a, input, left, 1920, 1920, 1);
    amps_render(&b, input, right, 1920, 1920, 1);
    for (i = 0; i < 1920; i++) {
        assert(isfinite(left[2*i]) && isfinite(left[2*i+1]));
        energy[0] += left[2*i]*left[2*i];
        energy[1] += left[2*i+1]*left[2*i+1];
    }
    assert(energy[0] > 4*energy[1]);
    memset(&a, 0, sizeof(a));
    amps_position(&a, -1, 0, 0);
    for (n = 0; n < 8; n++) amps_render(&a, input+240*n, split+480*n, 240, 240, 1);
    for (i = 0; i < 3840; i++) assert(fabsf(left[i]-split[i]) < 1e-6f);
    for (i = 2*HRTF_TAPS; i < 3840; i++) assert(left[i] == 0);
    /* End-of-stream rejects future source frames but retains the FIR history. */
    memset(&a, 0, sizeof(a)); memset(split, 0, sizeof(split));
    input[1000] = 1;
    amps_position(&a, -1, 0, 0);
    amps_render(&a, input, split, 1920, 1, 0.5f);
    for (i = 0; i < 3840; i++) assert(fabsf(left[i]*0.5f-split[i]) < 1e-6f);
    input[1000] = 0;
    /* 16 independent moving voices, timed separately from sanitizer runs. */
    start = (double)clock()/CLOCKS_PER_SEC;
    for (n = 0; n < 100; n++) {
        memset(split, 0, sizeof(split));
        for (i = 0; i < 16; i++) {
            amps_position(&voices[i], sinf((n+i)*0.1f), 0, cosf((n+i)*0.1f));
            amps_render(&voices[i], input, split, 480, 480, 0.01f);
        }
    }
    elapsed = (double)clock()/CLOCKS_PER_SEC-start;
    printf("PASS impulse direction, block continuity, finite output, FIR decay, partial end, gain.\n");
    printf("16 moving voices: %.3f ms CPU per 10 ms block (%u taps).\n", elapsed*10, HRTF_TAPS);
    return 0;
}
