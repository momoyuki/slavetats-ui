#include "native/NativeSlotWorkflowRuntime.h"

#include <chrono>
#include <expected>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using stui::core::ApplyTattooRequest;
using stui::core::ApplyTattooSuccess;
using stui::core::RemoveTattooRequest;
using stui::core::RemoveTattooSuccess;
using stui::core::ServiceErrorCode;
using stui::core::SetTattooLockedRequest;
using stui::core::SetTattooLockedSuccess;
using stui::core::SlotOccupancy;
using stui::core::TattooArea;
using stui::core::TattooSlot;
using stui::core::TattooSlots;
using stui::core::UpdateTattooAppearanceMode;
using stui::core::UpdateTattooAppearanceRequest;
using stui::core::UpdateTattooAppearanceResult;
using stui::core::UpdateTattooAppearanceSuccess;
using stui::native::ActorTarget;
using stui::native::ActorTargetKind;
using stui::native::ActorTargetResult;
using stui::native::LivePreviewStatus;
using stui::native::NearbyActorRuntimeTag;
using stui::native::NearbyActorScanResult;
using stui::native::NearbyActorList;
using stui::native::NearbyActorCandidate;
using stui::native::LoadedActorScanResult;
using stui::native::LoadedActorList;
using stui::native::LoadedActorCandidate;
using stui::native::NativeCatalogBrowserModel;
using stui::native::NativeSlotTask;
using stui::native::NativeSlotWorkflowModel;
using stui::native::NativeSlotWorkflowRuntime;
using stui::native::SlotWorkflowScreen;
using stui::repository::TattooCatalog;
using stui::repository::TattooDefinition;
using namespace std::chrono_literals;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        throw std::runtime_error(std::string(message));
    }
}

TattooSlots bodySlots();

void catalogPreviewSerializesSelectionCloseAndSave() {
    NativeCatalogBrowserModel catalog([] { return stui::repository::TattooCatalogSnapshot{}; });
    NativeSlotWorkflowModel model(catalog);
    std::vector<NativeSlotTask> scheduled;
    int begins{}, paints{}, restores{}, commits{};
    bool failFirstBegin = true;
    auto now = std::chrono::steady_clock::time_point{};
    std::vector<stui::core::CatalogPreviewCommitRequest> saveRequests;
    NativeSlotWorkflowRuntime runtime(
        model,
        []() -> ActorTargetResult { return ActorTarget{}; },
        [](std::uint32_t actor, TattooArea area) {
            auto slots = bodySlots(); slots.actorFormId = actor; slots.area = area;
            return stui::core::TattooSlotsResult(std::move(slots));
        },
        [](const ApplyTattooRequest&) -> stui::core::ApplyTattooResult {
            return std::unexpected(stui::core::ServiceError{ServiceErrorCode::applyFailed,
                "Legacy Apply must not run"});
        },
        [](const RemoveTattooRequest&) -> stui::core::RemoveTattooResult {
            return std::unexpected(stui::core::ServiceError{ServiceErrorCode::removeFailed,
                "unused"});
        },
        [](const UpdateTattooAppearanceRequest&) -> UpdateTattooAppearanceResult {
            return std::unexpected(stui::core::ServiceError{ServiceErrorCode::updateFailed,
                "unused"});
        },
        [](const SetTattooLockedRequest&) -> stui::core::SetTattooLockedResult {
            return std::unexpected(stui::core::ServiceError{ServiceErrorCode::lockFailed,
                "unused"});
        },
        [&scheduled](NativeSlotTask task) { scheduled.push_back(std::move(task)); },
        [&now] { return now; },
        {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
        [&begins, &failFirstBegin](const stui::core::CatalogPreviewBeginRequest& request)
            -> stui::core::CatalogPreviewBeginResult {
            expect(request.actorFormId == 0x14 && request.slot == 0,
                "begin must target selected Player slot");
            if (failFirstBegin) {
                failFirstBegin = false;
                return std::unexpected(stui::core::ServiceError{
                    ServiceErrorCode::previewUnavailable, "Visual target is unavailable"});
            }
            return stui::core::CatalogPreviewBeginSuccess{static_cast<std::uint64_t>(++begins)};
        },
        [&paints](const stui::core::CatalogPreviewPaintRequest& request)
            -> stui::core::CatalogPreviewPaintResult {
            ++paints;
            expect(request.candidate && request.candidate->name == "Mark",
                "click must paint the copied catalog candidate");
            return stui::core::CatalogPreviewPaintSuccess{};
        },
        [&restores, &begins](const stui::core::CatalogPreviewRestoreRequest& request)
            -> stui::core::CatalogPreviewRestoreResult {
            ++restores;
            expect(request.sessionId == static_cast<std::uint64_t>(begins),
                "Close must restore the exact preview session");
            return stui::core::CatalogPreviewRestoreSuccess{};
        },
        [&commits, &saveRequests](const stui::core::CatalogPreviewCommitRequest& request)
            -> stui::core::CatalogPreviewCommitResult {
            ++commits;
            saveRequests.push_back(request);
            if (commits == 1) return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::synchronizeFailed, "Synchronization failed",
                stui::core::MutationSideEffect::mayHaveOccurred});
            return stui::core::ApplyTattooSuccess{request.apply.actorFormId,
                request.apply.area, request.apply.slot, request.apply.section,
                request.apply.name};
        });
    std::size_t runCount{};
    const auto runNext = [&] {
        ++runCount;
        if (scheduled.empty())
            throw std::runtime_error("expected a scheduled preview task at step " +
                std::to_string(runCount));
        auto task = std::move(scheduled.front());
        scheduled.erase(scheduled.begin());
        task();
    };
    model.start(); runtime.pump(); runNext();
    expect(model.selectSlot(0), "empty slot should open catalog");
    runtime.pump(); expect(runtime.catalogPreviewStarting(), "begin should be scheduled");
    runNext();
    expect(!runtime.catalogPreviewActive() && runtime.catalogPreviewError() &&
        runtime.catalogPreviewError()->code == ServiceErrorCode::previewUnavailable,
        "failed begin should leave Browse open with a retryable error");
    runtime.pump();
    expect(scheduled.empty(), "failed begin must not spin without a user retry");
    runtime.retryCatalogPreview();
    runtime.pump();
    expect(runtime.catalogPreviewStarting(), "explicit retry should schedule another begin");
    runNext(); expect(runtime.catalogPreviewActive(), "retry should open preview");
    TattooDefinition mark;
    mark.section = "Pack"; mark.name = "Mark"; mark.area = "Body";
    mark.texturePath = "mark.dds"; mark.glow = 0x123456;
    runtime.pump();
    expect(scheduled.empty() && paints == 0,
        "open browser without a click must not paint an Actor tattoo");
    now += 6s;
    runtime.pump();
    expect(scheduled.empty() && paints == 0,
        "leaving the browser open without a click must never schedule a repaint");
    runtime.selectCatalogPreview(mark);
    expect(runtime.catalogPreviewIsPinned(mark), "clicked card should have a selected border");
    runtime.pump(); expect(paints == 0, "selection must wait for game-thread task");
    expect(!model.selectPlayerTarget(), "Actor switch must wait for preview cleanup");
    expect(runtime.closeCatalogPreview(false), "Cancel should request restoration");
    runNext(); expect(paints == 1, "in-flight selection should finish first");
    expect(!scheduled.empty(), "in-flight selection must schedule restoration after menu close");
    runNext();
    expect(restores == 1 && !runtime.catalogPreviewActive() &&
        model.screen() == SlotWorkflowScreen::currentSlots,
        "Cancel should restore before navigating away");
    expect(!runtime.catalogPreviewIsPinned(mark), "Cancel should clear the selected border");
    expect(!model.takeRecentTattooRequest(),
        "unsaved selection and Cancel must not enter Recently Used history");
    expect(model.selectSlot(0), "slot should reopen for pending-begin cancellation");
    runtime.pump();
    expect(runtime.catalogPreviewStarting(), "second begin should be queued");
    expect(runtime.closeCatalogPreview(false), "Cancel should cover a queued begin");
    runNext();
    expect(!scheduled.empty(), "cancelled begin should queue its own restore");
    runNext();
    expect(restores == 2 && !runtime.catalogPreviewActive() &&
        model.screen() == SlotWorkflowScreen::currentSlots &&
        !model.takeRecentTattooRequest(),
        "queued begin must restore without a selection or history write");
    expect(model.selectSlot(0), "slot should reopen after cancellation");
    runtime.pump(); runNext();
    runtime.selectCatalogPreview(mark);
    runtime.pump(); runNext();
    for (const auto elapsed : {499ms, 1ms, 5000ms, 30000ms}) {
        now += elapsed;
        runtime.pump();
        expect(scheduled.empty() && paints == 2,
            "idle selected catalog preview must not schedule automatic repaint at or after 500ms");
    }
    runtime.selectCatalogPreview(mark);
    runtime.pump();
    expect(scheduled.size() == 1 && paints == 2,
        "explicit click on the same selected card must schedule overwrite recovery");
    runNext();
    expect(paints == 3, "same-card click must repaint without an automatic timer");
    now += 5s;
    runtime.pump();
    expect(scheduled.empty() && paints == 3,
        "same-card recovery must not enable idle polling");
    runtime.setCatalogPreviewInk(0xABCDEF);
    runtime.pump();
    expect(scheduled.size() == 1 && paints == 3,
        "explicit Ink edit must still schedule a game-thread preview paint");
    runNext();
    expect(paints == 4 && runtime.catalogPreviewSelection()->color == 0xABCDEF,
        "explicit edit must paint the selected preview draft");
    now += 5s;
    runtime.pump();
    expect(scheduled.empty() && paints == 4,
        "explicit edit must not restart periodic repaint");
    expect(runtime.saveCatalogPreview(), "pinned tattoo should queue Save");
    runtime.pump(); runNext();
    expect(commits == 1 && runtime.catalogPreviewActive() &&
        runtime.catalogPreviewError() &&
        runtime.catalogPreviewError()->code == ServiceErrorCode::synchronizeFailed &&
        !model.takeRecentTattooRequest(),
        "failed synchronization should keep the Save retryable without history");
    expect(runtime.closeCatalogPreview(false), "Close may request a safe exit after failed Save");
    expect(restores == 2, "Close must not restore the pre-Save visual after a mutation");
    runtime.retryCatalogPreview();
    runtime.pump();
    expect(!scheduled.empty(), "retry should schedule synchronization-only Save");
    runNext();
    expect(commits == 2 && saveRequests.size() == 2 &&
        saveRequests[0].sessionId == saveRequests[1].sessionId &&
        saveRequests[0].sessionId == 3 &&
        saveRequests[0].apply.mode == stui::core::ApplyTattooMode::applyAndSynchronize &&
        saveRequests[1].apply.mode == stui::core::ApplyTattooMode::synchronizeOnly &&
        saveRequests[1].apply.name == "Mark" &&
        saveRequests[1].apply.appearance &&
        saveRequests[1].apply.appearance->glow == 0x123456 && restores == 2,
        "retry should synchronize the same saved tattoo without another mutation or restore");
    const auto history = model.takeRecentTattooRequest();
    expect(history && history->kind == stui::native::RecentTattooRequestKind::record &&
        history->identity && history->identity->name == "Mark" &&
        history->identity->area == TattooArea::body,
        "successful Save should record exactly the selected tattoo");
    runtime.pump(); runNext();
    now += 2s;
    runtime.pump();
    expect(scheduled.empty() && paints == 4,
        "completed Save must leave no idle preview paint");

    expect(model.selectSlot(0), "slot should reopen before world invalidation");
    runtime.pump();
    expect(runtime.catalogPreviewStarting(), "new preview begin should be queued");
    const int previousBegins = begins;
    runtime.invalidateCatalogPreview();
    runNext();
    expect(begins == previousBegins && !runtime.catalogPreviewStarting() &&
        !runtime.catalogPreviewActive() && !runtime.catalogPreviewError(),
        "queued preview begin must not touch a new game world after invalidation");
}

