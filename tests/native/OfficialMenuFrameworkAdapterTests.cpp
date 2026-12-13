#include "textures/TextureResolver.h"
#include <RE/Skyrim.h>

#include "localization/TranslationCatalog.h"
#include "native/OfficialMenuFrameworkAdapter.h"
#include "native/NativeCatalogBrowserModel.h"
#include "native/NativeThumbnailController.h"
#include "native/NativeSlotWorkflowModel.h"
#include "native/NativeSlotWorkflowRuntime.h"
#include "core/TattooModels.h"

#include "native/LocalizedImGui.h"

#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <regex>
#include <stdexcept>
#include <string>
#include <string_view>

extern "C" __declspec(dllimport) const char* recordedUnformattedText();

namespace {

void loadoutPresentationDistinguishesOutcomesAndAnchorsFooter() {
    using namespace stui;
    if (native::loadoutStatusMessage(0, false) != "No loadouts saved." ||
        native::canCreateLoadout(20, false) || native::canCreateLoadout(0, true) ||
        !native::canCreateLoadout(19, false)) {
        throw std::runtime_error("expected empty, limit and pending presentation");
    }
    const auto labels = native::loadoutDropdownLabels({{.name = "Zebra"}, {.name = "Alpha"}});
    if (labels != std::vector<std::string>{"Zebra", "Alpha"})
        throw std::runtime_error("expected JSON order without sorting");
    const auto counts = native::loadoutCaptureCounts({.entries = {
        {.area = core::TattooArea::body}, {.area = core::TattooArea::body},
        {.area = core::TattooArea::feet}}});
    if (counts != std::array<std::size_t, 4>{2, 0, 0, 1})
        throw std::runtime_error("expected all four capture counts");
    if (native::loadoutResultLabel(core::TattooLoadoutRestoreState::success) != "Loadout applied" ||
        native::loadoutResultLabel(core::TattooLoadoutRestoreState::rollbackComplete) != "Rollback complete" ||
        native::loadoutResultLabel(core::TattooLoadoutRestoreState::rollbackIncomplete) != "Rollback incomplete" ||
        native::loadoutResultLabel(core::TattooLoadoutRestoreState::preflightRejected) != "Preflight rejected" ||
        native::loadoutResultLabel(core::TattooLoadoutRestoreState::forwardSynchronizationPending) != "Synchronization pending" ||
        native::loadoutResultLabel(core::TattooLoadoutRestoreState::rollbackSynchronizationPending) != "Rollback synchronization pending")
        throw std::runtime_error("expected distinct terminal and retry outcomes");
    if (native::formatLoadoutSlotReason(core::TattooArea::hands, 3, "Locked") != "HANDS / Slot 3: Locked")
        throw std::runtime_error("expected blocker area, slot and reason");
    const auto progress = native::loadoutFooterPresentation(native::TattooLoadoutScreen::restoring, false);
    const auto blocked = native::loadoutFooterPresentation(native::TattooLoadoutScreen::preview, false);
    if (progress.back || progress.cancel || progress.close || progress.primaryEnabled ||
        !blocked.back || !blocked.cancel || blocked.primaryEnabled ||
        blocked.primary != "Apply Loadout")
        throw std::runtime_error("expected no cancellation during mutation and disabled blocked Apply");
    const auto layout = native::calculateLoadoutContentLayout(400, 30);
    if (layout.contentHeight != 370 || layout.footerOffset != 370)
        throw std::runtime_error("expected scrollable content above anchored footer");
    const stui::core::TattooLoadoutList full(20, {.name = "Crimson"});
    if (native::canSaveLoadoutName(full, "New", false) ||
        !native::canSaveLoadoutName(full, "  CRIMSON  ", false) ||
        native::canSaveLoadoutName(full, "Crimson", true) ||
        native::canSaveLoadoutName({}, " \t ", false))
        throw std::runtime_error("full store permits only a named overwrite, and blank or pending Save is disabled");
}

void loadoutSummaryGroupsActionsAndPreservedSlotsAcrossAreas() {
    using namespace stui;
    core::TattooLoadoutPlan plan;
    plan.actions = {
        {.kind = core::TattooLoadoutActionKind::add, .area = core::TattooArea::body},
        {.kind = core::TattooLoadoutActionKind::replace, .area = core::TattooArea::body},
        {.kind = core::TattooLoadoutActionKind::remove, .area = core::TattooArea::face},
        {.kind = core::TattooLoadoutActionKind::appearance, .area = core::TattooArea::hands},
        {.kind = core::TattooLoadoutActionKind::unchanged, .area = core::TattooArea::feet},
    };
    plan.preservedExternal = {{core::TattooArea::face, 2}, {core::TattooArea::feet, 5}};
    const auto summary = native::summarizeLoadoutPlan(plan);
    if (summary[0].add != 1 || summary[0].replace != 1 || summary[0].remove != 0 ||
        summary[1].remove != 1 || summary[1].preserved != 1 ||
        summary[2].appearance != 1 || summary[3].unchanged != 1 ||
        summary[3].preserved != 1) {
        throw std::runtime_error("expected grouped actions and read-only preserved slots");
    }
}

void expect(bool condition, std::string_view message) {
    if (!condition) {
        throw std::runtime_error(std::string(message));
    }
}

void actorTargetIdentityUsesFixedWidthUppercaseFormId() {
    using namespace stui::native;
    expect(formatActorTargetIdentity({ActorTargetKind::crosshair, 0xA2C8E, "Lydia"}) ==
               "Lydia [0x000A2C8E]",
        "expected exact actor name and eight-digit uppercase form ID");
    expect(formatActorTargetIdentity(ActorTarget{}) == "Player [0x00000014]",
        "expected Player identity to retain leading zeroes");
    expect(formatActorTargetIdentity({ActorTargetKind::crosshair, 0xFFFFFFFF, ""}) ==
               "Unnamed Actor [0xFFFFFFFF]",
        "expected fallback actor name and full-width form ID");
    const ActorTarget player;
    expect(actorTargetTitle(&player) == "Target: Player [0x00000014]",
        "expected Target title to identify Player");
    const ActorTarget lydia{ActorTargetKind::crosshair, 0xA2C8E, "Lydia"};
    expect(actorTargetTitle(&lydia) == "Target: Lydia [0x000A2C8E]",
        "expected Target title to use the selected Actor name");
    const ActorTarget unnamed{ActorTargetKind::crosshair, 0x1234, ""};
    expect(actorTargetTitle(&unnamed) == "Target: Unnamed Actor [0x00001234]" &&
               actorTargetTitle(nullptr) == "Target: None",
        "expected unnamed and missing targets never to use a Player title");
}

void cameraControlFrameStaysOppositeMenuAndBoundsPointer() {
    using namespace stui::native;
    const auto frame = calculateBrowserCameraControlFrame(
        {100.0F, 50.0F}, {1920.0F, 1080.0F}, stui::runtime::MenuSide::right);
    const auto panel = OfficialMenuFrameworkAdapter::calculateFoundationLayout(
        {100.0F, 50.0F}, {1920.0F, 1080.0F}, stui::runtime::MenuSide::right);
    expect(frame.position.x == 120.0F && frame.position.y == 70.0F &&
            frame.position.x + frame.size.width <= panel.position.x - 12.0F,
        "camera frame must use the visible scene opposite a right-side menu");
    expect(browserCameraFrameContains(frame, {130.0F, 90.0F}) &&
            !browserCameraFrameContains(frame, {110.0F, 90.0F}) &&
            !browserCameraFrameContains(frame, {panel.position.x, 90.0F}) &&
            !browserCameraFrameContains(frame, {130.0F, 49.0F}),
        "camera gestures must only start inside the visible control rectangle");
    const auto mirrored = calculateBrowserCameraControlFrame(
        {100.0F, 50.0F}, {1920.0F, 1080.0F}, stui::runtime::MenuSide::left);
    expect(mirrored.position.x > frame.position.x &&
            std::abs(mirrored.size.width - frame.size.width) < 0.01F,
        "changing menu side must mirror the control frame without resizing it");
    const auto tiny = calculateBrowserCameraControlFrame(
        {0, 0}, {100, 60}, stui::runtime::MenuSide::right);
    expect(tiny.size.width == 0 && !browserCameraFrameContains(tiny, tiny.position),
        "insufficient scene space must not create an invisible input area");
}

void actorPickerTitlesDistinguishNpcAndFollowerModes() {
    using namespace stui::native;
    expect(actorPickerTitle(ActorPickerMode::all) == "Choose NPC",
        "expected the all-Actor picker title");
    expect(actorPickerTitle(ActorPickerMode::followers) == "Choose Follower",
        "expected the follower picker title");
}

void actorTargetStatusAndActionAvailabilityRequireResolvedIdentity() {
    using namespace stui::native;
    const ActorTarget actor;
    expect(actorTargetStatusLabel(true, nullptr) == "Scanning nearby Actors..." &&
               actorTargetStatusLabel(true, &actor) == "Scanning nearby Actors...",
        "expected resolution status to take precedence over an identity");
    expect(actorTargetStatusLabel(false, nullptr) == "No nearby Actor found",
        "expected explicit missing-target status");
    expect(actorTargetStatusLabel(false, &actor).empty(),
        "expected no target error for a resolved Actor");
    expect(actorTargetActionsEnabled(false, &actor), "expected resolved Actor actions");
    expect(!actorTargetActionsEnabled(true, &actor) &&
               !actorTargetActionsEnabled(true, nullptr) &&
               !actorTargetActionsEnabled(false, nullptr),
        "expected slot and mutation actions disabled without a resolved Actor");
}

void actorPickerShowsScanFailureInsteadOfEmptyState() {
    using namespace stui;
    const core::ServiceError failure{core::ServiceErrorCode::actorNotFound,
        "Loaded Actor scan failed"};
    expect(native::loadedActorPickerStatusMessage(native::ActorPickerMode::all,
            false, false, &failure) ==
            "Loaded Actor scan failed",
        "expected picker to present the scan failure before an empty result");
    expect(native::loadedActorPickerStatusMessage(native::ActorPickerMode::all,
            true, false, nullptr) ==
            "Scanning loaded Actors...",
        "expected in-flight scan status");
    expect(native::loadedActorPickerStatusMessage(native::ActorPickerMode::all,
            false, false, nullptr) ==
            "No loaded NPC matches the search.",
        "expected empty result only when scanning succeeded");
    expect(native::loadedActorPickerStatusMessage(native::ActorPickerMode::followers,
            false, false, nullptr) == "No loaded followers found.",
        "expected follower empty state after a successful scan");
    expect(native::loadedActorPickerStatusMessage(native::ActorPickerMode::all,
            false, true, nullptr).empty(),
        "expected no status when selectable Actors exist");
}

void editAppearanceHeaderAppendsLivePreviewStatusToActorIdentity() {
    using namespace stui::native;
    const ActorTarget player;
    const ActorTarget lydia{ActorTargetKind::crosshair, 0xA2C8E, "Lydia"};
    expect(formatActorTargetIdentityWithPreviewStatus(
               false, &player, LivePreviewStatus::pending) ==
               "Target: Player [0x00000014] - Preview pending...",
        "expected pending preview status after the Player identity");
    expect(formatActorTargetIdentityWithPreviewStatus(
               false, &lydia, LivePreviewStatus::applied) ==
               "Target: Lydia [0x000A2C8E] - Preview applied",
        "expected applied preview status after the crosshair target identity");
    expect(formatActorTargetIdentityWithPreviewStatus(
               false, &player, LivePreviewStatus::clean) ==
               "Target: Player [0x00000014]",
        "expected clean preview state not to add redundant text");
    expect(formatActorTargetIdentityWithPreviewStatus(
               true, &player, LivePreviewStatus::pending) ==
               "Scanning nearby Actors... - Preview pending...",
        "expected target resolution status to remain visible with preview status");
}

void actorTargetControlsRespectMutationAndCrosshairMode() {
    using namespace stui::native;
    const NearbyActorCandidate nearby{
        ActorTarget{ActorTargetKind::nearby, 0xA2C8E, "Lydia"}, 42.4F};
    expect(formatNearbyActorSelectorLabel(nearby, 2) ==
               "Lydia [0x000A2C8E] - 42 units##NearbyActor2",
        "expected nearby selector labels to include identity, distance, and stable ID");
    const LoadedActorCandidate explicitNpc{
        ActorTarget{ActorTargetKind::explicitNpc, 0x1020304, "Serana"}, 128.6F};
    expect(formatLoadedActorSelectorLabel(explicitNpc, 4) ==
               "Serana [0x01020304] - 129 units##ExplicitNpc4",
        "expected explicit NPC selector labels to include identity, distance, and stable ID");
    const auto nearbyControls = actorTargetControlPresentation(
        ActorTargetKind::nearby, false, false);
    expect(nearbyControls.playerEnabled && nearbyControls.crosshairEnabled &&
               !nearbyControls.refreshVisible,
        "expected nearby selection without a crosshair refresh action");
    for (const auto kind : {ActorTargetKind::player, ActorTargetKind::crosshair}) {
        for (const bool resolving : {false, true}) {
            const auto idle = actorTargetControlPresentation(kind, resolving, false);
            expect(idle.playerEnabled == (!resolving || kind == ActorTargetKind::crosshair) &&
                       idle.crosshairEnabled == !resolving,
                "expected target selection to pause while nearby scanning is in flight");
            expect(idle.refreshVisible == (kind == ActorTargetKind::crosshair),
                "expected Refresh only in Crosshair mode");
            expect(idle.refreshEnabled == (kind == ActorTargetKind::crosshair && !resolving),
                "expected Refresh to wait for existing target resolution");
            const auto busy = actorTargetControlPresentation(kind, resolving, true);
            expect(!busy.playerEnabled && !busy.crosshairEnabled && !busy.refreshEnabled,
                "expected every target control disabled during mutation");
            expect(busy.refreshVisible == (kind == ActorTargetKind::crosshair),
                "expected mutation not to change Refresh visibility");
        }
    }
}

void actorTargetHeaderIntentsStopFramesOnlyAfterAcceptedChanges() {
    using namespace stui::native;
    NativeCatalogBrowserModel catalog([] { return nullptr; });
    NativeSlotWorkflowModel workflow(catalog);
    workflow.start();
    const auto initial = workflow.takeSlotQuery();
    expect(initial.has_value(), "expected initial query");
    workflow.completeSlotQuery(initial->generation, stui::core::TattooSlots{
        .actorFormId = 0x14, .area = stui::core::TattooArea::body,
        .configuredCount = 1,
        .slots = {{.index = 0, .occupancy = stui::core::SlotOccupancy::slaveTats,
            .tattoo = stui::core::TattooEntry{.runtimeHandle = 73, .slot = 0}}},
    });
    expect(workflow.selectSlot(0) && workflow.beginEditAppearance(),
        "expected active edit session before target input");
    expect(!applyActorTargetHeaderIntent(workflow, ActorTargetHeaderIntent::none) &&
               !applyActorTargetHeaderIntent(workflow, ActorTargetHeaderIntent::refresh),
        "expected no-op and hidden Refresh to keep the current frame");
    expect(workflow.editAppearance(), "expected no-op header to preserve edit session");
    expect(applyActorTargetHeaderIntent(workflow, ActorTargetHeaderIntent::crosshair),
        "expected accepted Crosshair input to end the old frame");
    expect(!workflow.editAppearance() && !workflow.slots() && !workflow.actorTarget() &&
               workflow.screen() == SlotWorkflowScreen::currentSlots,
        "expected accepted target input to invalidate all captured actor presentation");
    expect(!applyActorTargetHeaderIntent(workflow, ActorTargetHeaderIntent::refresh),
        "expected resolving Refresh input rejected");
    auto resolution = workflow.takeActorTargetRequest();
    expect(resolution.has_value(), "expected explicit Crosshair resolution");
    workflow.completeActorTargetResolution(resolution->generation,
        ActorTarget{ActorTargetKind::crosshair, 0xA2C8E, "Lydia"});
    expect(applyActorTargetHeaderIntent(workflow, ActorTargetHeaderIntent::refresh) &&
               !workflow.actorTarget(),
        "expected Refresh to invalidate the previous NPC identity");
    expect(applyActorTargetHeaderIntent(workflow, ActorTargetHeaderIntent::player) &&
               workflow.actorTarget() && workflow.actorTarget()->formId == 0x14,
        "expected explicit Player input to restore exactly Player");
    const auto playerQuery = workflow.takeSlotQuery();
    expect(playerQuery.has_value(), "expected query after explicit Player selection");
    workflow.completeSlotQuery(playerQuery->generation, stui::core::TattooSlots{
        .actorFormId = 0x14, .area = stui::core::TattooArea::body,
        .configuredCount = 1,
        .slots = {{.index = 0, .occupancy = stui::core::SlotOccupancy::slaveTats,
            .tattoo = stui::core::TattooEntry{.runtimeHandle = 73, .slot = 0}}},
    });
    expect(applyActorTargetHeaderIntent(workflow, ActorTargetHeaderIntent::npcPicker) &&
            workflow.explicitNpcPickerOpen(), "expected NPC button to open the unified picker");
    const auto scan = workflow.takeLoadedActorScanRequest();
    expect(scan.has_value(), "expected one explicit NPC scan");
    expect(!applyActorTargetHeaderIntent(workflow, ActorTargetHeaderIntent::npcPicker),
        "expected repeated NPC input blocked while its scan is pending");
    workflow.completeLoadedActorScan(scan->generation, LoadedActorList{});
    expect(applyActorTargetHeaderIntent(workflow, ActorTargetHeaderIntent::npcPicker) &&
            !workflow.explicitNpcPickerOpen() && workflow.actorTarget()->formId == 0x14 &&
            workflow.slots() && !workflow.takeLoadedActorScanRequest(),
        "second NPC click must close the picker without retargeting or rescanning");
    expect(workflow.toggleSlotLock(0), "expected pending mutation fixture");
    for (const auto intent : {ActorTargetHeaderIntent::player,
             ActorTargetHeaderIntent::crosshair, ActorTargetHeaderIntent::refresh,
             ActorTargetHeaderIntent::npcPicker}) {
        expect(!applyActorTargetHeaderIntent(workflow, intent),
            "expected header input rejected while mutation is pending");
    }
    expect(workflow.actorTarget() && workflow.actorTarget()->formId == 0x14 && workflow.slots(),
        "expected rejected header input to preserve the mutation Actor and snapshot");
}

float returnVersionThree() {
    return 3.13F;
}

struct FakeWindow {
    bool open{};
    bool blocking{true};
};

FakeWindow g_window;
std::string g_itemPath;
stui::native::MenuCallback g_itemCallback{};

void addSectionItem(const char* path, stui::native::MenuCallback callback) {
    g_itemPath = path;
    g_itemCallback = callback;
}

void* addWindow(stui::native::MenuCallback) {
    return &g_window;
}

void setWindowOpen(void* window, bool open) noexcept {
    static_cast<FakeWindow*>(window)->open = open;
}

bool isWindowOpen(const void* window) noexcept {
    return static_cast<const FakeWindow*>(window)->open;
}

void setWindowBlocking(void* window, bool blocking) noexcept {
    static_cast<FakeWindow*>(window)->blocking = blocking;
}

stui::native::MenuFrameworkBindings completeBindings() {
    return {
        &returnVersionThree,
        &addSectionItem,
        &addWindow,
        &setWindowOpen,
        &isWindowOpen,
        &setWindowBlocking,
    };
}

void rejectsIncompleteExportTable() {
    stui::native::MenuFrameworkBindings bindings{};
    bindings.getVersion = &returnVersionThree;

    const stui::native::OfficialMenuFrameworkAdapter adapter(bindings);

    expect(!adapter.available(), "expected incomplete export table rejection");
}

void translatesSectionAndNonPausingWindowState() {
    g_window = {};
    g_window.blocking = true;
    g_itemPath.clear();
    g_itemCallback = nullptr;
    stui::native::OfficialMenuFrameworkAdapter adapter(completeBindings());

    expect(adapter.available(), "expected complete bindings");
    expect(adapter.setSection("SlaveTatsUI").has_value(), "expected section setup");
    auto window = adapter.addWindow(nullptr, false);
    expect(window.has_value(), "expected opaque window token");
    expect(adapter.addSectionItem("Tattoo Browser", nullptr).has_value(),
           "expected browser item registration");
    adapter.setWindowOpen(*window, true);

    expect(g_itemPath == "SlaveTatsUI/Tattoo Browser", "expected composed item path");
    expect(!g_window.blocking, "expected non-pausing window");
    expect(adapter.isWindowOpen(*window), "expected translated open state");
}

void defaultAdapterIsUnavailableWithoutLoadedFramework() {
    const stui::native::OfficialMenuFrameworkAdapter adapter;

    expect(!adapter.available(), "expected absent runtime framework to remain optional");
    expect(adapter.version() == 0.0F, "expected zero version without loaded framework");
}

void foundationLayoutKeepsActorVisibleBesideLeftPanel() {
    const auto layout = stui::native::OfficialMenuFrameworkAdapter::calculateFoundationLayout(
        {10.0F, 20.0F}, {1000.0F, 800.0F});

    expect(layout.position.x == 30.0F && layout.position.y == 40.0F,
           "expected left-edge position with margin");
    expect(layout.size.width == 466.0F && layout.size.height == 760.0F,
           "expected actor-visible full-height side panel");
    const auto right = stui::native::OfficialMenuFrameworkAdapter::calculateFoundationLayout(
        {10.0F, 20.0F}, {1000.0F, 800.0F}, stui::runtime::MenuSide::right);
    expect(right.position.x == 524.0F && right.position.y == 40.0F &&
            right.size.width == layout.size.width && right.size.height == layout.size.height,
        "expected right-aligned panel to preserve size and viewport margin");
    const auto ultrawide = stui::native::OfficialMenuFrameworkAdapter::calculateFoundationLayout(
        {0.0F, 0.0F}, {2560.0F, 1080.0F});
    expect(ultrawide.position.x == 20.0F && ultrawide.size.width > 1100.0F &&
            ultrawide.size.width < 1280.0F && ultrawide.size.height == 1040.0F,
        "expected the ultrawide panel to leave the actor side visible");
    const auto narrow = stui::native::OfficialMenuFrameworkAdapter::calculateFoundationLayout(
        {0.0F, 0.0F}, {640.0F, 480.0F});
    expect(narrow.position.x == 20.0F && narrow.size.width == 360.0F &&
            narrow.size.height == 440.0F,
        "expected a usable panel on a narrow viewport");
    const auto tiny = stui::native::OfficialMenuFrameworkAdapter::calculateFoundationLayout(
        {0.0F, 0.0F}, {300.0F, 200.0F});
    expect(tiny.size.width == 260.0F && tiny.size.height == 160.0F,
        "expected panel bounds not to exceed a tiny viewport");
}

void cameraPointerInputUsesOnlySpaceOutsidePanel() {
    using stui::native::browserCameraPointerInput;
    stui::native::BrowserCameraGestureState gesture;
    const auto inside = browserCameraPointerInput(
        gesture, true, true, true, 15.0F, -8.0F, 1.0F);
    expect(inside.orbitX == 0.0F && inside.orbitY == 0.0F && inside.zoom == 0.0F,
        "drag and wheel over the actual menu must not move camera");
    const auto outside = browserCameraPointerInput(
        gesture, false, true, true, 15.0F, -8.0F, 0.0F);
    expect(outside.orbitX == 0.0F && outside.orbitY == 0.0F,
        "drag started on the menu must not orbit after leaving its bounds");
    (void)browserCameraPointerInput(gesture, false, false, false, 0.0F, 0.0F, 0.0F);
    (void)browserCameraPointerInput(gesture, false, true, false, 0.0F, 0.0F, 0.0F);
    const auto exteriorDrag = browserCameraPointerInput(
        gesture, false, true, true, 15.0F, -8.0F, 0.0F);
    expect(exteriorDrag.orbitX == 15.0F && exteriorDrag.orbitY == 8.0F,
        "drag started outside all UI should orbit camera");
    (void)browserCameraPointerInput(gesture, false, false, false, 0.0F, 0.0F, 0.0F);
    const auto noDrag = browserCameraPointerInput(
        gesture, false, false, false, 15.0F, -8.0F, 1.0F);
    expect(noDrag.orbitX == 0.0F && noDrag.orbitY == 0.0F,
        "hover alone must not orbit camera");
    expect(noDrag.zoom == 1.0F, "wheel outside UI may zoom camera");
    (void)browserCameraPointerInput(gesture, false, true, false, 0, 0, 0, true);
    const auto pan = browserCameraPointerInput(gesture, false, true, true, 10, -5, 0, true);
    expect(pan.panX == 10 && pan.panY == 5 && pan.orbitX == 0 && pan.orbitY == 0,
        "Alt drag must pan without also orbiting");
    const auto keys = browserCameraPointerInput(gesture, false, false, false,
        0, 0, 0, true, 1, 1, 0.02F);
    expect(keys.orbitX > 0 && keys.panY > 0,
        "Alt keyboard commands must reach the camera only within its frame");
    const auto blockedKeys = browserCameraPointerInput(gesture, true, false, false,
        0, 0, 0, true, 1, 1, 0.02F);
    expect(blockedKeys.empty(), "UI focus must block keyboard camera commands");
}

void cameraFocusIsLimitedToThePlayerForInitialQa() {
    using stui::native::ActorTarget;
    using stui::native::ActorTargetKind;
    using stui::native::browserCameraTargetFormId;
    const ActorTarget player{ActorTargetKind::player, 0x14, "Player"};
    const ActorTarget npc{ActorTargetKind::nearby, 0x1234, "NPC"};
    const ActorTarget invalidPlayer{ActorTargetKind::player, 0x1234, "Player"};
    expect(browserCameraTargetFormId(&player) == 0x14,
        "Player may receive camera focus");
    expect(browserCameraTargetFormId(&npc) == 0 &&
            browserCameraTargetFormId(&invalidPlayer) == 0 &&
            browserCameraTargetFormId(nullptr) == 0,
        "NPC, malformed Player and missing targets must release camera focus");
}

void thumbnailPresentationFitsWithoutStretchingAndLabelsFailures() {
    const auto wide = stui::native::fitCatalogThumbnail(400, 200, 180.0F, 140.0F);
    expect(wide.width == 180.0F && wide.height == 90.0F,
           "expected wide texture fitted without stretching");

    const auto tall = stui::native::fitCatalogThumbnail(100, 400, 180.0F, 140.0F);
    expect(tall.width == 35.0F && tall.height == 140.0F,
           "expected tall texture fitted without stretching");

    const auto visible = stui::native::fitVisibleThumbnail(
        1024, 1024, 0.25F, 0.375F, 0.75F, 0.625F, 180.0F, 140.0F);
    expect(visible.width == 180.0F && visible.height == 90.0F,
           "Slot and Browser should fit the visible tattoo rather than transparent margins");

    expect(stui::native::catalogThumbnailStatusLabel(
               stui::native::NativeThumbnailStatus::loading) == "Loading",
           "expected explicit loading label");
    expect(stui::native::catalogThumbnailStatusLabel(
               stui::native::NativeThumbnailStatus::missing) == "Missing",
           "expected explicit missing label");
    expect(stui::native::catalogThumbnailStatusLabel(
               stui::native::NativeThumbnailStatus::broken) == "Broken",
           "expected explicit broken label");
    expect(stui::native::catalogThumbnailStatusLabel(
               stui::native::NativeThumbnailStatus::ready).empty(),
           "expected ready texture without a status label");
    expect(stui::native::catalogThumbnailStatusLabel(
               stui::native::NativeThumbnailStatus::placeholder).empty(),
           "expected placeholder without a status label");
}

void thumbnailBackgroundButtonAlternatesBlackAndWhite() {
    using stui::native::ThumbnailBackgroundMode;
    auto mode = ThumbnailBackgroundMode::black;
    expect(stui::native::thumbnailBackgroundFillColor(mode) == 0xFF000000,
        "expected black as the initial thumbnail background");
    mode = stui::native::toggledThumbnailBackgroundMode(mode);
    expect(mode == ThumbnailBackgroundMode::white &&
            stui::native::thumbnailBackgroundFillColor(mode) == 0xFFFFFFFF,
        "expected first button press to choose white background");
    mode = stui::native::toggledThumbnailBackgroundMode(mode);
    expect(mode == ThumbnailBackgroundMode::black &&
            stui::native::thumbnailBackgroundFillColor(mode) == 0xFF000000,
        "expected second button press to restore black background");
}

void thumbnailViewLookupMapsDuplicatePathVariantsToOneView() {
    const std::vector<stui::native::NativeThumbnailView> views{
        {.texturePath = "textures/actors/character/slavetats/a.dds"},
        {.texturePath = "textures/actors/character/slavetats/b.dds"},
    };

    expect(stui::native::findCatalogThumbnailViewIndex(
               "textures/actors/character/slavetats/a.dds", views) == 0,
           "expected first entry to map to the first thumbnail view");
    expect(stui::native::findCatalogThumbnailViewIndex(
               "TEXTURES\\ACTORS\\CHARACTER\\SLAVETATS\\A.DDS", views) == 0,
           "expected slash and case variant to reuse the first thumbnail view");
    expect(stui::native::findCatalogThumbnailViewIndex(
               "textures/actors/character/slavetats/b.dds", views) == 1,
           "expected third entry to map to the second unique thumbnail view");
}

void thumbnailGridGroupsTwoCardsIntoEachRow() {
    const auto first = stui::native::catalogCardGridPosition(0, 2);
    const auto second = stui::native::catalogCardGridPosition(1, 2);
    const auto third = stui::native::catalogCardGridPosition(2, 2);

    expect(first.row == 0 && first.column == 0,
        "expected first card in row zero column zero");
    expect(second.row == 0 && second.column == 1,
        "expected second card beside first card in row zero");
    expect(third.row == 1 && third.column == 0,
        "expected third card at the start of row one");
}

void thumbnailGridHonorsConfiguredTattoosPerRow() {
    constexpr float nameLine = 20.0F;
    constexpr float verticalPadding = 8.0F;
    const auto four = stui::native::catalogGridMetrics(900.0F, 4, nameLine, verticalPadding);
    expect(four.columnCount == 4, "expected player count to become column count");
    expect(four.cardWidth == 225.0F, "expected card width to divide panel by count");
    expect(four.thumbnailHeight == 225.0F, "expected square thumbnail frame");
    expect(four.rowHeight == 253.0F, "expected row height from square frame plus name");
    const auto eight = stui::native::catalogGridMetrics(360.0F, 8, nameLine, verticalPadding);
    expect(eight.columnCount == 8 && eight.cardWidth == 45.0F,
        "expected eight columns even on a narrow panel");
    const auto invalid = stui::native::catalogGridMetrics(0.0F, 4, nameLine, verticalPadding);
    expect(invalid.columnCount == 1 && invalid.cardWidth == 0.0F,
        "expected invalid width to avoid divide-by-zero");
    const auto sixth = stui::native::catalogCardGridPosition(5, 6);
    const auto seventh = stui::native::catalogCardGridPosition(6, 6);
    expect(sixth.row == 0 && sixth.column == 5,
        "expected sixth card at the end of the first row");
    expect(seventh.row == 1 && seventh.column == 0,
        "expected seventh card to begin the next row");
}

void galleryRequestsOnlyNearbyRows() {
    const auto top = stui::native::catalogVisibleCardRange(0.0F, 320.0F, 160.0F, 6, 1000);
    expect(top.begin == 0 && top.end == 18,
        "expected first two rows plus one nearby row");
    const auto middle = stui::native::catalogVisibleCardRange(1600.0F, 320.0F, 160.0F, 6, 1000);
    expect(middle.begin == 54 && middle.end == 78,
        "expected bounded thumbnail window around the scrolled rows");
}

void browseFooterReservesStableSelectionSpace() {
    const auto waiting = stui::native::catalogBrowseFooterHeight(40.0F, false);
    const auto browsing = stui::native::catalogBrowseFooterHeight(40.0F, true);
    expect(waiting == 80.0F && browsing == 160.0F,
        "Browse should reserve enough footer space before a tattoo is selected");
    expect(stui::native::catalogBrowseFooterHeight(-1.0F, true) == 0.0F,
        "invalid frame height must not grow the footer");
}

void thumbnailCardWidgetsHaveStableUniqueIds() {
    expect(stui::native::catalogCardWidgetId("Thumbnail", "source-a.json", 7) ==
               "Thumbnail##source-a.json:7",
        "expected thumbnail ID derived from stable catalog identity");
    expect(stui::native::catalogCardWidgetId("Thumbnail", "source-a.json", 7) !=
               stui::native::catalogCardWidgetId("Thumbnail", "source-b.json", 7),
        "expected equal source indices from different files to remain unique");
}

void favoriteButtonsUseFontAwesomeStarIcons() {
    expect(stui::native::catalogFavoriteButtonIcon(false) == 0xF006U,
        "expected unselected favorite action to use the Font Awesome regular star icon");
    expect(stui::native::catalogFavoriteButtonIcon(true) == 0xF005U,
        "expected selected favorite action to use the Font Awesome solid star icon");
}

void favoriteButtonSizeContainsItsIcon() {
    expect(stui::native::catalogIconButtonSize(16.0F, 4.0F) == 24.0F,
        "expected the minimum icon button size for a normal font glyph");
    expect(stui::native::catalogIconButtonSize(30.0F, 4.0F) == 38.0F,
        "expected tall icon glyphs to expand the button rather than clip");
}

void browserGridUsesRemainingHeightWithoutVerticalScrolling() {
    const auto collapsed = stui::native::calculateCatalogBrowserGridLayout(
        700.0F, 40.0F, 60.0F, 3);
    expect(collapsed.gridHeight == 660.0F,
        "expected footer height reserved below the collapsed-filter grid");
    expect(collapsed.rowHeight == 220.0F && collapsed.thumbnailHeight == 160.0F,
        "expected three equal image-first rows with collapsed filters");

    const auto filterOverlay = stui::native::calculateCatalogBrowserGridLayout(
        700.0F, 40.0F, 60.0F, 3);
    expect(filterOverlay.gridHeight == collapsed.gridHeight &&
            filterOverlay.thumbnailHeight == collapsed.thumbnailHeight,
        "expected filter overlay to preserve the thumbnail grid height");

    const auto constrained = stui::native::calculateCatalogBrowserGridLayout(
        80.0F, 40.0F, 60.0F, 3);
    expect(constrained.thumbnailHeight == 0.0F,
        "expected small windows to clamp thumbnail height instead of going negative");
}

void catalogBadgeAnchorsInsideThumbnailTopRightCorner() {
    const auto badge = stui::native::calculateCatalogBadgeLayout(
        200.0F, 40.0F, 16.0F, 6.0F, 3.0F, 4.0F);

    expect(badge.x == 144.0F && badge.y == 4.0F,
        "expected area badge anchored four pixels from the thumbnail top-right");
    expect(badge.width == 52.0F && badge.height == 22.0F,
        "expected area badge padding around its text");
    expect(badge.textX == 150.0F && badge.textY == 7.0F,
        "expected area text inset inside the badge background");
}

void catalogMaterialBadgesUseStableOrderAndIgnoreLegacyMetadata() {
    stui::repository::TattooDefinition allThree;
    allThree.glow = 1;
    allThree.bump = "marks/all_n.dds";
    allThree.glossiness = 1.0F;

    expect(stui::native::catalogMaterialBadgeLabels(allThree) ==
            std::vector<std::string_view>{"Glow", "Bump", "Gloss"},
        "expected stable Glow Bump Gloss badge order");
    expect(stui::native::catalogMaterialBadgeLabels({}).empty(),
        "expected legacy metadata to produce no material badges");
}

void catalogMaterialBadgesAnchorBottomLeftAndOmitOverflow() {
    const std::vector<std::pair<std::string_view, float>> labels{
        {"Glow", 32.0F},
        {"Bump", 36.0F},
        {"Gloss", 38.0F},
    };
    const auto layouts = stui::native::calculateCatalogMaterialBadgeLayouts(
        labels, 160.0F, 120.0F, 16.0F, 4.0F, 2.0F, 4.0F, 4.0F, 32.0F);

    expect(layouts.size() == 3 && layouts[0].label == "Glow" &&
            layouts[1].label == "Bump" && layouts[2].label == "Gloss",
        "expected every fitting material badge in label order");
    expect(layouts[0].bounds.x == 4.0F && layouts[0].bounds.y == 96.0F,
        "expected first material badge anchored to the thumbnail bottom-left");
    expect(layouts[1].bounds.x == 48.0F && layouts[2].bounds.x == 96.0F,
        "expected material badges to advance horizontally with spacing");
    expect(layouts.back().bounds.x + layouts.back().bounds.width <= 156.0F,
        "expected material badges to remain inside the right margin");

    const auto constrained = stui::native::calculateCatalogMaterialBadgeLayouts(
        labels, 90.0F, 120.0F, 16.0F, 4.0F, 2.0F, 4.0F, 4.0F, 32.0F);
    expect(constrained.size() == 1 && constrained.front().label == "Glow",
        "expected a narrow thumbnail to omit rather than clip overflow badges");

    const auto shortThumbnail = stui::native::calculateCatalogMaterialBadgeLayouts(
        labels, 160.0F, 40.0F, 16.0F, 4.0F, 2.0F, 4.0F, 4.0F, 32.0F);
    expect(shortThumbnail.empty(),
        "expected a short thumbnail to omit badges that overlap top indicators");
    const auto smallerThanBadge = stui::native::calculateCatalogMaterialBadgeLayouts(
        labels, 160.0F, 16.0F, 16.0F, 4.0F, 2.0F, 4.0F, 4.0F, 0.0F);
    expect(smallerThanBadge.empty(),
        "expected a thumbnail shorter than a badge to omit material badges");
}

void catalogFilterControlsWrapAgainstTheActualRemainingRowWidth() {
    expect(stui::native::catalogControlFitsOnSameLine(300.0F, 180.0F, 8.0F, 100.0F),
        "expected next filter control to fit in the actual remaining row width");
    expect(!stui::native::catalogControlFitsOnSameLine(
               300.0F, 220.0F, 8.0F, 100.0F),
        "expected next filter control to wrap when previous controls consume the row");
}

void thumbnailCardsReserveNoPersistentMetadataRow() {
    const float metadataHeight =
        stui::native::calculateCatalogCardMetadataHeight(24.0F, 4.0F);
    expect(metadataHeight == 0.0F,
        "expected thumbnail cards to reserve no persistent name row");

    const auto layout = stui::native::calculateCatalogBrowserGridLayout(
        700.0F, 40.0F, metadataHeight, 3);
    expect(layout.thumbnailHeight == 220.0F,
        "expected each thumbnail to use the full available row height");
}

void footerControlAlignsToRightContentEdge() {
    expect(stui::native::calculateRightAlignedControlX(300.0F, 64.0F) == 236.0F,
        "expected close button aligned to the footer right edge");
    expect(stui::native::calculateRightAlignedControlX(40.0F, 64.0F) == 0.0F,
        "expected constrained footer alignment clamped inside its cell");
}

void unifiedFooterKeepsCloseAtRightEdge() {
    const auto layout = stui::native::calculateUnifiedFooterLayout(300.0F, 64.0F);

    expect(layout.actionWidth == 236.0F,
        "expected workflow actions to stop before the fixed Close column");
    expect(layout.closeWidth == 64.0F,
        "expected Close column to preserve its requested width");
    expect(layout.closeX == 236.0F,
        "expected Close to start at the same right-aligned position on every screen");

    const auto constrained = stui::native::calculateUnifiedFooterLayout(40.0F, 64.0F);
    expect(constrained.actionWidth == 0.0F && constrained.closeWidth == 40.0F &&
            constrained.closeX == 0.0F,
        "expected constrained unified footer to keep Close inside available content");
}

void pinnedFooterReservesTheBottomRowAfterShortContent() {
    expect(stui::native::calculatePinnedFooterY(220.0F, 180.0F, 24.0F) == 376.0F,
        "expected a short content region to place its footer at the bottom row");
    expect(stui::native::calculatePinnedFooterY(220.0F, 12.0F, 24.0F) == 220.0F,
        "expected an overflowing footer never to move above the current cursor");
}

void pickerFooterActionsStayRightAlignedInNavigationOrder() {
    const auto layout = stui::native::calculatePickerFooterActionLayout(
        200.0F,
        60.0F,
        50.0F,
        8.0F);

    expect(layout.groupWidth == 118.0F,
        "expected Cancel and Close widths plus one spacing interval");
    expect(layout.cancelX == 82.0F,
        "expected footer action group aligned to the right edge");
    expect(layout.closeX == 150.0F,
        "expected Close after Cancel in navigation order");
}

void tattooColorComponentsPreserveRgbChannelOrder() {
    const auto components = stui::native::tattooColorComponents(0x804020);

    expect(components.red == 128.0F / 255.0F &&
            components.green == 64.0F / 255.0F &&
            components.blue == 32.0F / 255.0F,
        "expected 0xRRGGBB unpacked without swapping color channels");
    expect(stui::native::tattooColorValue({1.0F, 128.0F / 255.0F, 0.0F}) ==
            0xFF8000,
        "expected RGB picker components rounded into 0xRRGGBB");

    const auto glow = stui::native::tattooColorComponents(0x102030);
    expect(stui::native::tattooColorValue(glow) == 0x102030,
        "expected glow RGB components to round-trip without swapping channels");
}

void editAppearanceUsesSessionStateForSaveAndThumbnailPresentation() {
    const stui::native::AppearanceEditSession unchangedSession{
        .texturePath = "textures/tattoos/unchanged.dds",
        .original = {.color = 0x123456, .alpha = 0.25F},
        .edited = {.color = 0x123456, .alpha = 0.25F},
    };
    const stui::native::AppearanceEditSession changedSession{
        .texturePath = "textures/tattoos/edited.dds",
        .glowTexture = "textures/tattoos/edited_g.dds",
        .bump = "textures/tattoos/edited_n.dds",
        .original = {
            .color = 0x123456,
            .alpha = 0.25F,
            .glow = 0x102030,
            .glossiness = 2.5F,
            .specularStrength = 1.25F,
            .emissiveMult = 3.0F,
        },
        .edited = {
            .color = 0x804020,
            .alpha = 0.75F,
            .glow = 0x102030,
            .glossiness = 2.5F,
            .specularStrength = 1.25F,
            .emissiveMult = 3.0F,
        },
    };
    auto materialChangedSession = changedSession;
    materialChangedSession.edited = materialChangedSession.original;
    materialChangedSession.edited.glow = 0x203040;

    expect(stui::native::isAppearanceSaveEnabled(
               stui::native::SlotWorkflowScreen::editAppearance,
               &unchangedSession),
        "unchanged appearance must allow Save to exit without writing");
    expect(stui::native::isAppearanceSaveEnabled(
               stui::native::SlotWorkflowScreen::editAppearance,
               &changedSession),
        "changed appearance must enable Save");
    expect(stui::native::isAppearanceSaveEnabled(
               stui::native::SlotWorkflowScreen::editAppearance,
               &materialChangedSession),
        "material-only edits must enable Save");
    expect(!stui::native::isAppearanceSaveEnabled(
               stui::native::SlotWorkflowScreen::savingAppearance,
               &changedSession),
        "saving appearance must disable duplicate Save");

    expect(stui::native::appearanceTextureMetadata(changedSession.glowTexture) ==
               "textures/tattoos/edited_g.dds" &&
               stui::native::appearanceTextureMetadata(changedSession.bump) ==
               "textures/tattoos/edited_n.dds" &&
               stui::native::appearanceTextureMetadata("") == "None",
        "expected advanced texture metadata to remain read-only and show None when absent");
    auto textureSelectedSession = changedSession;
    textureSelectedSession.edited.glowTexture = "textures/tattoos/selected_g.dds";
    textureSelectedSession.edited.bump = "textures/tattoos/selected_n.dds";
    expect(stui::native::appearanceTextureMetadata(textureSelectedSession, true) ==
               "textures/tattoos/selected_g.dds" &&
               stui::native::appearanceTextureMetadata(textureSelectedSession, false) ==
               "textures/tattoos/selected_n.dds",
        "expected current texture metadata to follow edited selections");

    const auto thumbnail = stui::native::editAppearanceThumbnailPresentation(&changedSession);
    expect(thumbnail && thumbnail->color.red == 128.0F / 255.0F &&
               thumbnail->color.green == 64.0F / 255.0F &&
               thumbnail->color.blue == 32.0F / 255.0F,
        "expected edit thumbnail tint to use the session edited RGB color");
    expect(thumbnail->alpha == 0.75F,
        "expected edit thumbnail tint to use the session edited alpha");
    expect(thumbnail->texturePath == "textures/tattoos/edited.dds",
        "expected edit thumbnail to use the session texture path");

    expect(!stui::native::editAppearanceThumbnailPresentation(nullptr),
        "expected cancelled edit sessions to stop thumbnail presentation safely");

    auto currentFrameSession = changedSession;
    currentFrameSession.edited = {.color = 0x204080, .alpha = 0.5F};
    const auto currentFrameThumbnail =
        stui::native::editAppearanceThumbnailPresentation(&currentFrameSession);
    expect(currentFrameThumbnail &&
               currentFrameThumbnail->color.red == 32.0F / 255.0F &&
               currentFrameThumbnail->color.green == 64.0F / 255.0F &&
               currentFrameThumbnail->color.blue == 128.0F / 255.0F &&
               currentFrameThumbnail->alpha == 0.5F,
        "expected thumbnail presentation to refresh from the current frame edit values");

    const auto save = stui::native::appearanceSavePresentation(
        stui::native::SlotWorkflowScreen::editAppearance,
        &changedSession);
    expect(save.label == "Save" && save.enabled,
        "expected full-update edits to present an enabled Save action");
    expect(stui::native::isAppearanceEditingEnabled(
               stui::native::SlotWorkflowScreen::editAppearance,
               &changedSession),
        "expected full-update appearance controls to remain enabled");

    auto retrySession = changedSession;
    retrySession.mode = stui::core::UpdateTattooAppearanceMode::synchronizeOnly;
    const auto retry = stui::native::appearanceSavePresentation(
        stui::native::SlotWorkflowScreen::editAppearance,
        &retrySession);
    expect(retry.label == "Save" && retry.enabled,
        "expected Save label to stay separate from operation retry");
    expect(!stui::native::isAppearanceEditingEnabled(
               stui::native::SlotWorkflowScreen::editAppearance,
               &retrySession),
        "expected synchronize-only retry to disable color and alpha controls");

    const auto savingRetry = stui::native::appearanceSavePresentation(
        stui::native::SlotWorkflowScreen::savingAppearance,
        &retrySession);
    expect(savingRetry.label == "Save" && !savingRetry.enabled,
        "expected saving appearance to disable duplicate Save");
}

void editAppearanceLayoutHidesEmptyMetadataAndUsesExpandedRanges() {
    using namespace stui::native;
    const std::vector<stui::repository::TattooTextureOption> options{
        {.label = "Pack default", .path = "marks/default_g.dds"},
        {.label = "Soft glow", .path = "marks/soft_g.dds"},
    };
    const auto hidden = materialTextureSelectorPresentation({}, "marks/current.dds", true);
    const auto selected = materialTextureSelectorPresentation(options, "marks/soft_g.dds", true);
    const auto unlisted = materialTextureSelectorPresentation(options, "marks/current.dds", false);
    const auto packDefault = materialTextureSelectorPresentation(options, "marks/default_g.dds", true);
    expect(!hidden.visible && selected.visible &&
            selected.currentLabel == "Soft glow" &&
            selected.widgetId == "##GlowTextureSelector" &&
            unlisted.currentLabel == "Current (unlisted)" &&
            unlisted.widgetId == "##BumpTextureSelector" &&
            packDefault.currentLabel == "Pack default" &&
            options[1].path == "marks/soft_g.dds",
        "expected controlled texture selector labels, exact paths, and stable IDs");
    expect(!shouldShowAppearanceTextureMetadata("") &&
               shouldShowAppearanceTextureMetadata("textures/tattoos/glow.dds"),
        "expected empty texture metadata to stay hidden");

    const auto spacious = calculateEditAppearanceThumbnailLayout(400.0F, 300.0F, 30.0F);
    expect(spacious.size == 160.0F && spacious.xOffset == 120.0F,
        "expected a centered 160-pixel square thumbnail when space permits");
    const auto narrow = calculateEditAppearanceThumbnailLayout(120.0F, 300.0F, 30.0F);
    expect(narrow.size == 120.0F && narrow.xOffset == 0.0F,
        "expected thumbnail size to fit narrow content without overflow");
    const auto shortLayout = calculateEditAppearanceThumbnailLayout(400.0F, 100.0F, 30.0F);
    expect(shortLayout.size == 70.0F && shortLayout.xOffset == 165.0F,
        "expected thumbnail size to preserve footer space");

    const auto ranges = editAppearanceControlRanges();
    expect(ranges.glossinessMax == 1000.0F && ranges.specularStrengthMax == 100.0F,
        "expected expanded material slider ranges");
}

void launcherShowsBuiltModVersion() {
    const std::string label(stui::native::launcherModVersionLabel());
    const std::string expectedPrefix = std::string("SlaveTats UI v") + SLAVETATSUI_VERSION + " (";
    expect(label.starts_with(expectedPrefix) &&
            std::regex_match(label.substr(expectedPrefix.size()),
                std::regex(R"([0-9a-f]{7}(-dirty)?\))")),
        "expected launcher version and short Git commit hash with optional dirty marker");
}

void appearancePresetPresentationCoversEmptyLimitAndPendingStates() {
    using namespace stui::native;
    expect(appearancePresetStatusMessage(AppearancePresetUiState::unavailable) ==
            "Unavailable" &&
            appearancePresetStatusMessage(AppearancePresetUiState::empty) ==
                "No appearance presets saved." &&
            appearancePresetStatusMessage(AppearancePresetUiState::ready).empty() &&
            appearancePresetStatusMessage(AppearancePresetUiState::limitReached) ==
                "20 preset limit reached" &&
            appearancePresetStatusMessage(AppearancePresetUiState::pending) ==
                "Updating appearance presets...",
        "expected deterministic preset status copy");
    expect(canCreateAppearancePreset(0, false) &&
            canCreateAppearancePreset(19, false) &&
            !canCreateAppearancePreset(20, false) &&
            !canCreateAppearancePreset(1, true),
        "expected create enabled only below limit while idle");
}

void editAppearanceRendererOrchestrationOrdersInputAndCancel() {
    stui::native::NativeCatalogBrowserModel catalog([] { return nullptr; });
    stui::native::NativeSlotWorkflowModel workflow(catalog);
    workflow.start();
    const auto query = workflow.takeSlotQuery();
    expect(query.has_value(), "expected initial slot query for renderer fixture");
    workflow.completeSlotQuery(query->generation, stui::core::TattooSlots{
        .actorFormId = 0x14,
        .area = stui::core::TattooArea::body,
        .configuredCount = 1,
        .slots = {{
            .index = 0,
            .occupancy = stui::core::SlotOccupancy::slaveTats,
            .tattoo = stui::core::TattooEntry{
                .runtimeHandle = 73,
                .texturePath = "textures/tattoos/current-frame.dds",
                .slot = 0,
                .color = 0x123456,
                .alpha = 0.25F,
                .glow = 0x102030,
                .glossiness = 2.5F,
                .specularStrength = 1.25F,
                .emissiveMult = 3.0F,
            },
        }},
    });
    expect(workflow.selectSlot(0) && workflow.beginEditAppearance(),
        "expected renderer fixture to open an edit session");

    std::vector<std::string> events;
    std::optional<stui::native::AppearanceThumbnailPresentation> thumbnail;
    stui::native::orchestrateEditAppearanceFrame(
        workflow,
        {
            .appearanceChanged = true,
            .color = 0x204080,
            .alpha = 0.5F,
            .glow = 0x406080,
            .glossiness = 3.5F,
            .specularStrength = 2.25F,
            .emissiveMult = 4.0F,
        },
        [&events] { events.emplace_back("teardown"); },
        [&events, &thumbnail](const auto& presentation) {
            events.emplace_back("thumbnail");
            thumbnail = presentation;
        });

    expect(events == std::vector<std::string>{"thumbnail"},
        "expected an active edit frame to continue into thumbnail presentation");
    expect(thumbnail &&
               thumbnail->texturePath == "textures/tattoos/current-frame.dds" &&
               thumbnail->color.red == 32.0F / 255.0F &&
               thumbnail->color.green == 64.0F / 255.0F &&
               thumbnail->color.blue == 128.0F / 255.0F &&
               thumbnail->alpha == 0.5F,
        "expected current-frame input applied before thumbnail presentation query");
    const auto* editedSession = workflow.editAppearance();
    expect(editedSession && editedSession->edited.glow == 0x406080 &&
               editedSession->edited.glossiness == 3.5F &&
               editedSession->edited.specularStrength == 2.25F &&
               editedSession->edited.emissiveMult == 4.0F,
        "expected frame interaction to forward every editable material value without mutation");

    events.clear();
    thumbnail.reset();
    bool sessionResetBeforeTeardown = false;
    stui::native::orchestrateEditAppearanceFrame(
        workflow,
        {.intent = stui::native::EditAppearanceIntent::cancel},
        [&workflow, &events, &sessionResetBeforeTeardown] {
            sessionResetBeforeTeardown = workflow.editAppearance() == nullptr;
            events.emplace_back("teardown");
        },
        [&events](const auto&) { events.emplace_back("continuation"); });

    expect(workflow.screen() == stui::native::SlotWorkflowScreen::slotActions &&
               !workflow.editAppearance(),
        "expected Cancel to reset the edit session and return to Slot Actions");
    expect(sessionResetBeforeTeardown &&
               events == std::vector<std::string>{"teardown"},
        "expected teardown before any post-Cancel renderer continuation");
}

void livePreviewPresentationMatchesTransactionState() {
    using namespace stui::native;
    expect(livePreviewStatusLabel(LivePreviewStatus::clean).empty(), "clean has no status");
    expect(livePreviewStatusLabel(LivePreviewStatus::pending) == "Preview pending...", "pending label");
    expect(livePreviewStatusLabel(LivePreviewStatus::updating) == "Updating preview...", "updating label");
    expect(livePreviewStatusLabel(LivePreviewStatus::applied) == "Preview applied", "applied label");
    expect(livePreviewStatusLabel(LivePreviewStatus::restoring) == "Restoring original appearance...", "restore label");
    expect(livePreviewStatusLabel(LivePreviewStatus::previewError).empty() &&
        livePreviewStatusLabel(LivePreviewStatus::restoreError).empty(), "errors use service messages");
    const auto absent = livePreviewPresentation(SlotWorkflowScreen::currentSlots, nullptr);
    expect(!absent.save.visible && !absent.cancel.visible && !absent.close.visible && !absent.retry.visible,
        "no session has no editor actions");
    AppearanceEditSession session;
    for (auto status : {LivePreviewStatus::clean, LivePreviewStatus::pending,
             LivePreviewStatus::updating, LivePreviewStatus::applied}) {
        session.status = status;
        const auto ui = livePreviewPresentation(SlotWorkflowScreen::editAppearance, &session);
        expect(ui.save.visible && ui.save.enabled && ui.cancel.enabled && ui.close.enabled && !ui.retry.visible,
            "editor allows one Save, Cancel or Close intent even while preview runs");
    }
    for (auto status : {LivePreviewStatus::previewError, LivePreviewStatus::restoreError}) {
        session.status = status;
        session.exitIntent = status == LivePreviewStatus::restoreError ? AppearanceExitIntent::close : AppearanceExitIntent::none;
        for (auto mode : {stui::core::UpdateTattooAppearanceMode::updateAndSynchronize,
                 stui::core::UpdateTattooAppearanceMode::synchronizeOnly}) {
            session.mode = mode;
            const auto ui = livePreviewPresentation(SlotWorkflowScreen::editAppearance, &session);
            const auto expected = status == LivePreviewStatus::restoreError
                ? (mode == stui::core::UpdateTattooAppearanceMode::synchronizeOnly ? "Retry Restore Sync" : "Retry Restore")
                : (mode == stui::core::UpdateTattooAppearanceMode::synchronizeOnly ? "Retry Preview Sync" : "Retry Preview");
            expect(ui.retry.visible && ui.retry.enabled && ui.retryLabel == expected && !ui.save.enabled,
                "retry matches failed purpose and preserves sync-only mode");
            expect(ui.cancel.enabled == (status == LivePreviewStatus::previewError) &&
                ui.close.enabled == (status == LivePreviewStatus::previewError), "restore error retains exit intent");
        }
    }
    for (auto intent : {AppearanceExitIntent::save, AppearanceExitIntent::cancel, AppearanceExitIntent::close}) {
        session.exitIntent = intent;
        session.status = intent == AppearanceExitIntent::save ? LivePreviewStatus::updating : LivePreviewStatus::restoring;
        const auto ui = livePreviewPresentation(SlotWorkflowScreen::editAppearance, &session);
        expect(!ui.save.enabled && !ui.cancel.enabled && !ui.close.enabled && !ui.retry.enabled,
            "accepted exit intent disables duplicate actions");
        expect(!isAppearanceEditingEnabled(SlotWorkflowScreen::editAppearance, &session), "exit blocks edits");
    }
}

struct LivePreviewRendererFixture {
    stui::native::NativeCatalogBrowserModel catalog{[] { return nullptr; }};
    stui::native::NativeSlotWorkflowModel workflow{catalog};

