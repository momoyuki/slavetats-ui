#include "native/LauncherHotkeyPresentation.h"

#include <format>

namespace stui::native {
namespace {

constexpr std::uint32_t kScanEsc = 0x01;
constexpr std::uint32_t kScanBackspace = 0x0E;
constexpr std::uint32_t kScanNumLock = 0x45;
constexpr std::uint32_t kScanScrollLock = 0x46;
constexpr std::uint32_t kScanPrtSc = 0xB7;
constexpr std::uint32_t kScanPause = 0xC5;
constexpr std::uint32_t kScanDelete = 0xD3;
constexpr std::uint32_t kScanLWin = 0xDB;
constexpr std::uint32_t kScanRWin = 0xDC;
constexpr std::uint32_t kScanAppsMenu = 0xDD;

std::string formatPrimaryTarget(const integrations::KeyConflictItem& item) {
    if (item.actionName.empty()) {
        return item.modName;
    }
    if (item.modName.empty()) {
        return item.actionName;
    }
    return item.modName + " - " + item.actionName;
}

const char* backendLabelKey(integrations::ScannerBackendMode mode) noexcept {
    switch (mode) {
    case integrations::ScannerBackendMode::Tier2Linked:
        return "Tier 2: KeybindInspector Live";
    case integrations::ScannerBackendMode::Tier1Embedded:
        return "Tier 1: Embedded Passive";
    case integrations::ScannerBackendMode::Uninitialized:
    default:
        return "Scanner initializing";
    }
}

}  // namespace

void HotkeyCaptureSession::begin() noexcept {
    {
        const std::scoped_lock lock(mutex_);
        pendingScanCode_.reset();
    }
    capturing_.store(true, std::memory_order_release);
}

void HotkeyCaptureSession::cancel() noexcept {
    capturing_.store(false, std::memory_order_release);
    const std::scoped_lock lock(mutex_);
    pendingScanCode_.reset();
}

bool HotkeyCaptureSession::isCapturing() const noexcept {
    return capturing_.load(std::memory_order_acquire);
}

void HotkeyCaptureSession::submitKeyboardScanCode(std::uint32_t dxScanCode) noexcept {
    if (!isCapturing() || dxScanCode == 0) {
        return;
    }
    const std::scoped_lock lock(mutex_);
    if (!pendingScanCode_) {
        pendingScanCode_ = dxScanCode;
    }
}

std::optional<std::uint32_t> HotkeyCaptureSession::consumePendingScanCode() noexcept {
    const std::scoped_lock lock(mutex_);
    auto result = pendingScanCode_;
    pendingScanCode_.reset();
    return result;
}

bool isNonBindableSystemKey(std::uint32_t dxScanCode) noexcept {
    return keybind::isModifierScanCode(dxScanCode) ||
        dxScanCode == kScanEsc ||
        dxScanCode == kScanNumLock ||
        dxScanCode == kScanScrollLock ||
        dxScanCode == kScanPrtSc ||
        dxScanCode == kScanPause ||
        dxScanCode == kScanLWin ||
        dxScanCode == kScanRWin ||
        dxScanCode == kScanAppsMenu;
}

std::string formatKeyDisplayName(std::optional<std::uint32_t> dxScanCode) {
    if (!dxScanCode || *dxScanCode == 0) {
        return "None";
    }
    if (const auto desc = keybind::findByDxScanCode(*dxScanCode)) {
        return std::string(desc->canonicalName);
    }
    return std::format("DIK 0x{:X}", *dxScanCode);
}

bool shouldTriggerConflictGuard(
    std::uint32_t dxScanCode,
    const integrations::KeyEvaluation& evaluation) noexcept {
    if (!evaluation.conflicts.empty()) {
        return true;
    }
    if (keybind::isReservedSystemKey(dxScanCode)) {
        return true;
    }
    return evaluation.occupancy != keybind::KeyOccupancyStatus::Free;
}

KeyTilePresentation classifyKeyboardTile(
    std::uint32_t dxScanCode,
    const keybind::KeyStatusSummary* summary,
    std::optional<std::uint32_t> currentHotkey,
    bool highlightFreeOnly) {
    if (isNonBindableSystemKey(dxScanCode)) {
        return KeyTilePresentation{
            .role = KeyTileVisualRole::DisabledSystem,
            .interactive = false,
            .dimmed = true,
            .statusKey = "System or modifier key (not bindable)",
        };
    }

    const bool isCurrent = currentHotkey && *currentHotkey == dxScanCode;
    const auto occupancy = summary ? summary->status : keybind::KeyOccupancyStatus::Free;

    if (isCurrent) {
        return KeyTilePresentation{
            .role = KeyTileVisualRole::ActiveCurrent,
            .interactive = true,
            .dimmed = false,
            .statusKey = "Your current hotkey",
        };
    }

    KeyTilePresentation result;
    switch (occupancy) {
    case keybind::KeyOccupancyStatus::Free:
        result.role = KeyTileVisualRole::Free;
        result.statusKey = "Free key";
        break;
    case keybind::KeyOccupancyStatus::MenuOnlyUsed:
    case keybind::KeyOccupancyStatus::PossibleConflict:
        result.role = KeyTileVisualRole::Caution;
        result.statusKey = "Menu-only or possible overlap";
        break;
    case keybind::KeyOccupancyStatus::ModUsed:
        result.role = KeyTileVisualRole::ModUsed;
        result.statusKey = "Used by another mod";
        break;
    case keybind::KeyOccupancyStatus::VanillaUsed:
    case keybind::KeyOccupancyStatus::ReservedSystem:
    case keybind::KeyOccupancyStatus::Conflicted:
    default:
        result.role = KeyTileVisualRole::VanillaOrConflict;
        result.statusKey = "Vanilla control or conflict detected";
        break;
    }

    if (highlightFreeOnly && occupancy != keybind::KeyOccupancyStatus::Free) {
        result.interactive = false;
        result.dimmed = true;
    }
    return result;
}

HotkeyStatusBanner buildHotkeyStatusBanner(
    const integrations::HotkeyConflictSnapshot& snapshot) {
    HotkeyStatusBanner banner;
    banner.backendKey = backendLabelKey(snapshot.backend);
    banner.totalBindings = snapshot.totalBindings;
    banner.canRescan = snapshot.scanState != integrations::ScanLifecycleState::Scanning;

    if (snapshot.scanState == integrations::ScanLifecycleState::Scanning) {
        banner.tone = HotkeyBannerTone::Scanning;
        banner.headlineKey = "Scanning installed mod keybinds...";
        return banner;
    }
    if (snapshot.scanState == integrations::ScanLifecycleState::Failed) {
        banner.tone = HotkeyBannerTone::Failed;
        banner.headlineKey = "Keybind scan failed.";
        banner.errorDetail = snapshot.lastError;
        return banner;
    }
    if (!snapshot.currentHotkey || *snapshot.currentHotkey == 0) {
        banner.tone = HotkeyBannerTone::Unbound;
        banner.headlineKey = "No hotkey assigned. Use Bind Key or Browse Free Keys.";
        return banner;
    }

    const auto& eval = snapshot.currentHotkeyEvaluation;
    banner.conflictCount = eval.conflicts.size();
    if (!eval.conflicts.empty()) {
        banner.primaryTarget = formatPrimaryTarget(eval.conflicts.front());
    }

    if (eval.highestSeverity == keybind::ConflictSeverity::Critical ||
        eval.occupancy == keybind::KeyOccupancyStatus::ReservedSystem ||
        eval.occupancy == keybind::KeyOccupancyStatus::Conflicted) {
        banner.tone = HotkeyBannerTone::Critical;
        banner.headlineKey = "Critical conflict detected";
        return banner;
    }
    if (eval.highestSeverity == keybind::ConflictSeverity::VanillaOverlap ||
        eval.occupancy == keybind::KeyOccupancyStatus::VanillaUsed ||
        eval.occupancy == keybind::KeyOccupancyStatus::ModUsed) {
        banner.tone = HotkeyBannerTone::OrangeUsed;
        banner.headlineKey = "Hotkey overlaps another binding";
        return banner;
    }
    if (eval.highestSeverity == keybind::ConflictSeverity::Possible ||
        eval.occupancy == keybind::KeyOccupancyStatus::MenuOnlyUsed ||
        eval.occupancy == keybind::KeyOccupancyStatus::PossibleConflict ||
        !eval.conflicts.empty()) {
        banner.tone = HotkeyBannerTone::Warning;
        banner.headlineKey = "Possible menu or heuristic overlap";
        return banner;
    }

    banner.tone = HotkeyBannerTone::Free;
    banner.headlineKey = "No conflicts detected";
    return banner;
}

std::string formatConflictSummaryLine(const integrations::KeyConflictItem& item) {
    std::string line = formatPrimaryTarget(item);
    if (!item.reason.empty()) {
        line += " (";
        line += item.reason;
        line += ")";
    }
    return line;
}

void LauncherHotkeyController::startCapture(HotkeyCaptureSession* session) noexcept {
    capturingKey_ = true;
    conflictGuardOpen_ = false;
    pendingCandidateKey_.reset();
    saveFailed_ = false;
    if (session) {
        session->begin();
    }
}

void LauncherHotkeyController::cancelCapture(HotkeyCaptureSession* session) noexcept {
    capturingKey_ = false;
    if (session) {
        session->cancel();
    }
}

void LauncherHotkeyController::openVisualKeyboard(bool highlightFreeOnly) noexcept {
    visualKeyboardOpen_ = true;
    highlightFreeOnly_ = highlightFreeOnly;
    saveFailed_ = false;
}

void LauncherHotkeyController::closeVisualKeyboard() noexcept {
    visualKeyboardOpen_ = false;
}

void LauncherHotkeyController::setHighlightFreeOnly(bool enabled) noexcept {
    highlightFreeOnly_ = enabled;
}

CandidateSelectionOutcome LauncherHotkeyController::handleCapturedKey(
    std::uint32_t dxScanCode,
    const EvaluateKeyFn& evaluateKey,
    const CommitKeyFn& commitKey,
    HotkeyCaptureSession* session) {
    if (!capturingKey_) {
        return CandidateSelectionOutcome::Ignored;
    }
    if (dxScanCode == kScanEsc) {
        cancelCapture(session);
        return CandidateSelectionOutcome::Cancelled;
    }
    if (dxScanCode == kScanBackspace || dxScanCode == kScanDelete) {
        cancelCapture(session);
        if (commitKey) {
            saveFailed_ = !commitKey(std::nullopt);
        }
        return CandidateSelectionOutcome::ClearedToNone;
    }
    if (isNonBindableSystemKey(dxScanCode)) {
        return CandidateSelectionOutcome::Ignored;
    }

    cancelCapture(session);
    return selectCandidateKey(dxScanCode, evaluateKey, commitKey);
}

CandidateSelectionOutcome LauncherHotkeyController::selectCandidateKey(
    std::uint32_t dxScanCode,
    const EvaluateKeyFn& evaluateKey,
    const CommitKeyFn& commitKey) {
    if (isNonBindableSystemKey(dxScanCode)) {
        return CandidateSelectionOutcome::Ignored;
    }
    saveFailed_ = false;

    integrations::KeyEvaluation eval{};
    eval.dxScanCode = dxScanCode;
    if (evaluateKey) {
        eval = evaluateKey(dxScanCode);
    }

    if (shouldTriggerConflictGuard(dxScanCode, eval)) {
        pendingCandidateKey_ = dxScanCode;
        pendingEvaluation_ = std::move(eval);
        conflictGuardOpen_ = true;
        return CandidateSelectionOutcome::OpenedConflictGuard;
    }

    if (commitKey) {
        saveFailed_ = !commitKey(dxScanCode);
    }
    if (!saveFailed_) {
        visualKeyboardOpen_ = false;
    }
    return CandidateSelectionOutcome::AppliedImmediately;
}

bool LauncherHotkeyController::confirmUseAnyway(const CommitKeyFn& commitKey) {
    if (!pendingCandidateKey_) {
        conflictGuardOpen_ = false;
        return false;
    }
    const auto candidate = pendingCandidateKey_;
    bool ok = true;
    if (commitKey) {
        ok = commitKey(candidate);
    }
    saveFailed_ = !ok;
    conflictGuardOpen_ = false;
    pendingCandidateKey_.reset();
    if (ok) {
        visualKeyboardOpen_ = false;
    }
    return ok;
}

void LauncherHotkeyController::choosePickFreeKeyFromGuard() noexcept {
    conflictGuardOpen_ = false;
    pendingCandidateKey_.reset();
    visualKeyboardOpen_ = true;
    highlightFreeOnly_ = true;
}

void LauncherHotkeyController::cancelConflictGuard() noexcept {
    conflictGuardOpen_ = false;
    pendingCandidateKey_.reset();
}

bool LauncherHotkeyController::clearHotkey(
    const CommitKeyFn& commitKey,
    HotkeyCaptureSession* session) {
    cancelCapture(session);
    bool ok = true;
    if (commitKey) {
        ok = commitKey(std::nullopt);
    }
    saveFailed_ = !ok;
    return ok;
}

}  // namespace stui::native