void catalogPreviewSlotConflictOnCloseAbandonsWithoutDeadlock() {
    NativeCatalogBrowserModel catalog([] { return stui::repository::TattooCatalogSnapshot{}; });
    NativeSlotWorkflowModel model(catalog);
    std::vector<NativeSlotTask> scheduled;
    int begins{}, paints{}, restores{}, foreignWrites{};
    bool slotChanged{};
    auto now = std::chrono::steady_clock::time_point{};
    NativeSlotWorkflowRuntime runtime(
        model,
        []() -> ActorTargetResult { return ActorTarget{}; },
        [](std::uint32_t actor, TattooArea area) {
            auto slots = bodySlots(); slots.actorFormId = actor; slots.area = area;
            return stui::core::TattooSlotsResult(std::move(slots));
        },
        [](const ApplyTattooRequest&) -> stui::core::ApplyTattooResult {
            return std::unexpected(stui::core::ServiceError{ServiceErrorCode::applyFailed, "unused"});
        },
        [](const RemoveTattooRequest&) -> stui::core::RemoveTattooResult {
            return std::unexpected(stui::core::ServiceError{ServiceErrorCode::removeFailed, "unused"});
        },
        [](const UpdateTattooAppearanceRequest&) -> UpdateTattooAppearanceResult {
            return std::unexpected(stui::core::ServiceError{ServiceErrorCode::updateFailed, "unused"});
        },
        [](const SetTattooLockedRequest&) -> stui::core::SetTattooLockedResult {
            return std::unexpected(stui::core::ServiceError{ServiceErrorCode::lockFailed, "unused"});
        },
        [&scheduled](NativeSlotTask task) { scheduled.push_back(std::move(task)); },
        [&now] { return now; },
        {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
        [&begins](const stui::core::CatalogPreviewBeginRequest&)
            -> stui::core::CatalogPreviewBeginResult {
            return stui::core::CatalogPreviewBeginSuccess{static_cast<std::uint64_t>(++begins)};
        },
        [&paints, &slotChanged, &foreignWrites](const stui::core::CatalogPreviewPaintRequest&)
            -> stui::core::CatalogPreviewPaintResult {
            ++paints;
            if (slotChanged) {
                return std::unexpected(stui::core::ServiceError{
                    ServiceErrorCode::previewConflict, "The selected slot changed during preview"});
            }
            return stui::core::CatalogPreviewPaintSuccess{};
        },
        [&restores, &slotChanged, &foreignWrites](const stui::core::CatalogPreviewRestoreRequest&)
            -> stui::core::CatalogPreviewRestoreResult {
            ++restores;
            if (slotChanged) {
                return std::unexpected(stui::core::ServiceError{
                    ServiceErrorCode::previewConflict, "The selected slot changed during preview"});
            }
            ++foreignWrites;
            return stui::core::CatalogPreviewRestoreSuccess{};
        },
        {});
    const auto runNext = [&] {
        if (scheduled.empty()) throw std::runtime_error("expected a scheduled task");
        auto task = std::move(scheduled.front());
        scheduled.erase(scheduled.begin());
        task();
    };

    TattooDefinition mark;
    mark.section = "Pack"; mark.name = "Mark"; mark.area = "Body"; mark.texturePath = "mark.dds";

    // Part 1: Painted -> slot changes -> Undo fails with previewConflict -> Cancel exits cleanly + refreshes slots.
    model.start(); runtime.pump(); runNext();
    expect(model.selectSlot(0), "slot 0 should open catalog");
    runtime.pump(); runNext();
    expect(runtime.catalogPreviewActive(), "preview should be active");
    runtime.selectCatalogPreview(mark);
    runtime.pump(); runNext();
    expect(paints == 1, "initial paint should succeed");

    slotChanged = true;
    runtime.undoCatalogPreview();
    runtime.pump(); runNext();
    expect(paints == 2 && runtime.catalogPreviewActive() && runtime.catalogPreviewError() &&
        runtime.catalogPreviewError()->code == ServiceErrorCode::previewConflict,
        "Undo after slot change should surface previewConflict without writing");
    expect(runtime.closeCatalogPreview(false), "Cancel should schedule restore check");
    runtime.pump(); runNext();
    expect(restores == 1 && foreignWrites == 0,
        "Cancel after slot change must not write to the foreign slot");
    expect(!runtime.catalogPreviewActive() && !runtime.catalogPreviewError(),
        "previewConflict on Cancel must clear preview active state and error");
    expect(model.screen() == SlotWorkflowScreen::currentSlots,
        "previewConflict on Cancel must return to Current Slots");
    expect(!model.takeMenuCloseRequest(),
        "Cancel must not request menu close");
    expect(model.takeSlotQuery().has_value(),
        "previewConflict on Cancel must request a fresh slot refresh");
    expect(model.selectPlayerTarget(),
        "returning from conflicted preview must unlock Actor target switching");

    // Part 2: Painted -> slot changes -> Close / [X] / Hotkey exits menu cleanly without deadlock.
    runtime.pump(); runNext();  // drain query from selectPlayerTarget
    slotChanged = false;
    expect(model.selectSlot(0), "slot 0 should reopen after conflict abandonment");
    runtime.pump(); runNext();
    expect(runtime.catalogPreviewActive(), "second preview should become active");
    runtime.selectCatalogPreview(mark);
    runtime.pump(); runNext();

    slotChanged = true;
    expect(runtime.closeCatalogPreview(true), "Close/Hotkey should schedule restore check");
    runtime.pump(); runNext();
    expect(restores == 2 && foreignWrites == 0,
        "Close/Hotkey after slot change must not write to the foreign slot");
    expect(!runtime.catalogPreviewActive() && !runtime.catalogPreviewError(),
        "previewConflict on Close/Hotkey must clear preview state");
    expect(model.screen() == SlotWorkflowScreen::currentSlots,
        "previewConflict on Close/Hotkey must leave Browse");
    expect(model.takeMenuCloseRequest(),
        "previewConflict on Close/Hotkey must request menu close cleanly");
}

void catalogPreviewRestoreFailureAllowsRetryAndSecondCloseAbandons() {
    NativeCatalogBrowserModel catalog([] { return stui::repository::TattooCatalogSnapshot{}; });
    NativeSlotWorkflowModel model(catalog);
    std::vector<NativeSlotTask> scheduled;
    int begins{}, paints{}, restores{}, commits{}, invalidations{};
    std::vector<stui::core::ApplyTattooMode> commitModes;
    bool failRestore = true;
    auto now = std::chrono::steady_clock::time_point{};
    NativeSlotWorkflowRuntime runtime(
        model,
        []() -> ActorTargetResult { return ActorTarget{}; },
        [](std::uint32_t actor, TattooArea area) {
            auto slots = bodySlots(); slots.actorFormId = actor; slots.area = area;
            return stui::core::TattooSlotsResult(std::move(slots));
        },
        [](const ApplyTattooRequest&) -> stui::core::ApplyTattooResult {
            return std::unexpected(stui::core::ServiceError{ServiceErrorCode::applyFailed, "unused"});
        },
        [](const RemoveTattooRequest&) -> stui::core::RemoveTattooResult {
            return std::unexpected(stui::core::ServiceError{ServiceErrorCode::removeFailed, "unused"});
        },
        [](const UpdateTattooAppearanceRequest&) -> UpdateTattooAppearanceResult {
            return std::unexpected(stui::core::ServiceError{ServiceErrorCode::updateFailed, "unused"});
        },
        [](const SetTattooLockedRequest&) -> stui::core::SetTattooLockedResult {
            return std::unexpected(stui::core::ServiceError{ServiceErrorCode::lockFailed, "unused"});
        },
        [&scheduled](NativeSlotTask task) { scheduled.push_back(std::move(task)); },
        [&now] { return now; },
        {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
        [&begins](const stui::core::CatalogPreviewBeginRequest&)
            -> stui::core::CatalogPreviewBeginResult {
            return stui::core::CatalogPreviewBeginSuccess{static_cast<std::uint64_t>(++begins)};
        },
        [&paints](const stui::core::CatalogPreviewPaintRequest&)
            -> stui::core::CatalogPreviewPaintResult {
            ++paints;
            return stui::core::CatalogPreviewPaintSuccess{};
        },
        [&restores, &failRestore](const stui::core::CatalogPreviewRestoreRequest&)
            -> stui::core::CatalogPreviewRestoreResult {
            ++restores;
            if (failRestore) {
                return std::unexpected(stui::core::ServiceError{
                    ServiceErrorCode::previewFailed, "Catalog preview restore failed"});
            }
            return stui::core::CatalogPreviewRestoreSuccess{};
        },
        [&commits, &commitModes](const stui::core::CatalogPreviewCommitRequest& request)
            -> stui::core::CatalogPreviewCommitResult {
            ++commits;
            commitModes.push_back(request.apply.mode);
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::synchronizeFailed, "Synchronization failed",
                request.apply.mode == stui::core::ApplyTattooMode::applyAndSynchronize
                    ? stui::core::MutationSideEffect::mayHaveOccurred
                    : stui::core::MutationSideEffect::none});
        });
    runtime.setCatalogPreviewInvalidateHook([&invalidations] { ++invalidations; });
    const auto runNext = [&] {
        if (scheduled.empty()) throw std::runtime_error("expected a scheduled task");
        auto task = std::move(scheduled.front());
        scheduled.erase(scheduled.begin());
        task();
    };

    TattooDefinition mark;
    mark.section = "Pack"; mark.name = "Mark"; mark.area = "Body"; mark.texturePath = "mark.dds";

    // Part 1: Non-conflict restore failure -> Retry still works -> second Close/Hotkey abandons cleanly.
    model.start(); runtime.pump(); runNext();
    expect(model.selectSlot(0), "slot 0 should open catalog");
    runtime.pump(); runNext();
    runtime.selectCatalogPreview(mark);
    runtime.pump(); runNext();

    expect(runtime.closeCatalogPreview(true), "first Close should attempt restore");
    runtime.pump(); runNext();
    expect(restores == 1 && runtime.catalogPreviewActive() && runtime.catalogPreviewError() &&
        runtime.catalogPreviewError()->code == ServiceErrorCode::previewFailed &&
        !model.takeMenuCloseRequest(),
        "first non-conflict restore failure must stay open and retryable");

    runtime.retryCatalogPreview();
    runtime.pump(); runNext();
    expect(restores == 2 && runtime.catalogPreviewActive() && runtime.catalogPreviewError() &&
        runtime.catalogPreviewError()->code == ServiceErrorCode::previewFailed,
        "Retry must attempt restore again while in failed-restore state");

    expect(!runtime.closeCatalogPreview(true),
        "second Close/Hotkey in failed-restore state must abandon and permit immediate menu close");
    expect(!runtime.catalogPreviewActive() && !runtime.catalogPreviewError() &&
        model.screen() == SlotWorkflowScreen::currentSlots,
        "abandoning failed restore must clear preview state and leave Browse");
    expect(scheduled.size() == 1 && invalidations == 0,
        "abandoning failed restore must schedule runtime invalidation on game thread");
    runNext();
    expect(invalidations == 1 && restores == 2,
        "scheduled runtime invalidation must retire stale session without calling restore");
    runtime.pump();
    expect(restores == 2 && scheduled.empty(),
        "abandoning failed restore must not schedule another restore write");

    // Part 2: Non-conflict restore failure -> second Cancel abandons cleanly and requests slot refresh.
    expect(model.selectSlot(0), "slot 0 should reopen after abandoning failed restore");
    runtime.pump(); runNext();
    runtime.selectCatalogPreview(mark);
    runtime.pump(); runNext();
    expect(runtime.closeCatalogPreview(false), "first Cancel should attempt restore");
    runtime.pump(); runNext();
    expect(restores == 3 && runtime.catalogPreviewActive() && runtime.catalogPreviewError() &&
        invalidations == 1,
        "first Cancel restore failure must remain retryable without invalidating yet");
    expect(!runtime.closeCatalogPreview(false),
        "second Cancel in failed-restore state must abandon cleanly");
    expect(!runtime.catalogPreviewActive() && !runtime.catalogPreviewError() &&
        model.screen() == SlotWorkflowScreen::currentSlots &&
        !model.takeMenuCloseRequest(),
        "second Cancel must return to Current Slots without closing the menu");
    expect(model.takeSlotQuery().has_value(),
        "second Cancel abandon must request a slot refresh");
    expect(scheduled.size() == 1, "second Cancel abandon must schedule runtime invalidation");
    runNext();
    expect(invalidations == 2 && restores == 3,
        "second Cancel runtime invalidation must retire stale session without writing");

    // Part 3: m_written == true on failing sync retry -> first Close keeps Retry Sync without restore;
    // second Close abandons safely without repeating apply or calling restore.
    expect(model.selectSlot(0), "slot 0 should reopen for sync-failure close test");
    runtime.pump(); runNext();
    runtime.selectCatalogPreview(mark);
    runtime.pump(); runNext();
    expect(runtime.saveCatalogPreview(), "Save should be queued");
    runtime.pump(); runNext();
    expect(commits == 1 && commitModes.back() == stui::core::ApplyTattooMode::applyAndSynchronize &&
        runtime.catalogPreviewActive() && runtime.catalogPreviewError() &&
        runtime.catalogPreviewError()->code == ServiceErrorCode::synchronizeFailed,
        "initial Save sync failure must keep preview open with synchronizeFailed");
    expect(runtime.closeCatalogPreview(true),
        "first Close after written Save failure must keep Retry Sync available");
    runtime.pump();
    expect(restores == 3 && scheduled.empty() && invalidations == 2,
        "Close after written Save must not schedule restore or invalidate before retry");
    runtime.retryCatalogPreview();
    runtime.pump(); runNext();
    expect(commits == 2 && commitModes.back() == stui::core::ApplyTattooMode::synchronizeOnly &&
        runtime.catalogPreviewActive() && runtime.catalogPreviewError(),
        "Retry after written Save must run synchronizeOnly without repeating apply");
    expect(!runtime.closeCatalogPreview(true),
        "subsequent Close after failing sync retry must abandon without trapping the user");
    expect(!runtime.catalogPreviewActive() && !runtime.catalogPreviewError() &&
        model.screen() == SlotWorkflowScreen::currentSlots &&
        restores == 3 && commits == 2,
        "abandoning failed sync retry must not restore old visual or repeat writes");
    expect(scheduled.size() == 1, "abandoning failed sync retry must schedule runtime invalidation");
    runNext();
    expect(invalidations == 3 && restores == 3 && commits == 2,
        "runtime invalidation after failed sync retry must retire session without writes");
}

void nearbyScanRunsOncePerOpenAndPrecedesSelectedActorQuery() {
    NativeCatalogBrowserModel catalog([] { return stui::repository::TattooCatalogSnapshot{}; });
    NativeSlotWorkflowModel model(catalog);
    std::vector<NativeSlotTask> scheduled;
    std::size_t scanCount{};
    NativeSlotWorkflowRuntime runtime(
        model,
        NearbyActorRuntimeTag{},
        [&scanCount]() -> NearbyActorScanResult {
            ++scanCount;
            return NearbyActorList{
                NearbyActorCandidate{ActorTarget{ActorTargetKind::nearby, 0x1234, "Lydia"}, 42.0F},
            };
        },
        [](std::uint32_t actor, TattooArea area) {
            auto result = bodySlots();
            result.actorFormId = actor;
            result.area = area;
            return stui::core::TattooSlotsResult(std::move(result));
        },
        [](const ApplyTattooRequest& request) {
            return stui::core::ApplyTattooResult(ApplyTattooSuccess{
                .actorFormId = request.actorFormId, .area = request.area, .slot = request.slot,
                .section = request.section, .name = request.name});
        },
        [](const RemoveTattooRequest& request) {
            return stui::core::RemoveTattooResult(RemoveTattooSuccess{
                .actorFormId = request.actorFormId, .area = request.area, .slot = request.slot});
        },
        [](const UpdateTattooAppearanceRequest& request) {
            return UpdateTattooAppearanceResult(UpdateTattooAppearanceSuccess{
                .actorFormId = request.actorFormId, .runtimeHandle = request.runtimeHandle});
        },
        [](const SetTattooLockedRequest& request) {
            return stui::core::SetTattooLockedResult(SetTattooLockedSuccess{
                .actorFormId = request.actorFormId, .runtimeHandle = request.runtimeHandle,
                .locked = request.locked});
        },
        [&scheduled](NativeSlotTask task) { scheduled.push_back(std::move(task)); },
        [] { return std::chrono::steady_clock::now(); });

    model.start();
    runtime.pump();
    expect(scheduled.size() == 1, "expected initial Player query to be scheduled");
    scheduled.back()();
    scheduled.clear();

    model.resetSession();
    runtime.pump();
    expect(scanCount == 0 && scheduled.size() == 1,
        "expected nearby scan to wait behind the scheduler");
    scheduled.back()();
    scheduled.clear();
    expect(scanCount == 1 && model.nearbyActors().size() == 1,
        "expected one nearby scan result on UI open");
    expect(model.selectNearbyActor(0), "expected nearby Actor selection");
    runtime.pump();
    expect(scheduled.size() == 1, "expected selected Actor query after scan completion");
    scheduled.back()();
    expect(model.slots() && model.slots()->actorFormId == 0x1234,
        "expected slots to belong to selected nearby Actor");
}