    LivePreviewRendererFixture() {
        using namespace stui::core;
        workflow.start();
        const auto query = workflow.takeSlotQuery();
        workflow.completeSlotQuery(query->generation, TattooSlots{
            .actorFormId = 0x14, .area = TattooArea::body, .configuredCount = 1,
            .slots = {{.index = 0, .occupancy = SlotOccupancy::slaveTats,
                .tattoo = TattooEntry{.runtimeHandle = 73, .texturePath = "preview.dds", .slot = 0}}}});
        expect(workflow.selectSlot(0) && workflow.beginEditAppearance(), "editor fixture");
        workflow.setEditedAppearance(0x123456, 0.5F);
    }
};

void livePreviewFrameRoutesOneIntentAndDefersClose() {
    using namespace stui::native;
    using namespace stui::core;
    using namespace std::chrono_literals;
    for (auto intent : {EditAppearanceIntent::save, EditAppearanceIntent::cancel, EditAppearanceIntent::close,
             EditAppearanceIntent::retry}) {
        LivePreviewRendererFixture fixture;
        auto& workflow = fixture.workflow;
        workflow.advanceLivePreview(std::chrono::steady_clock::time_point{});
        workflow.advanceLivePreview(std::chrono::steady_clock::time_point{} + 1000ms);
        const auto targetControls = actorTargetControlPresentation(
            workflow.selectedTargetKind(), workflow.isActorTargetResolutionInFlight(), workflow.isMutationInFlight());
        expect(!targetControls.playerEnabled && !targetControls.crosshairEnabled && !targetControls.refreshEnabled,
            "real preview ownership disables Actor header actions");
        expect(!applyActorTargetHeaderIntent(workflow, ActorTargetHeaderIntent::crosshair), "preview blocks target transition");
        workflow.selectArea(TattooArea::hands);
        workflow.backToSlots();
        expect(workflow.selectedArea() == TattooArea::body && workflow.screen() == SlotWorkflowScreen::editAppearance &&
            !workflow.selectSlot(0) && !workflow.requestRemove() && !workflow.toggleSelectedSlotLock(),
            "preview ownership blocks navigation and unrelated mutations");
        const auto preview = workflow.takeAppearanceRequest();
        expect(preview.has_value(), "preview fixture");
        if (intent == EditAppearanceIntent::retry) {
            workflow.completeAppearanceUpdate(preview->generation, std::unexpected(ServiceError{
                ServiceErrorCode::synchronizeFailed, "sync failed"}));
        } else {
            workflow.completeAppearanceUpdate(preview->generation, UpdateTattooAppearanceSuccess{});
        }
        int teardowns = 0;
        int continuations = 0;
        orchestrateEditAppearanceFrame(workflow, {.intent = intent}, [&] { ++teardowns; },
            [&](const auto& thumbnail) {
                expect(workflow.editAppearance() && thumbnail.texturePath == "preview.dds", "only live session references are rendered");
                ++continuations;
            });
        int closes = 0;
        if (intent == EditAppearanceIntent::save) {
            expect(!workflow.editAppearance() && !workflow.takeAppearanceRequest() && workflow.takeSlotQuery(),
                "Save commits applied preview with refresh and no duplicate write");
            expect(teardowns == 1 && continuations == 0, "Save invalidation ends frame before scoped rendering");
            expect(!dispatchMenuCloseRequest(workflow, [&] { ++closes; }), "Save never closes menu");
        } else {
            expect(teardowns == 0 && continuations == 1, "pending operation retains valid presentation");
            expect(!applyEditAppearanceIntent(workflow, intent), "duplicate input is rejected");
            const auto operation = workflow.takeAppearanceRequest();
            expect(operation && operation->purpose == (intent == EditAppearanceIntent::retry
                    ? AppearanceOperationPurpose::preview : AppearanceOperationPurpose::restore), "exact intent purpose");
            expect(operation->request.color == (intent == EditAppearanceIntent::retry ? 0x123456 : 0x000000), "exact edited or original value");
            expect(operation->request.mode == (intent == EditAppearanceIntent::retry
                    ? UpdateTattooAppearanceMode::synchronizeOnly : UpdateTattooAppearanceMode::updateAndSynchronize), "retry preserves sync-only");
            expect(!dispatchMenuCloseRequest(workflow, [&] { ++closes; }), "no close before restore success");
            workflow.completeAppearanceUpdate(operation->generation, UpdateTattooAppearanceSuccess{});
            expect(dispatchMenuCloseRequest(workflow, [&] { ++closes; }) == (intent == EditAppearanceIntent::close),
                "only Close emits menu callback after restore success");
        }
        expect(!dispatchMenuCloseRequest(workflow, [&] { ++closes; }) && closes == (intent == EditAppearanceIntent::close ? 1 : 0),
            "menu close is consumable exactly once");
    }
}

void livePreviewExitInputHandlesPendingAndInFlightFrames() {
    using namespace stui::native;
    using namespace stui::core;
    using namespace std::chrono_literals;
    for (bool inFlight : {false, true}) {
        for (auto intent : {EditAppearanceIntent::save, EditAppearanceIntent::cancel, EditAppearanceIntent::close}) {
            LivePreviewRendererFixture fixture;
            auto& workflow = fixture.workflow;
            std::optional<SlotAppearanceTicket> preview;
            if (inFlight) {
                workflow.advanceLivePreview(std::chrono::steady_clock::time_point{});
                workflow.advanceLivePreview(std::chrono::steady_clock::time_point{} + 1000ms);
                preview = workflow.takeAppearanceRequest();
                expect(preview.has_value(), "in-flight fixture");
            }
            expect(!applyEditAppearanceIntent(workflow, EditAppearanceIntent::none) &&
                !applyEditAppearanceIntent(workflow, EditAppearanceIntent::retry), "unavailable inputs cannot emit work");
            int teardowns = 0;
            int continuations = 0;
            orchestrateEditAppearanceFrame(workflow, {.intent = intent}, [&] { ++teardowns; },
                [&](const auto&) { ++continuations; });
            expect(!applyEditAppearanceIntent(workflow, intent), "pending exit rejects duplicate input");
            if (!inFlight && intent != EditAppearanceIntent::save) {
                expect(teardowns == 1 && continuations == 0 && !workflow.editAppearance() &&
                    !workflow.takeAppearanceRequest(), "Cancel and Close before preview end frame without runtime writes");
            } else {
                expect(teardowns == 0 && continuations == 1, "active operation keeps editor frame alive");
                if (inFlight) {
                    expect(!workflow.takeAppearanceRequest(), "exit waits for exact active preview");
                    workflow.completeAppearanceUpdate(preview->generation, UpdateTattooAppearanceSuccess{});
                }
                const auto operation = workflow.takeAppearanceRequest();
                if (inFlight && intent == EditAppearanceIntent::save) {
                    expect(!operation && !workflow.editAppearance(), "Save reuses successful active preview");
                } else {
                    expect(operation && operation->purpose == (intent == EditAppearanceIntent::save
                            ? AppearanceOperationPurpose::commit : AppearanceOperationPurpose::restore), "intent schedules only matching work");
                    workflow.completeAppearanceUpdate(operation->generation, UpdateTattooAppearanceSuccess{});
                }
            }
            int closes = 0;
            expect(dispatchMenuCloseRequest(workflow, [&] { ++closes; }) == (intent == EditAppearanceIntent::close),
                "only Close intent closes after completion");
            expect(!dispatchMenuCloseRequest(workflow, [&] { ++closes; }), "duplicate close dispatch is empty");
        }
    }
}

void livePreviewRetryInputPreservesFailedPurposeAndMode() {
    using namespace stui::native;
    using namespace stui::core;
    using namespace std::chrono_literals;
    for (bool restore : {false, true}) {
        for (auto error : {ServiceErrorCode::synchronizeFailed, ServiceErrorCode::actorNotFound}) {
            LivePreviewRendererFixture fixture;
            auto& workflow = fixture.workflow;
            workflow.advanceLivePreview(std::chrono::steady_clock::time_point{});
            workflow.advanceLivePreview(std::chrono::steady_clock::time_point{} + 1000ms);
            auto operation = workflow.takeAppearanceRequest();
            expect(operation.has_value(), "preview retry fixture");
            if (restore) {
                workflow.completeAppearanceUpdate(operation->generation, UpdateTattooAppearanceSuccess{});
                expect(applyEditAppearanceIntent(workflow, EditAppearanceIntent::close), "Close starts restore");
                operation = workflow.takeAppearanceRequest();
                expect(operation.has_value(), "restore retry fixture");
            }
            workflow.completeAppearanceUpdate(operation->generation, std::unexpected(ServiceError{error, "operation failed"}));
            expect(applyEditAppearanceIntent(workflow, EditAppearanceIntent::retry), "error offers matching retry input");
            expect(!applyEditAppearanceIntent(workflow, EditAppearanceIntent::retry), "retry input cannot duplicate pending work");
            const auto retry = workflow.takeAppearanceRequest();
            expect(retry && retry->purpose == operation->purpose && retry->request.actorFormId == 0x14 &&
                retry->request.runtimeHandle == 73 && retry->request.color == (restore ? 0x000000 : 0x123456),
                "retry retains purpose and exact appearance identity");
            expect(retry->request.mode == (error == ServiceErrorCode::synchronizeFailed
                    ? UpdateTattooAppearanceMode::synchronizeOnly : UpdateTattooAppearanceMode::updateAndSynchronize),
                "sync retry cannot repeat a completed write");
            int closes = 0;
            expect(!dispatchMenuCloseRequest(workflow, [&] { ++closes; }), "failed/pending restore does not close");
            workflow.completeAppearanceUpdate(retry->generation, UpdateTattooAppearanceSuccess{});
            if (restore) {
                expect(!dispatchMenuCloseRequest(workflow, {}), "missing callback does not lose close request");
            }
            expect(dispatchMenuCloseRequest(workflow, [&] { ++closes; }) == restore,
                "successful restore retry preserves requested Close");
            expect(!dispatchMenuCloseRequest(workflow, [&] { ++closes; }), "retry closes at most once");
        }
    }
}

void currentSlotColorSwatchUsesOwnedTattooColorAtBottomRight() {
    const stui::core::TattooSlot owned{
        .index = 2,
        .occupancy = stui::core::SlotOccupancy::slaveTats,
        .tattoo = stui::core::TattooEntry{.color = 0x123456},
    };

    const auto swatch = stui::native::calculateSlotColorSwatch(
        owned, 200.0F, 120.0F, 16.0F, 6.0F);

    expect(swatch.has_value(), "expected owned Current Slot to expose a color swatch");
    expect(swatch->x == 178.0F && swatch->y == 98.0F && swatch->size == 16.0F,
        "expected color swatch anchored inside the thumbnail bottom-right corner");
    expect(swatch->fillColor == 0xFF563412U,
        "expected 0xRRGGBB tattoo color packed for ImGui without swapped channels");
    expect(swatch->borderColor == 0xFF202020U,
        "expected a dark opaque outline around the color swatch");
}

void currentSlotColorSwatchSkipsEmptyAndExternalSlots() {
    const stui::core::TattooSlot empty{};
    const stui::core::TattooSlot external{
        .index = 3,
        .occupancy = stui::core::SlotOccupancy::external,
        .tattoo = stui::core::TattooEntry{.color = 0xABCDEF},
    };

    expect(!stui::native::calculateSlotColorSwatch(
                empty, 200.0F, 120.0F, 16.0F, 6.0F).has_value(),
        "expected empty Current Slot to omit the color swatch");
    expect(!stui::native::calculateSlotColorSwatch(
                external, 200.0F, 120.0F, 16.0F, 6.0F).has_value(),
        "expected external Current Slot to omit the color swatch");
}

void catalogTooltipIncludesInUseSlotDetails() {
    expect(stui::native::formatCatalogTattooTooltip("Corruption", {}) == "Corruption",
        "expected unused tattoo tooltip to contain only its name");
    expect(stui::native::formatCatalogTattooTooltip("Corruption", {2, 5}) ==
            "Corruption\nIn use: Slots 2, 5",
        "expected In Use tooltip to list every matching Current Slot");
}

void pageInputKeepsPendingEditsUntilEnterOrFocusLoss() {
    stui::native::CatalogBrowserPageInputState state;
    state.synchronize(1, 5);
    expect(state.pendingPageNumber() == 2, "expected one-based committed page value");

    state.pendingPageNumber() = 4;
    expect(!state.finishFrame(true, false, false).has_value(),
           "expected active edit not to commit on a keystroke");
    state.synchronize(1, 5);
    expect(state.pendingPageNumber() == 4,
           "expected pending edit to survive the next frame");

    const auto enterCommit = state.finishFrame(true, true, false);
    expect(enterCommit == 4, "expected Enter to commit the edited one-based value");
    state.synchronize(3, 5);
    expect(state.pendingPageNumber() == 4,
           "expected committed model page to resynchronize the input");

    state.pendingPageNumber() = 5;
    expect(!state.finishFrame(true, false, false).has_value(),
           "expected second pending edit not to commit early");
    const auto focusLossCommit = state.finishFrame(false, false, true);
    expect(focusLossCommit == 5,
           "expected focus loss to commit the edited one-based value");

    state.synchronize(0, 5);
    state.pendingPageNumber() = -7;
    expect(state.finishFrame(false, true, false) == 0,
           "expected invalid low input to reach model clamping as zero");
    state.synchronize(0, 0);
    state.pendingPageNumber() = 3;
    expect(!state.finishFrame(false, true, false).has_value(),
           "expected empty pagination not to commit");
}

void classifiesEmptyCatalogSeparatelyFromNoMatches() {
    const stui::repository::TattooPage validEmptyCatalog{
        .totalEntries = 0,
        .matchedEntries = 0,
        .pageCount = 0,
    };
    const auto emptyState =
        stui::native::classifyCatalogBrowserEmptyState(true, validEmptyCatalog);
    expect(emptyState == stui::native::CatalogBrowserEmptyState::emptyCatalog,
           "expected a valid zero-entry snapshot to be an empty catalog");
    expect(stui::native::catalogBrowserEmptyMessage(emptyState) ==
               "The tattoo catalog is empty. Refresh the catalog to browse tattoos.",
           "expected explicit empty-catalog message");

    const stui::repository::TattooPage noMatches{
        .totalEntries = 3,
        .matchedEntries = 0,
        .pageCount = 0,
    };
    const auto noMatchState =
        stui::native::classifyCatalogBrowserEmptyState(true, noMatches);
    expect(noMatchState == stui::native::CatalogBrowserEmptyState::noMatches,
           "expected filtered zero matches from a non-empty catalog");
    expect(stui::native::catalogBrowserEmptyMessage(noMatchState) ==
               "No tattoos match the current filters.",
           "expected explicit no-match message");

    expect(stui::native::classifyCatalogBrowserEmptyState(false, noMatches) ==
               stui::native::CatalogBrowserEmptyState::emptyCatalog,
           "expected no snapshot to remain an empty-catalog state");

    const auto noAppliedMatches =
        stui::native::classifyCatalogBrowserEmptyState(true, noMatches, true);
    expect(noAppliedMatches == stui::native::CatalogBrowserEmptyState::noAppliedMatches,
           "expected Applied-only empty results to have a distinct state");
    expect(stui::native::catalogBrowserEmptyMessage(noAppliedMatches) ==
               "No applied tattoos match the current filters.",
           "expected Applied-only empty state guidance");

    const auto noFavoriteMatches =
        stui::native::classifyCatalogBrowserEmptyState(true, noMatches, false, true);
    expect(noFavoriteMatches == stui::native::CatalogBrowserEmptyState::noFavoriteMatches &&
            stui::native::catalogBrowserEmptyMessage(noFavoriteMatches) ==
                "No favorite tattoos match the current filters.",
        "expected Favorites-only empty state guidance");
    const auto noFavoriteAppliedMatches =
        stui::native::classifyCatalogBrowserEmptyState(true, noMatches, true, true);
    expect(noFavoriteAppliedMatches == stui::native::CatalogBrowserEmptyState::noFavoriteAppliedMatches &&
            stui::native::catalogBrowserEmptyMessage(noFavoriteAppliedMatches) ==
                "No favorite applied tattoos match the current filters.",
        "expected combined filter empty state guidance");

    const auto noRecentMatches =
        stui::native::classifyCatalogBrowserEmptyState(true, noMatches, false, false, true);
    expect(stui::native::catalogBrowserEmptyMessage(noRecentMatches) ==
            "No recently used tattoos match the current filters.",
        "expected Recently Used empty state guidance");
    const auto noFavoriteRecentMatches =
        stui::native::classifyCatalogBrowserEmptyState(true, noMatches, false, true, true);
    expect(stui::native::catalogBrowserEmptyMessage(noFavoriteRecentMatches) ==
            "No favorite recently used tattoos match the current filters.",
        "expected Favorites and Recently Used empty state guidance");
    const auto noAppliedRecentMatches =
        stui::native::classifyCatalogBrowserEmptyState(true, noMatches, true, false, true);
    expect(stui::native::catalogBrowserEmptyMessage(noAppliedRecentMatches) ==
            "No applied recently used tattoos match the current filters.",
        "expected Applied and Recently Used empty state guidance");
    const auto noFavoriteAppliedRecentMatches =
        stui::native::classifyCatalogBrowserEmptyState(true, noMatches, true, true, true);
    expect(stui::native::catalogBrowserEmptyMessage(noFavoriteAppliedRecentMatches) ==
            "No favorite applied recently used tattoos match the current filters.",
        "expected combined Recently Used empty state guidance");
}

void sourceOptionsDistinguishDuplicatePackNamesAndPreserveIds() {
    const std::vector<stui::repository::TattooSourceOption> sources{
        {.sourceId = "source-a.json", .packName = "Shared Pack"},
        {.sourceId = "source-b.json", .packName = "Shared Pack"},
    };

    const auto options = stui::native::buildCatalogBrowserSourceOptions(sources);
    expect(options.size() == 2, "expected one presentation option per source");
    expect(options[0].label == "Shared Pack (source-a.json)" &&
               options[1].label == "Shared Pack (source-b.json)",
           "expected duplicate pack names to include distinct source IDs");
    expect(options[0].sourceId == "source-a.json" &&
               options[1].sourceId == "source-b.json",
           "expected selection payloads to preserve exact source IDs");
}

void slotCardsExposeAddReplaceAndDisabledTreatments() {
    expect(stui::native::slotCardTreatment(stui::core::SlotOccupancy::empty) ==
               stui::native::SlotCardTreatment::add,
        "expected empty slot Add treatment");
    expect(stui::native::slotCardTreatment(stui::core::SlotOccupancy::slaveTats) ==
               stui::native::SlotCardTreatment::replace,
        "expected SlaveTats slot Replace treatment");
    expect(stui::native::slotCardTreatment(stui::core::SlotOccupancy::external) ==
               stui::native::SlotCardTreatment::disabled,
        "expected external slot disabled treatment");
}

void slotAreaTabsOnlyForceSelectionWhenModelChanges() {
    using namespace stui::native;
    using stui::core::TattooArea;
    SlotAreaTabSelectionState state;
    expect(state.synchronize(TattooArea::body) == TattooArea::body,
        "initial tab must follow the workflow area");
    expect(!state.synchronize(TattooArea::body),
        "idle frames must not override a pending user tab click");
    expect(state.synchronize(TattooArea::face) == TattooArea::face,
        "a workflow area change must synchronize once");
    expect(!state.synchronize(TattooArea::face),
        "a synchronized tab must remain free to switch");
    expect(state.synchronize(TattooArea::feet) == TattooArea::feet,
        "programmatic area changes must synchronize too");
}

void slotCardsOmitActionTextAndKeepReadOnlyStatus() {
    expect(stui::native::slotCardStatusLabel(stui::core::SlotOccupancy::empty) ==
               "",
        "empty slot must not repeat an action label");
    expect(stui::native::slotCardStatusLabel(stui::core::SlotOccupancy::slaveTats) ==
               "",
        "managed slot must reserve space for the thumbnail");
    expect(stui::native::slotCardStatusLabel(stui::core::SlotOccupancy::external) ==
               "",
        "external slot must use its indicator instead of text");
    const auto dot = stui::native::calculateSlotReadOnlyIndicator(
        stui::core::SlotOccupancy::external, 210.0F, 26.0F);
    expect(dot && dot->x == 202.0F && dot->y == 13.0F && dot->radius == 4.0F &&
            dot->color == 0xFF4040EF,
        "external slot must have a red dot within its top-right header");
    expect(!stui::native::calculateSlotReadOnlyIndicator(
               stui::core::SlotOccupancy::empty, 210.0F, 26.0F) &&
            !stui::native::calculateSlotReadOnlyIndicator(
               stui::core::SlotOccupancy::slaveTats, 210.0F, 26.0F) &&
            !stui::native::calculateSlotReadOnlyIndicator(
               stui::core::SlotOccupancy::external, 8.0F, 4.0F),
        "owned, empty, and undersized cards must not draw a read-only dot");
}

void workflowBreadcrumbTracksEveryScreenAndConfirmation() {
    using stui::native::SlotWorkflowScreen;
    using stui::native::TattooLoadoutScreen;
    using stui::native::workflowBreadcrumb;
    expect(workflowBreadcrumb(SlotWorkflowScreen::currentSlots, TattooLoadoutScreen::none) ==
               "Current Slots",
        "slots breadcrumb should identify the root");
    expect(workflowBreadcrumb(SlotWorkflowScreen::picker, TattooLoadoutScreen::none) ==
               "Current Slots / Browse",
        "browse breadcrumb should retain its parent");
    expect(workflowBreadcrumb(SlotWorkflowScreen::preview, TattooLoadoutScreen::none) ==
               "Current Slots / Browse / Preview",
        "preview breadcrumb should show the selection path");
    expect(workflowBreadcrumb(SlotWorkflowScreen::applying, TattooLoadoutScreen::none) ==
               "Current Slots / Browse / Preview",
        "apply progress should keep preview context");
    expect(workflowBreadcrumb(SlotWorkflowScreen::slotActions, TattooLoadoutScreen::none) ==
               "Current Slots / Slot Actions",
        "slot actions breadcrumb should identify the selected slot screen");
    expect(workflowBreadcrumb(SlotWorkflowScreen::editAppearance, TattooLoadoutScreen::none) ==
               "Current Slots / Edit Appearance",
        "appearance breadcrumb should identify the editor");
    expect(workflowBreadcrumb(SlotWorkflowScreen::savingAppearance, TattooLoadoutScreen::none) ==
               "Current Slots / Edit Appearance",
        "save progress should keep editor context");
    expect(workflowBreadcrumb(SlotWorkflowScreen::removeConfirmation, TattooLoadoutScreen::none) ==
               "Current Slots / Slot Actions / Confirm Remove",
        "removal confirmation must remain distinct");
    expect(workflowBreadcrumb(SlotWorkflowScreen::removing, TattooLoadoutScreen::none) ==
               "Current Slots / Slot Actions / Confirm Remove",
        "removal progress should keep confirmation context");
    expect(workflowBreadcrumb(SlotWorkflowScreen::currentSlots,
               TattooLoadoutScreen::captureSummary) ==
               "Current Slots / Loadouts",
        "loadout capture should stay in loadout context");
    expect(workflowBreadcrumb(SlotWorkflowScreen::currentSlots,
               TattooLoadoutScreen::manage) ==
               "Current Slots / Loadouts",
        "loadout management should stay in loadout context");
    expect(workflowBreadcrumb(SlotWorkflowScreen::currentSlots,
               TattooLoadoutScreen::preview) ==
               "Current Slots / Loadouts / Preview",
        "loadout preview should be distinct from tattoo preview");
    expect(workflowBreadcrumb(SlotWorkflowScreen::currentSlots,
               TattooLoadoutScreen::restoring) ==
               "Current Slots / Loadouts / Restore",
        "loadout restore progress should retain context");
    expect(workflowBreadcrumb(SlotWorkflowScreen::currentSlots,
               TattooLoadoutScreen::result) ==
               "Current Slots / Loadouts / Restore",
        "loadout result should retain restore context");
    expect(workflowBreadcrumb(SlotWorkflowScreen::currentSlots,
               TattooLoadoutScreen::overwriteConfirmation) ==
               "Current Slots / Loadouts / Confirm Overwrite",
        "overwrite confirmation must remain distinct");
    expect(workflowBreadcrumb(SlotWorkflowScreen::currentSlots,
               TattooLoadoutScreen::deleteConfirmation) ==
               "Current Slots / Loadouts / Confirm Delete",
        "loadout confirmation must remain distinct");
}

void slotPaginationClampsToSixCardPages() {
    const auto first = stui::native::calculateSlotPage(12, 0, 6);
    expect(first.pageIndex == 0 && first.pageCount == 2 && first.begin == 0 &&
            first.end == 6,
        "expected first BODY page to contain six slots");

    const auto clamped = stui::native::calculateSlotPage(13, 9, 6);
    expect(clamped.pageIndex == 2 && clamped.pageCount == 3 &&
            clamped.begin == 12 && clamped.end == 13,
        "expected requested page clamped to the final partial page");

    const auto empty = stui::native::calculateSlotPage(0, 3, 6);
    expect(empty.pageIndex == 0 && empty.pageCount == 0 && empty.begin == 0 &&
            empty.end == 0,
        "expected empty slot collection to have safe zero bounds");
}

void slotAreaLabelsMatchSlaveTatsAreaNames() {
    expect(stui::native::slotAreaLabel(stui::core::TattooArea::body) == "BODY",
        "expected BODY tab label");
    expect(stui::native::slotAreaLabel(stui::core::TattooArea::face) == "FACE",
        "expected FACE tab label");
    expect(stui::native::slotAreaLabel(stui::core::TattooArea::hands) == "HANDS",
        "expected HANDS tab label");
    expect(stui::native::slotAreaLabel(stui::core::TattooArea::feet) == "FEET",
        "expected FEET tab label");
}

void slotThumbnailLookupSeparatesKinds() {
    using namespace stui;
    const auto external = textures::TextureResolver::resource(core::TextureResourceKind::external, "textures/actors/character/slavetats/mark.dds");
    const auto catalog = textures::TextureResolver::resource(core::TextureResourceKind::catalog, "mark.dds");
    expect(external && catalog, "valid identities");
    const core::TattooSlot slot{.index = 1, .occupancy = core::SlotOccupancy::external, .externalThumbnail = *external};
    const std::vector<native::NativeThumbnailView> views{
        {.texturePath = "same", .resource = *catalog}, {.texturePath = "same", .resource = *external}};
    expect(native::findSlotThumbnailViewIndex(slot, views) == 1, "external must not display managed image with same Data path");
    const core::TattooSlot missing{.index = 2, .occupancy = core::SlotOccupancy::external};
    expect(!native::findSlotThumbnailViewIndex(missing, views), "missing metadata must remain unavailable");
}
void visibleSlotResourcesIncludeReadOnlyExternalImages() {
    using namespace stui;
    const auto image = textures::TextureResolver::resource(core::TextureResourceKind::external, "textures/other/mark.dds");
    expect(image.has_value(), "valid external resource");
    const core::TattooSlots slots{.actorFormId = 0x14, .area = core::TattooArea::body, .slots = {
        {.index = 0, .occupancy = core::SlotOccupancy::external, .externalThumbnail = *image},
        {.index = 1, .occupancy = core::SlotOccupancy::external},
        {.index = 2, .occupancy = core::SlotOccupancy::slaveTats, .tattoo = core::TattooEntry{.texturePath = "owned/a.dds"}},
        {.index = 3, .occupancy = core::SlotOccupancy::external, .externalThumbnail = *image},
    }};
    const auto first = native::collectVisibleSlotResources(slots, 0, 3);
    expect(first.size() == 2 && first[0] == *image && first[1].kind() == core::TextureResourceKind::catalog,
        "visible resource collection must include available external and managed images only");
    expect(native::collectVisibleSlotResources(slots, 1, 3) == std::vector<core::TextureResource>{*image},
        "off-page resources must not be loaded");
}
void visibleSlotPathsIncludeOnlyOwnedCardsOnTheCurrentPage() {
    const stui::core::TattooSlots slots{
        .actorFormId = 0x14,
        .area = stui::core::TattooArea::body,
        .configuredCount = 8,
        .slots = {
            {.index = 0, .occupancy = stui::core::SlotOccupancy::empty},
            {.index = 1, .occupancy = stui::core::SlotOccupancy::external},
            {.index = 2,
                .occupancy = stui::core::SlotOccupancy::slaveTats,
                .tattoo = stui::core::TattooEntry{.texturePath = "owned/a.dds"}},
            {.index = 3,
                .occupancy = stui::core::SlotOccupancy::slaveTats,
                .tattoo = stui::core::TattooEntry{.texturePath = ""}},
            {.index = 4,
                .occupancy = stui::core::SlotOccupancy::slaveTats,
                .tattoo = stui::core::TattooEntry{.texturePath = "owned/b.dds"}},
            {.index = 5, .occupancy = stui::core::SlotOccupancy::empty},
            {.index = 6,
                .occupancy = stui::core::SlotOccupancy::slaveTats,
                .tattoo = stui::core::TattooEntry{.texturePath = "next/c.dds"}},
            {.index = 7,
                .occupancy = stui::core::SlotOccupancy::slaveTats,
                .tattoo = stui::core::TattooEntry{.texturePath = "next/d.dds"}},
        },
    };

    const auto firstPage = stui::native::collectVisibleSlotTexturePaths(slots, 0, 6);
    expect(firstPage == std::vector<std::string>{"owned/a.dds", "owned/b.dds"},
        "expected only owned non-empty paths from the visible slot page");
    const auto secondPage = stui::native::collectVisibleSlotTexturePaths(slots, 1, 6);
    expect(secondPage == std::vector<std::string>{"next/c.dds", "next/d.dds"},
        "expected slot path collection to follow the selected page");
}

void pickerAndPreviewHelpersExposeExactTargetIntent() {
    const stui::native::ActorTarget player;
    expect(stui::native::formatSlotTargetLabel(
               &player, stui::core::TattooArea::body, 2) == "Player / BODY / Slot 2",
        "expected exact Player BODY target label");
    const stui::native::ActorTarget lydia{
        stui::native::ActorTargetKind::crosshair, 0xA2C8E, "Lydia"};
    expect(stui::native::formatSlotTargetLabel(
               &lydia, stui::core::TattooArea::face, 3) == "Lydia / FACE / Slot 3",
        "expected NPC context to match the active Actor without repeating the form ID");
    const stui::native::ActorTarget unnamed{
        stui::native::ActorTargetKind::crosshair, 0x1234, ""};
    expect(stui::native::formatSlotTargetLabel(
               &unnamed, stui::core::TattooArea::hands, 1) == "Unnamed Actor / HANDS / Slot 1",
        "expected empty Actor names normalized consistently with the shared header");
    expect(stui::native::formatSlotTargetLabel(
               nullptr, stui::core::TattooArea::feet, 0) == "No active Actor / FEET / Slot 0",
        "expected absent Actor context never to fall back to Player");
    expect(stui::native::previewApplyButtonLabel(2) == "Apply to Slot 2",
        "expected Apply action to name the target slot");
    expect(stui::native::previewApplyButtonLabel(2, true) == "Retry Slot 2",
        "expected failed Apply action to identify a retry");
    expect(stui::native::isPreviewApplyEnabled(
               stui::native::SlotWorkflowScreen::preview, true, true),
        "expected complete Preview target to enable Apply");
    expect(!stui::native::isPreviewApplyEnabled(
               stui::native::SlotWorkflowScreen::applying, true, true),
        "expected Applying state to suppress duplicate Apply");
    expect(!stui::native::isPreviewApplyEnabled(
               stui::native::SlotWorkflowScreen::preview, false, true),
        "expected missing slot target to disable Apply");
}

void removeHelpersRequireExplicitTargetConfirmation() {
    expect(stui::native::removeButtonLabel(
               2, stui::native::RemoveButtonState::initial) == "Remove from Slot 2",
        "expected Remove action to name the target slot");
    expect(stui::native::removeButtonLabel(
               2, stui::native::RemoveButtonState::retryRemove) == "Retry Remove Slot 2",
        "expected failed Remove action to identify a retry");
    expect(stui::native::removeButtonLabel(
               2, stui::native::RemoveButtonState::retrySynchronization) ==
               "Retry Sync Slot 2",
        "expected post-mutation failure to retry synchronization only");
    expect(stui::native::isRemoveConfirmationEnabled(
               stui::native::SlotWorkflowScreen::removeConfirmation, true),
        "expected complete Remove confirmation to enable mutation");
    expect(!stui::native::isRemoveConfirmationEnabled(
               stui::native::SlotWorkflowScreen::slotActions, true),
        "expected Slot Actions alone not to enable Remove mutation");
    expect(!stui::native::isRemoveConfirmationEnabled(
               stui::native::SlotWorkflowScreen::removeConfirmation, false),
        "expected missing slot target to disable Remove");
}

void domainPresentationUsesDefaultFallback() {
    expect(stui::native::domainPresentationLabel("custom") == "custom",
        "expected explicit domain presentation preserved");
    expect(stui::native::domainPresentationLabel("") == "default",
        "expected empty applied domain presented as default");
    expect(stui::native::domainThumbnailBadgeLabel("default").empty(),
        "expected default domain omitted from thumbnail badges");
    expect(stui::native::domainThumbnailBadgeLabel("Default").empty(),
        "expected default domain matching to ignore ASCII case");
    expect(stui::native::domainThumbnailBadgeLabel("").empty(),
        "expected missing domain omitted from thumbnail badges");
    expect(stui::native::domainThumbnailBadgeLabel("custom") == "custom",
        "expected non-default domain retained in thumbnail badges");
}

void domainOptionsStartWithAllDomains() {
    const auto options = stui::native::buildCatalogBrowserDomainOptions({"custom", "default"});
    expect(options == std::vector<std::string>{"All Domains", "custom", "default"},
        "expected All Domains before discovered domain options");
}

void lockActionPresentationKeepsAppearanceEditable() {
    const auto unlocked = stui::native::slotLockActionPresentation(false);
    expect(unlocked.iconCodepoint == 0xF09C && unlocked.tooltip == "Lock tattoo" &&
            unlocked.mutationsEnabled,
        "expected unlocked slot to offer the Font Awesome unlock icon and Lock action");

    const auto locked = stui::native::slotLockActionPresentation(true);
    expect(locked.iconCodepoint == 0xF023 && locked.tooltip == "Unlock tattoo" &&
            !locked.mutationsEnabled,
        "expected locked slot to offer the Font Awesome lock icon and Unlock action");
}

void pickerVisiblePathsFollowOnlyTheSixRenderedCards() {
    const stui::repository::TattooPage page{
        .entries = {
            {.texturePath = "picker/a.dds"},
            {.texturePath = "picker/b.dds"},
            {.texturePath = ""},
            {.texturePath = "picker/d.dds"},
            {.texturePath = "picker/e.dds"},
            {.texturePath = "picker/f.dds"},
            {.texturePath = "picker/not-visible.dds"},
        },
    };

    const auto paths = stui::native::collectPickerTexturePaths(page);
    expect(stui::native::pickerVisibleCardCount(page) == 6,
        "expected renderer and thumbnail collector to share a six-card bound");
    expect(paths == std::vector<std::string>{
                        "picker/a.dds",
                        "picker/b.dds",
                        "picker/d.dds",
                        "picker/e.dds",
                        "picker/f.dds"},
        "expected thumbnail work only for non-empty paths in six visible Picker cards");

    const auto scrolledPaths = stui::native::collectPickerTexturePaths(page, 4, 7);
    expect(scrolledPaths == std::vector<std::string>{
                               "picker/e.dds", "picker/f.dds", "picker/not-visible.dds"},
        "expected scroll gallery to request only the selected card range");
}

void nullSnapshotModelHasSafeEmptyPageWithoutImGui() {
    stui::native::NativeCatalogBrowserModel model([] { return nullptr; });
    model.refresh();

    const auto& page = model.page();
    expect(page.entries.empty(), "expected no entries for a null snapshot");
    expect(page.totalEntries == 0 && page.matchedEntries == 0,
           "expected an empty catalog page");
    expect(page.pageCount == 0 && page.pageSize == 6,
           "expected safe six-item empty page metadata");

    void (*render)(
        stui::native::NativeSlotWorkflowModel&,
        stui::native::NativeSlotWorkflowRuntime&,
        stui::native::NativeCatalogBrowserModel&,
        stui::native::NativeThumbnailRuntime&,
        stui::runtime::MenuSide,
        const std::function<void(std::uint32_t, stui::native::BrowserCameraPointerInput)>&,
        const std::function<void()>&,
        stui::runtime::MenuSideSetting*,
        const std::function<std::optional<stui::native::BrowserCameraPan>()>&,
        stui::runtime::ThumbnailBackgroundSetting*,
        stui::runtime::TattoosPerRowSetting*,
        stui::runtime::ThumbnailTierSetting*,
        stui::runtime::ThumbnailCacheSetting*,
        stui::reactive::ReactiveTattooCoordinator*) =
        &stui::native::OfficialMenuFrameworkAdapter::renderFoundation;
    (void)render;
}

}  // namespace

