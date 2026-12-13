#pragma once

#include "integrations/SLOArousedProvider.h"
#include "reactive/ReactiveSlotStore.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace stui::reactive {

enum class ReactiveBaselineLookupStatus {
    matched,
    emptyOrReplaced,
    unavailable,
};

struct ReactiveBaselineLookupResult {
    ReactiveBaselineLookupStatus status{ReactiveBaselineLookupStatus::unavailable};
    ReactiveTattooBinding binding;
    ReactiveVisualState visual;
};

struct ReactiveNodeTarget {
    std::uintptr_t actor{};
    std::uintptr_t material{};
    std::string nodeName;

    bool operator==(const ReactiveNodeTarget&) const = default;
};

struct ReactiveCoordinatorBindings {
    std::function<ReactiveBaselineLookupResult(
        std::uint32_t actorFormId, core::TattooArea area, std::int32_t slot)>
        querySlotBaseline;
    std::function<std::optional<ReactiveNodeTarget>(
        std::uint32_t actorFormId, core::TattooArea area, std::int32_t slot)>
        resolveNode;
    std::function<bool(const ReactiveNodeTarget& target, const ReactiveVisualState& visual)>
        writeScalars;
    std::function<bool(std::uint32_t actorFormId, core::TattooArea area, std::int32_t slot)>
        isSlotPaused;
    std::function<bool()> isVisualBackendReady;
    std::function<bool()> isGameActive;
    std::function<void(std::function<void()>)> scheduleOnGameThread;
};

// Coordinates low-frequency, non-persistent SKEE reactive tattoo updates for the Player.
// Zero CPU when disabled or when no reactive slots are enabled.
class ReactiveTattooCoordinator {
public:
    ReactiveTattooCoordinator(
        const integrations::IArousalProvider& provider,
        ReactiveCoordinatorBindings bindings);
    ~ReactiveTattooCoordinator();

    ReactiveTattooCoordinator(const ReactiveTattooCoordinator&) = delete;
    ReactiveTattooCoordinator& operator=(const ReactiveTattooCoordinator&) = delete;

    [[nodiscard]] bool isAvailable() const noexcept;
    [[nodiscard]] bool supportsArousalGain() const noexcept;
    [[nodiscard]] std::optional<float> playerArousal() const;
    void requestArousalRefresh();
    [[nodiscard]] std::optional<ReactiveSlotRule> ruleForSlot(ReactiveSlotKey key) const;
    [[nodiscard]] ReactiveSlotStore& store() noexcept { return m_store; }
    [[nodiscard]] const ReactiveSlotStore& store() const noexcept { return m_store; }

    bool setRule(ReactiveSlotRule rule);
    bool removeRule(ReactiveSlotKey key);

    void invalidateBaselines();
    void onGameSessionReset();
    void onCoSaveLoaded();

    void tickOnGameThread();
    void restoreSlotBaselineOnGameThread(ReactiveSlotKey key);

    void startBackgroundTimer(std::chrono::milliseconds interval = std::chrono::milliseconds(1000));
    void stopBackgroundTimer();

private:
    struct SlotRuntimeState {
        bool hasBaseline{};
        bool baselineStale{};
        ReactiveVisualState baseline;
        bool hasApplied{};
        ReactiveVisualState lastApplied;
        std::uintptr_t lastMaterial{};
        bool hasAppliedArousalEffect{};
        float appliedArousalPerHour{0.0F};
    };

    void wakeTimer() noexcept;
    void scheduleTick();
    void scheduleRestore(ReactiveSlotKey key);

    const integrations::IArousalProvider& m_provider;
    ReactiveCoordinatorBindings m_bindings;
    ReactiveSlotStore m_store;

    mutable std::mutex m_stateMutex;
    std::map<ReactiveSlotKey, SlotRuntimeState> m_runtimeStates;
    std::optional<float> m_lastPlayerArousal;

    std::atomic_bool m_tickInFlight{};
    std::atomic_bool m_stopping{};
    std::mutex m_timerMutex;
    std::condition_variable m_timerCv;
    std::chrono::milliseconds m_timerInterval{1000};
    bool m_timerWakeRequested{};
    std::jthread m_timerThread;
};

}  // namespace stui::reactive