void explicitNpcScanRunsOnceAndQueriesSelectedActor() {
    NativeCatalogBrowserModel catalog([] { return stui::repository::TattooCatalogSnapshot{}; });
    NativeSlotWorkflowModel model(catalog);
    std::vector<NativeSlotTask> scheduled;
    std::size_t scanCount{};
    NativeSlotWorkflowRuntime runtime(
        model,
        NearbyActorRuntimeTag{},
        []() -> NearbyActorScanResult { return NearbyActorList{}; },
        [](std::uint32_t actor, TattooArea area) {
            auto result = bodySlots();
            result.actorFormId = actor;
            result.area = area;
            return stui::core::TattooSlotsResult(std::move(result));
        },
        [](const ApplyTattooRequest& request) {
            return stui::core::ApplyTattooResult(ApplyTattooSuccess{
                .actorFormId = request.actorFormId, .area = request.area, .slot = request.slot,
                .section = request.section, .name = request.name});
        },
        [](const RemoveTattooRequest& request) {
            return stui::core::RemoveTattooResult(RemoveTattooSuccess{
                .actorFormId = request.actorFormId, .area = request.area, .slot = request.slot});
        },
        [](const UpdateTattooAppearanceRequest& request) {
            return UpdateTattooAppearanceResult(UpdateTattooAppearanceSuccess{
                .actorFormId = request.actorFormId, .runtimeHandle = request.runtimeHandle});
        },
        [](const SetTattooLockedRequest& request) {
            return stui::core::SetTattooLockedResult(SetTattooLockedSuccess{
                .actorFormId = request.actorFormId, .runtimeHandle = request.runtimeHandle,
                .locked = request.locked});
        },
        [&scheduled](NativeSlotTask task) { scheduled.push_back(std::move(task)); },
        [] { return std::chrono::steady_clock::now(); },
        {}, {}, {}, {}, {}, {}, {}, {}, {},
        [&scanCount]() -> LoadedActorScanResult {
            ++scanCount;
            return LoadedActorList{
                LoadedActorCandidate{
                    ActorTarget{ActorTargetKind::explicitNpc, 0x4321, "Serana"}, 32.0F},
            };
        });

    model.start();
    runtime.pump();
    expect(scheduled.size() == 1, "expected initial Player query");
    scheduled.back()();
    scheduled.clear();
    expect(model.chooseExplicitNpcTarget(), "expected explicit NPC picker to open");
    runtime.pump();
    expect(scheduled.size() == 1, "expected one scheduled explicit NPC scan");
    scheduled.back()();
    scheduled.clear();
    expect(scanCount == 1 && model.explicitNpcActors().size() == 1,
        "expected one loaded Actor snapshot");
    expect(model.selectExplicitNpc(0), "expected explicit NPC selection");
    runtime.pump();
    expect(scheduled.size() == 1, "expected selected NPC query to be scheduled");
    scheduled.back()();
    expect(model.slots() && model.slots()->actorFormId == 0x4321,
        "expected query to remain scoped to selected NPC");
}

TattooSlots bodySlots() {
    return TattooSlots{
        .actorFormId = 0x14,
        .area = TattooArea::body,
        .configuredCount = 2,
        .slots = {
            TattooSlot{.index = 0, .occupancy = SlotOccupancy::empty},
            TattooSlot{.index = 1, .occupancy = SlotOccupancy::empty},
        },
    };
}

TattooSlots bodySlotsWithOwnedTattoo() {
    auto result = bodySlots();
    result.slots[1].occupancy = SlotOccupancy::slaveTats;
    result.slots[1].tattoo = stui::core::TattooEntry{
        .runtimeHandle = 73,
        .section = "Marks",
        .name = "Existing",
        .area = "BODY",
        .slot = 1,
    };
    return result;
}

TattooDefinition tattoo() {
    return TattooDefinition{
        .sourceId = "fixture.json",
        .sourceFile = "fixture.json",
        .packName = "Fixture",
        .name = "Rose",
        .section = "Marks",
        .texturePath = "rose.dds",
        .area = "Body",
    };
}

struct Fixture {
    Fixture()
        : catalog([this] { return snapshot; }),
          model(catalog),
          runtime(
              model,
              [this]() -> ActorTargetResult {
                  ++targetResolutionCount;
                  if (targetResolutionThrows) {
                      throw std::runtime_error("resolver failed");
                  }
                  return targetResult;
              },
              [this](std::uint32_t actor, TattooArea area) {
                  ++queryCount;
                  queriedActor = actor;
                  queriedArea = area;
                  if (queryThrows) {
                      throw std::runtime_error("query failed");
                  }
                  auto result = returnOwnedSlot ? bodySlotsWithOwnedTattoo() : bodySlots();
                  result.actorFormId = actor;
                  result.area = area;
                  return stui::core::TattooSlotsResult(std::move(result));
              },
              [this](const ApplyTattooRequest& request) {
                  ++applyCount;
                  appliedRequest = request;
                  if (applyThrows) {
                      throw std::runtime_error("apply failed");
                  }
                  return stui::core::ApplyTattooResult(ApplyTattooSuccess{
                      .actorFormId = request.actorFormId,
                      .area = request.area,
                      .slot = request.slot,
                      .section = request.section,
                      .name = request.name,
                  });
              },
              [this](const RemoveTattooRequest& request) {
                  ++removeCount;
                  removedRequest = request;
                  if (removeThrows) {
                      throw std::runtime_error("remove failed");
                  }
                  return stui::core::RemoveTattooResult(RemoveTattooSuccess{
                      .actorFormId = request.actorFormId,
                      .area = request.area,
                      .slot = request.slot,
                  });
              },
              [this](const UpdateTattooAppearanceRequest& request) {
                  ++appearanceCount;
                  appearanceRequest = request;
                  if (appearanceThrows) {
                      throw std::runtime_error("appearance update failed");
                  }
                  if (appearanceSyncFails) {
                      return UpdateTattooAppearanceResult(std::unexpected(stui::core::ServiceError{
                          .code = ServiceErrorCode::synchronizeFailed,
                          .message = "appearance synchronization failed",
                      }));
                  }
                  return UpdateTattooAppearanceResult(UpdateTattooAppearanceSuccess{
                      .actorFormId = request.actorFormId,
                      .runtimeHandle = request.runtimeHandle,
                  });
              },
              [this](const SetTattooLockedRequest& request) {
                  ++lockCount;
                  lockRequest = request;
                  return stui::core::SetTattooLockedResult(SetTattooLockedSuccess{
                      .actorFormId = request.actorFormId,
                      .runtimeHandle = request.runtimeHandle,
                      .locked = request.locked,
                  });
              },
              [this](NativeSlotTask task) {
                  if (schedulerThrows) {
                      schedulerThrows = false;
                      throw std::runtime_error("scheduler failed");
                  }
                  scheduled.push_back(std::move(task));
              },
              [this] { return now; },
              [this](const stui::repository::FavoriteIdentity&, bool) {
                  ++favoriteCount;
                  if (favoriteThrows) {
                      throw std::runtime_error("favorite save failed");
                  }
                  return favoriteResult;
              },
              [this] {
                  ++recentLoadCount;
                  return recentLoadResult;
              },
              [this](const stui::repository::RecentTattooIdentity& identity) {
                  ++recentRecordCount;
                  recordedRecentIdentity = identity;
                  return recentRecordResult;
              },
              [this](const stui::native::AppearancePresetTicket& ticket) {
                  ++appearancePresetCount;
                  appearancePresetTicket = ticket;
                  if (appearancePresetThrows) {
                      throw std::runtime_error("appearance preset failed");
                  }
                  return appearancePresetResult;
              },
              [this](const stui::native::TattooLoadoutStoreTicket& ticket) {
                  ++loadoutStoreCount;
                  loadoutStoreTicket = ticket;
                  return loadoutStoreResult;
              },
              [this](const stui::core::CaptureTattooLoadoutRequest& request) {
                  ++loadoutCaptureCount;
                  return stui::core::CaptureTattooLoadoutResult(
                      stui::core::TattooLoadoutCaptureValue{
                          .actorFormId = request.actorFormId,
                      });
              },
              [this](const stui::core::PreviewTattooLoadoutRequest& request) {
                  ++loadoutPreviewCount;
                  return stui::core::PreviewTattooLoadoutResult(
                      stui::core::TattooLoadoutPreviewValue{
                          .actorFormId = request.actorFormId,
                          .plan = {.actorFormId = request.actorFormId},
                      });
              },
              [this](const stui::core::RestoreTattooLoadoutRequest& request) {
                  ++loadoutRestoreCount;
                  loadoutRestoreRequest = request;
                  return stui::core::RestoreTattooLoadoutResult(
                      stui::core::TattooLoadoutRestoreResultValue{
                          .actorFormId = request.actorFormId,
                      });
              },
              [this](const stui::core::RetryTattooLoadoutSynchronizationRequest& request) {
                  ++loadoutRetryCount;
                  return stui::core::RestoreTattooLoadoutResult(
                      stui::core::TattooLoadoutRestoreResultValue{
                          .actorFormId = request.actorFormId,
                      });
              }) {}

    stui::repository::TattooCatalogSnapshot snapshot =
        std::make_shared<const TattooCatalog>(TattooCatalog{
            .repository = stui::repository::TattooRepository({}),
            .sourceCount = 0,
        });
    NativeCatalogBrowserModel catalog;
    NativeSlotWorkflowModel model;
    std::vector<NativeSlotTask> scheduled;
    std::size_t targetResolutionCount{};
    ActorTargetResult targetResult{ActorTarget{
        .kind = ActorTargetKind::crosshair, .formId = 0x1234, .displayName = "Lydia"}};
    std::size_t queryCount{};
    std::size_t applyCount{};
    std::size_t removeCount{};
    std::size_t appearanceCount{};
    std::size_t lockCount{};
    std::size_t favoriteCount{};
    std::size_t recentLoadCount{};
    std::size_t recentRecordCount{};
    std::size_t appearancePresetCount{};
    std::size_t loadoutStoreCount{};
    std::size_t loadoutCaptureCount{};
    std::size_t loadoutPreviewCount{};
    std::size_t loadoutRestoreCount{};
    std::size_t loadoutRetryCount{};
    stui::core::RestoreTattooLoadoutRequest loadoutRestoreRequest;
    std::uint32_t queriedActor{};
    TattooArea queriedArea{TattooArea::feet};
    ApplyTattooRequest appliedRequest;
    RemoveTattooRequest removedRequest;
    UpdateTattooAppearanceRequest appearanceRequest;
    SetTattooLockedRequest lockRequest;
    bool returnOwnedSlot{};
    bool targetResolutionThrows{};
    bool queryThrows{};
    bool applyThrows{};
    bool removeThrows{};
    bool appearanceThrows{};
    bool appearanceSyncFails{};
    bool schedulerThrows{};
    bool favoriteThrows{};
    bool appearancePresetThrows{};
    stui::runtime::FavoriteResult favoriteResult{stui::runtime::FavoriteList{}};
    stui::runtime::RecentTattooResult recentLoadResult{stui::runtime::RecentTattooList{}};
    stui::runtime::RecentTattooResult recentRecordResult{stui::runtime::RecentTattooList{}};
    stui::runtime::AppearancePresetResult appearancePresetResult{
        stui::runtime::AppearancePresetList{}};
    stui::runtime::TattooLoadoutResult loadoutStoreResult{
        stui::core::TattooLoadoutList{}};
    stui::native::AppearancePresetTicket appearancePresetTicket;
    stui::native::TattooLoadoutStoreTicket loadoutStoreTicket;
    stui::repository::RecentTattooIdentity recordedRecentIdentity;
    std::chrono::steady_clock::time_point now{};
    NativeSlotWorkflowRuntime runtime;
};

void completeInitialOwnedSlotQuery(Fixture& fixture) {
    fixture.returnOwnedSlot = true;
    fixture.model.start();
    fixture.runtime.pump();
    fixture.scheduled.back()();
}

void beginAppearanceEdit(Fixture& fixture) {
    completeInitialOwnedSlotQuery(fixture);
    expect(fixture.model.selectSlot(1) && fixture.model.beginEditAppearance(),
        "expected editable owned slot");
    fixture.model.setEditedAppearance(0x123456, 0.35F);
}

void prepareSynchronizeOnlyRetry(Fixture& fixture) {
    beginAppearanceEdit(fixture);
    expect(fixture.model.confirmAppearanceUpdate(), "expected full appearance update request");
    const auto fullUpdate = fixture.model.takeAppearanceRequest();
    expect(static_cast<bool>(fullUpdate), "expected full appearance update ticket");
    fixture.model.completeAppearanceUpdate(fullUpdate->generation, std::unexpected(
        stui::core::ServiceError{
            .code = ServiceErrorCode::synchronizeFailed,
            .message = "appearance synchronization failed",
        }));
    expect(fixture.model.confirmAppearanceUpdate(), "expected synchronization retry request");
}

void previewSchedulesOnceAtTheExactDebounceDeadline() {
    Fixture fixture;
    beginAppearanceEdit(fixture);
    fixture.model.setEditedAppearance(0x123456, 0.35F, 0x654321, 0.25F, 0.75F, 2.0F);
    fixture.runtime.pump();
    for (const auto elapsed : {0ms, 500ms, 999ms}) {
        fixture.now = std::chrono::steady_clock::time_point{} + elapsed;
        fixture.runtime.pump();
        expect(fixture.scheduled.size() == 1 && fixture.appearanceCount == 0,
            "expected no appearance work before 1000ms");
    }
    fixture.now += 1ms;
    fixture.runtime.pump();
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 2 && fixture.appearanceCount == 0,
        "expected exactly one deferred appearance operation at 1000ms");
    fixture.scheduled.back()();
    expect(fixture.appearanceCount == 1 && fixture.appearanceRequest.actorFormId == 0x14 &&
            fixture.appearanceRequest.runtimeHandle == 73 &&
            fixture.appearanceRequest.color == 0x123456 && fixture.appearanceRequest.alpha == 0.35F &&
            fixture.appearanceRequest.glow == 0x654321 && fixture.appearanceRequest.glossiness == 0.25F &&
            fixture.appearanceRequest.specularStrength == 0.75F && fixture.appearanceRequest.emissiveMult == 2.0F &&
            fixture.appearanceRequest.mode == UpdateTattooAppearanceMode::updateAndSynchronize,
        "expected exact preview identity and all editable values forwarded once");
    fixture.now += 5000ms;
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 2 && fixture.model.editAppearance() &&
            fixture.model.livePreviewStatus() == LivePreviewStatus::applied,
        "expected successful preview to keep editor open without repeat writes or refresh");
}

