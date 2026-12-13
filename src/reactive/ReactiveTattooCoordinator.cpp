#include "reactive/ReactiveTattooCoordinator.h"

#include "reactive/ReactiveTattooEvaluator.h"

#include <cmath>
#include <format>
#include <utility>

namespace stui::reactive {
namespace {

std::string reactiveArousalEffectId(ReactiveSlotKey key) {
    const char* areaName = "body";
    switch (key.area) {
    case core::TattooArea::body: areaName = "body"; break;
    case core::TattooArea::face: areaName = "face"; break;
    case core::TattooArea::hands: areaName = "hands"; break;
    case core::TattooArea::feet: areaName = "feet"; break;
    }
    return std::format("SlaveTatsUI_Reactive_{}_{}", areaName, key.slot);
}

}  // namespace

ReactiveTattooCoordinator::ReactiveTattooCoordinator(
    const integrations::IArousalProvider& provider,
    ReactiveCoordinatorBindings bindings)
    : m_provider(provider),
      m_bindings(std::move(bindings)) {}

ReactiveTattooCoordinator::~ReactiveTattooCoordinator() {
    stopBackgroundTimer();
}

bool ReactiveTattooCoordinator::isAvailable() const noexcept {
    return m_provider.isAvailable() &&
        (!m_bindings.isVisualBackendReady || m_bindings.isVisualBackendReady()) &&
        static_cast<bool>(m_bindings.querySlotBaseline) &&
        static_cast<bool>(m_bindings.resolveNode) &&
        static_cast<bool>(m_bindings.writeScalars);
}

bool ReactiveTattooCoordinator::supportsArousalGain() const noexcept {
    return isAvailable() && m_provider.supportsDynamicEffects();
}

std::optional<float> ReactiveTattooCoordinator::playerArousal() const {
    std::scoped_lock lock(m_stateMutex);
    return m_lastPlayerArousal;
}

void ReactiveTattooCoordinator::requestArousalRefresh() {
    if (!isAvailable()) return;
    scheduleTick();
}

std::optional<ReactiveSlotRule> ReactiveTattooCoordinator::ruleForSlot(
    ReactiveSlotKey key) const {
    return m_store.find(key);
}

bool ReactiveTattooCoordinator::setRule(ReactiveSlotRule rule) {
    const auto key = rule.key;
    const bool enabled = rule.profile.enabled;
    if (!m_store.upsert(std::move(rule))) {
        return false;
    }
    if (enabled) {
        {
            std::scoped_lock lock(m_stateMutex);
            auto& state = m_runtimeStates[key];
            state.baselineStale = true;
            state.hasApplied = false;
            if (rule.profile.arousalPerHour <= 0.0F) {
                // Ensure any pre-existing SLO dynamic effect (e.g. from co-save) is cleared on next tick.
                state.hasAppliedArousalEffect = true;
            }
        }
        wakeTimer();
        scheduleTick();
    } else {
        scheduleRestore(key);
    }
    return true;
}

bool ReactiveTattooCoordinator::removeRule(ReactiveSlotKey key) {
    const bool removed = m_store.remove(key);
    if (removed) {
        scheduleRestore(key);
    }
    return removed;
}

void ReactiveTattooCoordinator::invalidateBaselines() {
    {
        std::scoped_lock lock(m_stateMutex);
        for (auto& [key, state] : m_runtimeStates) {
            state.baselineStale = true;
            state.hasApplied = false;
        }
    }
    wakeTimer();
}

void ReactiveTattooCoordinator::onGameSessionReset() {
    std::scoped_lock lock(m_stateMutex);
    m_runtimeStates.clear();
    m_lastPlayerArousal.reset();
}

void ReactiveTattooCoordinator::onCoSaveLoaded() {
    {
        std::scoped_lock lock(m_stateMutex);
        m_runtimeStates.clear();
        m_lastPlayerArousal.reset();
    }
    wakeTimer();
}

void ReactiveTattooCoordinator::restoreSlotBaselineOnGameThread(ReactiveSlotKey key) {
    if (m_provider.supportsDynamicEffects()) {
        m_provider.clearDynamicEffect(kPlayerActorFormId, reactiveArousalEffectId(key));
    }
    if (!m_bindings.resolveNode || !m_bindings.writeScalars) {
        std::scoped_lock lock(m_stateMutex);
        m_runtimeStates.erase(key);
        return;
    }

    std::optional<ReactiveVisualState> baseline;
    {
        std::scoped_lock lock(m_stateMutex);
        if (const auto it = m_runtimeStates.find(key);
            it != m_runtimeStates.end() && it->second.hasBaseline) {
            baseline = it->second.baseline;
        }
        m_runtimeStates.erase(key);
    }

    if (!baseline && m_bindings.querySlotBaseline) {
        const auto queried = m_bindings.querySlotBaseline(
            kPlayerActorFormId, key.area, key.slot);
        if (queried.status == ReactiveBaselineLookupStatus::matched) {
            baseline = queried.visual;
        }
    }
    if (!baseline) return;

    if (const auto target = m_bindings.resolveNode(kPlayerActorFormId, key.area, key.slot);
        target && target->actor && target->material) {
        (void)m_bindings.writeScalars(*target, *baseline);
    }
}

void ReactiveTattooCoordinator::tickOnGameThread() {
    if (!isAvailable()) {
        return;
    }
    if (m_bindings.isGameActive && !m_bindings.isGameActive()) {
        return;
    }

    const auto arousal = m_provider.getArousal(kPlayerActorFormId);
    if (!arousal) {
        return;
    }
    {
        std::scoped_lock lock(m_stateMutex);
        m_lastPlayerArousal = *arousal;
    }

    const auto rules = m_store.enabledRules();
    if (rules.empty()) {
        return;
    }

    for (const auto& rule : rules) {
        if (m_bindings.isSlotPaused &&
            m_bindings.isSlotPaused(kPlayerActorFormId, rule.key.area, rule.key.slot)) {
            continue;
        }

        const auto target = m_bindings.resolveNode(
            kPlayerActorFormId, rule.key.area, rule.key.slot);
        if (!target || !target->actor || !target->material) {
            std::scoped_lock lock(m_stateMutex);
            if (auto it = m_runtimeStates.find(rule.key); it != m_runtimeStates.end()) {
                it->second.lastMaterial = 0;
                it->second.hasApplied = false;
            }
            continue;
        }

        SlotRuntimeState localState{};
        {
            std::scoped_lock lock(m_stateMutex);
            localState = m_runtimeStates[rule.key];
        }

        const bool materialChanged = localState.lastMaterial != target->material;
        const bool needBaselineQuery =
            !localState.hasBaseline || localState.baselineStale || materialChanged;
        if (needBaselineQuery) {
            const auto lookup = m_bindings.querySlotBaseline(
                kPlayerActorFormId, rule.key.area, rule.key.slot);
            if (lookup.status == ReactiveBaselineLookupStatus::unavailable) {
                continue;
            }
            if (lookup.status == ReactiveBaselineLookupStatus::emptyOrReplaced ||
                !bindingsMatch(rule.binding, lookup.binding)) {
                // Tattoo in this slot was removed or replaced — detach stale rule and clear effect safely.
                if (m_provider.supportsDynamicEffects()) {
                    m_provider.clearDynamicEffect(kPlayerActorFormId, reactiveArousalEffectId(rule.key));
                }
                (void)m_store.remove(rule.key);
                std::scoped_lock lock(m_stateMutex);
                m_runtimeStates.erase(rule.key);
                continue;
            }
            localState.baseline = lookup.visual;
            localState.hasBaseline = true;
            localState.baselineStale = false;
        }

        if (m_provider.supportsDynamicEffects()) {
            const float desiredRate = rule.profile.arousalPerHour;
            if (desiredRate > 0.0F) {
                if (!localState.hasAppliedArousalEffect ||
                    std::fabs(localState.appliedArousalPerHour - desiredRate) >= 0.01F) {
                    m_provider.setLinearEffect(
                        kPlayerActorFormId, reactiveArousalEffectId(rule.key), desiredRate, 100.0F);
                    localState.appliedArousalPerHour = desiredRate;
                    localState.hasAppliedArousalEffect = true;
                }
            } else if (localState.hasAppliedArousalEffect) {
                m_provider.clearDynamicEffect(kPlayerActorFormId, reactiveArousalEffectId(rule.key));
                localState.appliedArousalPerHour = 0.0F;
                localState.hasAppliedArousalEffect = false;
            }
        }

        const auto desired = evaluateReactiveVisual(
            localState.baseline, rule.profile, *arousal);
        const bool visualChanged = !localState.hasApplied ||
            visualDiffersBeyondEpsilon(localState.lastApplied, desired);
        if (!materialChanged && !visualChanged) {
            std::scoped_lock lock(m_stateMutex);
            m_runtimeStates[rule.key] = localState;
            continue;
        }

        if (m_bindings.writeScalars(*target, desired)) {
            localState.lastMaterial = target->material;
            localState.lastApplied = desired;
            localState.hasApplied = true;
            std::scoped_lock lock(m_stateMutex);
            m_runtimeStates[rule.key] = localState;
        }
    }
}

void ReactiveTattooCoordinator::startBackgroundTimer(std::chrono::milliseconds interval) {
    stopBackgroundTimer();
    if (!m_bindings.scheduleOnGameThread) return;
    if (interval < std::chrono::milliseconds(200)) {
        interval = std::chrono::milliseconds(200);
    }
    {
        std::scoped_lock lock(m_timerMutex);
        m_stopping.store(false, std::memory_order_release);
        m_timerInterval = interval;
        m_timerWakeRequested = false;
    }
    m_timerThread = std::jthread([this] {
        for (;;) {
            {
                std::unique_lock lock(m_timerMutex);
                if (m_stopping.load(std::memory_order_acquire)) return;
                const bool active = m_provider.isAvailable() && m_store.enabledCount() > 0;
                if (!active) {
                    // Sleep with zero CPU until a reactive slot is enabled or shutdown begins.
                    m_timerCv.wait(lock, [this] {
                        return m_stopping.load(std::memory_order_acquire) || m_timerWakeRequested;
                    });
                    m_timerWakeRequested = false;
                    if (m_stopping.load(std::memory_order_acquire)) return;
                    continue;
                }
                m_timerCv.wait_for(lock, m_timerInterval, [this] {
                    return m_stopping.load(std::memory_order_acquire) || m_timerWakeRequested;
                });
                m_timerWakeRequested = false;
                if (m_stopping.load(std::memory_order_acquire)) return;
            }
            scheduleTick();
        }
    });
}

void ReactiveTattooCoordinator::stopBackgroundTimer() {
    {
        std::scoped_lock lock(m_timerMutex);
        m_stopping.store(true, std::memory_order_release);
        m_timerWakeRequested = true;
    }
    m_timerCv.notify_all();
    if (m_timerThread.joinable()) {
        m_timerThread.join();
    }
}

void ReactiveTattooCoordinator::wakeTimer() noexcept {
    {
        std::scoped_lock lock(m_timerMutex);
        m_timerWakeRequested = true;
    }
    m_timerCv.notify_all();
}

void ReactiveTattooCoordinator::scheduleTick() {
    if (!m_bindings.scheduleOnGameThread) {
        tickOnGameThread();
        return;
    }
    if (m_stopping.load(std::memory_order_acquire)) return;
    bool expected = false;
    if (!m_tickInFlight.compare_exchange_strong(expected, true)) {
        return;
    }
    try {
        m_bindings.scheduleOnGameThread([this] {
            struct Guard {
                std::atomic_bool& flag;
                ~Guard() { flag.store(false, std::memory_order_release); }
            } guard{m_tickInFlight};
            if (m_stopping.load(std::memory_order_acquire)) return;
            try { tickOnGameThread(); } catch (...) {}
        });
    } catch (...) {
        m_tickInFlight.store(false, std::memory_order_release);
    }
}

void ReactiveTattooCoordinator::scheduleRestore(ReactiveSlotKey key) {
    if (!m_bindings.scheduleOnGameThread) {
        restoreSlotBaselineOnGameThread(key);
        return;
    }
    if (m_stopping.load(std::memory_order_acquire)) return;
    try {
        m_bindings.scheduleOnGameThread([this, key] {
            if (m_stopping.load(std::memory_order_acquire)) return;
            try { restoreSlotBaselineOnGameThread(key); } catch (...) {}
        });
    } catch (...) {}
}

}  // namespace stui::reactive
