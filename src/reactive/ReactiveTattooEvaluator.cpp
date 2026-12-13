#include "reactive/ReactiveTattooEvaluator.h"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace stui::reactive {
namespace {

float clampFinite(float value, float lo, float hi, float fallback) noexcept {
    if (!std::isfinite(value)) return fallback;
    return std::clamp(value, lo, hi);
}

std::int32_t clampRgb(std::int32_t rgb) noexcept {
    return std::clamp(rgb, 0, 0xFFFFFF);
}

int channelDiff(std::int32_t left, std::int32_t right, int shift) noexcept {
    const int a = (left >> shift) & 0xFF;
    const int b = (right >> shift) & 0xFF;
    return a > b ? a - b : b - a;
}

bool equalsFoldedPath(std::string_view left, std::string_view right) noexcept {
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i) {
        auto fold = [](char ch) noexcept {
            if (ch == '/') return '\\';
            if (ch >= 'A' && ch <= 'Z') return static_cast<char>(ch - 'A' + 'a');
            return ch;
        };
        if (fold(left[i]) != fold(right[i])) return false;
    }
    return true;
}

bool equalsFoldedAscii(std::string_view left, std::string_view right) noexcept {
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i) {
        auto fold = [](char ch) noexcept {
            return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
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

float normalizeArousal(float arousal, float minArousal, float maxArousal) noexcept {
    if (!std::isfinite(arousal)) return 0.0F;
    const float clamped = std::clamp(arousal, 0.0F, 100.0F);
    const float lo = clampFinite(minArousal, 0.0F, 100.0F, 0.0F);
    const float hi = std::max(lo, clampFinite(maxArousal, 0.0F, 100.0F, 100.0F));
    if (hi <= lo) {
        return clamped >= hi ? 1.0F : 0.0F;
    }
    return std::clamp((clamped - lo) / (hi - lo), 0.0F, 1.0F);
}

std::int32_t interpolateColorRgb(std::int32_t lowRgb, std::int32_t highRgb, float t) noexcept {
    const float factor = clampFinite(t, 0.0F, 1.0F, 0.0F);
    const auto low = clampRgb(lowRgb);
    const auto high = clampRgb(highRgb);
    const auto lerpChannel = [factor](int a, int b) noexcept -> std::int32_t {
        const float value = static_cast<float>(a) + (static_cast<float>(b - a) * factor);
        return std::clamp(static_cast<std::int32_t>(std::lround(value)), 0, 255);
    };
    const auto r = lerpChannel((low >> 16) & 0xFF, (high >> 16) & 0xFF);
    const auto g = lerpChannel((low >> 8) & 0xFF, (high >> 8) & 0xFF);
    const auto b = lerpChannel(low & 0xFF, high & 0xFF);
    return (r << 16) | (g << 8) | b;
}

ReactiveVisualState evaluateReactiveVisual(
    const ReactiveVisualState& baseline,
    const ReactiveTattooProfile& rawProfile,
    float arousal) noexcept {
    const auto profile = sanitizeReactiveProfile(rawProfile);
    ReactiveVisualState result = baseline;
    if (!profile.enabled) {
        return result;
    }

    const float t = normalizeArousal(arousal, profile.minArousal, profile.maxArousal);
    if (profile.affectGlow) {
        result.glow = interpolateColorRgb(profile.lowGlowColor, profile.highGlowColor, t);
        result.emissiveMult = std::clamp(
            profile.lowEmissiveMult + (profile.highEmissiveMult - profile.lowEmissiveMult) * t,
            0.0F, kMaxReactiveEmissiveMult);
    }
    if (profile.affectAlpha) {
        result.alpha = std::clamp(
            profile.lowAlpha + (profile.highAlpha - profile.lowAlpha) * t,
            0.0F, 1.0F);
    }
    if (profile.affectColor) {
        result.tint = interpolateColorRgb(profile.lowColor, profile.highColor, t);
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
