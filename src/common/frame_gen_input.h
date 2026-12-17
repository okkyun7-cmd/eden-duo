// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <atomic>

#include "common/common_types.h"

namespace Common {

namespace detail {
inline std::atomic<f32> g_primary_rstick_p1{0.0f};
inline std::atomic<f32> g_primary_rstick_hh{0.0f};
} // namespace detail

inline void SetPrimaryRightStickMagnitude(bool is_handheld, f32 magnitude) noexcept {
    const f32 clamped = std::clamp(magnitude, 0.0f, 1.0f);
    if (is_handheld) {
        detail::g_primary_rstick_hh.store(clamped, std::memory_order_relaxed);
    } else {
        detail::g_primary_rstick_p1.store(clamped, std::memory_order_relaxed);
    }
}

[[nodiscard]] inline f32 GetPrimaryRightStickMagnitude() noexcept {
    const f32 p1 = detail::g_primary_rstick_p1.load(std::memory_order_relaxed);
    const f32 hh = detail::g_primary_rstick_hh.load(std::memory_order_relaxed);
    return std::max(p1, hh);
}

} // namespace Common
