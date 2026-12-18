#include "native/LauncherHotkeyPresentation.h"

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

void expect(bool ok, std::string_view message) {
    if (!ok) {
        throw std::runtime_error(std::string(message));
    }
}

using stui::integrations::HotkeyConflictSnapshot;
using stui::integrations::KeyConflictItem;
using stui::integrations::KeyEvaluation;
using stui::integrations::ScanLifecycleState;
using stui::integrations::ScannerBackendMode;
using stui::native::CandidateSelectionOutcome;
using stui::native::HotkeyBannerTone;
using stui::native::HotkeyCaptureSession;
using stui::native::KeyTileVisualRole;
using stui::native::LauncherHotkeyController;
using stui::native::buildHotkeyStatusBanner;
using stui::native::classifyKeyboardTile;
using stui::native::formatKeyDisplayName;

void testCaptureSessionLifecycle() {
    HotkeyCaptureSession session;
    expect(!session.isCapturing(), "session starts idle");
    session.submitKeyboardScanCode(0x57);
    expect(!session.consumePendingScanCode().has_value(), "ignored when idle");

    session.begin();
    expect(session.isCapturing(), "begin enables capturing");
    session.submitKeyboardScanCode(0x57);
    session.submitKeyboardScanCode(0x58);
    expect(session.consumePendingScanCode() == std::optional<std::uint32_t>{0x57},
        "first submitted scan code wins until consumed");
    expect(!session.consumePendingScanCode().has_value(), "consume clears queue");

    session.submitKeyboardScanCode(0x3F);
    session.cancel();
    expect(!session.isCapturing(), "cancel disables capturing");
    expect(!session.consumePendingScanCode().has_value(), "cancel clears pending scan code");
}

void testControllerCaptureAndConflictGuardFlows() {
    LauncherHotkeyController controller;
    HotkeyCaptureSession session;
    std::optional<std::uint32_t> savedHotkey = 0x57;  // F11
    int commitCalls = 0;

    auto commit = [&](std::optional<std::uint32_t> nextKey) {
        ++commitCalls;
        savedHotkey = nextKey;
        return true;
    };

    auto eval = [](std::uint32_t scan) {
        KeyEvaluation ev{};
        ev.dxScanCode = scan;
        if (scan == 0x3F) {  // F5 QuickSave
            ev.highestSeverity = keybind::ConflictSeverity::Critical;
            ev.occupancy = keybind::KeyOccupancyStatus::ReservedSystem;
            ev.conflicts.push_back(KeyConflictItem{
                .severity = keybind::ConflictSeverity::Critical,
                .source = keybind::KeySourceType::VanillaControl,
                .modName = "Skyrim",
                .actionName = "QuickSave",
                .reason = "Reserved QuickSave key",
            });
        } else if (scan == 0x44) {  // F10 used by another mod
            ev.highestSeverity = keybind::ConflictSeverity::Possible;
            ev.occupancy = keybind::KeyOccupancyStatus::ModUsed;
            ev.conflicts.push_back(KeyConflictItem{
                .severity = keybind::ConflictSeverity::Possible,
                .source = keybind::KeySourceType::McmHelper,
                .modName = "RaceMenu",
                .actionName = "Open Menu",
            });
        }
        return ev;
    };

    // Modifiers are ignored without cancelling capture.
    controller.startCapture(&session);
    expect(controller.handleCapturedKey(0x2A, eval, commit, &session) == CandidateSelectionOutcome::Ignored,
        "LShift ignored during capture");
    expect(controller.capturingKey() && session.isCapturing(), "modifier keeps capture active");

    // Esc cancels capture cleanly.
    expect(controller.handleCapturedKey(0x01, eval, commit, &session) == CandidateSelectionOutcome::Cancelled,
        "Esc cancels capture");
    expect(!controller.capturingKey() && !session.isCapturing(), "capture stopped after Esc");
    expect(commitCalls == 0, "Esc does not commit");

    // Backspace / Del unbind to None.
    controller.startCapture(&session);
    expect(controller.handleCapturedKey(0x0E, eval, commit, &session) == CandidateSelectionOutcome::ClearedToNone,
        "Backspace unbinds hotkey");
    expect(!savedHotkey.has_value() && commitCalls == 1, "Backspace cleared saved hotkey");

    // Free key commits immediately.
    controller.startCapture(&session);
    expect(controller.handleCapturedKey(0x58, eval, commit, &session) == CandidateSelectionOutcome::AppliedImmediately,
        "Free F12 applies immediately");
    expect(savedHotkey == std::optional<std::uint32_t>{0x58}, "F12 committed");

    // Conflicted F5 opens Conflict Guard without committing yet.
    controller.startCapture(&session);
    expect(controller.handleCapturedKey(0x3F, eval, commit, &session) == CandidateSelectionOutcome::OpenedConflictGuard,
        "F5 triggers Conflict Guard");
    expect(controller.conflictGuardOpen(), "Conflict Guard open");
    expect(savedHotkey == std::optional<std::uint32_t>{0x58}, "F5 not yet committed");

    // Choose [Pick a Free Key] -> switches to visual keyboard with Highlight Free Only enabled.
    controller.choosePickFreeKeyFromGuard();
    expect(!controller.conflictGuardOpen(), "guard closed");
    expect(controller.visualKeyboardOpen() && controller.highlightFreeOnly(),
        "Pick a Free Key opens Visual Keyboard with free-only highlight");

    // Selecting conflicted mod key in visual keyboard also opens Conflict Guard, Cancel keeps old hotkey.
    expect(controller.selectCandidateKey(0x44, eval, commit) == CandidateSelectionOutcome::OpenedConflictGuard,
        "Occupied mod key opens Conflict Guard");
    controller.cancelConflictGuard();
    expect(!controller.conflictGuardOpen(), "Cancel closes Conflict Guard");
    expect(savedHotkey == std::optional<std::uint32_t>{0x58}, "Cancel leaves hotkey intact");

    // Re-select F5 and choose [Use Anyway].
    expect(controller.selectCandidateKey(0x3F, eval, commit) == CandidateSelectionOutcome::OpenedConflictGuard,
        "F5 opens guard again");
    expect(controller.confirmUseAnyway(commit), "Use Anyway commits");
    expect(savedHotkey == std::optional<std::uint32_t>{0x3F}, "F5 committed after override");
    expect(!controller.conflictGuardOpen() && !controller.visualKeyboardOpen(),
        "modals close after Use Anyway");

    // Save failure is preserved.
    auto failCommit = [](std::optional<std::uint32_t>) { return false; };
    controller.openVisualKeyboard(false);
    expect(controller.selectCandidateKey(0x57, eval, failCommit) == CandidateSelectionOutcome::AppliedImmediately,
        "selectCandidateKey attempts commit");
    expect(controller.saveFailed() && controller.visualKeyboardOpen(),
        "failed save keeps visual keyboard open and flags error");
}

