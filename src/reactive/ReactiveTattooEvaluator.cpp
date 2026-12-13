#include "reactive/ReactiveTattooEvaluator.h"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace stui::reactive {
namespace {

inline float clampFinite(const float value, const float lo, const float hi, const float fallback) noexcept {
    if (!std::isfinite(value)) return fallback;
    return value < lo ? lo : (value > hi ? hi : value);
}

inline std::int32_t clampRgb(const std::int32_t rgb) noexcept {
    return rgb < 0 ? 0 : (rgb > 0xFFFFFF ? 0xFFFFFF : rgb);
}

inline std::int32_t interpolateClampedRgb(
    const std::int32_t low,
    const std::int32_t high,
    const float factor) noexcept {
    const int r0 = (low >> 16) & 0xFF;
    const int g0 = (low >> 8) & 0xFF;
    const int b0 = low & 0xFF;
    const int r1 = (high >> 16) & 0xFF;
    const int g1 = (high >> 8) & 0xFF;
    const int b1 = high & 0xFF;
    // Both endpoints are in [0, 255] and factor is in [0, 1], so the sum is always >= 0;
    // + 0.5F truncation matches std::lround (round half away from zero) without CRT calls.
    const auto r = static_cast<std::int32_t>(static_cast<float>(r0) + static_cast<float>(r1 - r0) * factor + 0.5F);
    const auto g = static_cast<std::int32_t>(static_cast<float>(g0) + static_cast<float>(g1 - g0) * factor + 0.5F);
    const auto b = static_cast<std::int32_t>(static_cast<float>(b0) + static_cast<float>(b1 - b0) * factor + 0.5F);
    return (std::clamp(r, 0, 255) << 16) | (std::clamp(g, 0, 255) << 8) | std::clamp(b, 0, 255);
}

inline int channelDiff(const std::int32_t left, const std::int32_t right, const int shift) noexcept {
    const int a = (left >> shift) & 0xFF;
    const int b = (right >> shift) & 0xFF;
    return a > b ? a - b : b - a;
}

bool equalsFoldedPath(const std::string_view left, const std::string_view right) noexcept {
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i) {
        auto fold = [](const char ch) noexcept {
            if (ch == '/') return '\\';
            if (ch >= 'A' && ch <= 'Z') return static_cast<char>(ch - 'A' + 'a');
            return ch;
        };
        if (fold(left[i]) != fold(right[i])) return false;
    }
    return true;
}

bool equalsFoldedAscii(const std::string_view left, const std::string_view right) noexcept {
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i) {
        auto fold = [](const char ch) noexcept {
            return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
        };
        if (fold(left[i]) != fold(right[i])) return false;
    }
    return true;
}

}  // namespace

ReactiveTattooProfile sanitizeReactiveProfile(ReactiveTattooProfile profile) noexcept {
    profile.minArousal = clampFinite(profile.minArousal, 0.0F, 100.0F, 40.0F);
    profile.maxArousal = clampFinite(profile.maxArousal, 0.0F, 100.0F, 100.0F);
    if (profile.maxArousal < profile.minArousal) {
        profile.maxArousal = profile.minArousal;
    }
    profile.arousalPerHour = clampFinite(
        profile.arousalPerHour, 0.0F, kMaxReactiveArousalPerHour, 0.0F);

    profile.lowGlowColor = clampRgb(profile.lowGlowColor);
    profile.highGlowColor = clampRgb(profile.highGlowColor);
    profile.lowEmissiveMult = clampFinite(profile.lowEmissiveMult, 0.0F, kMaxReactiveEmissiveMult, 0.0F);
    profile.highEmissiveMult = clampFinite(profile.highEmissiveMult, 0.0F, kMaxReactiveEmissiveMult, 1.5F);

    profile.lowAlpha = clampFinite(profile.lowAlpha, 0.0F, 1.0F, 0.25F);
    profile.highAlpha = clampFinite(profile.highAlpha, 0.0F, 1.0F, 1.0F);

    profile.lowColor = clampRgb(profile.lowColor);
    profile.highColor = clampRgb(profile.highColor);
    return profile;
}