void previewObservesLatestEditsBeforeTheInFlightGuard() {
    for (const bool deadlineElapsed : {false, true}) {
        Fixture fixture;
        beginAppearanceEdit(fixture);
        fixture.runtime.pump();
        fixture.now += 1000ms;
        fixture.runtime.pump();
        fixture.now += 100ms;
        fixture.model.setEditedAppearance(0x222222, 0.2F);
        fixture.runtime.pump();
        fixture.now += 500ms;
        fixture.model.setEditedAppearance(0x333333, 0.3F, 0, 0, 0, 0);
        fixture.runtime.pump();
        if (deadlineElapsed) {
            fixture.now += 1400ms;
            fixture.runtime.pump();
        }
        expect(fixture.scheduled.size() == 2,
            "expected later edits to coalesce while the first preview is scheduled");
        fixture.scheduled.back()();
        expect(fixture.appearanceRequest.color == 0x123456 &&
                fixture.model.livePreviewStatus() == LivePreviewStatus::pending,
            "expected queued request immutable and latest local edit retained");
        if (!deadlineElapsed) {
            fixture.now += 999ms;
            fixture.runtime.pump();
            expect(fixture.scheduled.size() == 2, "expected latest edit to restart debounce");
            fixture.now += 1ms;
        }
        fixture.runtime.pump();
        fixture.runtime.pump();
        expect(fixture.scheduled.size() == 3,
            "expected latest observed edit scheduled once after completion and deadline");
        fixture.scheduled.back()();
        expect(fixture.appearanceCount == 2 && fixture.appearanceRequest.color == 0x333333 &&
                fixture.appearanceRequest.alpha == 0.3F && fixture.appearanceRequest.glow == 0 &&
                fixture.appearanceRequest.emissiveMult == 0,
            "expected only newest appearance after in-flight completion");
    }
}

void saveFlushesPendingPreviewWithoutWaitingForClock() {
    Fixture fixture;
    beginAppearanceEdit(fixture);
    fixture.runtime.pump();
    fixture.now += 400ms;
    fixture.model.setEditedAppearance(0xABCDEF, 0.8F);
    expect(fixture.model.confirmAppearanceUpdate(), "expected immediate Save intent");
    fixture.runtime.pump();
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 2, "expected Save to bypass debounce exactly once");
    fixture.scheduled.back()();
    expect(fixture.appearanceCount == 1 && fixture.appearanceRequest.color == 0xABCDEF &&
            fixture.model.screen() == SlotWorkflowScreen::currentSlots,
        "expected Save to commit latest edit before its preview deadline");
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 3, "expected Save completion to release guard for refresh");
}

void previewExceptionsRemainRetryableAndReleaseTheGuard() {
    for (const bool rejectScheduler : {false, true}) {
        Fixture fixture;
        beginAppearanceEdit(fixture);
        fixture.runtime.pump();
        fixture.now += 1000ms;
        fixture.schedulerThrows = rejectScheduler;
        fixture.appearanceThrows = !rejectScheduler;
        fixture.runtime.pump();
        if (!rejectScheduler) {
            fixture.scheduled.back()();
        }
        expect(fixture.model.editAppearance() && fixture.model.error() &&
                fixture.model.error()->code == ServiceErrorCode::updateFailed &&
                fixture.model.livePreviewStatus() == LivePreviewStatus::previewError,
            "expected preview exception reported as retryable updateFailed");
        const auto beforeRetry = fixture.scheduled.size();
        fixture.now += 5000ms;
        fixture.runtime.pump();
        expect(fixture.scheduled.size() == beforeRetry, "expected no automatic retry after failure");
        fixture.appearanceThrows = false;
        expect(fixture.model.retryLivePreviewOperation(), "expected explicit preview retry accepted");
        fixture.runtime.pump();
        fixture.runtime.pump();
        expect(fixture.scheduled.size() == beforeRetry + 1, "expected failed task to release runtime guard");
        fixture.scheduled.back()();
        expect(fixture.appearanceRequest.mode == UpdateTattooAppearanceMode::updateAndSynchronize &&
                fixture.model.livePreviewStatus() == LivePreviewStatus::applied && !fixture.model.error(),
            "expected successful full retry to retain preview purpose");
    }
}

void previewSynchronizationRetryNeverRequestsAnotherWrite() {
    for (const bool rejectScheduler : {false, true}) {
        Fixture fixture;
        beginAppearanceEdit(fixture);
        fixture.runtime.pump();
        fixture.now += 1000ms;
        fixture.appearanceSyncFails = true;
        fixture.runtime.pump();
        fixture.scheduled.back()();
        expect(fixture.appearanceCount == 1 &&
                fixture.appearanceRequest.mode == UpdateTattooAppearanceMode::updateAndSynchronize,
            "expected one original write before synchronization failure");
        fixture.appearanceSyncFails = false;
        expect(fixture.model.retryLivePreviewOperation(), "expected preview synchronization retry");
        fixture.schedulerThrows = rejectScheduler;
        fixture.appearanceThrows = !rejectScheduler;
        fixture.runtime.pump();
        if (!rejectScheduler) {
            fixture.scheduled.back()();
            expect(fixture.appearanceRequest.mode == UpdateTattooAppearanceMode::synchronizeOnly,
                "expected throwing retry to request synchronization only");
        }
        expect(fixture.model.error() && fixture.model.error()->code == ServiceErrorCode::synchronizeFailed,
            "expected retry exception to retain synchronization error semantics");
        fixture.appearanceThrows = false;
        expect(fixture.model.retryLivePreviewOperation(), "expected failed sync retry to remain retryable");
        const auto beforeRetry = fixture.scheduled.size();
        fixture.runtime.pump();
        fixture.runtime.pump();
        expect(fixture.scheduled.size() == beforeRetry + 1, "expected one scheduled synchronization retry");
        fixture.scheduled.back()();
        expect(fixture.appearanceRequest.actorFormId == 0x14 && fixture.appearanceRequest.runtimeHandle == 73 &&
                fixture.appearanceRequest.mode == UpdateTattooAppearanceMode::synchronizeOnly &&
                fixture.model.livePreviewStatus() == LivePreviewStatus::applied && fixture.model.editAppearance(),
            "expected synchronization-only success to preserve identity and preview purpose");
    }
}

void stalePreviewCompletionCannotChangeAReplacementSession() {
    for (const bool operationThrows : {false, true}) {
        Fixture fixture;
        beginAppearanceEdit(fixture);
        fixture.runtime.pump();
        fixture.now += 1000ms;
        auto ticketView = fixture.model;
        ticketView.advanceLivePreview(fixture.now);
        const auto oldTicket = ticketView.takeAppearanceRequest();
        expect(oldTicket.has_value(), "expected copied model to expose the scheduled generation");
        fixture.runtime.pump();

        // Inject an earlier delivered failure so the delayed scheduler completion is obsolete.
        fixture.model.completeAppearanceUpdate(oldTicket->generation, std::unexpected(stui::core::ServiceError{
            .code = ServiceErrorCode::updateFailed, .message = "earlier delivered failure",
        }));
        fixture.model.cancelEditAppearance();
        expect(fixture.model.selectCrosshairTarget(), "expected safe target replacement after failed write");
        const auto target = fixture.model.takeActorTargetRequest();
        expect(target.has_value(), "expected replacement target resolution");
        fixture.model.completeActorTargetResolution(target->generation, fixture.targetResult);
        const auto query = fixture.model.takeSlotQuery();
        expect(query.has_value(), "expected replacement Actor query");
        auto slots = bodySlotsWithOwnedTattoo();
        slots.actorFormId = 0x1234;
        slots.slots[1].tattoo->runtimeHandle = 99;
        slots.slots[1].tattoo->texturePath = "replacement.dds";
        fixture.model.completeSlotQuery(query->generation, std::move(slots));
        expect(fixture.model.selectSlot(1) && fixture.model.beginEditAppearance(), "expected replacement edit session");
        fixture.model.setEditedAppearance(0xABCDEF, 0.8F);
        fixture.runtime.pump();
        fixture.now += 1000ms;
        fixture.runtime.pump();
        expect(fixture.scheduled.size() == 2, "expected old task to retain coordinator guard");
        fixture.appearanceThrows = operationThrows;
        fixture.scheduled.back()();
        expect(fixture.model.actorTarget()->formId == 0x1234 && fixture.model.editAppearance() &&
                fixture.model.editAppearance()->runtimeHandle == 99 &&
                fixture.model.editAppearance()->texturePath == "replacement.dds" &&
                fixture.model.editAppearance()->edited.color == 0xABCDEF &&
                !fixture.model.error() && !fixture.model.takeMenuCloseRequest(),
            "expected stale success or failure not to alter replacement identity, edits, error, or Close");
        fixture.appearanceThrows = false;
        fixture.runtime.pump();
        fixture.runtime.pump();
        expect(fixture.scheduled.size() == 3, "expected stale completion to release guard for replacement preview");
        fixture.scheduled.back()();
        expect(fixture.appearanceRequest.actorFormId == 0x1234 && fixture.appearanceRequest.runtimeHandle == 99 &&
                fixture.appearanceRequest.color == 0xABCDEF &&
                fixture.model.livePreviewStatus() == LivePreviewStatus::applied,
            "expected only current Actor appearance completion accepted");
    }
}

void schedulesOnlyOneQueryAndCompletesModel() {
    Fixture fixture;
    fixture.model.start();

    fixture.runtime.pump();
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 1,
        "expected repeated pumps to preserve one in-flight query");
    expect(fixture.queryCount == 0, "expected operation deferred to scheduler task");

    fixture.scheduled.front()();
    expect(fixture.queryCount == 1 && fixture.queriedActor == 0x14 &&
            fixture.queriedArea == TattooArea::body,
        "expected Player BODY query on scheduled task");
    expect(fixture.model.slots() && fixture.model.slots()->slots.size() == 2,
        "expected query completion published to workflow model");
}

void applySchedulesOnlyAfterExplicitConfirmation() {
    Fixture fixture;
    fixture.model.start();
    fixture.runtime.pump();
    fixture.scheduled.front()();
    expect(fixture.model.selectSlot(1), "expected empty slot selection");
    fixture.model.selectTattoo(tattoo());

    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 1,
        "expected preview alone not to schedule Apply");
    expect(fixture.model.confirmApply(), "expected explicit Apply confirmation");
    fixture.runtime.pump();
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 2,
        "expected one Apply task after confirmation");

    fixture.scheduled.back()();
    expect(fixture.applyCount == 1 && fixture.appliedRequest.slot == 1,
        "expected confirmed slot request forwarded once");
    expect(fixture.model.screen() == SlotWorkflowScreen::currentSlots,
        "expected successful Apply to return to Current Slots");
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 3,
        "expected successful Apply to schedule a fresh slot query");
}

void removeSchedulesOnlyAfterExplicitConfirmation() {
    Fixture fixture;
    fixture.returnOwnedSlot = true;
    fixture.model.start();
    fixture.runtime.pump();
    fixture.scheduled.front()();
    expect(fixture.model.selectSlot(1), "expected owned slot selection");
    expect(fixture.model.requestRemove(), "expected Remove action");

    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 1,
        "expected confirmation screen alone not to schedule Remove");
    expect(fixture.model.confirmRemove(), "expected explicit Remove confirmation");
    fixture.runtime.pump();
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 2,
        "expected one Remove task after confirmation");

    fixture.scheduled.back()();
    expect(fixture.removeCount == 1 &&
            fixture.removedRequest.actorFormId == 0x14 &&
            fixture.removedRequest.area == TattooArea::body &&
            fixture.removedRequest.slot == 1,
        "expected confirmed Remove target forwarded once");
    expect(fixture.model.screen() == SlotWorkflowScreen::currentSlots,
        "expected successful Remove to return to Current Slots");
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 3,
        "expected successful Remove to schedule a fresh slot query");
}

void lockSchedulesOneActorScopedMutationAndRefreshes() {
    Fixture fixture;
    completeInitialOwnedSlotQuery(fixture);
    expect(fixture.model.selectSlot(1), "expected owned slot selected");
    expect(fixture.model.toggleSelectedSlotLock(), "expected Lock action accepted");

    fixture.runtime.pump();
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 2, "expected one scheduled lock mutation");
    fixture.scheduled.back()();

    expect(fixture.lockCount == 1 && fixture.lockRequest.actorFormId == 0x14 &&
            fixture.lockRequest.runtimeHandle == 73 && fixture.lockRequest.locked,
        "expected actor-scoped Lock request forwarded once");
    expect(fixture.model.screen() == SlotWorkflowScreen::currentSlots,
        "expected successful Lock to return to Current Slots");
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 3,
        "expected successful Lock to refresh selected slots");
}

void convertsOperationAndSchedulerExceptionsToModelErrors() {
    Fixture queryFailure;
    queryFailure.queryThrows = true;
    queryFailure.model.start();
    queryFailure.runtime.pump();
    queryFailure.scheduled.front()();
    expect(queryFailure.model.error() &&
            queryFailure.model.error()->code == ServiceErrorCode::slotQueryFailed,
        "expected query exception converted to slotQueryFailed");

    Fixture schedulingFailure;
    schedulingFailure.schedulerThrows = true;
    schedulingFailure.model.start();
    schedulingFailure.runtime.pump();
    expect(schedulingFailure.model.error() &&
            schedulingFailure.model.error()->code == ServiceErrorCode::slotQueryFailed,
        "expected scheduler exception to complete the pending query");
}

void convertsApplyAndApplySchedulerExceptionsToModelErrors() {
    Fixture applyFailure;
    applyFailure.model.start();
    applyFailure.runtime.pump();
    applyFailure.scheduled.front()();
    expect(applyFailure.model.selectSlot(0), "expected Apply failure target slot");
    applyFailure.model.selectTattoo(tattoo());
    expect(applyFailure.model.confirmApply(), "expected Apply failure confirmation");
    applyFailure.applyThrows = true;
    applyFailure.runtime.pump();
    applyFailure.scheduled.back()();
    expect(applyFailure.model.screen() == SlotWorkflowScreen::preview &&
            applyFailure.model.error() &&
            applyFailure.model.error()->code == ServiceErrorCode::applyFailed,
        "expected Apply exception converted to retryable applyFailed error");

    Fixture schedulingFailure;
    schedulingFailure.model.start();
    schedulingFailure.runtime.pump();
    schedulingFailure.scheduled.front()();
    expect(schedulingFailure.model.selectSlot(0),
        "expected Apply scheduler failure target slot");
    schedulingFailure.model.selectTattoo(tattoo());
    expect(schedulingFailure.model.confirmApply(),
        "expected Apply scheduler failure confirmation");
    schedulingFailure.schedulerThrows = true;
    schedulingFailure.runtime.pump();
    expect(schedulingFailure.model.screen() == SlotWorkflowScreen::preview &&
            schedulingFailure.model.error() &&
            schedulingFailure.model.error()->code == ServiceErrorCode::applyFailed,
        "expected Apply scheduler exception converted to retryable error");
}

