#include "reactive/ReactiveSlotStore.h"
#include "reactive/ReactiveTattooCoordinator.h"
#include "reactive/ReactiveTattooEvaluator.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace stui;
using namespace stui::reactive;

void expect(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

bool near(float a, float b, float eps = 1e-4F) {
    return std::fabs(a - b) <= eps;
}

class FakeArousalProvider final : public integrations::IArousalProvider {
public:
    bool available{true};
    bool dynamicEffects{true};
    std::optional<float> value{0.0F};
    mutable std::vector<std::pair<std::string, float>> linearEffectWrites;
    mutable std::vector<std::string> clearedEffects;

    bool isAvailable() const noexcept override { return available; }
    bool supportsDynamicEffects() const noexcept override { return available && dynamicEffects; }
    std::optional<float> getArousal(std::uint32_t actorFormId) const override {
        if (!available || actorFormId != kPlayerActorFormId) return std::nullopt;
        return value;
    }
    void setLinearEffect(
        std::uint32_t actorFormId,
        std::string_view effectId,
        float ratePerHour,
        float) const override {
        if (!supportsDynamicEffects() || actorFormId != kPlayerActorFormId) return;
        linearEffectWrites.emplace_back(std::string(effectId), ratePerHour);
    }
    void clearDynamicEffect(
        std::uint32_t actorFormId,
        std::string_view effectId) const override {
        if (!supportsDynamicEffects() || actorFormId != kPlayerActorFormId) return;
        clearedEffects.emplace_back(effectId);
    }
};

void testNormalizeAndColorInterpolation() {
    expect(near(normalizeArousal(std::numeric_limits<float>::quiet_NaN(), 20.0F, 80.0F), 0.0F),
        "NaN arousal normalizes to 0");
    expect(near(normalizeArousal(std::numeric_limits<float>::infinity(), 20.0F, 80.0F), 0.0F),
        "Inf arousal normalizes to 0");
    expect(near(normalizeArousal(-10.0F, 0.0F, 100.0F), 0.0F), "negative arousal clamps to 0");
    expect(near(normalizeArousal(150.0F, 0.0F, 100.0F), 1.0F), "high arousal clamps to 1");
    expect(near(normalizeArousal(40.0F, 40.0F, 100.0F), 0.0F), "min arousal maps to 0");
    expect(near(normalizeArousal(70.0F, 40.0F, 100.0F), 0.5F), "midpoint maps to 0.5");
    expect(near(normalizeArousal(100.0F, 40.0F, 100.0F), 1.0F), "max arousal maps to 1");
    expect(near(normalizeArousal(49.9F, 50.0F, 50.0F), 0.0F), "degenerate step below threshold is 0");
    expect(near(normalizeArousal(50.0F, 50.0F, 50.0F), 1.0F), "degenerate step at threshold is 1");

    // Verify exact 0x00RRGGBB channel order (no R/B channel swap).
    expect(interpolateColorRgb(0xFF0000, 0x0000FF, 0.0F) == 0xFF0000, "t=0 preserves red");
    expect(interpolateColorRgb(0xFF0000, 0x0000FF, 1.0F) == 0x0000FF, "t=1 preserves blue");
    expect(interpolateColorRgb(0xFF0000, 0x00FF00, 0.5F) == 0x808000, "t=0.5 interpolates R and G");
    expect(interpolateColorRgb(0x102030, 0x304050, 0.5F) == 0x203040, "exact midpoint per channel");
}

void testEvaluateReactiveVisual() {
    const ReactiveVisualState baseline{
        .tint = 0x112233,
        .alpha = 0.80F,
        .glow = 0x000000,
        .emissiveMult = 0.0F,
    };

    ReactiveTattooProfile profile{};
    profile.enabled = false;
    profile.minArousal = 40.0F;
    profile.maxArousal = 100.0F;
    profile.affectGlow = true;
    profile.lowGlowColor = 0x000000;
    profile.highGlowColor = 0xFF20A0;
    profile.lowEmissiveMult = 0.0F;
    profile.highEmissiveMult = 3.0F;
    profile.affectAlpha = false;
    profile.affectColor = false;

    // Disabled profile returns exact baseline.
    expect(evaluateReactiveVisual(baseline, profile, 100.0F) == baseline,
        "disabled profile returns baseline untouched");

    // Glow-only: preserves baseline tint & alpha, handles 0 and > 1 emissive multipliers.
    profile.enabled = true;
    const auto glowLow = evaluateReactiveVisual(baseline, profile, 20.0F);
    expect(glowLow.tint == baseline.tint && near(glowLow.alpha, baseline.alpha),
        "glow-only preserves tint and alpha at low arousal");
    expect(glowLow.glow == 0x000000 && near(glowLow.emissiveMult, 0.0F),
        "glow-only at low arousal transitions to non-glowing");

    const auto glowHigh = evaluateReactiveVisual(baseline, profile, 100.0F);
    expect(glowHigh.glow == 0xFF20A0 && near(glowHigh.emissiveMult, 3.0F),
        "glow-only at high arousal reaches >1 emissive multiplier and RGB glow color");
    expect(glowHigh.tint == baseline.tint && near(glowHigh.alpha, baseline.alpha),
        "glow-only preserves baseline tint and alpha at high arousal");

    // Glow -> Non-glow transition when arousal drops back below threshold.
    const auto glowBackDown = evaluateReactiveVisual(baseline, profile, 0.0F);
    expect(glowBackDown.glow == 0x000000 && near(glowBackDown.emissiveMult, 0.0F),
        "glowing to non-glowing transition resets emissive");

    // All three effects enabled together.
    profile.affectAlpha = true;
    profile.lowAlpha = 0.20F;
    profile.highAlpha = 1.00F;
    profile.affectColor = true;
    profile.lowColor = 0x000000;
    profile.highColor = 0xFE8040;
    const auto allMid = evaluateReactiveVisual(baseline, profile, 70.0F);
    expect(allMid.tint == 0x7F4020, "midpoint diffuse color");
    expect(near(allMid.alpha, 0.60F), "midpoint alpha");
    expect(allMid.glow == 0x801050, "midpoint glow color");
    expect(near(allMid.emissiveMult, 1.5F), "midpoint emissive mult");

    // Epsilon gating checks.
    ReactiveVisualState tinyDelta = allMid;
    tinyDelta.emissiveMult += 0.01F;
    tinyDelta.alpha += 0.005F;
    tinyDelta.glow = 0x811050;  // +1 channel delta (< 2)
    expect(!visualDiffersBeyondEpsilon(allMid, tinyDelta),
        "sub-epsilon changes should be suppressed");

    ReactiveVisualState bigEmissive = allMid;
    bigEmissive.emissiveMult += 0.05F;
    expect(visualDiffersBeyondEpsilon(allMid, bigEmissive),
        "above-epsilon emissive triggers update");

    ReactiveVisualState bigAlpha = allMid;
    bigAlpha.alpha += 0.02F;
    expect(visualDiffersBeyondEpsilon(allMid, bigAlpha),
        "above-epsilon alpha triggers update");

    ReactiveVisualState bigColor = allMid;
    bigColor.tint = 0x814020;  // +2 red delta
    expect(visualDiffersBeyondEpsilon(allMid, bigColor),
        "above-epsilon RGB channel triggers update");
}

void testStoreSerializationAndValidation() {
    ReactiveSlotStore store;
    ReactiveSlotRule rule{
        .key = {core::TattooArea::body, 2},
        .binding = {
            .domain = "default",
            .section = "Arcane",
            .name = "Womb Crest",
            .texturePath = "arcane\\womb_crest.dds",
        },
        .profile = {
            .enabled = true,
            .minArousal = 30.0F,
            .maxArousal = 90.0F,
            .arousalPerHour = 6.5F,
            .affectGlow = true,
            .lowGlowColor = 0x100020,
            .highGlowColor = 0xFF40B0,
            .lowEmissiveMult = 0.0F,
            .highEmissiveMult = 2.5F,
            .affectAlpha = true,
            .lowAlpha = 0.30F,
            .highAlpha = 1.0F,
            .affectColor = true,
            .lowColor = 0x222222,
            .highColor = 0xFF66CC,
        },
    };
    expect(store.upsert(rule), "upsert valid rule");
    expect(store.size() == 1 && store.enabledCount() == 1, "store tracks enabled count");

    const std::string payload = store.serialize();
    expect(!payload.empty() && payload.size() <= ReactiveSlotStore::kMaxSerializedBytes,
        "serialized payload size is bounded");

    ReactiveSlotStore loaded;
    expect(loaded.deserialize(payload), "deserialize round-trip succeeds");
    const auto restored = loaded.find({core::TattooArea::body, 2});
    expect(restored.has_value(), "restored rule found");
    expect(*restored == rule, "round-trip rule matches identically");

    // Backward-compatible deserialize without arousalPerHour defaults cleanly to 0.0.
    expect(loaded.deserialize(
               R"({"version":1,"rules":[{"area":0,"slot":1,"domain":"default","section":"S","name":"N","texture":"t.dds","enabled":true}]})"),
        "legacy v1 payload without arousalPerHour deserializes");
    const auto legacyRule = loaded.find({core::TattooArea::body, 1});
    expect(legacyRule.has_value() && near(legacyRule->profile.arousalPerHour, 0.0F),
        "missing arousalPerHour defaults to 0.0");

    // Corrupt / wrong-version / oversized payloads rejected cleanly without crashing.
    expect(!loaded.deserialize("{not-json"), "malformed JSON rejected");
    expect(!loaded.deserialize(R"({"version":99,"rules":[]})"), "unknown version rejected");
    expect(!loaded.deserialize(std::string(ReactiveSlotStore::kMaxSerializedBytes + 1, ' ')),
        "oversized payload rejected");

    // Out-of-range keys & JSON string escaping round-trip cleanly.
    expect(!loaded.find({static_cast<core::TattooArea>(99), 0}).has_value(),
        "invalid area key in find() returns nullopt safely");
    expect(!loaded.find({core::TattooArea::body, 64}).has_value(),
        "out-of-range slot key in find() returns nullopt safely");
    ReactiveSlotRule escapedRule = rule;
    escapedRule.key = {core::TattooArea::face, 7};
    escapedRule.binding.name = "Quote\"Backslash\\Tab\tEnd";
    ReactiveSlotStore escapedStore;
    expect(escapedStore.upsert(escapedRule), "upsert rule with JSON-escaped characters");
    const std::string escapedJson = escapedStore.serialize();
    ReactiveSlotStore escapedReloaded;
    expect(escapedReloaded.deserialize(escapedJson), "escaped JSON round-trip succeeds");
    const auto restoredEscaped = escapedReloaded.find(escapedRule.key);
    expect(restoredEscaped && restoredEscaped->binding.name == escapedRule.binding.name,
        "escaped characters survive round-trip identically");
}

void testCoordinatorLifecycleAndSafety() {
    FakeArousalProvider provider;
    provider.value = 100.0F;

    ReactiveBaselineLookupResult currentLookup{
        .status = ReactiveBaselineLookupStatus::matched,
        .binding = {"default", "Pack", "Crest", "pack\\crest.dds"},
        .visual = {.tint = 0x202020, .alpha = 0.50F, .glow = 0x000000, .emissiveMult = 0.0F},
    };
    std::optional<ReactiveNodeTarget> currentNode = ReactiveNodeTarget{
        .actor = 0x1000u,
        .material = 0x2000u,
        .nodeName = "Body [Ovl0]",
    };
    bool slotPaused = false;
    bool gameActive = true;
    int baselineQueryCount = 0;
    std::vector<ReactiveVisualState> writes;

    ReactiveCoordinatorBindings bindings{
        .querySlotBaseline = [&](std::uint32_t, core::TattooArea, std::int32_t) {
            ++baselineQueryCount;
            return currentLookup;
        },
        .resolveNode = [&](std::uint32_t, core::TattooArea, std::int32_t) {
            return currentNode;
        },
        .writeScalars = [&](const ReactiveNodeTarget&, const ReactiveVisualState& visual) {
            writes.push_back(visual);
            return true;
        },
        .isSlotPaused = [&](std::uint32_t, core::TattooArea, std::int32_t) {
            return slotPaused;
        },
        .isVisualBackendReady = [] { return true; },
        .isGameActive = [&] { return gameActive; },
    };

    ReactiveTattooCoordinator coordinator(provider, bindings);
    expect(coordinator.isAvailable(), "coordinator available when provider + bindings ready");

    const ReactiveSlotKey key{core::TattooArea::body, 0};
    ReactiveSlotRule rule{
        .key = key,
        .binding = currentLookup.binding,
        .profile = {
            .enabled = true,
            .minArousal = 40.0F,
            .maxArousal = 100.0F,
            .affectGlow = true,
            .lowGlowColor = 0x000000,
            .highGlowColor = 0xFF0080,
            .lowEmissiveMult = 0.0F,
            .highEmissiveMult = 2.0F,
            .affectAlpha = true,
            .lowAlpha = 0.25F,
            .highAlpha = 1.0F,
            .affectColor = false,
        },
    };

    // Synchronous setRule schedules immediate tick (no scheduleOnGameThread -> inline).
    expect(coordinator.setRule(rule), "setRule succeeds");
    expect(writes.size() == 1, "initial reactive apply writes once");
    expect(baselineQueryCount == 1, "baseline queried once lazily");
    expect(writes.back().glow == 0xFF0080 && near(writes.back().emissiveMult, 2.0F) &&
               near(writes.back().alpha, 1.0F) && writes.back().tint == 0x202020,
        "applied visual matches full arousal with untouched diffuse color");

    // Repeated tick with same arousal -> zero extra JContainers queries and zero SKEE writes!
    coordinator.tickOnGameThread();
    expect(writes.size() == 1, "unchanged arousal writes 0 times");
    expect(baselineQueryCount == 1, "unchanged material performs 0 baseline queries");

    // Sub-epsilon arousal drift -> zero writes.
    provider.value = 99.8F;
    coordinator.tickOnGameThread();
    expect(writes.size() == 1, "sub-epsilon arousal drift writes 0 times");

    // Pause while Edit Appearance / Catalog Preview is active -> zero writes even on big arousal jump.
    slotPaused = true;
    provider.value = 0.0F;
    coordinator.tickOnGameThread();
    expect(writes.size() == 1, "paused slot receives no reactive writes");

    // Unpause -> transitions smoothly from glowing to non-glowing.
    slotPaused = false;
    coordinator.tickOnGameThread();
    expect(writes.size() == 2, "unpaused slot updates immediately");
    expect(writes.back().glow == 0x000000 && near(writes.back().emissiveMult, 0.0F) &&
               near(writes.back().alpha, 0.25F),
        "low arousal transition clears glow and dims alpha");

    // Material pointer changes (cell load / armor rebuild) -> re-queries baseline and re-applies.
    currentNode->material = 0x3000u;
    coordinator.tickOnGameThread();
    expect(baselineQueryCount == 2, "material change triggers baseline re-query");
    expect(writes.size() == 3, "material change re-applies reactive scalars");

    // Transient unavailable baseline lookup -> does NOT detach the rule!
    currentNode->material = 0x4000u;
    currentLookup.status = ReactiveBaselineLookupStatus::unavailable;
    coordinator.tickOnGameThread();
    expect(coordinator.ruleForSlot(key).has_value(), "unavailable lookup preserves rule");
    expect(writes.size() == 3, "unavailable lookup performs no write");

    // Disabling rule restores exact cached baseline immediately.
    currentLookup.status = ReactiveBaselineLookupStatus::matched;
    rule.profile.enabled = false;
    expect(coordinator.setRule(rule), "disabling rule succeeds");
    expect(writes.size() == 4, "disabling rule restores baseline via SKEE");
    expect(writes.back() == currentLookup.visual, "restored visual matches exact baseline");

    // Re-enable, then replace tattoo in the slot -> auto-detaches stale rule without writing!
    rule.profile.enabled = true;
    expect(coordinator.setRule(rule), "re-enabling rule succeeds");
    const std::size_t writesBeforeReplace = writes.size();
    currentNode->material = 0x5000u;
    currentLookup.binding.name = "Different Tattoo";
    coordinator.tickOnGameThread();
    // Per-slot Arousal / hour dynamic effect lifecycle (set, update, zero, disable, remove/replace).
    ReactiveTattooProfile hourlyProfile{};
    hourlyProfile.enabled = true;
    hourlyProfile.arousalPerHour = 5.0F;
    hourlyProfile.affectGlow = false;
    hourlyProfile.affectAlpha = false;
    hourlyProfile.affectColor = false;

    const ReactiveSlotKey slot6{core::TattooArea::body, 6};
    provider.linearEffectWrites.clear();
    provider.clearedEffects.clear();
    expect(coordinator.supportsArousalGain(), "coordinator exposes dynamic effect support");
    currentLookup.binding = {"default", "Pack", "LewdMark", "pack\\mark.dds"};
    expect(coordinator.setRule(ReactiveSlotRule{
        .key = slot6,
        .binding = currentLookup.binding,
        .profile = hourlyProfile,
    }), "setRule with arousalPerHour > 0 succeeds");
    expect(provider.linearEffectWrites.size() == 1 &&
               provider.linearEffectWrites.back().first == "SlaveTatsUI_Reactive_body_6" &&
               near(provider.linearEffectWrites.back().second, 5.0F),
        "registers per-slot linear arousal effect");

    // Repeated tick with unchanged rate does not spam SLO dynamic effect writes.
    coordinator.tickOnGameThread();
    expect(provider.linearEffectWrites.size() == 1, "unchanged hourly rate writes 0 extra times");

    // Updating rate updates the same per-slot effect.
    hourlyProfile.arousalPerHour = 12.5F;
    expect(coordinator.setRule(ReactiveSlotRule{
        .key = slot6,
        .binding = currentLookup.binding,
        .profile = hourlyProfile,
    }), "updating arousalPerHour succeeds");
    expect(provider.linearEffectWrites.size() == 2 &&
               near(provider.linearEffectWrites.back().second, 12.5F),
        "updated hourly rate applies cleanly");

    // Setting rate back to 0 clears the per-slot effect immediately.
    hourlyProfile.arousalPerHour = 0.0F;
    expect(coordinator.setRule(ReactiveSlotRule{
        .key = slot6,
        .binding = currentLookup.binding,
        .profile = hourlyProfile,
    }), "setting arousalPerHour to 0 succeeds");
    expect(!provider.clearedEffects.empty() &&
               provider.clearedEffects.back() == "SlaveTatsUI_Reactive_body_6",
        "zeroing arousalPerHour clears per-slot dynamic effect");

    // Re-enable hourly rate, then replace tattoo -> auto-clears dynamic effect on detach.
    hourlyProfile.arousalPerHour = 8.0F;
    expect(coordinator.setRule(ReactiveSlotRule{
        .key = slot6,
        .binding = currentLookup.binding,
        .profile = hourlyProfile,
    }), "re-enabling arousalPerHour succeeds");
    provider.clearedEffects.clear();
    currentNode->material = 0x6000u;
    currentLookup.binding.name = "Replaced Mark";
    coordinator.tickOnGameThread();
    expect(!coordinator.ruleForSlot(slot6).has_value(), "replaced tattoo detaches hourly rule");
    expect(provider.clearedEffects.size() == 1 &&
               provider.clearedEffects.back() == "SlaveTatsUI_Reactive_body_6",
        "replacing tattoo auto-clears per-slot dynamic effect");
}

void testBackgroundTimerSleepWakeStop() {
    FakeArousalProvider provider;
    provider.value = 80.0F;
    std::atomic_int scheduledTicks{0};

    ReactiveCoordinatorBindings bindings{
        .querySlotBaseline = [](std::uint32_t, core::TattooArea, std::int32_t) {
            return ReactiveBaselineLookupResult{
                .status = ReactiveBaselineLookupStatus::matched,
                .binding = {"default", "Pack", "Crest", "pack\\crest.dds"},
                .visual = {},
            };
        },
        .resolveNode = [](std::uint32_t, core::TattooArea, std::int32_t) {
            return ReactiveNodeTarget{0x1000u, 0x2000u, "Body [Ovl0]"};
        },
        .writeScalars = [](const ReactiveNodeTarget&, const ReactiveVisualState&) {
            return true;
        },
        .isVisualBackendReady = [] { return true; },
        .isGameActive = [] { return true; },
        .scheduleOnGameThread = [&](std::function<void()> task) {
            scheduledTicks.fetch_add(1, std::memory_order_relaxed);
            task();
        },
    };

    ReactiveTattooCoordinator coordinator(provider, bindings);
    coordinator.startBackgroundTimer(std::chrono::milliseconds(200));

    // With 0 enabled rules, timer sleeps without firing ticks.
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    expect(scheduledTicks.load() == 0, "idle timer fires 0 ticks when no rules are enabled");

    // Enabling a rule wakes the timer and runs ticks.
    expect(coordinator.setRule(ReactiveSlotRule{
        .key = {core::TattooArea::body, 0},
        .binding = {"default", "Pack", "Crest", "pack\\crest.dds"},
        .profile = {.enabled = true},
    }), "enabling rule wakes timer");

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (scheduledTicks.load() < 2 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    expect(scheduledTicks.load() >= 2, "woken timer fires periodic ticks");
    coordinator.stopBackgroundTimer();
}

}  // namespace

int main() {
    try {
        testNormalizeAndColorInterpolation();
        testEvaluateReactiveVisual();
        testStoreSerializationAndValidation();
        testCoordinatorLifecycleAndSafety();
        testBackgroundTimerSleepWakeStop();
        std::cout << "PASS reactive evaluator, store, coordinator, and background timer\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
