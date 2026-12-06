#include "s1_runtime.h"
#ifndef THREAD_LOCAL
#define THREAD_LOCAL _Thread_local
#endif
#include "softfloat.h"

int s1_fp_sqrt64(SeCpu *c, uint64_t a, uint64_t *out) {
    static const uint_fast8_t rounds[] = {
        softfloat_round_near_even,
        softfloat_round_min,
        softfloat_round_max,
        softfloat_round_minMag,
    };
    softfloat_roundingMode = rounds[(c->mxcsr >> 13) & 3];
    softfloat_exceptionFlags = 0;
    softfloat_detectTininess = softfloat_tininess_afterRounding;
    float64_t res = f64_sqrt((float64_t){a});
    uint32_t exc = 0;
    if (softfloat_exceptionFlags & softfloat_flag_invalid) exc |= 1u;
    if (softfloat_exceptionFlags & softfloat_flag_infinite) exc |= 4u;
    if (softfloat_exceptionFlags & softfloat_flag_overflow) exc |= 8u;
    if (softfloat_exceptionFlags & softfloat_flag_underflow) exc |= 16u;
    if (softfloat_exceptionFlags & softfloat_flag_inexact) exc |= 32u;
    c->mxcsr |= exc;
    uint32_t unmasked = (~(c->mxcsr >> 7)) & 0x3fu;
    if (exc & unmasked) {
        c->error = SE_TRAP;
        return SE_TRAP;
    }
    *out = res.v;
    return SE_OK;
}