void convertsRemoveExceptionsToRetryableModelErrors() {
    Fixture removeFailure;
    removeFailure.returnOwnedSlot = true;
    removeFailure.model.start();
    removeFailure.runtime.pump();
    removeFailure.scheduled.front()();
    expect(removeFailure.model.selectSlot(1) &&
            removeFailure.model.requestRemove() &&
            removeFailure.model.confirmRemove(),
        "expected confirmed Remove failure flow");
    removeFailure.removeThrows = true;
    removeFailure.runtime.pump();
    removeFailure.scheduled.back()();

    expect(removeFailure.model.screen() == SlotWorkflowScreen::removeConfirmation &&
            removeFailure.model.error() &&
            removeFailure.model.error()->code == ServiceErrorCode::removeFailed,
        "expected Remove exception converted to retryable error");
}

void schedulesFullAppearanceUpdateOnceAndReleasesInFlightGuard() {
    Fixture fixture;
    beginAppearanceEdit(fixture);
    expect(fixture.model.confirmAppearanceUpdate(), "expected full appearance update request");

    fixture.runtime.pump();
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 2,
        "expected repeated pumps to schedule one full appearance update");
    expect(fixture.appearanceCount == 0,
        "expected appearance operation deferred to the game-thread task");

    fixture.scheduled.back()();
    expect(fixture.appearanceCount == 1 && fixture.appearanceRequest.actorFormId == 0x14 &&
            fixture.appearanceRequest.runtimeHandle == 73 &&
            fixture.appearanceRequest.color == 0x123456 &&
            fixture.appearanceRequest.alpha == 0.35F &&
            fixture.appearanceRequest.mode == UpdateTattooAppearanceMode::updateAndSynchronize,
        "expected full appearance request forwarded to the scheduled operation");
    expect(fixture.model.screen() == SlotWorkflowScreen::currentSlots,
        "expected successful full appearance update to complete the model");

    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 3,
        "expected full appearance completion to release the in-flight guard for refresh");
}

void schedulesSynchronizeOnlyAppearanceUpdateAndReleasesInFlightGuard() {
    Fixture fixture;
    prepareSynchronizeOnlyRetry(fixture);

    fixture.runtime.pump();
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 2,
        "expected repeated pumps to schedule one synchronization-only update");
    fixture.scheduled.back()();

    expect(fixture.appearanceCount == 1 &&
            fixture.appearanceRequest.mode == UpdateTattooAppearanceMode::synchronizeOnly,
        "expected synchronization retry forwarded without a second full update");
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 3,
        "expected synchronization completion to release the in-flight guard for refresh");
}

void mapsFullAppearanceExceptionsAndSchedulerRejectionToUpdateFailed() {
    Fixture operationFailure;
    beginAppearanceEdit(operationFailure);
    expect(operationFailure.model.confirmAppearanceUpdate(),
        "expected full appearance operation failure request");
    operationFailure.appearanceThrows = true;
    operationFailure.runtime.pump();
    operationFailure.scheduled.back()();
    expect(operationFailure.model.screen() == SlotWorkflowScreen::editAppearance &&
            operationFailure.model.error() &&
            operationFailure.model.error()->code == ServiceErrorCode::updateFailed &&
            operationFailure.model.error()->mutationSideEffect ==
                stui::core::MutationSideEffect::mayHaveOccurred,
        "expected in-task appearance exception to disclose a possible partial write");
    operationFailure.appearanceThrows = false;
    expect(operationFailure.model.confirmAppearanceUpdate(),
        "expected full appearance exception to remain retryable");
    operationFailure.runtime.pump();
    expect(operationFailure.scheduled.size() == 3,
        "expected operation exception to release the in-flight guard");

    Fixture schedulingFailure;
    beginAppearanceEdit(schedulingFailure);
    expect(schedulingFailure.model.confirmAppearanceUpdate(),
        "expected full appearance scheduler failure request");
    schedulingFailure.schedulerThrows = true;
    schedulingFailure.runtime.pump();
    expect(schedulingFailure.model.screen() == SlotWorkflowScreen::editAppearance &&
            schedulingFailure.model.error() &&
            schedulingFailure.model.error()->code == ServiceErrorCode::updateFailed &&
            schedulingFailure.model.error()->mutationSideEffect ==
                stui::core::MutationSideEffect::none,
        "expected pre-task scheduler rejection to confirm that no write occurred");
    expect(schedulingFailure.model.confirmAppearanceUpdate(),
        "expected full appearance scheduler rejection to remain retryable");
    schedulingFailure.runtime.pump();
    expect(schedulingFailure.scheduled.size() == 2,
        "expected scheduler rejection to release the in-flight guard");
}

void mapsSynchronizeOnlyExceptionsAndSchedulerRejectionToSynchronizeFailed() {
    Fixture operationFailure;
    prepareSynchronizeOnlyRetry(operationFailure);
    operationFailure.appearanceThrows = true;
    operationFailure.runtime.pump();
    operationFailure.scheduled.back()();
    expect(operationFailure.model.screen() == SlotWorkflowScreen::editAppearance &&
            operationFailure.model.error() &&
            operationFailure.model.error()->code == ServiceErrorCode::synchronizeFailed,
        "expected synchronization exception converted to synchronizeFailed");
    expect(operationFailure.model.confirmAppearanceUpdate(),
        "expected synchronization exception to remain retryable");
    operationFailure.runtime.pump();
    expect(operationFailure.scheduled.size() == 3,
        "expected synchronization exception to release the in-flight guard");

    Fixture schedulingFailure;
    prepareSynchronizeOnlyRetry(schedulingFailure);
    schedulingFailure.schedulerThrows = true;
    schedulingFailure.runtime.pump();
    expect(schedulingFailure.model.screen() == SlotWorkflowScreen::editAppearance &&
            schedulingFailure.model.error() &&
            schedulingFailure.model.error()->code == ServiceErrorCode::synchronizeFailed,
        "expected synchronization scheduler rejection converted to synchronizeFailed");
    expect(schedulingFailure.model.confirmAppearanceUpdate(),
        "expected synchronization scheduler rejection to remain retryable");
    schedulingFailure.runtime.pump();
    expect(schedulingFailure.scheduled.size() == 2,
        "expected synchronization scheduler rejection to release the in-flight guard");
}

void schedulesOneCrosshairResolutionBeforeQueryingResolvedActor() {
    Fixture fixture;
    fixture.model.start();
    expect(fixture.model.selectCrosshairTarget(), "expected Crosshair selection");
    fixture.runtime.pump();
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 1 && fixture.targetResolutionCount == 0 &&
            fixture.queryCount == 0,
        "expected exactly one deferred target resolution and no early query");
    fixture.scheduled.front()();
    expect(fixture.targetResolutionCount == 1 && fixture.model.actorTarget() &&
            fixture.model.actorTarget()->formId == 0x1234 &&
            fixture.model.actorTarget()->displayName == "Lydia" &&
            !fixture.model.isActorTargetResolutionInFlight(),
        "expected resolved Crosshair target delivered to model");
    fixture.runtime.pump();
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 2, "expected one query after resolution completes");
    fixture.scheduled.back()();
    expect(fixture.queryCount == 1 && fixture.queriedActor == 0x1234 &&
            fixture.model.slots() && fixture.model.slots()->actorFormId == 0x1234,
        "expected slots queried for resolved Actor only");
}

void resolverExceptionFailsWithoutFallbackAndAllowsRefresh() {
    Fixture fixture;
    fixture.model.start();
    fixture.targetResolutionThrows = true;
    expect(fixture.model.selectCrosshairTarget(), "expected Crosshair selection");
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 1, "expected scheduled resolver");
    fixture.scheduled.front()();
    expect(!fixture.model.isActorTargetResolutionInFlight() &&
            !fixture.model.actorTarget() && fixture.model.error() &&
            fixture.model.error()->code == ServiceErrorCode::actorNotFound &&
            fixture.model.error()->message == "Failed to resolve crosshair Actor.",
        "expected resolver exception delivered as stable actorNotFound error");
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 1 && fixture.queryCount == 0 &&
            fixture.model.selectedTargetKind() == ActorTargetKind::crosshair,
        "expected failed resolution to retain Crosshair mode without Player query");
    fixture.targetResolutionThrows = false;
    expect(fixture.model.refreshCrosshairTarget(), "expected explicit refresh accepted");
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 2, "expected resolver exception to release guard");
    fixture.scheduled.back()();
    expect(fixture.model.actorTarget() && fixture.model.actorTarget()->formId == 0x1234,
        "expected successful explicit retry");
}

void schedulerExceptionFailsWithoutFallbackAndAllowsRefresh() {
    Fixture fixture;
    fixture.model.start();
    fixture.schedulerThrows = true;
    expect(fixture.model.selectCrosshairTarget(), "expected Crosshair selection");
    fixture.runtime.pump();
    expect(!fixture.model.isActorTargetResolutionInFlight() &&
            !fixture.model.actorTarget() && fixture.model.error() &&
            fixture.model.error()->code == ServiceErrorCode::actorNotFound &&
            fixture.model.error()->message == "Failed to resolve crosshair Actor.",
        "expected scheduler exception delivered as stable actorNotFound error");
    fixture.runtime.pump();
    expect(fixture.scheduled.empty() && fixture.targetResolutionCount == 0 &&
            fixture.queryCount == 0 &&
            fixture.model.selectedTargetKind() == ActorTargetKind::crosshair,
        "expected scheduling failure to produce no resolution or Player query");
    expect(fixture.model.refreshCrosshairTarget(), "expected explicit refresh accepted");
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 1, "expected scheduler exception to release guard");
    fixture.scheduled.back()();
    expect(fixture.model.actorTarget() && fixture.model.actorTarget()->formId == 0x1234,
        "expected successful refresh after scheduler failure");
}

void deliversResolverFailureWithoutReplacingItsError() {
    Fixture fixture;
    fixture.model.start();
    fixture.targetResult = std::unexpected(stui::core::ServiceError{
        .code = ServiceErrorCode::actorNotFound, .message = "No valid crosshair Actor"});
    expect(fixture.model.selectCrosshairTarget(), "expected Crosshair selection");
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 1, "expected scheduled resolver");
    fixture.scheduled.front()();
    fixture.runtime.pump();
    expect(!fixture.model.actorTarget() && fixture.model.error() &&
            fixture.model.error()->message == "No valid crosshair Actor" &&
            fixture.queryCount == 0 && fixture.scheduled.size() == 1,
        "expected typed provider failure preserved without fallback query");
}

void ignoresCrosshairCompletionAfterPlayerReselection() {
    for (bool resolverThrows : {false, true}) {
        Fixture fixture;
        fixture.model.start();
        fixture.targetResolutionThrows = resolverThrows;
        expect(fixture.model.selectCrosshairTarget(), "expected Crosshair selection");
        fixture.runtime.pump();
        expect(fixture.scheduled.size() == 1, "expected scheduled Crosshair resolution");
        expect(fixture.model.selectPlayerTarget(), "expected explicit Player reselection");
        fixture.runtime.pump();
        expect(fixture.scheduled.size() == 1, "expected old resolution to retain runtime guard");
        fixture.scheduled.front()();
        expect(fixture.model.actorTarget() && fixture.model.actorTarget()->formId == 0x14 &&
                !fixture.model.error() && !fixture.model.slots(),
            "expected stale resolution success or failure ignored after Player reselection");
        fixture.runtime.pump();
        expect(fixture.scheduled.size() == 2, "expected Player query after stale completion");
        fixture.scheduled.back()();
        expect(fixture.queryCount == 1 && fixture.queriedActor == 0x14 &&
                fixture.model.slots() && fixture.model.slots()->actorFormId == 0x14,
            "expected explicit Player query only after reselection");
    }
}

void ignoresStaleCompletionAfterAReplacementQuery() {
    Fixture fixture;
    fixture.model.start();
    fixture.runtime.pump();
    fixture.model.refreshSelectedArea();

    fixture.scheduled.front()();
    expect(!fixture.model.slots(), "expected stale completion ignored by generation guard");
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 2,
        "expected replacement query scheduled after old task completes");
    fixture.scheduled.back()();
    expect(fixture.model.slots(), "expected replacement completion accepted");
}

void favoriteCompletionPublishesOnlyOnTheNextPump() {
    Fixture fixture;
    fixture.catalog.refresh();
    const auto selected = tattoo();
    fixture.favoriteResult = stui::runtime::FavoriteList{
        stui::repository::favoriteIdentity(selected)};

    expect(fixture.model.requestFavorite(selected, true), "expected favorite intent");
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 1 && fixture.model.favoritePending(),
        "expected favorite storage to be scheduled without optimistic catalog update");
    fixture.scheduled.front()();
    expect(fixture.favoriteCount == 1 && fixture.model.favoritePending() &&
            !fixture.catalog.isFavorite(selected),
        "expected storage callback to leave catalog unchanged before presentation pump");
    fixture.runtime.pump();
    expect(!fixture.model.favoritePending() && fixture.catalog.isFavorite(selected),
        "expected next presentation pump to publish favorite completion");
}

void recentLoadCompletionPublishesOnlyOnTheNextPump() {
    Fixture fixture;
    const auto selected = tattoo();
    fixture.snapshot = std::make_shared<const TattooCatalog>(TattooCatalog{
        .repository = stui::repository::TattooRepository({selected}),
        .sourceCount = 1,
    });
    fixture.catalog.refresh();
    const auto identity = stui::repository::recentTattooIdentity(selected, TattooArea::body);
    fixture.recentLoadResult = stui::runtime::RecentTattooList{identity};

    fixture.model.initializeRecentTattoos();
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 1 && fixture.model.recentlyUsedPending(),
        "expected recent history load to be scheduled");
    fixture.scheduled.front()();
    expect(fixture.recentLoadCount == 1 && fixture.model.recentlyUsedPending(),
        "expected worker completion to remain in the runtime mailbox");
    fixture.runtime.pump();
    fixture.model.setRecentlyUsedOnly(true);
    expect(!fixture.model.recentlyUsedPending() && fixture.catalog.page().entries.size() == 1,
        "expected next presentation pump to publish recent history");
}

void successfulApplySchedulesRecentRecordThroughTheMailbox() {
    Fixture fixture;
    fixture.model.start();
    fixture.runtime.pump();
    fixture.scheduled.back()();
    expect(fixture.model.selectSlot(1), "expected empty slot selection");
    const auto selected = tattoo();
    fixture.model.selectTattoo(selected);
    expect(fixture.model.confirmApply(), "expected Apply confirmation");
    fixture.runtime.pump();
    fixture.scheduled.back()();

    fixture.runtime.pump();
    fixture.scheduled.back()();
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 4 && fixture.model.recentlyUsedPending(),
        "expected successful Apply to schedule history after the refresh query");
    fixture.scheduled.back()();
    expect(fixture.recentRecordCount == 1 &&
            fixture.recordedRecentIdentity ==
                stui::repository::recentTattooIdentity(selected, TattooArea::body) &&
            fixture.model.recentlyUsedPending(),
        "expected exact identity persisted without publishing from the worker");
    fixture.runtime.pump();
    expect(!fixture.model.recentlyUsedPending(),
        "expected next presentation pump to publish recorded history");
}