void testKeyboardTileClassificationAndBanners() {
    expect(formatKeyDisplayName(std::nullopt) == "None", "nullopt formats as None");
    expect(formatKeyDisplayName(0x3F) == "F5", "F5 formats cleanly");

    const auto shiftTile = classifyKeyboardTile(0x2A, nullptr, 0x57, false);
    expect(shiftTile.role == KeyTileVisualRole::DisabledSystem && !shiftTile.interactive,
        "modifier key non-interactive");

    const auto currentTile = classifyKeyboardTile(0x57, nullptr, 0x57, true);
    expect(currentTile.role == KeyTileVisualRole::ActiveCurrent && currentTile.interactive,
        "current hotkey stays interactive even when highlighting free only");

    keybind::KeyStatusSummary modUsed{
        .dxScanCode = 0x44,
        .status = keybind::KeyOccupancyStatus::ModUsed,
    };
    const auto dimmedTile = classifyKeyboardTile(0x44, &modUsed, 0x57, true);
    expect(dimmedTile.role == KeyTileVisualRole::ModUsed && !dimmedTile.interactive && dimmedTile.dimmed,
        "Highlight Free Only dims and disables occupied key");

    const auto normalModTile = classifyKeyboardTile(0x44, &modUsed, 0x57, false);
    expect(normalModTile.interactive && !normalModTile.dimmed,
        "occupied key remains clickable when Highlight Free Only is off");

    HotkeyConflictSnapshot scanning{};
    scanning.backend = ScannerBackendMode::Tier1Embedded;
    scanning.scanState = ScanLifecycleState::Scanning;
    const auto scanBanner = buildHotkeyStatusBanner(scanning);
    expect(scanBanner.tone == HotkeyBannerTone::Scanning && !scanBanner.canRescan,
        "scanning disables Rescan");

    HotkeyConflictSnapshot crit{};
    crit.backend = ScannerBackendMode::Tier2Linked;
    crit.scanState = ScanLifecycleState::Ready;
    crit.currentHotkey = 0x3F;
    crit.totalBindings = 42;
    crit.currentHotkeyEvaluation = KeyEvaluation{
        .dxScanCode = 0x3F,
        .highestSeverity = keybind::ConflictSeverity::Critical,
        .occupancy = keybind::KeyOccupancyStatus::ReservedSystem,
        .conflicts = {KeyConflictItem{.modName = "Skyrim", .actionName = "QuickSave"}},
    };
    const auto critBanner = buildHotkeyStatusBanner(crit);
    expect(critBanner.tone == HotkeyBannerTone::Critical &&
        critBanner.backendKey == "Tier 2: KeybindInspector Live" &&
        critBanner.primaryTarget == "Skyrim - QuickSave" &&
        critBanner.canRescan,
        "critical banner surfaces Tier 2 and target");
}

}  // namespace

int main() {
    testCaptureSessionLifecycle();
    testControllerCaptureAndConflictGuardFlows();
    testKeyboardTileClassificationAndBanners();
    return 0;
}
