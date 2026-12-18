#pragma once

#include "KeybindInspectorAPI.h"
#include "keybind/FreeKeyFinder.h"
#include "keybind/KeybindModels.h"
#include "keybind/scanners/ScannerCommon.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace stui::integrations {

enum class ScannerBackendMode : std::uint8_t {
    Uninitialized = 0,
    Tier1Embedded = 1,
    Tier2Linked = 2,
};

enum class ScanLifecycleState : std::uint8_t {
    Idle = 0,
    Scanning = 1,
    Ready = 2,
    Failed = 3,
};

struct KeyConflictItem {
    keybind::ConflictSeverity severity{keybind::ConflictSeverity::None};
    keybind::KeySourceType source{keybind::KeySourceType::SksePluginHeuristic};
    keybind::ConfidenceLevel confidence{keybind::ConfidenceLevel::Heuristic};
    keybind::InputContextScope scope{keybind::InputContextScope::Gameplay};
    std::string modName;
    std::string actionName;
    std::string configPath;
    std::string reason;
};

struct KeyEvaluation {
    std::uint32_t dxScanCode{0};
    keybind::ConflictSeverity highestSeverity{keybind::ConflictSeverity::None};
    keybind::KeyOccupancyStatus occupancy{keybind::KeyOccupancyStatus::Free};
    std::vector<KeyConflictItem> conflicts;
};

struct HotkeyConflictSnapshot {
    ScannerBackendMode backend{ScannerBackendMode::Uninitialized};
    ScanLifecycleState scanState{ScanLifecycleState::Idle};
    std::uint64_t generation{0};
    std::uint64_t apiGeneration{0};
    std::size_t totalBindings{0};
    std::optional<std::uint32_t> currentHotkey;
    KeyEvaluation currentHotkeyEvaluation;
    std::vector<keybind::KeyStatusSummary> keyboardMap;
    std::vector<std::uint32_t> recommendedFreeKeys;
    std::string lastError;
};

struct KeybindBridgeDependencies {
    std::function<keybind::scanners::PassiveScanEnvironment()> makePassiveEnv;
    std::function<std::vector<keybind::KeyBindingEntry>()> scanVanillaControls;
    std::function<void(std::string_view)> onScanError;
    std::string selfModName{"SlaveTats UI"};
    std::string selfBindingId{"slavetats-ui:open-browser"};
    std::string selfActionName{"Open Tattoo Browser"};
    std::string selfConfigRelativePath{"skse/plugins/slavetatsui.json"};
};

// Coordinates Tier 2 external KeybindInspector API discovery and Tier 1
// embedded passive keybind conflict scanning off the UI render thread.
class KeybindConflictBridge {
public:
    explicit KeybindConflictBridge(KeybindBridgeDependencies deps = {});
    ~KeybindConflictBridge();

    KeybindConflictBridge(const KeybindConflictBridge&) = delete;
    KeybindConflictBridge& operator=(const KeybindConflictBridge&) = delete;

    // Attempts to bind an optional Tier 2 InterfaceV1 discovered over SKSE messaging.
    bool attachExternalApi(keybind::api::InterfaceV1* api) noexcept;

    // Synchronizes SlaveTats UI's active hotkey with the Tier 2 registry (if linked)
    // and refreshes currentHotkeyEvaluation using cached or external state.
    void notifyHotkeyChanged(std::optional<std::uint32_t> newKey);

    // Lazily triggers the first background scan when not yet initialized.
    // Safe to call from UI presentation: never performs I/O on the calling thread.
    void ensureStarted(std::optional<std::uint32_t> currentHotkey);

    // Requests an asynchronous rescan off the render thread.
    void requestRescanAsync(std::optional<std::uint32_t> currentHotkey);

    // Runs a synchronous scan on the calling thread (primarily for tests or shutdown-safe CLI tools).
    HotkeyConflictSnapshot runScanSynchronously(std::optional<std::uint32_t> currentHotkey);

    // Evaluates a candidate DXScanCode without performing disk I/O.
    [[nodiscard]] KeyEvaluation evaluateKey(std::uint32_t dxScanCode) const;

    [[nodiscard]] HotkeyConflictSnapshot snapshot() const;
    [[nodiscard]] bool isTier2Linked() const noexcept;

private:
    [[nodiscard]] HotkeyConflictSnapshot executeScan(std::optional<std::uint32_t> currentHotkey);
    [[nodiscard]] KeyEvaluation evaluateKeyFromTier2(
        keybind::api::InterfaceV1* api,
        std::uint32_t dxScanCode) const;
    [[nodiscard]] KeyEvaluation evaluateKeyFromEntries(
        const std::vector<keybind::KeyBindingEntry>& entries,
        std::uint32_t dxScanCode) const;
    void syncHotkeyWithTier2(
        keybind::api::InterfaceV1* api,
        std::optional<std::uint32_t> currentHotkey) const noexcept;

    KeybindBridgeDependencies deps_;

    mutable std::mutex mutex_;
    keybind::api::InterfaceV1* externalApi_{nullptr};
    std::vector<keybind::KeyBindingEntry> cachedTier1Entries_;
    HotkeyConflictSnapshot snapshot_;
    std::atomic_bool stopRequested_{false};
    std::thread worker_;
    bool scanStartedOnce_{false};
};

}  // namespace stui::integrations