void appearancePresetCompletionPublishesOnlyOnNextPumpAndMapsFailures() {
    for (int failure = 0; failure < 3; ++failure) {
        Fixture fixture;
        fixture.model.initializeAppearancePresets();
        fixture.appearancePresetResult = stui::runtime::AppearancePresetList{
            stui::runtime::AppearancePreset{.name = "First"}};
        fixture.appearancePresetThrows = failure == 1;
        fixture.schedulerThrows = failure == 2;

        fixture.runtime.pump();
        if (failure == 2) {
            expect(fixture.model.appearancePresetPending(),
                "expected scheduler rejection completion held in mailbox");
        } else {
            expect(fixture.scheduled.size() == 1 && fixture.model.appearancePresetPending(),
                "expected preset storage scheduled");
            fixture.scheduled.front()();
            expect(fixture.appearancePresetCount == 1 &&
                    fixture.appearancePresetTicket.kind ==
                        stui::native::AppearancePresetRequestKind::load &&
                    fixture.model.appearancePresetPending(),
                "expected worker result held until presentation pump");
        }
        fixture.runtime.pump();
        if (failure == 0) {
            expect(!fixture.model.appearancePresetPending() &&
                    fixture.model.appearancePresets().size() == 1 &&
                    !fixture.model.appearancePresetError(),
                "expected successful preset completion published on next pump");
        } else {
            expect(!fixture.model.appearancePresetPending() &&
                    fixture.model.appearancePresetError(),
                "expected exception and scheduler rejection mapped to preset error");
        }
    }
}

void missingAppearancePresetOperationCompletesAsRetryableError() {
    auto snapshot = std::make_shared<const TattooCatalog>(TattooCatalog{
        .repository = stui::repository::TattooRepository({}), .sourceCount = 0});
    NativeCatalogBrowserModel catalog([&snapshot] { return snapshot; });
    NativeSlotWorkflowModel model(catalog);
    std::vector<NativeSlotTask> scheduled;
    NativeSlotWorkflowRuntime runtime(
        model, {}, {}, {}, {}, {}, {},
        [&](NativeSlotTask task) { scheduled.push_back(std::move(task)); },
        [] { return std::chrono::steady_clock::time_point{}; });

    model.initializeAppearancePresets();
    runtime.pump();
    expect(scheduled.size() == 1, "expected unavailable preset operation scheduled");
    scheduled.front()();
    runtime.pump();
    expect(model.appearancePresetError() && model.retryAppearancePreset(),
        "expected missing preset operation exposed as retryable error");
}

void loadoutStoreAndPreviewPublishThroughMailboxes() {
    Fixture fixture;
    stui::core::TattooLoadout saved{.name = "Crimson Set"};
    fixture.loadoutStoreResult = stui::core::TattooLoadoutList{saved};

    fixture.model.initializeTattooLoadouts();
    fixture.runtime.pump();
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 1 && fixture.loadoutStoreCount == 0,
        "expected one loadout store task under the single in-flight guard");
    fixture.scheduled.back()();
    expect(fixture.loadoutStoreCount == 1 && fixture.model.tattooLoadouts().empty(),
        "expected worker completion held in the loadout mailbox");
    fixture.runtime.pump();
    expect(fixture.model.tattooLoadouts() == stui::core::TattooLoadoutList{saved},
        "expected loadout store completion published on presentation pump");

    fixture.model.selectTattooLoadout(0);
    expect(fixture.model.requestTattooLoadoutPreview(),
        "expected selected loadout preview intent");
    fixture.runtime.pump();
    expect(fixture.scheduled.size() == 2 && fixture.loadoutPreviewCount == 0,
        "expected preview scheduled once");
    fixture.scheduled.back()();
    expect(fixture.loadoutPreviewCount == 1 && !fixture.model.tattooLoadoutPreview(),
        "expected Actor completion held in the loadout mailbox");
    fixture.runtime.pump();
    expect(fixture.model.tattooLoadoutPreview() &&
            fixture.model.tattooLoadoutPreview()->actorFormId == 0x14,
        "expected preview completion published for the explicit Player Actor");
    const auto approved = fixture.model.tattooLoadoutPreview()->plan;
    expect(fixture.model.confirmTattooLoadoutRestore(), "expected approved restore");
    fixture.runtime.pump();
    fixture.scheduled.back()();
    expect(fixture.loadoutRestoreCount == 1 && fixture.loadoutRestoreRequest.approvedPlan == approved &&
        fixture.loadoutRestoreRequest.actorFormId == 0x14 && fixture.loadoutRestoreRequest.loadout == saved,
        "scheduler must forward the approved plan and exact Actor/loadout through the service boundary");
    fixture.runtime.pump();
}

void catalogPreviewCommitLatentPollPacesOnePerFrameAndSucceedsOnThirdPoll() {
    NativeCatalogBrowserModel catalog([] { return stui::repository::TattooCatalogSnapshot{}; });
    NativeSlotWorkflowModel model(catalog);
    int queryCount{}, begins{}, paints{}, commits{}, pollCount{};
    bool hasLatent = false;
    auto now = std::chrono::steady_clock::time_point{};
    NativeSlotWorkflowRuntime runtime(
        model,
        []() -> ActorTargetResult { return ActorTarget{}; },
        [&queryCount](std::uint32_t actor, TattooArea area) {
            ++queryCount;
            auto slots = bodySlots();
            slots.actorFormId = actor;
            slots.area = area;
            return stui::core::TattooSlotsResult(std::move(slots));
        },
        [](const ApplyTattooRequest&) -> stui::core::ApplyTattooResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::applyFailed, "unused"});
        },
        [](const RemoveTattooRequest&) -> stui::core::RemoveTattooResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::removeFailed, "unused"});
        },
        [](const UpdateTattooAppearanceRequest&) -> UpdateTattooAppearanceResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::updateFailed, "unused"});
        },
        [](const SetTattooLockedRequest&) -> stui::core::SetTattooLockedResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::lockFailed, "unused"});
        },
        [](NativeSlotTask task) { task(); },
        [&now] { return now; },
        {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
        [&begins](const stui::core::CatalogPreviewBeginRequest&)
            -> stui::core::CatalogPreviewBeginResult {
            return stui::core::CatalogPreviewBeginSuccess{static_cast<std::uint64_t>(++begins)};
        },
        [&paints](const stui::core::CatalogPreviewPaintRequest&)
            -> stui::core::CatalogPreviewPaintResult {
            ++paints;
            return stui::core::CatalogPreviewPaintSuccess{};
        },
        [](const stui::core::CatalogPreviewRestoreRequest&)
            -> stui::core::CatalogPreviewRestoreResult {
            return stui::core::CatalogPreviewRestoreSuccess{};
        },
        [&commits, &hasLatent](const stui::core::CatalogPreviewCommitRequest& request)
            -> stui::core::CatalogPreviewCommitResult {
            ++commits;
            hasLatent = true;
            return stui::core::ApplyTattooSuccess{
                request.apply.actorFormId,
                request.apply.area,
                request.apply.slot,
                request.apply.section,
                request.apply.name,
            };
        });
    runtime.setApplyLatentHooks(
        [&hasLatent] { return hasLatent; },
        [&pollCount, &hasLatent]() -> std::optional<stui::core::ApplyTattooResult> {
            ++pollCount;
            if (pollCount < 3) return std::nullopt;
            hasLatent = false;
            return stui::core::ApplyTattooSuccess{
                .actorFormId = 0x14,
                .area = TattooArea::body,
                .slot = 0,
                .section = "Pack",
                .name = "Mark",
            };
        });

    model.start();
    runtime.pump();
    expect(model.selectSlot(0), "empty slot should open catalog");
    runtime.pump();
    expect(runtime.catalogPreviewActive(), "preview should open with immediate scheduler");
    TattooDefinition mark;
    mark.section = "Pack";
    mark.name = "Mark";
    mark.area = "Body";
    mark.texturePath = "mark.dds";
    runtime.selectCatalogPreview(mark);
    runtime.pump();
    expect(paints == 1, "selection should paint before Save");
    expect(runtime.saveCatalogPreview(), "pinned tattoo should queue Save");

    const int queriesBeforeCommit = queryCount;
    runtime.pump();
    expect(commits == 1 && pollCount == 0 && runtime.catalogPreviewActive() &&
            !runtime.catalogPreviewError(),
        "initial preview commit must not synchronously spin latent polls in the same frame");

    model.refreshSelectedArea();
    for (const auto step : {0ms, 5ms, 10ms}) {
        now += step;
        runtime.pump();
        expect(pollCount == 0 && queryCount == queriesBeforeCommit,
            "rapid pumps below 16ms must dispatch 0 polls and keep in-flight guard held");
    }

    now += 1ms;
    runtime.pump();
    expect(pollCount == 1 && runtime.catalogPreviewActive() && !runtime.catalogPreviewError() &&
            queryCount == queriesBeforeCommit,
        "16ms tick must dispatch exactly poll 1 and stay in-flight");

    now += 15ms;
    runtime.pump();
    expect(pollCount == 1, "sub-16ms tick after poll 1 must dispatch 0 polls");

    now += 1ms;
    runtime.pump();
    expect(pollCount == 2 && runtime.catalogPreviewActive() && !runtime.catalogPreviewError(),
        "second 16ms tick must dispatch exactly poll 2");

    now += 16ms;
    runtime.pump();
    expect(pollCount == 3 && commits == 1 && !runtime.catalogPreviewActive() &&
            !runtime.catalogPreviewError(),
        "third 16ms tick must complete preview commit cleanly without Retry");

    runtime.pump();
    expect(queryCount == queriesBeforeCommit + 1,
        "completed preview latent commit must release in-flight guard for refresh");
}

void applyLatentPollPacesOnePerFrameAndSucceedsOnThirdPoll() {
    NativeCatalogBrowserModel catalog([] { return stui::repository::TattooCatalogSnapshot{}; });
    NativeSlotWorkflowModel model(catalog);
    int queryCount{}, applyCount{}, favoriteCount{}, pollCount{};
    bool hasLatent = false;
    auto now = std::chrono::steady_clock::time_point{};
    NativeSlotWorkflowRuntime runtime(
        model,
        []() -> ActorTargetResult { return ActorTarget{}; },
        [&queryCount](std::uint32_t actor, TattooArea area) {
            ++queryCount;
            auto slots = bodySlots();
            slots.actorFormId = actor;
            slots.area = area;
            return stui::core::TattooSlotsResult(std::move(slots));
        },
        [&applyCount, &hasLatent](const ApplyTattooRequest& request)
            -> stui::core::ApplyTattooResult {
            ++applyCount;
            hasLatent = true;
            return ApplyTattooSuccess{
                .actorFormId = request.actorFormId,
                .area = request.area,
                .slot = request.slot,
                .section = request.section,
                .name = request.name,
            };
        },
        [](const RemoveTattooRequest&) -> stui::core::RemoveTattooResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::removeFailed, "unused"});
        },
        [](const UpdateTattooAppearanceRequest&) -> UpdateTattooAppearanceResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::updateFailed, "unused"});
        },
        [](const SetTattooLockedRequest&) -> stui::core::SetTattooLockedResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::lockFailed, "unused"});
        },
        [](NativeSlotTask task) { task(); },
        [&now] { return now; },
        [&favoriteCount](const stui::repository::FavoriteIdentity&, bool)
            -> stui::runtime::FavoriteResult {
            ++favoriteCount;
            return stui::runtime::FavoriteList{};
        });
    runtime.setApplyLatentHooks(
        [&hasLatent] { return hasLatent; },
        [&pollCount, &hasLatent]() -> std::optional<stui::core::ApplyTattooResult> {
            ++pollCount;
            if (pollCount < 3) return std::nullopt;
            hasLatent = false;
            return ApplyTattooSuccess{
                .actorFormId = 0x14,
                .area = TattooArea::body,
                .slot = 1,
                .section = "Marks",
                .name = "Rose",
            };
        });

    model.start();
    runtime.pump();
    expect(model.selectSlot(1), "empty slot selection should succeed");
    const auto selected = tattoo();
    model.selectTattoo(selected);
    expect(model.confirmApply(), "Apply confirmation should succeed");

    runtime.pump();
    expect(applyCount == 1 && pollCount == 0 &&
            model.screen() == SlotWorkflowScreen::applying && !model.error(),
        "initial Apply must not synchronously spin latent polls in the same frame");

    expect(model.requestFavorite(selected, true), "concurrent favorite request should queue");
    for (const auto step : {0ms, 8ms, 7ms}) {
        now += step;
        runtime.pump();
        expect(pollCount == 0 && favoriteCount == 0,
            "rapid pumps below 16ms must dispatch 0 apply polls and block concurrent ops");
    }

    now += 1ms;
    runtime.pump();
    expect(pollCount == 1 && model.screen() == SlotWorkflowScreen::applying &&
            favoriteCount == 0,
        "16ms tick must dispatch exactly apply poll 1");

    now += 15ms;
    runtime.pump();
    expect(pollCount == 1, "sub-16ms tick after apply poll 1 must dispatch 0 polls");

    now += 1ms;
    runtime.pump();
    expect(pollCount == 2 && model.screen() == SlotWorkflowScreen::applying,
        "second 16ms tick must dispatch exactly apply poll 2");

    now += 16ms;
    runtime.pump();
    expect(pollCount == 3 && applyCount == 1 &&
            model.screen() == SlotWorkflowScreen::currentSlots && !model.error(),
        "third 16ms tick must complete Apply cleanly without Retry");

    const int queriesBeforeRelease = queryCount;
    runtime.pump();
    runtime.pump();
    expect(queryCount == queriesBeforeRelease + 1 && favoriteCount == 1,
        "completed latent Apply must release in-flight guard for refresh and queued ops");
}

