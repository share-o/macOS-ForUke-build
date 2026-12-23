/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include <stdint.h>

static inline bool ukeBacklightInitialReady(int32_t first, int32_t second) {
    return first >= 0 && first <= 2047 && second >= 0 && second <= 2047;
}
static inline uint32_t ukeBacklightLevelForNits(int32_t fixed) {
    // Zero or negative nits turns the LCD backlight completely off (sleep / display blanking).
    if (fixed <= 0) return 0;
    // Map active CoreBrightness nits [2..500] (16.16 fixed-point) to ~15%..90% of hardware [0..2047]
    // (307..1842): dimly lit at minimum slider, gentle low/mid slope, wider step increments near top.
    const int64_t minNits = 2ll << 16;
    const int64_t maxNits = 500ll << 16;
    int64_t f = fixed;
    if (f < minNits) f = minNits;
    if (f > maxNits) f = maxNits;
    const uint64_t t = (uint64_t)((f - minNits) * 1000ll) / (uint64_t)(maxNits - minNits);
    constexpr uint32_t kMinLevel = 307u, kPivotLevel = 920u, kMaxLevel = 1842u;
    constexpr uint64_t kPivotT = 280ull; // ~140 nits (slider mid-point)
    uint32_t level;
    if (t <= kPivotT) {
        level = kMinLevel + (uint32_t)((t * (kPivotLevel - kMinLevel) + kPivotT / 2) / kPivotT);
    } else {
        const uint64_t span = 1000ull - kPivotT;
        level = kPivotLevel + (uint32_t)(((t - kPivotT) * (kMaxLevel - kPivotLevel) + span / 2) / span);
        level = ((level + 6u) / 12u) * 12u;
    }
    return level < kMinLevel ? kMinLevel : level > kMaxLevel ? kMaxLevel : level;
}

static inline bool ukeBacklightWakeReady(bool counted, uint32_t flips, uint32_t latches, uint64_t elapsedMs) {
    return counted ? flips >= 2 || latches >= 2 || elapsedMs >= 1500 : elapsedMs >= 600;
}
