#pragma once

#include "reactive/ReactiveTattooProfile.h"

namespace stui::reactive {

[[nodiscard]] ReactiveTattooProfile sanitizeReactiveProfile(
    ReactiveTattooProfile profile) noexcept;

[[nodiscard]] float normalizeArousal(
    float arousal,
    float minArousal,
    float maxArousal) noexcept;

[[nodiscard]] std::int32_t interpolateColorRgb(
    std::int32_t lowRgb,
    std::int32_t highRgb,
    float t) noexcept;

[[nodiscard]] ReactiveVisualState evaluateReactiveVisual(
    const ReactiveVisualState& baseline,
    const ReactiveTattooProfile& profile,
    float arousal) noexcept;

[[nodiscard]] bool visualDiffersBeyondEpsilon(
    const ReactiveVisualState& left,
    const ReactiveVisualState& right) noexcept;

[[nodiscard]] bool bindingsMatch(
    const ReactiveTattooBinding& left,
    const ReactiveTattooBinding& right) noexcept;

}  // namespace stui::reactive