void loadoutRestoreLatentPollPacesOnePerFrameAndSucceedsOnThirdPoll() {
    NativeCatalogBrowserModel catalog([] { return stui::repository::TattooCatalogSnapshot{}; });
    NativeSlotWorkflowModel model(catalog);
    stui::core::TattooLoadout saved{.name = "Crimson Set"};
    int queryCount{}, restoreCount{}, favoriteCount{}, pollCount{};
    bool hasLatent = false;
    auto now = std::chrono::steady_clock::time_point{};
    NativeSlotWorkflowRuntime runtime(
        model,
        []() -> ActorTargetResult { return ActorTarget{}; },
        [&queryCount](std::uint32_t actor, TattooArea area) {
            ++queryCount;
            auto slots = bodySlots();
            slots.actorFormId = actor;
            slots.area = area;
            return stui::core::TattooSlotsResult(std::move(slots));
        },
        [](const ApplyTattooRequest&) -> stui::core::ApplyTattooResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::applyFailed, "unused"});
        },
        [](const RemoveTattooRequest&) -> stui::core::RemoveTattooResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::removeFailed, "unused"});
        },
        [](const UpdateTattooAppearanceRequest&) -> UpdateTattooAppearanceResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::updateFailed, "unused"});
        },
        [](const SetTattooLockedRequest&) -> stui::core::SetTattooLockedResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::lockFailed, "unused"});
        },
        [](NativeSlotTask task) { task(); },
        [&now] { return now; },
        [&favoriteCount](const stui::repository::FavoriteIdentity&, bool)
            -> stui::runtime::FavoriteResult {
            ++favoriteCount;
            return stui::runtime::FavoriteList{};
        },
        {}, {}, {},
        [&saved](const stui::native::TattooLoadoutStoreTicket&)
            -> stui::runtime::TattooLoadoutResult {
            return stui::core::TattooLoadoutList{saved};
        },
        {},
        [](const stui::core::PreviewTattooLoadoutRequest& request)
            -> stui::core::PreviewTattooLoadoutResult {
            return stui::core::TattooLoadoutPreviewValue{
                .actorFormId = request.actorFormId,
                .plan = {.actorFormId = request.actorFormId},
            };
        },
        [&restoreCount, &hasLatent](const stui::core::RestoreTattooLoadoutRequest& request)
            -> stui::core::RestoreTattooLoadoutResult {
            ++restoreCount;
            hasLatent = true;
            return stui::core::TattooLoadoutRestoreResultValue{
                .actorFormId = request.actorFormId,
            };
        });
    runtime.setLoadoutLatentHooks(
        [&hasLatent] { return hasLatent; },
        [&pollCount, &hasLatent]() -> std::optional<stui::core::RestoreTattooLoadoutResult> {
            ++pollCount;
            if (pollCount < 3) return std::nullopt;
            hasLatent = false;
            return stui::core::TattooLoadoutRestoreResultValue{
                .actorFormId = 0x14,
            };
        });

    model.initializeTattooLoadouts();
    runtime.pump();
    runtime.pump();
    model.selectTattooLoadout(0);
    expect(model.requestTattooLoadoutPreview(), "loadout preview intent should succeed");
    runtime.pump();
    runtime.pump();
    expect(model.confirmTattooLoadoutRestore(), "approved restore should queue");

    runtime.pump();
    expect(restoreCount == 1 && pollCount == 0 && model.tattooLoadoutActorPending() &&
            !model.error(),
        "initial loadout restore must not synchronously spin latent polls in the same frame");

    expect(model.requestFavorite(tattoo(), true), "concurrent favorite request should queue");
    for (const auto step : {0ms, 10ms, 5ms}) {
        now += step;
        runtime.pump();
        expect(pollCount == 0 && favoriteCount == 0,
            "rapid pumps below 16ms must dispatch 0 loadout polls and block concurrent ops");
    }

    now += 1ms;
    runtime.pump();
    expect(pollCount == 1 && model.tattooLoadoutActorPending() && favoriteCount == 0,
        "16ms tick must dispatch exactly loadout poll 1");

    now += 15ms;
    runtime.pump();
    expect(pollCount == 1, "sub-16ms tick after loadout poll 1 must dispatch 0 polls");

    now += 1ms;
    runtime.pump();
    expect(pollCount == 2 && model.tattooLoadoutActorPending(),
        "second 16ms tick must dispatch exactly loadout poll 2");

    now += 16ms;
    const int queriesBeforeComplete = queryCount;
    runtime.pump();
    expect(pollCount == 3 && restoreCount == 1,
        "third 16ms tick must complete loadout restore poll");

    runtime.pump();
    expect(!model.tattooLoadoutActorPending() && !model.error() &&
            model.tattooLoadoutResult() && queryCount == queriesBeforeComplete + 1,
        "completed latent loadout restore must publish result and release in-flight for refresh");

    for (int i = 0; i < 4; ++i) {
        runtime.pump();
    }
    expect(favoriteCount == 1,
        "queued favorite must run after post-restore area refreshes complete");
}

void latentPollTimeoutsAfterThirtyPacedFramesReleaseInFlightAndReportFailure() {
    // 1. CatalogPreviewCommit timeout
    {
        NativeCatalogBrowserModel catalog([] { return stui::repository::TattooCatalogSnapshot{}; });
        NativeSlotWorkflowModel model(catalog);
        int begins{}, commits{}, pollCount{};
        bool hasLatent = false;
        std::vector<stui::core::CatalogPreviewCommitRequest> commitRequests;
        auto now = std::chrono::steady_clock::time_point{};
        NativeSlotWorkflowRuntime runtime(
            model,
            []() -> ActorTargetResult { return ActorTarget{}; },
            [](std::uint32_t actor, TattooArea area) {
                auto slots = bodySlots();
                slots.actorFormId = actor;
                slots.area = area;
                return stui::core::TattooSlotsResult(std::move(slots));
            },
            [](const ApplyTattooRequest&) -> stui::core::ApplyTattooResult {
                return std::unexpected(stui::core::ServiceError{
                    ServiceErrorCode::applyFailed, "unused"});
            },
            [](const RemoveTattooRequest&) -> stui::core::RemoveTattooResult {
                return std::unexpected(stui::core::ServiceError{
                    ServiceErrorCode::removeFailed, "unused"});
            },
            [](const UpdateTattooAppearanceRequest&) -> UpdateTattooAppearanceResult {
                return std::unexpected(stui::core::ServiceError{
                    ServiceErrorCode::updateFailed, "unused"});
            },
            [](const SetTattooLockedRequest&) -> stui::core::SetTattooLockedResult {
                return std::unexpected(stui::core::ServiceError{
                    ServiceErrorCode::lockFailed, "unused"});
            },
            [](NativeSlotTask task) { task(); },
            [&now] { return now; },
            {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
            [&begins](const stui::core::CatalogPreviewBeginRequest&)
                -> stui::core::CatalogPreviewBeginResult {
                return stui::core::CatalogPreviewBeginSuccess{static_cast<std::uint64_t>(++begins)};
            },
            [](const stui::core::CatalogPreviewPaintRequest&)
                -> stui::core::CatalogPreviewPaintResult {
                return stui::core::CatalogPreviewPaintSuccess{};
            },
            [](const stui::core::CatalogPreviewRestoreRequest&)
                -> stui::core::CatalogPreviewRestoreResult {
                return stui::core::CatalogPreviewRestoreSuccess{};
            },
            [&commits, &hasLatent, &commitRequests](
                const stui::core::CatalogPreviewCommitRequest& request)
                -> stui::core::CatalogPreviewCommitResult {
                ++commits;
                commitRequests.push_back(request);
                hasLatent = (commits == 1);
                return stui::core::ApplyTattooSuccess{
                    request.apply.actorFormId,
                    request.apply.area,
                    request.apply.slot,
                    request.apply.section,
                    request.apply.name,
                };
            });
        runtime.setApplyLatentHooks(
            [&hasLatent] { return hasLatent; },
            [&pollCount]() -> std::optional<stui::core::ApplyTattooResult> {
                ++pollCount;
                return std::nullopt;
            });

        model.start();
        runtime.pump();
        expect(model.selectSlot(0), "slot should open for preview timeout test");
        runtime.pump();
        TattooDefinition mark;
        mark.section = "Pack";
        mark.name = "Mark";
        mark.area = "Body";
        mark.texturePath = "mark.dds";
        runtime.selectCatalogPreview(mark);
        runtime.pump();
        expect(runtime.saveCatalogPreview(), "Save should queue for timeout test");
        runtime.pump();
        expect(pollCount == 0, "initial commit must not poll synchronously");
        for (int frame = 1; frame < 30; ++frame) {
            now += 16ms;
            runtime.pump();
            expect(pollCount == frame && !runtime.catalogPreviewError(),
                "preview commit must stay pending before attempt 30");
        }
        now += 16ms;
        runtime.pump();
        expect(pollCount == 30 && runtime.catalogPreviewActive() &&
                runtime.catalogPreviewError() &&
                runtime.catalogPreviewError()->code == ServiceErrorCode::applyFailed,
            "preview commit must report applyFailed on 30th paced poll");
        runtime.retryCatalogPreview();
        runtime.pump();
        expect(commits == 2 && commitRequests.size() == 2 &&
                commitRequests[1].apply.mode == stui::core::ApplyTattooMode::synchronizeOnly &&
                !runtime.catalogPreviewActive() && !runtime.catalogPreviewError(),
            "preview commit timeout must release in-flight and preserve synchronizeOnly retry");
    }

    // 2. Slot Apply timeout
    {
        NativeCatalogBrowserModel catalog([] { return stui::repository::TattooCatalogSnapshot{}; });
        NativeSlotWorkflowModel model(catalog);
        int queryCount{}, applyCount{}, pollCount{};
        bool hasLatent = false;
        auto now = std::chrono::steady_clock::time_point{};
        NativeSlotWorkflowRuntime runtime(
            model,
            []() -> ActorTargetResult { return ActorTarget{}; },
            [&queryCount](std::uint32_t actor, TattooArea area) {
                ++queryCount;
                auto slots = bodySlots();
                slots.actorFormId = actor;
                slots.area = area;
                return stui::core::TattooSlotsResult(std::move(slots));
            },
            [&applyCount, &hasLatent](const ApplyTattooRequest& request)
                -> stui::core::ApplyTattooResult {
                ++applyCount;
                hasLatent = (applyCount == 1);
                return ApplyTattooSuccess{
                    .actorFormId = request.actorFormId,
                    .area = request.area,
                    .slot = request.slot,
                    .section = request.section,
                    .name = request.name,
                };
            },
            [](const RemoveTattooRequest&) -> stui::core::RemoveTattooResult {
                return std::unexpected(stui::core::ServiceError{
                    ServiceErrorCode::removeFailed, "unused"});
            },
            [](const UpdateTattooAppearanceRequest&) -> UpdateTattooAppearanceResult {
                return std::unexpected(stui::core::ServiceError{
                    ServiceErrorCode::updateFailed, "unused"});
            },
            [](const SetTattooLockedRequest&) -> stui::core::SetTattooLockedResult {
                return std::unexpected(stui::core::ServiceError{
                    ServiceErrorCode::lockFailed, "unused"});
            },
            [](NativeSlotTask task) { task(); },
            [&now] { return now; });
        runtime.setApplyLatentHooks(
            [&hasLatent] { return hasLatent; },
            [&pollCount]() -> std::optional<stui::core::ApplyTattooResult> {
                ++pollCount;
                return std::nullopt;
            });

        model.start();
        runtime.pump();
        expect(model.selectSlot(1), "slot should open for apply timeout test");
        model.selectTattoo(tattoo());
        expect(model.confirmApply(), "Apply should queue for timeout test");
        runtime.pump();
        expect(pollCount == 0, "initial apply must not poll synchronously");
        for (int frame = 1; frame < 30; ++frame) {
            now += 16ms;
            runtime.pump();
            expect(pollCount == frame && !model.error() &&
                    model.screen() == SlotWorkflowScreen::applying,
                "apply must stay pending before attempt 30");
        }
        now += 16ms;
        runtime.pump();
        expect(pollCount == 30 && model.screen() == SlotWorkflowScreen::preview &&
                model.error() && model.error()->code == ServiceErrorCode::applyFailed &&
                model.error()->mutationSideEffect ==
                    stui::core::MutationSideEffect::mayHaveOccurred,
            "apply must report applyFailed with mayHaveOccurred on 30th paced poll");
        expect(model.confirmApply(), "timed-out apply must remain retryable");
        runtime.pump();
        expect(applyCount == 2 && model.screen() == SlotWorkflowScreen::currentSlots &&
                !model.error(),
            "apply timeout must release in-flight guard for subsequent retry");
    }

    // 3. LoadoutRestore timeout
    {
        NativeCatalogBrowserModel catalog([] { return stui::repository::TattooCatalogSnapshot{}; });
        NativeSlotWorkflowModel model(catalog);
        stui::core::TattooLoadout saved{.name = "Crimson Set"};
        int favoriteCount{}, pollCount{};
        bool hasLatent = false;
        auto now = std::chrono::steady_clock::time_point{};
        NativeSlotWorkflowRuntime runtime(
            model,
            []() -> ActorTargetResult { return ActorTarget{}; },
            [](std::uint32_t actor, TattooArea area) {
                auto slots = bodySlots();
                slots.actorFormId = actor;
                slots.area = area;
                return stui::core::TattooSlotsResult(std::move(slots));
            },
            [](const ApplyTattooRequest&) -> stui::core::ApplyTattooResult {
                return std::unexpected(stui::core::ServiceError{
                    ServiceErrorCode::applyFailed, "unused"});
            },
            [](const RemoveTattooRequest&) -> stui::core::RemoveTattooResult {
                return std::unexpected(stui::core::ServiceError{
                    ServiceErrorCode::removeFailed, "unused"});
            },
            [](const UpdateTattooAppearanceRequest&) -> UpdateTattooAppearanceResult {
                return std::unexpected(stui::core::ServiceError{
                    ServiceErrorCode::updateFailed, "unused"});
            },
            [](const SetTattooLockedRequest&) -> stui::core::SetTattooLockedResult {
                return std::unexpected(stui::core::ServiceError{
                    ServiceErrorCode::lockFailed, "unused"});
            },
            [](NativeSlotTask task) { task(); },
            [&now] { return now; },
            [&favoriteCount](const stui::repository::FavoriteIdentity&, bool)
                -> stui::runtime::FavoriteResult {
                ++favoriteCount;
                return stui::runtime::FavoriteList{};
            },
            {}, {}, {},
            [&saved](const stui::native::TattooLoadoutStoreTicket&)
                -> stui::runtime::TattooLoadoutResult {
                return stui::core::TattooLoadoutList{saved};
            },
            {},
            [](const stui::core::PreviewTattooLoadoutRequest& request)
                -> stui::core::PreviewTattooLoadoutResult {
                return stui::core::TattooLoadoutPreviewValue{
                    .actorFormId = request.actorFormId,
                    .plan = {.actorFormId = request.actorFormId},
                };
            },
            [&hasLatent](const stui::core::RestoreTattooLoadoutRequest& request)
                -> stui::core::RestoreTattooLoadoutResult {
                hasLatent = true;
                return stui::core::TattooLoadoutRestoreResultValue{
                    .actorFormId = request.actorFormId,
                };
            });
        runtime.setLoadoutLatentHooks(
            [&hasLatent] { return hasLatent; },
            [&pollCount]() -> std::optional<stui::core::RestoreTattooLoadoutResult> {
                ++pollCount;
                return std::nullopt;
            });

        model.initializeTattooLoadouts();
        runtime.pump();
        runtime.pump();
        model.selectTattooLoadout(0);
        expect(model.requestTattooLoadoutPreview(), "preview should succeed for timeout test");
        runtime.pump();
        runtime.pump();
        expect(model.confirmTattooLoadoutRestore(), "restore should queue for timeout test");
        runtime.pump();
        expect(pollCount == 0, "initial loadout restore must not poll synchronously");
        for (int frame = 1; frame < NativeSlotWorkflowRuntime::kLoadoutLatentPollMaxAttempts; ++frame) {
            now += 16ms;
            runtime.pump();
            expect(pollCount == frame && model.tattooLoadoutActorPending(),
                "loadout restore must stay pending before loadout safety cap");
        }
        now += 16ms;
        runtime.pump();
        expect(pollCount == NativeSlotWorkflowRuntime::kLoadoutLatentPollMaxAttempts,
            "loadout restore must timeout on loadout safety cap");
        expect(model.requestFavorite(tattoo(), true), "post-timeout op should queue");
        runtime.pump();
        expect(!model.tattooLoadoutActorPending() && model.error() &&
                model.error()->code == ServiceErrorCode::applyFailed &&
                model.error()->mutationSideEffect ==
                    stui::core::MutationSideEffect::mayHaveOccurred &&
                favoriteCount == 1,
            "loadout restore timeout must publish failure and release in-flight guard");
    }
}

void multiTattooLoadoutRestoreExceedingThirtyPollsSucceedsWithoutCutoff() {
    NativeCatalogBrowserModel catalog([] { return stui::repository::TattooCatalogSnapshot{}; });
    NativeSlotWorkflowModel model(catalog);
    stui::core::TattooLoadout saved{.name = "Large Set"};
    int pollCount{};
    bool hasLatent = false;
    auto now = std::chrono::steady_clock::time_point{};
    NativeSlotWorkflowRuntime runtime(
        model,
        []() -> ActorTargetResult { return ActorTarget{}; },
        [](std::uint32_t actor, TattooArea area) {
            auto slots = bodySlots();
            slots.actorFormId = actor;
            slots.area = area;
            return stui::core::TattooSlotsResult(std::move(slots));
        },
        [](const ApplyTattooRequest&) -> stui::core::ApplyTattooResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::applyFailed, "unused"});
        },
        [](const RemoveTattooRequest&) -> stui::core::RemoveTattooResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::removeFailed, "unused"});
        },
        [](const UpdateTattooAppearanceRequest&) -> UpdateTattooAppearanceResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::updateFailed, "unused"});
        },
        [](const SetTattooLockedRequest&) -> stui::core::SetTattooLockedResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::lockFailed, "unused"});
        },
        [](NativeSlotTask task) { task(); },
        [&now] { return now; },
        {}, {}, {}, {},
        [&saved](const stui::native::TattooLoadoutStoreTicket&)
            -> stui::runtime::TattooLoadoutResult {
            return stui::core::TattooLoadoutList{saved};
        },
        {},
        [](const stui::core::PreviewTattooLoadoutRequest& request)
            -> stui::core::PreviewTattooLoadoutResult {
            return stui::core::TattooLoadoutPreviewValue{
                .actorFormId = request.actorFormId,
                .plan = {.actorFormId = request.actorFormId},
            };
        },
        [&hasLatent](const stui::core::RestoreTattooLoadoutRequest& request)
            -> stui::core::RestoreTattooLoadoutResult {
            hasLatent = true;
            return stui::core::TattooLoadoutRestoreResultValue{
                .actorFormId = request.actorFormId,
            };
        });
    constexpr int kMultiTattooPolls = 45;
    runtime.setLoadoutLatentHooks(
        [&hasLatent] { return hasLatent; },
        [&pollCount, &hasLatent]() -> std::optional<stui::core::RestoreTattooLoadoutResult> {
            ++pollCount;
            if (pollCount < kMultiTattooPolls) return std::nullopt;
            hasLatent = false;
            return stui::core::TattooLoadoutRestoreResultValue{
                .actorFormId = 0x14,
            };
        });

    model.initializeTattooLoadouts();
    runtime.pump();
    runtime.pump();
    model.selectTattooLoadout(0);
    expect(model.requestTattooLoadoutPreview(), "preview should succeed for multi-tattoo test");
    runtime.pump();
    runtime.pump();
    expect(model.confirmTattooLoadoutRestore(), "restore should queue for multi-tattoo test");
    runtime.pump();
    expect(pollCount == 0, "initial multi-tattoo restore must not poll synchronously");
    for (int frame = 1; frame < kMultiTattooPolls; ++frame) {
        now += 16ms;
        runtime.pump();
        expect(pollCount == frame && model.tattooLoadoutActorPending(),
            "multi-tattoo loadout restore must keep polling past 30 total frames");
    }
    now += 16ms;
    runtime.pump();
    expect(pollCount == kMultiTattooPolls, "multi-tattoo restore must finish on poll 45");
    runtime.pump();
    expect(!model.tattooLoadoutActorPending() && !model.error() &&
            model.tattooLoadoutResult(),
        "multi-tattoo loadout restore must succeed cleanly past 30 total polls");
}