float normalizeArousal(const float arousal, const float minArousal, const float maxArousal) noexcept {
    if (!std::isfinite(arousal)) return 0.0F;
    const float clamped = std::clamp(arousal, 0.0F, 100.0F);
    const float lo = clampFinite(minArousal, 0.0F, 100.0F, 0.0F);
    const float hi = std::max(lo, clampFinite(maxArousal, 0.0F, 100.0F, 100.0F));
    if (hi <= lo) {
        return clamped >= hi ? 1.0F : 0.0F;
    }
    return std::clamp((clamped - lo) / (hi - lo), 0.0F, 1.0F);
}

std::int32_t interpolateColorRgb(
    const std::int32_t lowRgb,
    const std::int32_t highRgb,
    const float t) noexcept {
    const float factor = clampFinite(t, 0.0F, 1.0F, 0.0F);
    return interpolateClampedRgb(clampRgb(lowRgb), clampRgb(highRgb), factor);
}

ReactiveVisualState evaluateReactiveVisual(
    const ReactiveVisualState& baseline,
    const ReactiveTattooProfile& profile,
    const float arousal) noexcept {
    ReactiveVisualState result = baseline;
    if (!profile.enabled) {
        return result;
    }

    const float lo = clampFinite(profile.minArousal, 0.0F, 100.0F, 40.0F);
    const float hi = std::max(lo, clampFinite(profile.maxArousal, 0.0F, 100.0F, 100.0F));
    float t = 0.0F;
    if (std::isfinite(arousal)) {
        const float clamped = std::clamp(arousal, 0.0F, 100.0F);
        if (hi <= lo) {
            t = clamped >= hi ? 1.0F : 0.0F;
        } else {
            t = std::clamp((clamped - lo) / (hi - lo), 0.0F, 1.0F);
        }
    }

    if (profile.affectGlow) {
        result.glow = interpolateClampedRgb(
            clampRgb(profile.lowGlowColor), clampRgb(profile.highGlowColor), t);
        const float lowE = clampFinite(profile.lowEmissiveMult, 0.0F, kMaxReactiveEmissiveMult, 0.0F);
        const float highE = clampFinite(profile.highEmissiveMult, 0.0F, kMaxReactiveEmissiveMult, 1.5F);
        result.emissiveMult = std::clamp(lowE + (highE - lowE) * t, 0.0F, kMaxReactiveEmissiveMult);
    }
    if (profile.affectAlpha) {
        const float lowA = clampFinite(profile.lowAlpha, 0.0F, 1.0F, 0.25F);
        const float highA = clampFinite(profile.highAlpha, 0.0F, 1.0F, 1.0F);
        result.alpha = std::clamp(lowA + (highA - lowA) * t, 0.0F, 1.0F);
    }
    if (profile.affectColor) {
        result.tint = interpolateClampedRgb(
            clampRgb(profile.lowColor), clampRgb(profile.highColor), t);
    }
    return result;
}

bool visualDiffersBeyondEpsilon(
    const ReactiveVisualState& left,
    const ReactiveVisualState& right) noexcept {
    constexpr float kEmissiveEpsilon = 0.02F;
    constexpr float kAlphaEpsilon = 0.01F;
    constexpr int kColorChannelEpsilon = 2;

    if (std::fabs(left.emissiveMult - right.emissiveMult) >= kEmissiveEpsilon) {
        return true;
    }
    if (std::fabs(left.alpha - right.alpha) >= kAlphaEpsilon) {
        return true;
    }
    if (channelDiff(left.glow, right.glow, 16) >= kColorChannelEpsilon ||
        channelDiff(left.glow, right.glow, 8) >= kColorChannelEpsilon ||
        channelDiff(left.glow, right.glow, 0) >= kColorChannelEpsilon) {
        return true;
    }
    if (channelDiff(left.tint, right.tint, 16) >= kColorChannelEpsilon ||
        channelDiff(left.tint, right.tint, 8) >= kColorChannelEpsilon ||
        channelDiff(left.tint, right.tint, 0) >= kColorChannelEpsilon) {
        return true;
    }
    return false;
}

bool bindingsMatch(
    const ReactiveTattooBinding& left,
    const ReactiveTattooBinding& right) noexcept {
    const std::string_view leftDomain = left.domain.empty() ? std::string_view("default") : left.domain;
    const std::string_view rightDomain = right.domain.empty() ? std::string_view("default") : right.domain;
    return equalsFoldedAscii(leftDomain, rightDomain) &&
        equalsFoldedAscii(left.section, right.section) &&
        equalsFoldedAscii(left.name, right.name) &&
        equalsFoldedPath(left.texturePath, right.texturePath);
}

}  // namespace stui::reactive
