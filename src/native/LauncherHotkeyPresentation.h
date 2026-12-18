#pragma once

#include "integrations/KeybindConflictBridge.h"
#include "keybind/FreeKeyFinder.h"
#include "keybind/KeyCode.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace stui::native {

class HotkeyCaptureSession {
public:
    void begin() noexcept;
    void cancel() noexcept;
    [[nodiscard]] bool isCapturing() const noexcept;

    void submitKeyboardScanCode(std::uint32_t dxScanCode) noexcept;
    [[nodiscard]] std::optional<std::uint32_t> consumePendingScanCode() noexcept;

private:
    std::atomic<bool> capturing_{false};
    mutable std::mutex mutex_;
    std::optional<std::uint32_t> pendingScanCode_;
};

enum class KeyTileVisualRole : std::uint8_t {
    DisabledSystem = 0,
    ActiveCurrent = 1,
    Free = 2,
    Caution = 3,
    ModUsed = 4,
    VanillaOrConflict = 5,
};

struct KeyTilePresentation {
    KeyTileVisualRole role{KeyTileVisualRole::Free};
    bool interactive{true};
    bool dimmed{false};
    std::string statusKey;
};

enum class HotkeyBannerTone : std::uint8_t {
    Unbound = 0,
    Free = 1,
    Warning = 2,
    OrangeUsed = 3,
    Critical = 4,
    Scanning = 5,
    Failed = 6,
};

struct HotkeyStatusBanner {
    HotkeyBannerTone tone{HotkeyBannerTone::Unbound};
    std::string backendKey;
    std::string headlineKey;
    std::string primaryTarget;
    std::size_t conflictCount{0};
    std::size_t totalBindings{0};
    std::string errorDetail;
    bool canRescan{true};
};

enum class CandidateSelectionOutcome : std::uint8_t {
    Ignored = 0,
    Cancelled = 1,
    ClearedToNone = 2,
    AppliedImmediately = 3,
    OpenedConflictGuard = 4,
};

[[nodiscard]] bool isNonBindableSystemKey(std::uint32_t dxScanCode) noexcept;
[[nodiscard]] std::string formatKeyDisplayName(std::optional<std::uint32_t> dxScanCode);
[[nodiscard]] bool shouldTriggerConflictGuard(
    std::uint32_t dxScanCode,
    const integrations::KeyEvaluation& evaluation) noexcept;

[[nodiscard]] KeyTilePresentation classifyKeyboardTile(
    std::uint32_t dxScanCode,
    const keybind::KeyStatusSummary* summary,
    std::optional<std::uint32_t> currentHotkey,
    bool highlightFreeOnly);

[[nodiscard]] HotkeyStatusBanner buildHotkeyStatusBanner(
    const integrations::HotkeyConflictSnapshot& snapshot);

[[nodiscard]] std::string formatConflictSummaryLine(
    const integrations::KeyConflictItem& item);

class LauncherHotkeyController {
public:
    void startCapture(HotkeyCaptureSession* session = nullptr) noexcept;
    void cancelCapture(HotkeyCaptureSession* session = nullptr) noexcept;

    void openVisualKeyboard(bool highlightFreeOnly = false) noexcept;
    void closeVisualKeyboard() noexcept;
    void setHighlightFreeOnly(bool enabled) noexcept;

    using EvaluateKeyFn = std::function<integrations::KeyEvaluation(std::uint32_t)>;
    using CommitKeyFn = std::function<bool(std::optional<std::uint32_t>)>;

    CandidateSelectionOutcome handleCapturedKey(
        std::uint32_t dxScanCode,
        const EvaluateKeyFn& evaluateKey,
        const CommitKeyFn& commitKey,
        HotkeyCaptureSession* session = nullptr);

    CandidateSelectionOutcome selectCandidateKey(
        std::uint32_t dxScanCode,
        const EvaluateKeyFn& evaluateKey,
        const CommitKeyFn& commitKey);

    bool confirmUseAnyway(const CommitKeyFn& commitKey);
    void choosePickFreeKeyFromGuard() noexcept;
    void cancelConflictGuard() noexcept;
    bool clearHotkey(const CommitKeyFn& commitKey, HotkeyCaptureSession* session = nullptr);

    [[nodiscard]] bool capturingKey() const noexcept { return capturingKey_; }
    [[nodiscard]] bool visualKeyboardOpen() const noexcept { return visualKeyboardOpen_; }
    [[nodiscard]] bool highlightFreeOnly() const noexcept { return highlightFreeOnly_; }
    [[nodiscard]] bool conflictGuardOpen() const noexcept { return conflictGuardOpen_; }
    [[nodiscard]] bool saveFailed() const noexcept { return saveFailed_; }
    [[nodiscard]] std::optional<std::uint32_t> pendingCandidateKey() const noexcept {
        return pendingCandidateKey_;
    }
    [[nodiscard]] const integrations::KeyEvaluation& pendingEvaluation() const noexcept {
        return pendingEvaluation_;
    }

private:
    bool capturingKey_{false};
    bool visualKeyboardOpen_{false};
    bool highlightFreeOnly_{false};
    bool conflictGuardOpen_{false};
    bool saveFailed_{false};
    std::optional<std::uint32_t> pendingCandidateKey_;
    integrations::KeyEvaluation pendingEvaluation_{};
};

}  // namespace stui::native