void unformattedRenderingPreservesComposedActorAndPresetText() {
    using namespace stui;
    const auto directory = std::filesystem::temp_directory_path() / "stui-rendered-translation-tests";
    std::filesystem::create_directories(directory);
    {
        std::ofstream output(directory / "fr.tsv", std::ios::binary);
        output << "Save\tEnregistrer\n"
                  "Enregistrer\tTranslated twice\n"
                  "Target: Alice [0x00000014]\tDifferent Actor\n"
                  "Alice / BODY / Slot 2\tDifferent slot\n"
                  "Delete 'My preset' permanently?\tDifferent preset\n";
    }
    expect(localization::catalog().load(directory), "expected valid community render fixture");
    localization::selectLanguage("fr");
    const native::ActorTarget actor{
        .kind = native::ActorTargetKind::player, .formId = 0x14, .displayName = "Alice"};
    const auto identity = native::actorTargetTitle(&actor);
    native::localizedUi::TextUnformatted(identity.c_str());
    expect(std::string_view(recordedUnformattedText()) == "Target: Alice [0x00000014]",
        "renderer must preserve the composed Actor identity without another lookup");
    const auto slot = native::formatSlotTargetLabel(&actor, core::TattooArea::body, 2);
    native::localizedUi::TextUnformatted(slot.c_str());
    expect(std::string_view(recordedUnformattedText()) == "Alice / BODY / Slot 2",
        "renderer must preserve the Actor name in a composed slot label");
    const std::string presetName{"My preset"};
    const auto confirmation = std::vformat(
        localization::tr("Delete '{}' permanently?"), std::make_format_args(presetName));
    native::localizedUi::TextUnformatted(confirmation.c_str());
    expect(std::string_view(recordedUnformattedText()) == "Delete 'My preset' permanently?",
        "renderer must preserve a preset name after formatting");
    native::localizedUi::TextUnformatted(localization::tr("Save"));
    expect(std::string_view(recordedUnformattedText()) == "Enregistrer",
        "a translated literal must reach the renderer without being translated again");
    localization::selectLanguage(localization::Language::english);
    std::filesystem::remove_all(directory);
}