void invalidateCatalogPreviewClearsPendingLatentPollAndReleasesInFlight() {
    NativeCatalogBrowserModel catalog([] { return stui::repository::TattooCatalogSnapshot{}; });
    NativeSlotWorkflowModel model(catalog);
    int queryCount{}, begins{}, pollCount{};
    bool hasLatent = false;
    auto now = std::chrono::steady_clock::time_point{};
    NativeSlotWorkflowRuntime runtime(
        model,
        []() -> ActorTargetResult { return ActorTarget{}; },
        [&queryCount](std::uint32_t actor, TattooArea area) {
            ++queryCount;
            auto slots = bodySlots();
            slots.actorFormId = actor;
            slots.area = area;
            return stui::core::TattooSlotsResult(std::move(slots));
        },
        [](const ApplyTattooRequest&) -> stui::core::ApplyTattooResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::applyFailed, "unused"});
        },
        [](const RemoveTattooRequest&) -> stui::core::RemoveTattooResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::removeFailed, "unused"});
        },
        [](const UpdateTattooAppearanceRequest&) -> UpdateTattooAppearanceResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::updateFailed, "unused"});
        },
        [](const SetTattooLockedRequest&) -> stui::core::SetTattooLockedResult {
            return std::unexpected(stui::core::ServiceError{
                ServiceErrorCode::lockFailed, "unused"});
        },
        [](NativeSlotTask task) { task(); },
        [&now] { return now; },
        {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
        [&begins](const stui::core::CatalogPreviewBeginRequest&)
            -> stui::core::CatalogPreviewBeginResult {
            return stui::core::CatalogPreviewBeginSuccess{static_cast<std::uint64_t>(++begins)};
        },
        [](const stui::core::CatalogPreviewPaintRequest&)
            -> stui::core::CatalogPreviewPaintResult {
            return stui::core::CatalogPreviewPaintSuccess{};
        },
        [](const stui::core::CatalogPreviewRestoreRequest&)
            -> stui::core::CatalogPreviewRestoreResult {
            return stui::core::CatalogPreviewRestoreSuccess{};
        },
        [&hasLatent](const stui::core::CatalogPreviewCommitRequest& request)
            -> stui::core::CatalogPreviewCommitResult {
            hasLatent = true;
            return stui::core::ApplyTattooSuccess{
                request.apply.actorFormId,
                request.apply.area,
                request.apply.slot,
                request.apply.section,
                request.apply.name,
            };
        });
    runtime.setApplyLatentHooks(
        [&hasLatent] { return hasLatent; },
        [&pollCount]() -> std::optional<stui::core::ApplyTattooResult> {
            ++pollCount;
            return std::nullopt;
        });

    model.start();
    runtime.pump();
    expect(model.selectSlot(0), "slot should open for invalidation test");
    runtime.pump();
    TattooDefinition mark;
    mark.section = "Pack";
    mark.name = "Mark";
    mark.area = "Body";
    mark.texturePath = "mark.dds";
    runtime.selectCatalogPreview(mark);
    runtime.pump();
    expect(runtime.saveCatalogPreview(), "Save should queue before invalidation");
    runtime.pump();
    expect(pollCount == 0, "initial commit must park latent poll before invalidation");

    const int queriesBeforeInvalidate = queryCount;
    runtime.invalidateCatalogPreview();
    model.refreshSelectedArea();
    now += 16ms;
    runtime.pump();
    expect(pollCount == 0 && queryCount == queriesBeforeInvalidate + 1,
        "invalidateCatalogPreview must clear pending preview poll and release in-flight guard");
}

template <class Test>
int run(std::string_view name, Test&& test) {
    try {
        std::forward<Test>(test)();
        std::cout << "PASS " << name << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        return 1;
    }
}

}  // namespace

int main() {
    int failures = 0;
    failures += run("catalog preview serializes selection, Cancel and Save",
        catalogPreviewSerializesSelectionCloseAndSave);
    failures += run("catalog preview slot conflict on close abandons without deadlock",
        catalogPreviewSlotConflictOnCloseAbandonsWithoutDeadlock);
    failures += run("catalog preview restore failure allows retry and second close abandons",
        catalogPreviewRestoreFailureAllowsRetryAndSecondCloseAbandons);
    failures += run("nearby scan runs once per open and precedes selected Actor query",
        nearbyScanRunsOncePerOpenAndPrecedesSelectedActorQuery);
    failures += run("explicit NPC scan runs once and queries selected Actor",
        explicitNpcScanRunsOnceAndQueriesSelectedActor);
    failures += run("preview schedules once at exact debounce deadline", previewSchedulesOnceAtTheExactDebounceDeadline);
    failures += run("preview observes latest edits before in-flight guard", previewObservesLatestEditsBeforeTheInFlightGuard);
    failures += run("Save flushes pending preview without waiting for clock", saveFlushesPendingPreviewWithoutWaitingForClock);
    failures += run("preview exceptions remain retryable and release guard", previewExceptionsRemainRetryableAndReleaseTheGuard);
    failures += run("preview synchronization retry never requests another write", previewSynchronizationRetryNeverRequestsAnotherWrite);
    failures += run("stale preview completion cannot change replacement session", stalePreviewCompletionCannotChangeAReplacementSession);
    failures += run("schedules one Crosshair resolution before querying resolved Actor",
        schedulesOneCrosshairResolutionBeforeQueryingResolvedActor);
    failures += run("resolver exception fails without fallback and allows refresh",
        resolverExceptionFailsWithoutFallbackAndAllowsRefresh);
    failures += run("scheduler exception fails without fallback and allows refresh",
        schedulerExceptionFailsWithoutFallbackAndAllowsRefresh);
    failures += run("delivers resolver failure without replacing its error",
        deliversResolverFailureWithoutReplacingItsError);
    failures += run("ignores Crosshair completion after Player reselection",
        ignoresCrosshairCompletionAfterPlayerReselection);
    failures += run("schedules only one query and completes model", schedulesOnlyOneQueryAndCompletesModel);
    failures += run("apply schedules only after explicit confirmation", applySchedulesOnlyAfterExplicitConfirmation);
    failures += run("remove schedules only after explicit confirmation", removeSchedulesOnlyAfterExplicitConfirmation);
    failures += run("lock schedules one actor-scoped mutation and refreshes",
        lockSchedulesOneActorScopedMutationAndRefreshes);
    failures += run("converts operation and scheduler exceptions to model errors", convertsOperationAndSchedulerExceptionsToModelErrors);
    failures += run("converts Apply and scheduler exceptions to model errors", convertsApplyAndApplySchedulerExceptionsToModelErrors);
    failures += run("converts Remove exceptions to retryable model errors", convertsRemoveExceptionsToRetryableModelErrors);
    failures += run("schedules full appearance update once and releases in-flight guard", schedulesFullAppearanceUpdateOnceAndReleasesInFlightGuard);
    failures += run("schedules synchronization-only appearance update and releases in-flight guard", schedulesSynchronizeOnlyAppearanceUpdateAndReleasesInFlightGuard);
    failures += run("maps full appearance exceptions and scheduler rejection to updateFailed", mapsFullAppearanceExceptionsAndSchedulerRejectionToUpdateFailed);
    failures += run("maps synchronization-only exceptions and scheduler rejection to synchronizeFailed", mapsSynchronizeOnlyExceptionsAndSchedulerRejectionToSynchronizeFailed);
    failures += run("ignores stale completion after replacement query", ignoresStaleCompletionAfterAReplacementQuery);
    failures += run("favorite completion publishes only on next pump",
        favoriteCompletionPublishesOnlyOnTheNextPump);
    failures += run("recent load completion publishes only on next pump",
        recentLoadCompletionPublishesOnlyOnTheNextPump);
    failures += run("successful Apply schedules recent record through mailbox",
        successfulApplySchedulesRecentRecordThroughTheMailbox);
    failures += run("appearance preset completion publishes on next pump and maps failures",
        appearancePresetCompletionPublishesOnlyOnNextPumpAndMapsFailures);
    failures += run("missing appearance preset operation is retryable",
        missingAppearancePresetOperationCompletesAsRetryableError);
    failures += run("loadout store and preview publish through mailboxes",
        loadoutStoreAndPreviewPublishThroughMailboxes);
    failures += run("catalog preview commit latent poll paces one per frame and succeeds on third poll",
        catalogPreviewCommitLatentPollPacesOnePerFrameAndSucceedsOnThirdPoll);
    failures += run("apply latent poll paces one per frame and succeeds on third poll",
        applyLatentPollPacesOnePerFrameAndSucceedsOnThirdPoll);
    failures += run("loadout restore latent poll paces one per frame and succeeds on third poll",
        loadoutRestoreLatentPollPacesOnePerFrameAndSucceedsOnThirdPoll);
    failures += run("latent poll timeouts after 30 paced frames release in-flight and report failure",
        latentPollTimeoutsAfterThirtyPacedFramesReleaseInFlightAndReportFailure);
    failures += run("multi-tattoo loadout restore exceeding 30 polls succeeds without cutoff",
        multiTattooLoadoutRestoreExceedingThirtyPollsSucceedsWithoutCutoff);
    failures += run("invalidateCatalogPreview clears pending latent poll and releases in-flight",
        invalidateCatalogPreviewClearsPendingLatentPollAndReleasesInFlight);
    return failures == 0 ? 0 : 1;
}
