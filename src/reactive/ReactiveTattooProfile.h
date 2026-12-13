#pragma once

#include "core/TattooModels.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace stui::reactive {

inline constexpr std::uint32_t kPlayerActorFormId = 0x00000014u;
inline constexpr std::size_t kMaxReactiveSlotRules = 64;
inline constexpr float kMaxReactiveEmissiveMult = 10.0F;
inline constexpr float kMaxReactiveArousalPerHour = 100.0F;
inline constexpr std::int32_t kDefaultReactiveGlowColor = 0xFF40A0;

struct ReactiveSlotKey {
    core::TattooArea area{core::TattooArea::body};
    std::int32_t slot{-1};

    bool operator==(const ReactiveSlotKey&) const = default;
    auto operator<=>(const ReactiveSlotKey&) const = default;
};

struct ReactiveTattooBinding {
    std::string domain{"default"};
    std::string section;
    std::string name;
    std::string texturePath;

    bool operator==(const ReactiveTattooBinding&) const = default;
};

struct ReactiveVisualState {
    std::int32_t tint{0x000000};
    float alpha{1.0F};
    std::int32_t glow{0x000000};
    float emissiveMult{1.0F};

    bool operator==(const ReactiveVisualState&) const = default;
};

struct ReactiveTattooProfile {
    bool enabled{};

    float minArousal{40.0F};
    float maxArousal{100.0F};
    float arousalPerHour{0.0F};

    bool affectGlow{true};
    std::int32_t lowGlowColor{0x000000};
    std::int32_t highGlowColor{kDefaultReactiveGlowColor};
    float lowEmissiveMult{0.0F};
    float highEmissiveMult{1.5F};

    bool affectAlpha{};
    float lowAlpha{0.25F};
    float highAlpha{1.0F};

    bool affectColor{};
    std::int32_t lowColor{0x000000};
    std::int32_t highColor{kDefaultReactiveGlowColor};

    bool operator==(const ReactiveTattooProfile&) const = default;
};

struct ReactiveSlotRule {
    ReactiveSlotKey key;
    ReactiveTattooBinding binding;
    ReactiveTattooProfile profile;

    bool operator==(const ReactiveSlotRule&) const = default;
};

[[nodiscard]] inline ReactiveTattooProfile makeDefaultReactiveProfile(
    const ReactiveVisualState& baseline) noexcept {
    ReactiveTattooProfile profile{};
    profile.enabled = false;
    profile.lowGlowColor = baseline.glow;
    profile.highGlowColor = baseline.glow != 0 ? baseline.glow : kDefaultReactiveGlowColor;
    profile.lowEmissiveMult = 0.0F;
    profile.highEmissiveMult = baseline.emissiveMult > 0.5F ? baseline.emissiveMult : 1.5F;
    profile.lowAlpha = 0.25F;
    profile.highAlpha = baseline.alpha > 0.0F ? baseline.alpha : 1.0F;
    profile.lowColor = baseline.tint;
    profile.highColor = baseline.glow != 0 ? baseline.glow : kDefaultReactiveGlowColor;
    return profile;
}

}  // namespace stui::reactive