void localizedPresentationPreservesRuntimeIdentifiers() {
    using namespace stui;
    expect(localization::catalog().load(SLAVETATSUI_TRANSLATIONS_DIR), "expected valid shipped translations");
    localization::selectLanguage(localization::Language::japanese);
    const native::ActorTarget actor{.kind = native::ActorTargetKind::player, .formId = 0x14, .displayName = "Save"};
    expect(native::formatSlotTargetLabel(&actor, core::TattooArea::body, 2) == "Save / 体 / スロット 2",
        "expected localized template with actor name preserved");
    expect(native::slotAreaLabel(core::TattooArea::body) == "BODY", "expected canonical area unchanged");
    expect(native::domainPresentationLabel("default") == "default", "expected canonical domain unchanged");
    const auto options = native::buildCatalogBrowserDomainOptions({"Save", "custom"});
    expect(options[1] == "Save" && options[2] == "custom", "expected domain values unchanged");
    localization::selectLanguage(localization::Language::korean);
    expect(std::string(localization::tr("Save")) == "저장", "expected live switch to Korean");
    localization::selectLanguage(localization::Language::chinese);
    expect(std::string(localization::tr("Save")) != "Save", "expected live switch to Chinese");
    localization::selectLanguage(localization::Language::english);
    expect(native::formatSlotTargetLabel(&actor, core::TattooArea::body, 2) == "Save / BODY / Slot 2",
        "expected switch back to original English presentation");
}

int main() {
    try {
        loadoutPresentationDistinguishesOutcomesAndAnchorsFooter();
        std::cout << "PASS loadout outcomes, limits and anchored footer\n";
        loadoutSummaryGroupsActionsAndPreservedSlotsAcrossAreas();
        std::cout << "PASS grouped loadout actions and preserved slots\n";
        actorTargetIdentityUsesFixedWidthUppercaseFormId();
        cameraControlFrameStaysOppositeMenuAndBoundsPointer();
        actorPickerTitlesDistinguishNpcAndFollowerModes();
        std::cout << "PASS actor target identity and Current Slots title\n";
        actorTargetStatusAndActionAvailabilityRequireResolvedIdentity();
        actorPickerShowsScanFailureInsteadOfEmptyState();
        std::cout << "PASS actor target status and action availability\n";
        editAppearanceHeaderAppendsLivePreviewStatusToActorIdentity();
        std::cout << "PASS Edit Appearance header appends Preview status\n";
        actorTargetControlsRespectMutationAndCrosshairMode();
        std::cout << "PASS actor target control presentation\n";
        actorTargetHeaderIntentsStopFramesOnlyAfterAcceptedChanges();
        std::cout << "PASS actor target header intent frame safety\n";
        rejectsIncompleteExportTable();
        std::cout << "PASS rejects incomplete export table\n";
        translatesSectionAndNonPausingWindowState();
        std::cout << "PASS translates section and non-pausing window state\n";
        defaultAdapterIsUnavailableWithoutLoadedFramework();
        std::cout << "PASS default adapter is unavailable without loaded framework\n";
        foundationLayoutKeepsActorVisibleBesideLeftPanel();
        std::cout << "PASS foundation layout keeps actor visible beside left panel\n";
        thumbnailPresentationFitsWithoutStretchingAndLabelsFailures();
        std::cout << "PASS thumbnail presentation fits and labels failures\n";
        thumbnailBackgroundButtonAlternatesBlackAndWhite();
        std::cout << "PASS thumbnail background button alternates black and white\n";
        thumbnailViewLookupMapsDuplicatePathVariantsToOneView();
        std::cout << "PASS thumbnail view lookup maps duplicate path variants\n";
        thumbnailGridGroupsTwoCardsIntoEachRow();
        std::cout << "PASS thumbnail grid groups two cards into each row\n";
        thumbnailGridHonorsConfiguredTattoosPerRow();
        galleryRequestsOnlyNearbyRows();
        browseFooterReservesStableSelectionSpace();
        cameraPointerInputUsesOnlySpaceOutsidePanel();
        cameraFocusIsLimitedToThePlayerForInitialQa();
        thumbnailCardWidgetsHaveStableUniqueIds();
        std::cout << "PASS thumbnail card widgets have stable unique IDs\n";
        favoriteButtonsUseFontAwesomeStarIcons();
        std::cout << "PASS favorite buttons use Font Awesome star icons\n";
        favoriteButtonSizeContainsItsIcon();
        std::cout << "PASS favorite button size contains its icon\n";
        browserGridUsesRemainingHeightWithoutVerticalScrolling();
        std::cout << "PASS browser grid uses remaining height without scrolling\n";
        catalogBadgeAnchorsInsideThumbnailTopRightCorner();
        std::cout << "PASS catalog badge anchors inside thumbnail top-right\n";
        catalogMaterialBadgesUseStableOrderAndIgnoreLegacyMetadata();
        std::cout << "PASS catalog material badges use stable order\n";
        catalogMaterialBadgesAnchorBottomLeftAndOmitOverflow();
        std::cout << "PASS catalog material badges anchor bottom-left\n";
        catalogFilterControlsWrapAgainstTheActualRemainingRowWidth();
        std::cout << "PASS catalog filters wrap against remaining row width\n";
        thumbnailCardsReserveNoPersistentMetadataRow();
        std::cout << "PASS thumbnail cards reserve no persistent metadata row\n";
        footerControlAlignsToRightContentEdge();
        std::cout << "PASS footer control aligns to right content edge\n";
        unifiedFooterKeepsCloseAtRightEdge();
        std::cout << "PASS unified footer keeps Close at right edge\n";
        pinnedFooterReservesTheBottomRowAfterShortContent();
        std::cout << "PASS pinned footer reserves the bottom row\n";
        pickerFooterActionsStayRightAlignedInNavigationOrder();
        std::cout << "PASS Picker footer actions stay right-aligned\n";
        tattooColorComponentsPreserveRgbChannelOrder();
        std::cout << "PASS tattoo color components preserve RGB channel order\n";
        editAppearanceUsesSessionStateForSaveAndThumbnailPresentation();
        std::cout << "PASS Edit Appearance uses session save and thumbnail state\n";
        editAppearanceLayoutHidesEmptyMetadataAndUsesExpandedRanges();
        std::cout << "PASS Edit Appearance layout and expanded ranges\n";
        launcherShowsBuiltModVersion();
        std::cout << "PASS launcher shows built mod version\n";
        appearancePresetPresentationCoversEmptyLimitAndPendingStates();
        std::cout << "PASS Appearance Preset presentation states\n";
        editAppearanceRendererOrchestrationOrdersInputAndCancel();
        std::cout << "PASS Edit Appearance renderer orders input and Cancel\n";
        livePreviewPresentationMatchesTransactionState();
        std::cout << "PASS Live Preview labels and action presentation\n";
        livePreviewFrameRoutesOneIntentAndDefersClose();
        std::cout << "PASS Live Preview routing and deferred Close\n";
        livePreviewExitInputHandlesPendingAndInFlightFrames();
        std::cout << "PASS Live Preview pending and in-flight frame safety\n";
        livePreviewRetryInputPreservesFailedPurposeAndMode();
        std::cout << "PASS Live Preview retry purpose and mode\n";
        currentSlotColorSwatchUsesOwnedTattooColorAtBottomRight();
        std::cout << "PASS Current Slot color swatch uses owned tattoo color\n";
        currentSlotColorSwatchSkipsEmptyAndExternalSlots();
        std::cout << "PASS Current Slot color swatch skips empty and external slots\n";
        const auto measure = [](std::string_view value) {
            return static_cast<float>(value.size());
        };
        expect(stui::native::fitCatalogCardName("Short", 5, measure) == "Short",
            "fitting names should remain unchanged");
        expect(stui::native::fitCatalogCardName("Long name", 6, measure) == "Lon...",
            "long names should reserve space for ellipsis");
        expect(stui::native::fitCatalogCardName("Long", 2, measure).empty(),
            "narrow cards must not overflow even with ellipsis");
        const auto proportionalMeasure = [](std::string_view value) {
            float width = 0.0F;
            for (const auto character : value) width += character == 'W' ? 4.0F : 1.0F;
            return width;
        };
        expect(stui::native::fitCatalogCardName("WWiii", 8, proportionalMeasure) == "W...",
            "name fitting must use measured glyph widths rather than character count");
        expect(stui::native::fitCatalogCardName("\xE0\xB8\x81\xE0\xB8\x82xyz", 7, measure) ==
                "\xE0\xB8\x81...", "truncation must preserve UTF-8 boundaries");
        catalogTooltipIncludesInUseSlotDetails();
        std::cout << "PASS catalog tooltip includes In Use Slot details\n";
        pageInputKeepsPendingEditsUntilEnterOrFocusLoss();
        std::cout << "PASS page input keeps pending edits until commit\n";
        classifiesEmptyCatalogSeparatelyFromNoMatches();
        std::cout << "PASS classifies empty catalog separately from no matches\n";
        sourceOptionsDistinguishDuplicatePackNamesAndPreserveIds();
        std::cout << "PASS source options distinguish duplicate pack names\n";
        slotCardsExposeAddReplaceAndDisabledTreatments();
        slotCardsOmitActionTextAndKeepReadOnlyStatus();
        slotAreaTabsOnlyForceSelectionWhenModelChanges();
        workflowBreadcrumbTracksEveryScreenAndConfirmation();
        std::cout << "PASS slot cards expose intended treatments\n";
        slotPaginationClampsToSixCardPages();
        std::cout << "PASS slot pagination clamps to six-card pages\n";
        slotAreaLabelsMatchSlaveTatsAreaNames();
        std::cout << "PASS slot area labels match SlaveTats areas\n";
        slotThumbnailLookupSeparatesKinds();
        visibleSlotResourcesIncludeReadOnlyExternalImages();
        visibleSlotPathsIncludeOnlyOwnedCardsOnTheCurrentPage();
        std::cout << "PASS visible slot paths include only owned cards\n";
        pickerAndPreviewHelpersExposeExactTargetIntent();
        std::cout << "PASS picker and Preview helpers expose exact target intent\n";
        removeHelpersRequireExplicitTargetConfirmation();
        std::cout << "PASS Remove helpers require explicit target confirmation\n";
        domainPresentationUsesDefaultFallback();
        std::cout << "PASS domain presentation uses default fallback\n";
        domainOptionsStartWithAllDomains();
        std::cout << "PASS Domain options start with All Domains\n";
        lockActionPresentationKeepsAppearanceEditable();
        std::cout << "PASS Lock actions preserve Edit Appearance access\n";
        pickerVisiblePathsFollowOnlyTheSixRenderedCards();
        std::cout << "PASS Picker visible paths follow six rendered cards\n";
        nullSnapshotModelHasSafeEmptyPageWithoutImGui();
        localizedPresentationPreservesRuntimeIdentifiers();
        unformattedRenderingPreservesComposedActorAndPresetText();
        {
            const auto desktop = stui::native::calculateConfirmationModalLayout(
                {10.0F, 20.0F}, {1920.0F, 1080.0F});
            expect(desktop.center.x == 970.0F && desktop.center.y == 560.0F,
                "expected confirmation modal center to track viewport position and size");
            expect(desktop.minWidth == 440.0F && desktop.maxWidth == 520.0F &&
                    desktop.maxHeight == 360.0F && desktop.wrapWidth == 408.0F,
                "expected confirmation modal bounds to stay compact and readable on desktop");
            const auto narrow = stui::native::calculateConfirmationModalLayout(
                {0.0F, 0.0F}, {360.0F, 240.0F});
            expect(narrow.minWidth == 320.0F && narrow.maxWidth == 320.0F &&
                    narrow.maxHeight == 200.0F && narrow.wrapWidth == 288.0F,
                "expected confirmation modal bounds to clamp safely inside narrow viewports");
            const auto invalid = stui::native::calculateConfirmationModalLayout(
                {std::numeric_limits<float>::quiet_NaN(), 0.0F}, {-100.0F, 0.0F});
            expect(invalid.center.x == 960.0F && invalid.center.y == 540.0F &&
                    invalid.minWidth == 440.0F && invalid.maxHeight == 360.0F,
                "expected confirmation modal layout to fall back safely on non-positive or NaN viewport");
        }
        {
            const auto desktop = stui::native::calculateAssetAuditModalLayout(
                {0.0F, 0.0F}, {1920.0F, 1080.0F});
            expect(desktop.center.x == 960.0F && desktop.center.y == 540.0F &&
                    desktop.size.width == 1200.0F && desktop.size.height <= 820.0F &&
                    desktop.listHeight >= 140.0F,
                "expected asset audit modal to size cleanly on 1080p desktop");
            const auto narrow = stui::native::calculateAssetAuditModalLayout(
                {0.0F, 0.0F}, {500.0F, 360.0F});
            expect(narrow.size.width <= 460.0F && narrow.size.height <= 320.0F,
                "expected asset audit modal to stay inside small viewports");
            const auto fallback = stui::native::calculateAssetAuditModalLayout(
                {std::numeric_limits<float>::quiet_NaN(), 0.0F}, {0.0F, -1.0F});
            expect(fallback.center.x == 960.0F && fallback.center.y == 540.0F &&
                    fallback.size.width == 1200.0F,
                "expected asset audit modal to fall back safely on invalid viewport");
            expect(stui::native::assetAuditMatchesFilter("", "a.json", "Alpha"),
                "empty filter should match every audit entry");
            expect(stui::native::assetAuditMatchesFilter("JURI", "cosplay.json", "Juri Body", "juri/body.dds"),
                "filter should match case-insensitively across source, name, and path");
            expect(!stui::native::assetAuditMatchesFilter("nomatch", "cosplay.json", "Juri Body", "juri/body.dds"),
                "non-matching filter should reject entry");
        }
        std::cout << "PASS null snapshot model has safe empty page without ImGui\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
    return 0;
}
