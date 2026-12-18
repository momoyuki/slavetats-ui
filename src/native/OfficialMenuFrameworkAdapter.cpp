#include "native/OfficialMenuFrameworkAdapter.h"
#include "native/LauncherHotkeyPresentation.h"
#include "integrations/KeybindConflictBridge.h"
#include "keybind/KeyCode.h"
#include "textures/TextureResolver.h"
#include "runtime/HotkeyBinding.h"

#include <RE/Skyrim.h>

#include "native/NativeThumbnailRuntime.h"
#include "native/NativeAssetAuditRuntime.h"
#include "native/NativeSlotWorkflowModel.h"
#include "native/NativeSlotWorkflowRuntime.h"
#include "reactive/ReactiveTattooCoordinator.h"
#include "reactive/ReactiveTattooEvaluator.h"
#include "repository/TattooMaterialClassification.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <format>
#include <functional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "SKSEMenuFramework.h"
#include "native/LocalizedImGui.h"
#include "runtime/LanguageSetting.h"
#include "runtime/ThumbnailTierPolicy.h"
#include "runtime/ThumbnailTierSetting.h"

namespace stui::native {
using localization::tr;
namespace ui = localizedUi;

template <class... Args>
std::string translatedFormat(const char* source, Args&&... args) {
    return std::vformat(tr(source), std::make_format_args(args...));
}

namespace {
runtime::MenuSide g_renderMenuSide = runtime::MenuSide::left;

struct ThumbnailTierApplyResult {
    std::uint32_t tier{192};
    std::uint32_t diskLimitMiB{256};
    bool tierChanged{false};
};

// Apply the active tier and automatic disk limit only. Do not clear or rebuild the
// disk cache here: changing tattoos-per-row (or auto tier) must stay cheap. The
// player rebuilds with Build Thumbnail Cache; browsing still preloads visible cards.
ThumbnailTierApplyResult resolveAndApplyThumbnailTier(
    NativeThumbnailRuntime& thumbnails,
    runtime::ThumbnailCacheSetting* cacheSetting,
    runtime::ThumbnailTierSetting* thumbnailTier,
    runtime::TattoosPerRowSetting* tattoosPerRow,
    std::size_t textureCount,
    float panelWidth,
    float panelHeight) {
    const auto contentWidth = runtime::ThumbnailTierPolicy::estimateContentWidth(panelWidth);
    const auto contentHeight = runtime::ThumbnailTierPolicy::estimateContentHeight(panelHeight);
    const auto perRow = tattoosPerRow
        ? tattoosPerRow->count()
        : runtime::TattoosPerRowSetting::defaultCount;
    const auto manual = thumbnailTier ? thumbnailTier->manualTier() : std::nullopt;
    const auto selected = runtime::ThumbnailTierPolicy::resolve(
        contentWidth, contentHeight, perRow, textureCount, manual);
    ThumbnailTierApplyResult result{
        .tier = selected.tier,
        .diskLimitMiB = selected.diskLimitMiB,
        .tierChanged = false,
    };
    result.tierChanged = thumbnails.applyThumbnailMaxSize(selected.tier);
    if (!cacheSetting) return result;
    const auto desiredLimit = cacheSetting->automatic()
        ? selected.diskLimitMiB
        : cacheSetting->limitMiB();
    if (thumbnails.diskCacheLimitMiB() != desiredLimit) {
        // Automatic mode must not write a fixed MiB back into JSON.
        (void)thumbnails.requestDiskCacheLimit(desiredLimit,
            cacheSetting->automatic()
                ? std::function<bool(std::uint32_t)>{}
                : [cacheSetting](std::uint32_t limit) {
                      return cacheSetting->select(limit);
                  });
    }
    return result;
}
}

std::string_view loadoutStatusMessage(std::size_t count, bool pending) noexcept {
    if (pending) return "Saving or loading loadouts...";
    if (count == 0) return "No loadouts saved.";
    if (count >= core::kTattooLoadoutLimit) return "Loadout limit reached. Overwrite, rename or delete an existing loadout.";
    return {};
}
bool canCreateLoadout(std::size_t count, bool pending) noexcept {
    return !pending && count < core::kTattooLoadoutLimit;
}
std::vector<std::string> loadoutDropdownLabels(const core::TattooLoadoutList& loadouts) {
    std::vector<std::string> result;
    for (const auto& loadout : loadouts) result.push_back(loadout.name);
    return result;
}
std::array<std::size_t, 4> loadoutCaptureCounts(const core::TattooLoadoutCaptureValue& capture) noexcept {
    std::array<std::size_t, 4> result{};
    for (const auto& entry : capture.entries) ++result[static_cast<std::size_t>(entry.area)];
    return result;
}
std::string_view loadoutResultLabel(core::TattooLoadoutRestoreState state) noexcept {
    switch (state) {
    case core::TattooLoadoutRestoreState::success: return "Loadout applied";
    case core::TattooLoadoutRestoreState::preflightRejected: return "Preflight rejected";
    case core::TattooLoadoutRestoreState::forwardSynchronizationPending: return "Synchronization pending";
    case core::TattooLoadoutRestoreState::rollbackSynchronizationPending: return "Rollback synchronization pending";
    case core::TattooLoadoutRestoreState::rollbackComplete: return "Rollback complete";
    case core::TattooLoadoutRestoreState::rollbackIncomplete: return "Rollback incomplete";
    }
    return "Loadout failed";
}
std::string formatLoadoutSlotReason(core::TattooArea area, std::int32_t slot, std::string_view reason) {
    return slot < 0 ? std::format("{}: {}", tr(slotAreaLabel(area).data()), reason)
        : translatedFormat("{} / Slot {}: {}", tr(slotAreaLabel(area).data()), slot, reason);
}
LoadoutFooterPresentation loadoutFooterPresentation(TattooLoadoutScreen screen, bool primaryEnabled) noexcept {
    if (screen == TattooLoadoutScreen::restoring) return {};
    if (screen == TattooLoadoutScreen::result) return {.back = true, .close = true};
    const auto primary = screen == TattooLoadoutScreen::preview ? "Apply Loadout"
        : screen == TattooLoadoutScreen::manage ? "Rename"
        : screen == TattooLoadoutScreen::overwriteConfirmation ? "Overwrite"
        : screen == TattooLoadoutScreen::deleteConfirmation ? "Delete" : "Save Loadout";
    return {.back = true, .cancel = true,
        .primary = primary,
        .primaryEnabled = primaryEnabled};
}
LoadoutContentLayout calculateLoadoutContentLayout(float availableHeight, float footerHeight) noexcept {
    const auto height = std::max(0.0F, availableHeight - footerHeight);
    return {height, height};
}

std::array<LoadoutAreaSummary, 4> summarizeLoadoutPlan(
    const core::TattooLoadoutPlan& plan) noexcept {
    std::array<LoadoutAreaSummary, 4> result{};
    for (const auto& action : plan.actions) {
        auto& area = result[static_cast<std::size_t>(action.area)];
        switch (action.kind) {
        case core::TattooLoadoutActionKind::add: ++area.add; break;
        case core::TattooLoadoutActionKind::replace: ++area.replace; break;
        case core::TattooLoadoutActionKind::remove: ++area.remove; break;
        case core::TattooLoadoutActionKind::appearance: ++area.appearance; break;
        case core::TattooLoadoutActionKind::unchanged: ++area.unchanged; break;
        }
    }
    for (const auto& slot : plan.preservedExternal) {
        ++result[static_cast<std::size_t>(slot.area)].preserved;
    }
    return result;
}

namespace {

SKSEMenuFramework::Model::AddSectionItemFunction g_addSectionItem{};
SKSEMenuFramework::Model::AddWindowFunction g_addWindow{};

bool equalsFoldedASCII(std::string_view left, std::string_view right) noexcept {
    if (left.size() != right.size()) {
        return false;
    }
    return std::ranges::equal(left, right, [](char lhs, char rhs) {
        const auto fold = [](char value) {
            return value >= 'A' && value <= 'Z'
                ? static_cast<char>(value + ('a' - 'A'))
                : value;
        };
        return fold(lhs) == fold(rhs);
    });
}

int resizeInputTextString(ImGuiMCP::ImGuiInputTextCallbackData* data) {
    if (!data || data->EventFlag != ImGuiMCP::ImGuiInputTextFlags_CallbackResize) {
        return 0;
    }
    auto* value = static_cast<std::string*>(data->UserData);
    value->resize(static_cast<std::size_t>(data->BufTextLen));
    data->Buf = value->data();
    return 0;
}

bool inputTextString(const char* label, std::string& value) {
    if (value.capacity() == 0) {
        value.reserve(32);
    }
    return ui::InputText(
        label,
        value.data(),
        value.capacity() + 1,
        ImGuiMCP::ImGuiInputTextFlags_CallbackResize,
        &resizeInputTextString,
        &value);
}

void addOfficialSectionItem(const char* path, MenuCallback callback) {
    g_addSectionItem(
        path, reinterpret_cast<SKSEMenuFramework::Model::RenderFunction>(callback));
}

void* addOfficialWindow(MenuCallback callback) {
    return g_addWindow(
        reinterpret_cast<SKSEMenuFramework::Model::RenderFunction>(callback));
}

void setOfficialWindowOpen(void* window, bool open) noexcept {
    static_cast<SKSEMenuFramework::Model::WindowInterface*>(window)->IsOpen = open;
}

bool isOfficialWindowOpen(const void* window) noexcept {
    return static_cast<const SKSEMenuFramework::Model::WindowInterface*>(window)->IsOpen.load();
}

void setOfficialWindowBlocking(void* window, bool blocking) noexcept {
    static_cast<SKSEMenuFramework::Model::WindowInterface*>(window)->BlockUserInput = blocking;
}

MenuFrameworkBindings resolveBindings() {
    const HMODULE module = GetModuleHandleW(L"SKSEMenuFramework.dll");
    if (!module) {
        return {};
    }
    g_addSectionItem = reinterpret_cast<SKSEMenuFramework::Model::AddSectionItemFunction>(
        GetProcAddress(module, "AddSectionItem"));
    g_addWindow = reinterpret_cast<SKSEMenuFramework::Model::AddWindowFunction>(
        GetProcAddress(module, "AddWindow"));
    return {
        reinterpret_cast<MenuFrameworkBindings::GetVersionFunction>(
            GetProcAddress(module, "GetMenuFrameworkVersion")),
        g_addSectionItem ? &addOfficialSectionItem : nullptr,
        g_addWindow ? &addOfficialWindow : nullptr,
        &setOfficialWindowOpen,
        &isOfficialWindowOpen,
        &setOfficialWindowBlocking,
    };
}

}  // namespace

OfficialMenuFrameworkAdapter::OfficialMenuFrameworkAdapter()
    : OfficialMenuFrameworkAdapter(resolveBindings()) {}

OfficialMenuFrameworkAdapter::OfficialMenuFrameworkAdapter(MenuFrameworkBindings bindings)
    : bindings_(std::move(bindings)) {}

std::string formatActorTargetIdentity(const ActorTarget& target) {
    return std::format("{} [0x{:08X}]",
        target.displayName.empty() ? tr("Unnamed Actor") : target.displayName,
        target.formId);
}

std::string formatNearbyActorSelectorLabel(
    const NearbyActorCandidate& candidate, std::size_t index) {
    return translatedFormat("{} - {:.0f} units",
        formatActorTargetIdentity(candidate.target), candidate.distance) + std::format("##NearbyActor{}", index);
}

std::string formatLoadedActorSelectorLabel(
    const LoadedActorCandidate& candidate, std::size_t index) {
    return translatedFormat("{} - {:.0f} units",
        formatActorTargetIdentity(candidate.target), candidate.distance) + std::format("##ExplicitNpc{}", index);
}

std::string_view actorPickerTitle(ActorPickerMode mode) noexcept {
    return mode == ActorPickerMode::followers ? "Choose Follower" : "Choose NPC";
}

std::string_view loadedActorPickerStatusMessage(
    ActorPickerMode mode, bool resolving, bool hasResults,
    const core::ServiceError* error) noexcept {
    if (resolving) return "Scanning loaded Actors...";
    if (error) return error->message;
    if (hasResults) return "";
    return mode == ActorPickerMode::followers
        ? "No loaded followers found." : "No loaded NPC matches the search.";
}

std::string actorTargetTitle(const ActorTarget* target) {
    if (!target) {
        return tr("Target: None");
    }
    return std::string(tr("Target: ")) + formatActorTargetIdentity(*target);
}

std::string_view actorTargetStatusLabel(bool resolving, const ActorTarget* target) noexcept {
    return resolving ? "Scanning nearby Actors..." : target ? "" : "No nearby Actor found";
}

bool actorTargetActionsEnabled(bool resolving, const ActorTarget* target) noexcept {
    return target && !resolving;
}

ActorTargetControlPresentation actorTargetControlPresentation(
    ActorTargetKind kind, bool resolving, bool mutationInFlight) noexcept {
    const bool crosshair = kind == ActorTargetKind::crosshair;
    const bool playerSelectable = !mutationInFlight && (!resolving || crosshair);
    const bool crosshairSelectable = !mutationInFlight && !resolving;
    return {playerSelectable, crosshairSelectable, crosshair,
        crosshair && !resolving && !mutationInFlight};
}

bool applyActorTargetHeaderIntent(
    NativeSlotWorkflowModel& workflow, ActorTargetHeaderIntent intent) {
    const auto controls = actorTargetControlPresentation(
        workflow.selectedTargetKind(), workflow.isActorTargetResolutionInFlight(),
        workflow.isMutationInFlight());
    switch (intent) {
    case ActorTargetHeaderIntent::player:
        return controls.playerEnabled && workflow.selectPlayerTarget();
    case ActorTargetHeaderIntent::crosshair:
        return controls.crosshairEnabled && workflow.selectCrosshairTarget();
    case ActorTargetHeaderIntent::refresh:
        return controls.refreshEnabled && workflow.refreshCrosshairTarget();
    case ActorTargetHeaderIntent::npcPicker:
        if (workflow.isMutationInFlight() || workflow.isActorTargetResolutionInFlight()) {
            return false;
        }
        if (workflow.explicitNpcPickerOpen()) {
            workflow.closeExplicitNpcPicker();
            return true;
        }
        return workflow.chooseExplicitNpcTarget();
    case ActorTargetHeaderIntent::none:
        return false;
    }
    return false;
}

SlotCardTreatment slotCardTreatment(core::SlotOccupancy occupancy) noexcept {
    switch (occupancy) {
    case core::SlotOccupancy::empty:
        return SlotCardTreatment::add;
    case core::SlotOccupancy::slaveTats:
        return SlotCardTreatment::replace;
    case core::SlotOccupancy::external:
        return SlotCardTreatment::disabled;
    }
    return SlotCardTreatment::disabled;
}

std::string_view slotCardStatusLabel(core::SlotOccupancy occupancy) noexcept {
    switch (occupancy) {
    case core::SlotOccupancy::empty: return "";
    case core::SlotOccupancy::slaveTats: return "";
    case core::SlotOccupancy::external: return "";
    }
    return "Unavailable";
}

std::optional<core::TattooArea> SlotAreaTabSelectionState::synchronize(
    core::TattooArea selectedArea) noexcept {
    if (m_selectedArea == selectedArea) return std::nullopt;
    m_selectedArea = selectedArea;
    return selectedArea;
}

std::optional<SlotReadOnlyIndicator> calculateSlotReadOnlyIndicator(
    core::SlotOccupancy occupancy, float width, float headerHeight) noexcept {
    if (occupancy != core::SlotOccupancy::external ||
        width < 16.0F || headerHeight < 8.0F) return std::nullopt;
    return SlotReadOnlyIndicator{
        .x = width - 8.0F, .y = headerHeight / 2.0F,
        .radius = 4.0F, .color = 0xFF4040EF};
}

std::string_view workflowBreadcrumb(
    SlotWorkflowScreen screen, TattooLoadoutScreen loadoutScreen) noexcept {
    switch (loadoutScreen) {
    case TattooLoadoutScreen::captureSummary:
    case TattooLoadoutScreen::manage:
        return "Current Slots / Loadouts";
    case TattooLoadoutScreen::preview:
        return "Current Slots / Loadouts / Preview";
    case TattooLoadoutScreen::restoring:
    case TattooLoadoutScreen::result:
        return "Current Slots / Loadouts / Restore";
    case TattooLoadoutScreen::overwriteConfirmation:
        return "Current Slots / Loadouts / Confirm Overwrite";
    case TattooLoadoutScreen::deleteConfirmation:
        return "Current Slots / Loadouts / Confirm Delete";
    case TattooLoadoutScreen::none:
        break;
    }
    switch (screen) {
    case SlotWorkflowScreen::currentSlots: return "Current Slots";
    case SlotWorkflowScreen::slotActions: return "Current Slots / Slot Actions";
    case SlotWorkflowScreen::picker: return "Current Slots / Browse";
    case SlotWorkflowScreen::preview:
    case SlotWorkflowScreen::applying:
        return "Current Slots / Browse / Preview";
    case SlotWorkflowScreen::editAppearance:
    case SlotWorkflowScreen::savingAppearance:
        return "Current Slots / Edit Appearance";
    case SlotWorkflowScreen::removeConfirmation:
    case SlotWorkflowScreen::removing:
        return "Current Slots / Slot Actions / Confirm Remove";
    }
    return "Current Slots";
}

SlotPageRange calculateSlotPage(
    std::size_t slotCount,
    std::size_t requestedPage,
    std::size_t pageSize) noexcept {
    if (slotCount == 0 || pageSize == 0) {
        return {};
    }

    const std::size_t pageCount = slotCount / pageSize +
        (slotCount % pageSize != 0 ? 1 : 0);
    const std::size_t pageIndex = std::min(requestedPage, pageCount - 1);
    const std::size_t begin = pageIndex * pageSize;
    return {
        .pageIndex = pageIndex,
        .pageCount = pageCount,
        .begin = begin,
        .end = std::min(slotCount, begin + pageSize),
    };
}

std::string_view slotAreaLabel(core::TattooArea area) noexcept {
    switch (area) {
    case core::TattooArea::body:
        return "BODY";
    case core::TattooArea::face:
        return "FACE";
    case core::TattooArea::hands:
        return "HANDS";
    case core::TattooArea::feet:
        return "FEET";
    }
    return "BODY";
}

std::optional<std::size_t> findSlotThumbnailViewIndex(const core::TattooSlot& slot,
    const std::vector<NativeThumbnailView>& views) {
    std::optional<core::TextureResource> identity;
    if (slot.occupancy == core::SlotOccupancy::external) identity = slot.externalThumbnail;
    else if (slot.occupancy == core::SlotOccupancy::slaveTats && slot.tattoo) {
        auto resource = textures::TextureResolver::resource(core::TextureResourceKind::catalog, slot.tattoo->texturePath);
        if (resource) identity = std::move(*resource);
    }
    if (!identity) return std::nullopt;
    for (std::size_t index = 0; index < views.size(); ++index) {
        if (views[index].resource && *views[index].resource == *identity) return index;
    }
    if (slot.occupancy == core::SlotOccupancy::slaveTats && slot.tattoo)
        return findCatalogThumbnailViewIndex(slot.tattoo->texturePath, views);
    return std::nullopt;
}

std::vector<core::TextureResource> collectVisibleSlotResources(const core::TattooSlots& slots,
    std::size_t pageIndex, std::size_t pageSize) {
    const auto page = calculateSlotPage(slots.slots.size(), pageIndex, pageSize);
    std::vector<core::TextureResource> resources;
    for (std::size_t index = page.begin; index < page.end; ++index) {
        const auto& slot = slots.slots[index];
        if (slot.occupancy == core::SlotOccupancy::external && slot.externalThumbnail) {
            resources.push_back(*slot.externalThumbnail);
        } else if (slot.occupancy == core::SlotOccupancy::slaveTats && slot.tattoo) {
            auto resource = textures::TextureResolver::resource(core::TextureResourceKind::catalog, slot.tattoo->texturePath);
            if (resource) resources.push_back(std::move(*resource));
        }
    }
    return resources;
}

std::vector<std::string> collectVisibleSlotTexturePaths(
    const core::TattooSlots& slots,
    std::size_t pageIndex,
    std::size_t pageSize) {
    const auto page = calculateSlotPage(slots.slots.size(), pageIndex, pageSize);
    std::vector<std::string> paths;
    paths.reserve(page.end - page.begin);
    for (std::size_t index = page.begin; index < page.end; ++index) {
        const auto& slot = slots.slots[index];
        if (slot.occupancy == core::SlotOccupancy::slaveTats && slot.tattoo &&
            !slot.tattoo->texturePath.empty()) {
            paths.push_back(slot.tattoo->texturePath);
        }
    }
    return paths;
}

std::string formatSlotTargetLabel(
    const ActorTarget* actor, core::TattooArea area, std::int32_t slot) {
    const std::string_view name = !actor ? tr("No active Actor") :
        actor->displayName.empty() ? tr("Unnamed Actor") : std::string_view(actor->displayName);
    return translatedFormat("{} / {} / Slot {}", name, tr(slotAreaLabel(area).data()), slot);
}

std::string previewApplyButtonLabel(std::int32_t slot, bool retry) {
    return std::string(retry ? tr("Retry Slot ") : tr("Apply to Slot ")) +
        std::to_string(slot);
}

bool isPreviewApplyEnabled(
    SlotWorkflowScreen screen,
    bool hasTarget,
    bool hasTattoo) noexcept {
    return screen == SlotWorkflowScreen::preview && hasTarget && hasTattoo;
}

bool isAppearanceSaveEnabled(
    SlotWorkflowScreen screen,
    const AppearanceEditSession* session) noexcept {
    return screen == SlotWorkflowScreen::editAppearance && session &&
        session->exitIntent == AppearanceExitIntent::none &&
        session->status != LivePreviewStatus::previewError &&
        session->status != LivePreviewStatus::restoreError;
}

bool isAppearanceEditingEnabled(
    SlotWorkflowScreen screen,
    const AppearanceEditSession* session) noexcept {
    return screen == SlotWorkflowScreen::editAppearance && session &&
        session->exitIntent == AppearanceExitIntent::none &&
        session->mode == core::UpdateTattooAppearanceMode::updateAndSynchronize;
}

AppearanceSavePresentation appearanceSavePresentation(
    SlotWorkflowScreen screen,
    const AppearanceEditSession* session) noexcept {
    return {
        .label = "Save",
        .enabled = isAppearanceSaveEnabled(screen, session),
    };
}

std::string_view livePreviewStatusLabel(LivePreviewStatus status) noexcept {
    switch (status) {
    case LivePreviewStatus::pending: return "Preview pending...";
    case LivePreviewStatus::updating: return "Updating preview...";
    case LivePreviewStatus::applied: return "Preview applied";
    case LivePreviewStatus::restoring: return "Restoring original appearance...";
    default: return {};
    }
}

std::string formatActorTargetIdentityWithPreviewStatus(
    bool resolving, const ActorTarget* target, LivePreviewStatus previewStatus) {
    const auto targetStatus = actorTargetStatusLabel(resolving, target);
    std::string text = targetStatus.empty() && target
        ? actorTargetTitle(target)
        : std::string(tr(targetStatus.data()));
    const auto previewStatusText = livePreviewStatusLabel(previewStatus);
    if (!previewStatusText.empty()) {
        if (!text.empty()) {
            text += " - ";
        }
        text += tr(previewStatusText.data());
    }
    return text;
}

LivePreviewPresentation livePreviewPresentation(
    SlotWorkflowScreen screen, const AppearanceEditSession* session) noexcept {
    const bool visible = session && (screen == SlotWorkflowScreen::editAppearance ||
        screen == SlotWorkflowScreen::savingAppearance);
    const bool failed = visible && (session->status == LivePreviewStatus::previewError ||
        session->status == LivePreviewStatus::restoreError);
    const bool canExit = visible && screen == SlotWorkflowScreen::editAppearance &&
        (session->exitIntent == AppearanceExitIntent::none ||
            (failed && session->exitIntent == AppearanceExitIntent::save));
    std::string_view retryLabel;
    if (failed) {
        const bool sync = session->mode == core::UpdateTattooAppearanceMode::synchronizeOnly;
        retryLabel = session->status == LivePreviewStatus::restoreError
            ? (sync ? "Retry Restore Sync" : "Retry Restore")
            : (sync ? "Retry Preview Sync" : "Retry Preview");
    }
    return {
        .save = {visible, visible && isAppearanceSaveEnabled(screen, session)},
        .cancel = {visible, canExit},
        .close = {visible, canExit},
        .retry = {failed, failed && screen == SlotWorkflowScreen::editAppearance},
        .retryLabel = retryLabel,
    };
}

bool applyEditAppearanceIntent(NativeSlotWorkflowModel& workflow, EditAppearanceIntent intent) {
    const auto ui = livePreviewPresentation(
        workflow.screen(), workflow.editAppearance());
    switch (intent) {
    case EditAppearanceIntent::save:
        return ui.save.enabled && workflow.confirmAppearanceUpdate();
    case EditAppearanceIntent::cancel:
        if (!ui.cancel.enabled) {
            return false;
        }
        workflow.cancelEditAppearance();
        return true;
    case EditAppearanceIntent::close:
        return ui.close.enabled && workflow.requestEditAppearanceClose();
    case EditAppearanceIntent::retry:
        return ui.retry.enabled && workflow.retryLivePreviewOperation();
    default:
        return false;
    }
}

bool dispatchMenuCloseRequest(
    NativeSlotWorkflowModel& workflow, const std::function<void()>& close) {
    if (!close || !workflow.takeMenuCloseRequest()) {
        return false;
    }
    close();
    return true;
}

std::string removeButtonLabel(std::int32_t slot, RemoveButtonState state) {
    switch (state) {
    case RemoveButtonState::initial:
        return tr("Remove from Slot ") + std::to_string(slot);
    case RemoveButtonState::retryRemove:
        return tr("Retry Remove Slot ") + std::to_string(slot);
    case RemoveButtonState::retrySynchronization:
        return tr("Retry Sync Slot ") + std::to_string(slot);
    }
    return tr("Remove from Slot ") + std::to_string(slot);
}

bool isRemoveConfirmationEnabled(
    SlotWorkflowScreen screen,
    bool hasTarget) noexcept {
    return screen == SlotWorkflowScreen::removeConfirmation && hasTarget;
}

SlotLockActionPresentation slotLockActionPresentation(bool locked) noexcept {
    return {
        .iconCodepoint = locked ? 0xF023U : 0xF09CU,
        .tooltip = locked ? "Unlock tattoo" : "Lock tattoo",
        .mutationsEnabled = !locked,
    };
}

std::string_view domainPresentationLabel(std::string_view domain) noexcept {
    return domain.empty() ? "default" : domain;
}

std::string_view domainThumbnailBadgeLabel(std::string_view domain) noexcept {
    return domain.empty() || equalsFoldedASCII(domain, "default") ? "" : domain;
}

std::vector<std::string> buildCatalogBrowserDomainOptions(
    const std::vector<std::string>& domains) {
    std::vector<std::string> options;
    options.reserve(domains.size() + 1);
    options.emplace_back("All Domains");
    options.insert(options.end(), domains.begin(), domains.end());
    return options;
}

std::vector<std::string> collectPickerTexturePaths(
    const repository::TattooPage& page) {
    return collectPickerTexturePaths(page, 0, pickerVisibleCardCount(page));
}

std::vector<std::string> collectPickerTexturePaths(
    const repository::TattooPage& page,
    std::size_t begin,
    std::size_t end) {
    begin = std::min(begin, page.entries.size());
    end = std::clamp(end, begin, page.entries.size());
    std::vector<std::string> paths;
    paths.reserve(end - begin);
    for (std::size_t index = begin; index < end; ++index) {
        if (!page.entries[index].texturePath.empty()) {
            paths.push_back(page.entries[index].texturePath);
        }
    }
    return paths;
}

std::size_t pickerVisibleCardCount(const repository::TattooPage& page) noexcept {
    constexpr std::size_t maximumVisibleCards = 6;
    return std::min(page.entries.size(), maximumVisibleCards);
}

bool OfficialMenuFrameworkAdapter::available() const noexcept {
    return bindings_.getVersion && bindings_.addSectionItem && bindings_.addWindow &&
           bindings_.setWindowOpen && bindings_.isWindowOpen && bindings_.setWindowBlocking;
}

float OfficialMenuFrameworkAdapter::version() const noexcept {
    return bindings_.getVersion ? bindings_.getVersion() : 0.0F;
}

RegistrationResult OfficialMenuFrameworkAdapter::setSection(std::string_view section) {
    if (!available()) {
        return std::unexpected(MenuRegistrationError::missingExport);
    }
    section_ = section;
    return {};
}

RegistrationResult OfficialMenuFrameworkAdapter::addSectionItem(
    std::string_view path, MenuCallback callback) {
    if (!bindings_.addSectionItem || section_.empty()) {
        return std::unexpected(MenuRegistrationError::missingExport);
    }
    const std::string fullPath = section_ + "/" + std::string(path);
    bindings_.addSectionItem(fullPath.c_str(), callback);
    return {};
}

std::expected<MenuWindow, MenuRegistrationError> OfficialMenuFrameworkAdapter::addWindow(
    MenuCallback callback, bool pauseGame) {
    if (!bindings_.addWindow || !bindings_.setWindowBlocking) {
        return std::unexpected(MenuRegistrationError::missingExport);
    }
    void* window = bindings_.addWindow(callback);
    if (!window) {
        return std::unexpected(MenuRegistrationError::windowCreationFailed);
    }
    bindings_.setWindowBlocking(window, pauseGame);
    return reinterpret_cast<MenuWindow>(window);
}

void OfficialMenuFrameworkAdapter::setWindowOpen(MenuWindow window, bool open) noexcept {
    if (bindings_.setWindowOpen && window != 0) {
        bindings_.setWindowOpen(reinterpret_cast<void*>(window), open);
    }
}

bool OfficialMenuFrameworkAdapter::isWindowOpen(MenuWindow window) const noexcept {
    return bindings_.isWindowOpen && window != 0 &&
           bindings_.isWindowOpen(reinterpret_cast<const void*>(window));
}

FoundationLayout OfficialMenuFrameworkAdapter::calculateFoundationLayout(
    MenuPosition viewportPosition, MenuSize viewportSize, runtime::MenuSide side) noexcept {
    constexpr float margin = 20.0F;
    constexpr float minimumPanelWidth = 360.0F;
    const float availableWidth = std::max(0.0F, viewportSize.width - (margin * 2.0F));
    const MenuSize panelSize{
        std::min(std::max(viewportSize.width * 0.466F, minimumPanelWidth), availableWidth),
        std::max(0.0F, viewportSize.height - (margin * 2.0F)),
    };
    return {
        {
            viewportPosition.x + (side == runtime::MenuSide::left
                ? margin : viewportSize.width - panelSize.width - margin),
            viewportPosition.y + margin,
        },
        panelSize,
    };
}

AssetAuditModalLayout calculateAssetAuditModalLayout(
    MenuPosition viewportPosition, MenuSize viewportSize) noexcept {
    constexpr float margin = 40.0F;
    constexpr float minimumWidth = 320.0F;
    constexpr float minimumHeight = 260.0F;
    const float safeWidth =
        std::isfinite(viewportSize.width) && viewportSize.width > 0.0F
            ? viewportSize.width
            : 1920.0F;
    const float safeHeight =
        std::isfinite(viewportSize.height) && viewportSize.height > 0.0F
            ? viewportSize.height
            : 1080.0F;
    const float safePosX =
        std::isfinite(viewportPosition.x) ? viewportPosition.x : 0.0F;
    const float safePosY =
        std::isfinite(viewportPosition.y) ? viewportPosition.y : 0.0F;

    const float usableWidth = std::max(minimumWidth, safeWidth - margin);
    const float usableHeight = std::max(minimumHeight, safeHeight - margin);
    const float maxAllowedWidth = std::min(1200.0F, usableWidth);
    const float width = std::clamp(
        safeWidth * 0.72F, std::min(560.0F, maxAllowedWidth), maxAllowedWidth);
    const float maxAllowedHeight = std::min(820.0F, usableHeight);
    const float height = std::clamp(
        safeHeight * 0.72F, std::min(400.0F, maxAllowedHeight), maxAllowedHeight);
    return {
        .center = {
            safePosX + safeWidth * 0.5F,
            safePosY + safeHeight * 0.5F,
        },
        .size = {width, height},
        .listHeight = std::max(140.0F, height - 245.0F),
    };
}

bool assetAuditMatchesFilter(
    std::string_view query,
    std::string_view primary,
    std::string_view secondary,
    std::string_view tertiary) noexcept {
    if (query.empty()) return true;
    const auto fold = [](char ch) noexcept {
        return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
    };
    const auto containsFolded = [&](std::string_view haystack) noexcept {
        if (query.size() > haystack.size()) return false;
        for (std::size_t i = 0; i + query.size() <= haystack.size(); ++i) {
            bool match = true;
            for (std::size_t j = 0; j < query.size(); ++j) {
                if (fold(haystack[i + j]) != fold(query[j])) {
                    match = false;
                    break;
                }
            }
            if (match) return true;
        }
        return false;
    };
    return containsFolded(primary) ||
        (!secondary.empty() && containsFolded(secondary)) ||
        (!tertiary.empty() && containsFolded(tertiary));
}

ConfirmationModalLayout calculateConfirmationModalLayout(
    MenuPosition viewportPosition, MenuSize viewportSize) noexcept {
    constexpr float margin = 40.0F;
    constexpr float preferredMinWidth = 440.0F;
    constexpr float preferredMaxWidth = 520.0F;
    constexpr float preferredMaxHeight = 360.0F;
    constexpr float minimumWidth = 240.0F;
    constexpr float minimumHeight = 140.0F;
    constexpr float textPadding = 32.0F;

    const float safeWidth =
        std::isfinite(viewportSize.width) && viewportSize.width > 0.0F
            ? viewportSize.width
            : 1920.0F;
    const float safeHeight =
        std::isfinite(viewportSize.height) && viewportSize.height > 0.0F
            ? viewportSize.height
            : 1080.0F;
    const float safePosX =
        std::isfinite(viewportPosition.x) ? viewportPosition.x : 0.0F;
    const float safePosY =
        std::isfinite(viewportPosition.y) ? viewportPosition.y : 0.0F;

    const float usableWidth = std::max(minimumWidth, safeWidth - margin);
    const float usableHeight = std::max(minimumHeight, safeHeight - margin);
    const float minWidth = std::min(preferredMinWidth, usableWidth);
    const float maxWidth = std::max(minWidth, std::min(preferredMaxWidth, usableWidth));
    const float maxHeight = std::min(preferredMaxHeight, usableHeight);
    const float wrapWidth = std::max(minimumWidth - textPadding, minWidth - textPadding);
    return {
        .center = {safePosX + safeWidth * 0.5F, safePosY + safeHeight * 0.5F},
        .minWidth = minWidth,
        .maxWidth = maxWidth,
        .maxHeight = maxHeight,
        .wrapWidth = wrapWidth,
    };
}

std::uint32_t browserCameraTargetFormId(const ActorTarget* target) noexcept {
    return target && target->kind == ActorTargetKind::player && target->formId == 0x14
        ? target->formId : 0;
}

FoundationLayout calculateBrowserCameraControlFrame(
    MenuPosition viewportPosition, MenuSize viewportSize, runtime::MenuSide side) noexcept {
    const auto panel = OfficialMenuFrameworkAdapter::calculateFoundationLayout(
        viewportPosition, viewportSize, side);
    constexpr float margin = 20.0F;
    constexpr float gap = 12.0F;
    const float left = side == runtime::MenuSide::right
        ? viewportPosition.x + margin : panel.position.x + panel.size.width + gap;
    const float right = side == runtime::MenuSide::right
        ? panel.position.x - gap : viewportPosition.x + viewportSize.width - margin;
    return {{left, viewportPosition.y + margin},
        {std::max(0.0F, right - left), std::max(0.0F, viewportSize.height - 2.0F * margin)}};
}

bool browserCameraFrameContains(const FoundationLayout& frame, MenuPosition pointer) noexcept {
    return frame.size.width > 0.0F && frame.size.height > 0.0F &&
        pointer.x >= frame.position.x && pointer.x < frame.position.x + frame.size.width &&
        pointer.y >= frame.position.y && pointer.y < frame.position.y + frame.size.height;
}

BrowserCameraPointerInput browserCameraPointerInput(
    BrowserCameraGestureState& state, bool overUi, bool leftDown,
    bool dragging, float deltaX, float deltaY, float wheel, bool alt,
    float keyboardOrbit, float keyboardPan, float deltaTime) noexcept {
    if (!leftDown) {
        state.dragStartedOutside = false;
    } else if (!state.wasLeftDown) {
        state.dragStartedOutside = !overUi;
        state.panDrag = alt;
    }
    state.wasLeftDown = leftDown;
    BrowserCameraPointerInput result{
        .orbitX = dragging && state.dragStartedOutside && !overUi ? deltaX : 0.0F,
        .orbitY = dragging && state.dragStartedOutside && !overUi ? -deltaY : 0.0F,
        .zoom = overUi ? 0.0F : wheel,
    };
    if (state.panDrag) {
        result.panX = std::exchange(result.orbitX, 0.0F);
        result.panY = std::exchange(result.orbitY, 0.0F);
    }
    if (alt && !overUi) {
        const float seconds = std::clamp(deltaTime, 0.0F, 0.05F);
        result.orbitX += keyboardOrbit * seconds * 180.0F;
        result.panY += keyboardPan * seconds * 200.0F;
    }
    return result;
}

CatalogThumbnailFit fitCatalogThumbnail(
    std::size_t textureWidth,
    std::size_t textureHeight,
    float maximumWidth,
    float maximumHeight) noexcept {
    if (textureWidth == 0 || textureHeight == 0 || maximumWidth <= 0.0F ||
        maximumHeight <= 0.0F) {
        return {};
    }

    const float width = static_cast<float>(textureWidth);
    const float height = static_cast<float>(textureHeight);
    const float scale = std::min(maximumWidth / width, maximumHeight / height);
    return {.width = width * scale, .height = height * scale};
}

CatalogThumbnailFit fitVisibleThumbnail(
    std::size_t textureWidth, std::size_t textureHeight,
    float left, float top, float right, float bottom,
    float maximumWidth, float maximumHeight) noexcept {
    return fitCatalogThumbnail(
        std::max<std::size_t>(1, static_cast<std::size_t>(
            textureWidth * (right - left))),
        std::max<std::size_t>(1, static_cast<std::size_t>(
            textureHeight * (bottom - top))),
        maximumWidth, maximumHeight);
}

std::uint32_t thumbnailBackgroundFillColor(ThumbnailBackgroundMode mode) noexcept {
    return mode == ThumbnailBackgroundMode::white ? 0xFFFFFFFF : 0xFF000000;
}

ThumbnailBackgroundMode toggledThumbnailBackgroundMode(ThumbnailBackgroundMode mode) noexcept {
    return mode == ThumbnailBackgroundMode::black ? ThumbnailBackgroundMode::white
                                                   : ThumbnailBackgroundMode::black;
}

CatalogCardGridPosition catalogCardGridPosition(
    std::size_t index,
    std::size_t columnCount) noexcept {
    if (columnCount == 0) {
        return {};
    }
    return {.row = index / columnCount, .column = index % columnCount};
}

std::size_t catalogColumnCount(float availableWidth) noexcept {
    constexpr float minimumCardWidth = 140.0F;
    if (!std::isfinite(availableWidth) || availableWidth <= 0.0F) {
        return 1;
    }
    return std::clamp(static_cast<std::size_t>(availableWidth / minimumCardWidth),
        std::size_t{1}, std::size_t{6});
}

CatalogGridMetrics catalogGridMetrics(
    float availableWidth,
    std::size_t tattoosPerRow,
    float nameLine,
    float verticalPadding) noexcept {
    if (!std::isfinite(availableWidth) || availableWidth <= 0.0F || tattoosPerRow == 0) {
        return {
            .columnCount = 1,
            .cardWidth = 0.0F,
            .thumbnailHeight = 0.0F,
            .rowHeight = std::max(0.0F, nameLine + verticalPadding),
        };
    }
    const float cardWidth = availableWidth / static_cast<float>(tattoosPerRow);
    return {
        .columnCount = tattoosPerRow,
        .cardWidth = cardWidth,
        .thumbnailHeight = cardWidth,
        .rowHeight = cardWidth + nameLine + verticalPadding,
    };
}

CatalogVisibleCardRange catalogVisibleCardRange(
    float scrollY,
    float viewportHeight,
    float rowHeight,
    std::size_t columnCount,
    std::size_t entryCount) noexcept {
    if (rowHeight <= 0.0F || columnCount == 0 || entryCount == 0) {
        return {};
    }
    const auto firstRow = static_cast<std::size_t>(std::max(0.0F, scrollY) / rowHeight);
    const auto visibleRows = static_cast<std::size_t>(
        std::ceil(std::max(0.0F, viewportHeight) / rowHeight));
    const auto beginRow = firstRow == 0 ? 0 : firstRow - 1;
    const auto endRow = firstRow + visibleRows + 1;
    return {
        .begin = std::min(entryCount, beginRow * columnCount),
        .end = std::min(entryCount, endRow * columnCount),
    };
}

float catalogBrowseFooterHeight(
    float frameHeightWithSpacing, bool previewActive) noexcept {
    return std::max(0.0F, frameHeightWithSpacing) *
        (previewActive ? 4.0F : 2.0F);
}

std::string catalogCardWidgetId(
    std::string_view role,
    std::string_view sourceId,
    std::size_t sourceIndex) {
    return std::string(role) + "##" + std::string(sourceId) + ":" +
        std::to_string(sourceIndex);
}

unsigned int catalogFavoriteButtonIcon(const bool favorite) noexcept {
    return favorite ? 0xF005U : 0xF006U;
}

float catalogIconButtonSize(const float iconHeight, const float verticalPadding) noexcept {
    return std::max(24.0F, std::max(0.0F, iconHeight) +
        std::max(0.0F, verticalPadding) * 2.0F);
}

CatalogBrowserGridLayout calculateCatalogBrowserGridLayout(
    float availableHeight,
    float footerHeight,
    float metadataHeight,
    std::size_t rowCount) noexcept {
    if (rowCount == 0) {
        return {};
    }

    const float gridHeight = std::max(0.0F, availableHeight - footerHeight);
    const float rowHeight = gridHeight / static_cast<float>(rowCount);
    return {
        .gridHeight = gridHeight,
        .rowHeight = rowHeight,
        .thumbnailHeight = std::max(0.0F, rowHeight - metadataHeight),
    };
}

CatalogBadgeLayout calculateCatalogBadgeLayout(
    float containerWidth,
    float textWidth,
    float textHeight,
    float horizontalPadding,
    float verticalPadding,
    float margin) noexcept {
    const float width = std::max(0.0F, textWidth + horizontalPadding * 2.0F);
    const float height = std::max(0.0F, textHeight + verticalPadding * 2.0F);
    const float x = std::max(0.0F, containerWidth - margin - width);
    const float y = std::max(0.0F, margin);
    return {
        .x = x,
        .y = y,
        .width = width,
        .height = height,
        .textX = x + horizontalPadding,
        .textY = y + verticalPadding,
    };
}

std::vector<std::string_view> catalogMaterialBadgeLabels(
    const repository::TattooDefinition& tattoo) {
    const auto material = repository::classifyTattooMaterial(tattoo);
    std::vector<std::string_view> labels;
    labels.reserve(3);
    if (material.glow) {
        labels.emplace_back("Glow");
    }
    if (material.bump) {
        labels.emplace_back("Bump");
    }
    if (material.gloss) {
        labels.emplace_back("Gloss");
    }
    return labels;
}

std::vector<CatalogMaterialBadgeLayout> calculateCatalogMaterialBadgeLayouts(
    const std::vector<std::pair<std::string_view, float>>& labelsAndWidths,
    const float containerWidth,
    const float containerHeight,
    const float textHeight,
    const float horizontalPadding,
    const float verticalPadding,
    const float margin,
    const float spacing,
    const float minimumY) {
    std::vector<CatalogMaterialBadgeLayout> layouts;
    layouts.reserve(labelsAndWidths.size());
    float x = std::max(0.0F, margin);
    const float height = std::max(0.0F, textHeight + verticalPadding * 2.0F);
    const float y = std::max(0.0F, containerHeight - margin - height);
    const float rightEdge = std::max(0.0F, containerWidth - margin);
    if (y < minimumY || y + height > containerHeight - margin) {
        return layouts;
    }
    for (const auto& [label, textWidth] : labelsAndWidths) {
        const float width = std::max(0.0F, textWidth + horizontalPadding * 2.0F);
        if (x + width > rightEdge) {
            break;
        }
        layouts.push_back({
            .label = label,
            .bounds = {
                .x = x,
                .y = y,
                .width = width,
                .height = height,
                .textX = x + horizontalPadding,
                .textY = y + verticalPadding,
            },
        });
        x += width + spacing;
    }
    return layouts;
}

bool catalogControlFitsOnSameLine(
    const float contentRightX,
    const float previousItemRightX,
    const float spacing,
    const float nextControlWidth) noexcept {
    return previousItemRightX + spacing + nextControlWidth <= contentRightX;
}

float calculateCatalogCardMetadataHeight(
    float,
    float) noexcept {
    return 0.0F;
}

float calculateRightAlignedControlX(
    float availableWidth,
    float controlWidth) noexcept {
    return std::max(0.0F, availableWidth - controlWidth);
}

UnifiedFooterLayout calculateUnifiedFooterLayout(
    float availableWidth,
    float closeWidth) noexcept {
    const float safeAvailableWidth = std::max(0.0F, availableWidth);
    const float safeCloseWidth = std::clamp(closeWidth, 0.0F, safeAvailableWidth);
    const float closeX = safeAvailableWidth - safeCloseWidth;
    return {
        .actionWidth = closeX,
        .closeWidth = safeCloseWidth,
        .closeX = closeX,
    };
}

float calculatePinnedFooterY(
    float cursorY,
    float availableHeight,
    float footerHeight) noexcept {
    return std::max(0.0F, cursorY) + std::max(
        0.0F,
        std::max(0.0F, availableHeight) - std::max(0.0F, footerHeight));
}

PickerFooterActionLayout calculatePickerFooterActionLayout(
    float availableWidth,
    float cancelWidth,
    float closeWidth,
    float itemSpacing) noexcept {
    const float safeCancelWidth = std::max(0.0F, cancelWidth);
    const float safeCloseWidth = std::max(0.0F, closeWidth);
    const float safeItemSpacing = std::max(0.0F, itemSpacing);
    const float groupWidth = safeCancelWidth + safeItemSpacing + safeCloseWidth;
    const float cancelX = calculateRightAlignedControlX(availableWidth, groupWidth);
    return PickerFooterActionLayout{
        .groupWidth = groupWidth,
        .cancelX = cancelX,
        .closeX = cancelX + safeCancelWidth + safeItemSpacing,
    };
}

TattooColorComponents tattooColorComponents(std::int32_t color) noexcept {
    const auto value = static_cast<std::uint32_t>(
        std::clamp(color, 0, 0xFFFFFF));
    return TattooColorComponents{
        .red = static_cast<float>((value >> 16U) & 0xFFU) / 255.0F,
        .green = static_cast<float>((value >> 8U) & 0xFFU) / 255.0F,
        .blue = static_cast<float>(value & 0xFFU) / 255.0F,
    };
}

std::int32_t tattooColorValue(TattooColorComponents components) noexcept {
    const auto channel = [](float value) {
        return static_cast<std::uint32_t>(
            std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
    };
    return static_cast<std::int32_t>(
        (channel(components.red) << 16U) |
        (channel(components.green) << 8U) |
        channel(components.blue));
}

std::string_view appearanceTextureMetadata(std::string_view texturePath) noexcept {
    return texturePath.empty() ? "None" : texturePath;
}

std::string_view appearanceTextureMetadata(
    const AppearanceEditSession& session, bool glow) noexcept {
    return appearanceTextureMetadata(glow ? session.edited.glowTexture : session.edited.bump);
}

bool shouldShowAppearanceTextureMetadata(std::string_view texturePath) noexcept {
    return !texturePath.empty();
}

MaterialTextureSelectorPresentation materialTextureSelectorPresentation(
    const std::vector<repository::TattooTextureOption>& options,
    std::string_view currentPath,
    bool glow) noexcept {
    MaterialTextureSelectorPresentation presentation{
        .visible = !options.empty(),
        .currentLabel = "Current (unlisted)",
        .widgetId = glow ? "##GlowTextureSelector" : "##BumpTextureSelector",
    };
    for (const auto& option : options) {
        if (option.path == currentPath) {
            presentation.currentLabel = option.label;
            break;
        }
    }
    return presentation;
}

EditAppearanceThumbnailLayout calculateEditAppearanceThumbnailLayout(
    float availableWidth,
    float availableHeight,
    float reservedFooterHeight,
    float preferredSize) noexcept {
    const float usableWidth = std::max(0.0F, availableWidth);
    const float usableHeight = std::max(0.0F, availableHeight - reservedFooterHeight);
    const float size = std::min({preferredSize, usableWidth, usableHeight});
    return {
        .xOffset = std::max(0.0F, (usableWidth - size) * 0.5F),
        .size = size,
    };
}

EditAppearanceControlRanges editAppearanceControlRanges() noexcept {
    return {.glossinessMax = 1000.0F, .specularStrengthMax = 100.0F};
}

std::string_view appearancePresetStatusMessage(
    const AppearancePresetUiState state) noexcept {
    switch (state) {
    case AppearancePresetUiState::unavailable:
        return "Unavailable";
    case AppearancePresetUiState::empty:
        return "No appearance presets saved.";
    case AppearancePresetUiState::ready:
        return {};
    case AppearancePresetUiState::limitReached:
        return "20 preset limit reached";
    case AppearancePresetUiState::pending:
        return "Updating appearance presets...";
    }
    return {};
}

bool canSaveLoadoutName(const core::TattooLoadoutList& loadouts, std::string_view name, bool pending) noexcept {
    const auto first = name.find_first_not_of(" \t\r\n");
    if (pending || first == std::string_view::npos) return false;
    name = name.substr(first, name.find_last_not_of(" \t\r\n") - first + 1);
    return canCreateLoadout(loadouts.size(), pending) || std::ranges::any_of(loadouts, [&](const auto& loadout) {
        return equalsFoldedASCII(loadout.name, name);
    });
}

bool canCreateAppearancePreset(const std::size_t count, const bool pending) noexcept {
    return !pending && count < runtime::kAppearancePresetLimit;
}

std::optional<AppearanceThumbnailPresentation> editAppearanceThumbnailPresentation(
    const AppearanceEditSession* session) noexcept {
    if (!session) {
        return std::nullopt;
    }
    return AppearanceThumbnailPresentation{
        .texturePath = session->texturePath,
        .color = tattooColorComponents(session->edited.color),
        .alpha = session->edited.alpha,
    };
}

EditAppearanceFramePresentation editAppearanceFramePresentation(
    SlotWorkflowScreen screen,
    const AppearanceEditSession* postCommandSession) noexcept {
    const bool shouldContinue =
        (screen == SlotWorkflowScreen::editAppearance ||
            screen == SlotWorkflowScreen::savingAppearance) &&
        postCommandSession;
    return {
        .shouldContinue = shouldContinue,
        .thumbnail = shouldContinue
            ? editAppearanceThumbnailPresentation(postCommandSession)
            : std::nullopt,
    };
}

void orchestrateEditAppearanceFrame(
    NativeSlotWorkflowModel& workflow,
    EditAppearanceFrameInteraction interaction,
    const std::function<void()>& teardown,
    const std::function<void(const AppearanceThumbnailPresentation&)>& continueRendering) {
    if (interaction.appearanceChanged &&
        isAppearanceEditingEnabled(workflow.screen(), workflow.editAppearance())) {
        workflow.setEditedAppearance(
            interaction.color,
            interaction.alpha,
            interaction.glow,
            interaction.glossiness,
            interaction.specularStrength,
            interaction.emissiveMult);
    }
    (void)applyEditAppearanceIntent(workflow, interaction.intent);

    const auto presentation = editAppearanceFramePresentation(
        workflow.screen(), workflow.editAppearance());
    if (!presentation.shouldContinue) {
        if (teardown) {
            teardown();
        }
        return;
    }
    if (continueRendering) {
        continueRendering(presentation.thumbnail.value());
    }
}

std::string fitCatalogCardName(
    std::string_view name, float width,
    const std::function<float(std::string_view)>& measure) {
    if (!(width > 0.0F)) return {};
    if (measure(name) <= width) return std::string(name);
    constexpr std::string_view suffix = "...";
    if (measure(suffix) > width) return {};
    auto end = name.size();
    while (end > 0) {
        --end;
        while (end > 0 &&
            (static_cast<unsigned char>(name[end]) & 0xC0) == 0x80) --end;
        auto candidate = std::string(name.substr(0, end));
        candidate += suffix;
        if (measure(candidate) <= width) return candidate;
    }
    return std::string(suffix);
}

std::string formatCatalogTattooTooltip(
    std::string_view tattooName,
    const std::vector<std::int32_t>& inUseSlots) {
    std::string tooltip(tattooName);
    if (inUseSlots.empty()) {
        return tooltip;
    }

    tooltip += tr("\nIn use: Slots ");
    for (std::size_t index = 0; index < inUseSlots.size(); ++index) {
        if (index != 0) {
            tooltip += ", ";
        }
        tooltip += std::to_string(inUseSlots[index]);
    }
    return tooltip;
}

std::optional<SlotColorSwatchPresentation> calculateSlotColorSwatch(
    const core::TattooSlot& slot,
    float containerWidth,
    float containerHeight,
    float size,
    float margin) noexcept {
    if (slot.occupancy != core::SlotOccupancy::slaveTats || !slot.tattoo) {
        return std::nullopt;
    }

    const float safeWidth = std::max(0.0F, containerWidth);
    const float safeHeight = std::max(0.0F, containerHeight);
    const float safeMargin = std::max(0.0F, margin);
    const float maximumSize = std::max(
        0.0F,
        std::min(safeWidth, safeHeight) - safeMargin * 2.0F);
    const float safeSize = std::clamp(size, 0.0F, maximumSize);
    const auto rgb = static_cast<std::uint32_t>(
        std::clamp(slot.tattoo->color, 0, 0xFFFFFF));
    const auto imGuiColor = 0xFF000000U |
        ((rgb & 0x0000FFU) << 16U) |
        (rgb & 0x00FF00U) |
        ((rgb & 0xFF0000U) >> 16U);

    return SlotColorSwatchPresentation{
        .x = std::max(0.0F, safeWidth - safeMargin - safeSize),
        .y = std::max(0.0F, safeHeight - safeMargin - safeSize),
        .size = safeSize,
        .fillColor = imGuiColor,
        .borderColor = 0xFF202020U,
    };
}

namespace {

char canonicalThumbnailPathCharacter(char character) noexcept {
    if (character == '\\') {
        return '/';
    }
    if (character >= 'A' && character <= 'Z') {
        return static_cast<char>(character - 'A' + 'a');
    }
    return character;
}

bool equivalentThumbnailPaths(std::string_view left, std::string_view right) noexcept {
    return left.size() == right.size() && std::ranges::equal(
        left,
        right,
        {},
        canonicalThumbnailPathCharacter,
        canonicalThumbnailPathCharacter);
}

}  // namespace

std::string_view catalogThumbnailStatusLabel(NativeThumbnailStatus status) noexcept {
    switch (status) {
    case NativeThumbnailStatus::loading:
        return "Loading";
    case NativeThumbnailStatus::missing:
        return "Missing";
    case NativeThumbnailStatus::broken:
        return "Broken";
    case NativeThumbnailStatus::placeholder:
    case NativeThumbnailStatus::ready:
        return {};
    }
    return {};
}

std::optional<std::size_t> findCatalogThumbnailViewIndex(
    std::string_view texturePath,
    const std::vector<NativeThumbnailView>& thumbnailViews) noexcept {
    for (std::size_t index = 0; index < thumbnailViews.size(); ++index) {
        if (equivalentThumbnailPaths(texturePath, thumbnailViews[index].texturePath)) {
            return index;
        }
    }
    return std::nullopt;
}

void CatalogBrowserPageInputState::synchronize(
    std::size_t pageIndex,
    std::size_t pageCount) noexcept {
    const std::size_t oneBasedPage = pageCount == 0 ? 0 : pageIndex + 1;
    const int committedPageNumber = static_cast<int>(std::min(
        oneBasedPage,
        static_cast<std::size_t>(std::numeric_limits<int>::max())));
    if (!editing_ || committedPageNumber != committedPageNumber_ || pageCount != pageCount_) {
        pendingPageNumber_ = committedPageNumber;
    }
    committedPageNumber_ = committedPageNumber;
    pageCount_ = pageCount;
    if (pageCount_ == 0) {
        editing_ = false;
    }
}

int& CatalogBrowserPageInputState::pendingPageNumber() noexcept {
    return pendingPageNumber_;
}

std::optional<std::size_t> CatalogBrowserPageInputState::finishFrame(
    bool itemActive,
    bool committedOnEnter,
    bool committedOnDeactivate) noexcept {
    if (pageCount_ == 0) {
        editing_ = false;
        return std::nullopt;
    }
    if (committedOnEnter || committedOnDeactivate) {
        editing_ = false;
        return pendingPageNumber_ > 0 ? static_cast<std::size_t>(pendingPageNumber_) : 0;
    }
    editing_ = itemActive;
    return std::nullopt;
}

CatalogBrowserEmptyState classifyCatalogBrowserEmptyState(
    bool hasSnapshot,
    const repository::TattooPage& page,
    bool appliedOnly,
    bool favoritesOnly,
    bool recentlyUsedOnly) noexcept {
    if (!hasSnapshot || page.totalEntries == 0) {
        return CatalogBrowserEmptyState::emptyCatalog;
    }
    if (page.matchedEntries == 0) {
        if (recentlyUsedOnly) {
            if (favoritesOnly && appliedOnly) {
                return CatalogBrowserEmptyState::noFavoriteAppliedRecentMatches;
            }
            if (favoritesOnly) {
                return CatalogBrowserEmptyState::noFavoriteRecentMatches;
            }
            if (appliedOnly) {
                return CatalogBrowserEmptyState::noAppliedRecentMatches;
            }
            return CatalogBrowserEmptyState::noRecentMatches;
        }
        if (favoritesOnly && appliedOnly) {
            return CatalogBrowserEmptyState::noFavoriteAppliedMatches;
        }
        if (favoritesOnly) {
            return CatalogBrowserEmptyState::noFavoriteMatches;
        }
        return appliedOnly ? CatalogBrowserEmptyState::noAppliedMatches
                           : CatalogBrowserEmptyState::noMatches;
    }
    return CatalogBrowserEmptyState::none;
}

std::string_view catalogBrowserEmptyMessage(CatalogBrowserEmptyState state) noexcept {
    switch (state) {
    case CatalogBrowserEmptyState::emptyCatalog:
        return "The tattoo catalog is empty. Refresh the catalog to browse tattoos.";
    case CatalogBrowserEmptyState::noMatches:
        return "No tattoos match the current filters.";
    case CatalogBrowserEmptyState::noAppliedMatches:
        return "No applied tattoos match the current filters.";
    case CatalogBrowserEmptyState::noFavoriteMatches:
        return "No favorite tattoos match the current filters.";
    case CatalogBrowserEmptyState::noFavoriteAppliedMatches:
        return "No favorite applied tattoos match the current filters.";
    case CatalogBrowserEmptyState::noRecentMatches:
        return "No recently used tattoos match the current filters.";
    case CatalogBrowserEmptyState::noFavoriteRecentMatches:
        return "No favorite recently used tattoos match the current filters.";
    case CatalogBrowserEmptyState::noAppliedRecentMatches:
        return "No applied recently used tattoos match the current filters.";
    case CatalogBrowserEmptyState::noFavoriteAppliedRecentMatches:
        return "No favorite applied recently used tattoos match the current filters.";
    case CatalogBrowserEmptyState::none:
        return {};
    }
    return {};
}

std::vector<CatalogBrowserSourceOption> buildCatalogBrowserSourceOptions(
    const std::vector<repository::TattooSourceOption>& sources) {
    std::vector<CatalogBrowserSourceOption> options;
    options.reserve(sources.size());
    for (const auto& source : sources) {
        options.push_back({
            .label = source.packName + " (" + source.sourceId + ")",
            .sourceId = source.sourceId,
        });
    }
    return options;
}

namespace {

NativeThumbnailEpoch slotThumbnailEpoch(core::TattooArea area) {
    static const std::array<NativeThumbnailEpoch, 4> epochs{
        std::make_shared<int>(0),
        std::make_shared<int>(1),
        std::make_shared<int>(2),
        std::make_shared<int>(3),
    };
    switch (area) {
    case core::TattooArea::body:
        return epochs[0];
    case core::TattooArea::face:
        return epochs[1];
    case core::TattooArea::hands:
        return epochs[2];
    case core::TattooArea::feet:
        return epochs[3];
    }
    return epochs[0];
}

void renderSlotImage(
    const core::TattooSlot& slot,
    const std::vector<NativeThumbnailView>& thumbnailViews,
    ImGuiMCP::ImVec2 region,
    ThumbnailBackgroundMode backgroundMode,
    ImGuiMCP::ImVec4 tint = {1.0F, 1.0F, 1.0F, 1.0F}) {
    if (slot.occupancy == core::SlotOccupancy::empty) {
        return;
    }
    if (slot.occupancy == core::SlotOccupancy::external && !slot.externalThumbnail) {
        ui::TextUnformatted(tr("Unavailable"));
        return;
    }
    if (slot.occupancy == core::SlotOccupancy::slaveTats && (!slot.tattoo || slot.tattoo->texturePath.empty())) {
        ui::TextUnformatted(tr("No thumbnail"));
        return;
    }

    const auto thumbnailIndex = findSlotThumbnailViewIndex(slot, thumbnailViews);
    const NativeThumbnailView* thumbnail = thumbnailIndex
        ? &thumbnailViews[*thumbnailIndex]
        : nullptr;
    if (thumbnail && thumbnail->status == NativeThumbnailStatus::ready &&
        thumbnail->texture && thumbnail->texture->shaderResourceView) {
        const auto& bounds = thumbnail->texture->visibleBounds;
        const auto fit = fitVisibleThumbnail(
            thumbnail->texture->width,
            thumbnail->texture->height,
            bounds.left, bounds.top, bounds.right, bounds.bottom,
            region.x,
            region.y);
        const auto origin = ImGuiMCP::GetCursorPos();
        ImGuiMCP::SetCursorPos({
            origin.x + (region.x - fit.width) / 2.0F,
            origin.y + (region.y - fit.height) / 2.0F,
        });
        const auto imageOrigin = ImGuiMCP::GetCursorScreenPos();
        ImGuiMCP::ImDrawListManager::AddRectFilled(
            ImGuiMCP::GetWindowDrawList(),
            imageOrigin,
            {imageOrigin.x + fit.width, imageOrigin.y + fit.height},
            thumbnailBackgroundFillColor(backgroundMode),
            0.0F,
            0);
        ImGuiMCP::Image(
            static_cast<ImGuiMCP::ImTextureID>(
                thumbnail->texture->shaderResourceView.get()),
            {fit.width, fit.height},
            {bounds.left, bounds.top},
            {bounds.right, bounds.bottom},
            tint);
        return;
    }
    if (slot.occupancy == core::SlotOccupancy::external) {
        ui::TextUnformatted(tr(!thumbnail || thumbnail->status == NativeThumbnailStatus::placeholder ||
            thumbnail->status == NativeThumbnailStatus::loading ? "Loading" : "Unavailable"));
        return;
    }
    if (thumbnail) {
        const auto label = catalogThumbnailStatusLabel(thumbnail->status);
        if (!label.empty()) {
            ui::TextUnformatted(tr(label.data()));
        }
    }
}

bool renderActorTargetHeader(
    NativeSlotWorkflowModel& workflow,
    LivePreviewStatus previewStatus = LivePreviewStatus::clean,
    bool showBreadcrumb = true) {
    const auto kind = workflow.selectedTargetKind();
    const bool resolving = workflow.isActorTargetResolutionInFlight();
    const auto controls = actorTargetControlPresentation(
        kind, resolving, workflow.isMutationInFlight());
    ActorTargetHeaderIntent intent = ActorTargetHeaderIntent::none;
    ImGuiMCP::BeginDisabled(!controls.playerEnabled);
    if (ui::Button("Player")) {
        intent = ActorTargetHeaderIntent::player;
    }
    ImGuiMCP::EndDisabled();
    ImGuiMCP::SameLine();
    const bool chooseNpcEnabled =
        !workflow.isActorTargetResolutionInFlight() && !workflow.isMutationInFlight();
    ImGuiMCP::BeginDisabled(!chooseNpcEnabled);
    if (ui::Button("Choose NPC")) {
        intent = ActorTargetHeaderIntent::npcPicker;
    }
    ImGuiMCP::EndDisabled();

    if (intent != ActorTargetHeaderIntent::none) {
        return applyActorTargetHeaderIntent(workflow, intent);
    }

    if (workflow.explicitNpcPickerOpen()) {
        const auto pickerTitle = actorPickerTitle(workflow.actorPickerMode());
        ImGuiMCP::Separator();
        ui::TextUnformatted(tr(pickerTitle.data()));
        ImGuiMCP::BeginDisabled(workflow.isActorTargetResolutionInFlight());
        auto search = workflow.explicitNpcSearch();
        if (inputTextString("Search##ExplicitNpc", search)) {
            workflow.setExplicitNpcSearch(std::move(search));
        }
        ImGuiMCP::EndDisabled();
        const auto& actors = workflow.explicitNpcActors();
        const auto results = workflow.explicitNpcSearchResults();
        ImGuiMCP::BeginDisabled(workflow.isActorTargetResolutionInFlight());
        for (const auto index : results) {
            const auto& candidate = actors[index];
            const bool selected = workflow.actorTarget() &&
                workflow.actorTarget()->formId == candidate.target.formId;
            const auto label = formatLoadedActorSelectorLabel(candidate, index);
            if (ImGuiMCP::Selectable(label.c_str(), selected)) {
                (void)workflow.selectExplicitNpc(index);
            }
        }
        ImGuiMCP::EndDisabled();
        const auto pickerStatus = loadedActorPickerStatusMessage(
            workflow.actorPickerMode(), workflow.isActorTargetResolutionInFlight(),
            !results.empty(), workflow.error());
        if (!pickerStatus.empty()) {
            ui::TextWrapped("%s", tr(pickerStatus.data()));
        }
        ImGuiMCP::BeginDisabled(workflow.isActorTargetResolutionInFlight());
        if (ui::Button("Refresh NPC List")) {
            (void)workflow.refreshExplicitNpcTargetList();
        }
        ImGuiMCP::EndDisabled();
        ImGuiMCP::SameLine();
        if (ui::Button("Close NPC Picker")) {
            workflow.closeExplicitNpcPicker();
        }
        if (workflow.explicitNpcScanRetryAvailable()) {
            if (ui::Button("Retry NPC Scan")) {
                (void)workflow.retryExplicitNpcScan();
            }
        }
        return true;
    }

    const auto* target = workflow.actorTarget();
    const auto identity = formatActorTargetIdentityWithPreviewStatus(
        resolving, target, previewStatus);
    ImGuiMCP::SameLine();
    ui::TextUnformatted(identity.c_str());
    if (showBreadcrumb &&
        (workflow.screen() != SlotWorkflowScreen::currentSlots ||
         workflow.tattooLoadoutScreen() != TattooLoadoutScreen::none)) {
        ui::TextWrapped("%s", tr(workflowBreadcrumb(
            workflow.screen(), workflow.tattooLoadoutScreen()).data()));
        ImGuiMCP::Separator();
    }
    return false;
}

void renderLoadoutStoreStatus(NativeSlotWorkflowModel& workflow) {
    const auto status = loadoutStatusMessage(workflow.tattooLoadouts().size(), workflow.tattooLoadoutStorePending());
    if (!status.empty()) ui::TextUnformatted(tr(status.data()));
    if (const auto* error = workflow.tattooLoadoutStoreError()) {
        const auto message = tr("Loadouts: ") + error->message;
        ui::TextWrapped("%s", message.c_str());
        ImGuiMCP::BeginDisabled(workflow.tattooLoadoutStorePending());
        if (ui::Button("Retry##LoadoutStore"))
            (void)workflow.applyTattooLoadoutIntent(TattooLoadoutIntent::retryStore);
        ImGuiMCP::EndDisabled();
    }
}

void renderLoadoutControls(NativeSlotWorkflowModel& workflow) {
    const auto& loadouts = workflow.tattooLoadouts();
    const auto selected = workflow.selectedTattooLoadout();
    const auto labels = loadoutDropdownLabels(loadouts);
    const bool pending = workflow.tattooLoadoutStorePending() || workflow.tattooLoadoutActorPending();
    const bool actorEnabled = actorTargetActionsEnabled(workflow.isActorTargetResolutionInFlight(), workflow.actorTarget()) &&
        !workflow.isMutationInFlight();
    ImGuiMCP::BeginDisabled(pending || loadouts.empty() || workflow.isMutationInFlight());
    if (ui::BeginCombo("Loadout", selected ? labels[*selected].c_str() : tr("Select loadout"))) {
        for (std::size_t index = 0; index < labels.size(); ++index) {
            ImGuiMCP::PushID(static_cast<int>(index));
            if (ImGuiMCP::Selectable(labels[index].c_str(), selected == index)) workflow.selectTattooLoadout(index);
            ImGuiMCP::PopID();
        }
        ImGuiMCP::EndCombo();
    }
    ImGuiMCP::EndDisabled();
    ImGuiMCP::BeginDisabled(pending || !actorEnabled || !selected);
    if (ui::Button("Load##Loadout")) (void)workflow.requestTattooLoadoutPreview();
    ImGuiMCP::EndDisabled();
    ImGuiMCP::SameLine();
    ImGuiMCP::BeginDisabled(pending || !actorEnabled);
    if (ui::Button("Save Current")) (void)workflow.requestTattooLoadoutCapture();
    ImGuiMCP::EndDisabled();
    ImGuiMCP::SameLine();
    ImGuiMCP::BeginDisabled(pending || !selected || workflow.isMutationInFlight());
    if (ui::Button("Manage##Loadouts")) (void)workflow.applyTattooLoadoutIntent(TattooLoadoutIntent::manage);
    ImGuiMCP::EndDisabled();
    if (workflow.tattooLoadoutActorPending()) ui::TextUnformatted(tr("Reading fresh Actor state..."));
    renderLoadoutStoreStatus(workflow);
}

void renderLoadoutScreen(NativeSlotWorkflowModel& workflow, const std::function<void()>& close) {
    const auto* viewport = ImGuiMCP::GetMainViewport();
    if (!viewport) return;
    const auto layout = OfficialMenuFrameworkAdapter::calculateFoundationLayout(
        {viewport->Pos.x, viewport->Pos.y}, {viewport->Size.x, viewport->Size.y},
        g_renderMenuSide);
    ImGuiMCP::SetNextWindowPos({layout.position.x, layout.position.y}, ImGuiMCP::ImGuiCond_Appearing, {0, 0});
    ImGuiMCP::SetNextWindowSize({layout.size.width, layout.size.height}, ImGuiMCP::ImGuiCond_Appearing);
    const auto screen = workflow.tattooLoadoutScreen();
    bool open = true;
    ImGuiMCP::PushStyleVar(ImGuiMCP::ImGuiStyleVar_WindowBorderSize, 0.0F);
    ui::Begin("Tattoo Browser##SlaveTatsUI",
        workflow.tattooLoadoutCanDismiss() ? &open : nullptr,
        ImGuiMCP::ImGuiWindowFlags_NoCollapse | ImGuiMCP::ImGuiWindowFlags_NoScrollbar |
            ImGuiMCP::ImGuiWindowFlags_NoScrollWithMouse);
    if (renderActorTargetHeader(workflow)) {
        ImGuiMCP::End(); ImGuiMCP::PopStyleVar(); return;
    }
    ui::TextUnformatted(tr("Saved Tattoo Loadouts"));
    const auto selected = workflow.selectedTattooLoadout();
    if (selected) ImGuiMCP::TextUnformatted(workflow.tattooLoadouts()[*selected].name.c_str());
    const float startY = ImGuiMCP::GetCursorPosY();
    const auto content = calculateLoadoutContentLayout(ImGuiMCP::GetContentRegionAvail().y, ImGuiMCP::GetFrameHeightWithSpacing());
    const bool pending = workflow.tattooLoadoutStorePending() || workflow.tattooLoadoutActorPending();
    bool primaryEnabled = !pending;
    if (ImGuiMCP::BeginChild("LoadoutContent", {0, content.contentHeight})) {
        renderLoadoutStoreStatus(workflow);
        if (const auto* error = workflow.error()) ui::TextWrapped("%s", error->message.c_str());
        if (screen == TattooLoadoutScreen::captureSummary) {
            ui::TextUnformatted(tr("Save managed tattoos from all four areas. External overlays are omitted."));
            if (const auto* capture = workflow.tattooLoadoutCapture()) {
                const auto counts = loadoutCaptureCounts(*capture);
                for (std::size_t index = 0; index < counts.size(); ++index)
                    ui::Text("%s: %zu", tr(slotAreaLabel(static_cast<core::TattooArea>(index)).data()), counts[index]);
            }
            ImGuiMCP::BeginDisabled(pending);
            (void)inputTextString("Name##Loadout", workflow.tattooLoadoutName());
            ImGuiMCP::EndDisabled();
            primaryEnabled = canSaveLoadoutName(workflow.tattooLoadouts(), workflow.tattooLoadoutName(), pending);
        } else if (screen == TattooLoadoutScreen::manage) {
            ImGuiMCP::BeginDisabled(pending);
            (void)inputTextString("Name##RenameLoadout", workflow.tattooLoadoutName());
            if (ui::Button("Delete...")) (void)workflow.applyTattooLoadoutIntent(TattooLoadoutIntent::requestDelete);
            ImGuiMCP::EndDisabled();
            primaryEnabled = primaryEnabled && workflow.tattooLoadoutName().find_first_not_of(" \t\r\n") != std::string::npos;
        } else if (screen == TattooLoadoutScreen::overwriteConfirmation) {
            ui::TextWrapped("Overwrite the selected loadout with the captured four-area state?");
        } else if (screen == TattooLoadoutScreen::deleteConfirmation) {
            ui::TextWrapped("Delete this saved loadout? Actor tattoos will remain unchanged.");
        } else if (screen == TattooLoadoutScreen::preview) {
            const auto* preview = workflow.tattooLoadoutPreview();
            primaryEnabled = primaryEnabled && preview && preview->blockers.empty();
            ui::TextWrapped("Exact restore removes managed tattoos absent from this loadout.");
            if (preview && preview->blockers.empty()) {
                const auto summary = summarizeLoadoutPlan(preview->plan);
                for (std::size_t index = 0; index < summary.size(); ++index) {
                    const auto& area = summary[index];
                    ui::SeparatorText(slotAreaLabel(static_cast<core::TattooArea>(index)).data());
                    ui::Text("Add: %zu / Replace: %zu / Remove: %zu", area.add, area.replace, area.remove);
                    ui::Text("Appearance: %zu / Unchanged: %zu / Preserved: %zu", area.appearance, area.unchanged, area.preserved);
                }
            } else if (preview) {
                ui::TextUnformatted(tr("Preflight rejected. Resolve these conflicts and run Load again:"));
                for (const auto& blocker : preview->blockers) {
                    const auto reason = formatLoadoutSlotReason(blocker.area, blocker.slot, blocker.message);
                    ui::TextWrapped("%s", reason.c_str());
                }
            }
        } else if (screen == TattooLoadoutScreen::restoring) {
            ui::TextUnformatted(tr("Restoring loadout... Please wait."));
        } else if (screen == TattooLoadoutScreen::result) {
            if (const auto* result = workflow.tattooLoadoutResult()) {
                ui::TextUnformatted(tr(loadoutResultLabel(result->state).data()));
                if (result->state == core::TattooLoadoutRestoreState::rollbackComplete)
                    ui::TextWrapped("Restore failed. The original managed tattoos were recovered and verified.");
                if (result->state == core::TattooLoadoutRestoreState::rollbackIncomplete)
                    ui::TextWrapped("Restore failed and recovery could not be verified. Inspect the affected slots.");
                if (!result->synchronizationRetryAvailable && !workflow.tattooLoadoutCanDismiss())
                    ui::TextWrapped("Current Slots must refresh before returning. Use Refresh Slots if the refresh fails.");
                for (const auto& blocker : result->blockers) {
                    const auto reason = formatLoadoutSlotReason(blocker.area, blocker.slot, blocker.message);
                    ui::TextWrapped("%s", reason.c_str());
                }
                for (const auto& slot : result->affectedSlots) {
                    const auto reason = formatLoadoutSlotReason(slot.area, slot.slot, slot.message);
                    ui::TextWrapped("%s", reason.c_str());
                }
            }
        }
    }
    ImGuiMCP::EndChild();
    ImGuiMCP::SetCursorPosY(startY + content.footerOffset);
    const auto footer = loadoutFooterPresentation(screen, primaryEnabled);
    const auto* style = ImGuiMCP::GetStyle();
    const auto padding = style ? style->FramePadding.x * 2 : 16.0F;
    const auto rightLabel = footer.cancel ? "Cancel" : "Close";
    if (ImGuiMCP::BeginTable("LoadoutFooter", 3, ImGuiMCP::ImGuiTableFlags_SizingStretchProp | ImGuiMCP::ImGuiTableFlags_NoPadOuterX)) {
        ImGuiMCP::TableSetupColumn("Back", ImGuiMCP::ImGuiTableColumnFlags_WidthFixed, ui::CalcTextSize("Back").x + padding);
        ImGuiMCP::TableSetupColumn("Actions", ImGuiMCP::ImGuiTableColumnFlags_WidthStretch);
        ImGuiMCP::TableSetupColumn("Close", ImGuiMCP::ImGuiTableColumnFlags_WidthFixed, ui::CalcTextSize(rightLabel).x + padding);
        ImGuiMCP::TableNextRow(); ImGuiMCP::TableSetColumnIndex(0);
        ImGuiMCP::BeginDisabled(pending || !workflow.tattooLoadoutCanDismiss());
        if (footer.back && ui::Button("Back")) (void)workflow.applyTattooLoadoutIntent(TattooLoadoutIntent::back);
        ImGuiMCP::EndDisabled();
        ImGuiMCP::TableSetColumnIndex(1);
        if (!footer.primary.empty()) {
            ImGuiMCP::BeginDisabled(!footer.primaryEnabled);
            if (ui::Button(footer.primary.data())) {
                if (screen == TattooLoadoutScreen::preview) (void)workflow.confirmTattooLoadoutRestore();
                else (void)workflow.applyTattooLoadoutIntent(
                    screen == TattooLoadoutScreen::manage ? TattooLoadoutIntent::rename :
                    screen == TattooLoadoutScreen::overwriteConfirmation ? TattooLoadoutIntent::overwrite :
                    screen == TattooLoadoutScreen::deleteConfirmation ? TattooLoadoutIntent::deleteConfirmed : TattooLoadoutIntent::save);
            }
            ImGuiMCP::EndDisabled();
        }
        if (const auto* result = workflow.tattooLoadoutResult(); result && result->synchronizationRetryAvailable && result->retryId) {
            ImGuiMCP::BeginDisabled(pending);
            if (ui::Button("Retry Synchronization")) (void)workflow.retryTattooLoadoutSynchronization();
            ImGuiMCP::EndDisabled();
        } else if (workflow.tattooLoadoutResult()) {
            ImGuiMCP::BeginDisabled(pending);
            if (ui::Button("Refresh Slots")) (void)workflow.applyTattooLoadoutIntent(TattooLoadoutIntent::refreshSlots);
            ImGuiMCP::EndDisabled();
        }
        ImGuiMCP::TableSetColumnIndex(2);
        ImGuiMCP::BeginDisabled(pending || !workflow.tattooLoadoutCanDismiss());
        if (footer.cancel && ui::Button("Cancel")) (void)workflow.applyTattooLoadoutIntent(TattooLoadoutIntent::cancel);
        if (footer.close && ui::Button("Close")) open = false;
        ImGuiMCP::EndDisabled();
        ImGuiMCP::EndTable();
    }
    ImGuiMCP::End(); ImGuiMCP::PopStyleVar();
    if (!open && workflow.applyTattooLoadoutIntent(TattooLoadoutIntent::cancel) && close) close();
}

void renderCurrentSlots(
    NativeSlotWorkflowModel& workflow,
    NativeThumbnailRuntime& thumbnails,
    ThumbnailBackgroundMode backgroundMode,
    const std::function<void()>& close) {
    const auto* viewport = ImGuiMCP::GetMainViewport();
    if (!viewport) {
        return;
    }
    const auto layout = OfficialMenuFrameworkAdapter::calculateFoundationLayout(
        {viewport->Pos.x, viewport->Pos.y},
        {viewport->Size.x, viewport->Size.y}, g_renderMenuSide);
    ImGuiMCP::SetNextWindowPos(
        {layout.position.x, layout.position.y}, ImGuiMCP::ImGuiCond_Appearing, {0.0F, 0.0F});
    ImGuiMCP::SetNextWindowSize(
        {layout.size.width, layout.size.height}, ImGuiMCP::ImGuiCond_Appearing);
    bool open = true;
    ImGuiMCP::PushStyleVar(ImGuiMCP::ImGuiStyleVar_WindowBorderSize, 0.0F);
    ui::Begin(
        "Tattoo Browser##SlaveTatsUI",
        &open,
        ImGuiMCP::ImGuiWindowFlags_NoCollapse |
            ImGuiMCP::ImGuiWindowFlags_NoScrollbar |
            ImGuiMCP::ImGuiWindowFlags_NoScrollWithMouse);

    if (renderActorTargetHeader(workflow)) {
        ImGuiMCP::End();
        ImGuiMCP::PopStyleVar();
        return;
    }
    const bool targetActionsEnabled = actorTargetActionsEnabled(
        workflow.isActorTargetResolutionInFlight(), workflow.actorTarget());
    const auto* style = ImGuiMCP::GetStyle();
    const float footerHeight = ImGuiMCP::GetFrameHeightWithSpacing();
    SlotPageRange page;
    bool tattoosTab = false;
    if (ImGuiMCP::BeginTabBar("CurrentSlotsTabs")) {
        if (ui::BeginTabItem("Tattoos")) {
            tattoosTab = true;
            constexpr std::array<core::TattooArea, 4> areas{
                core::TattooArea::body,
                core::TattooArea::face,
                core::TattooArea::hands,
                core::TattooArea::feet,
            };
            if (ImGuiMCP::BeginTabBar("SlotAreaTabs")) {
                static SlotAreaTabSelectionState areaTabState;
                const auto forcedArea = areaTabState.synchronize(workflow.selectedArea());
                for (std::size_t index = 0; index < areas.size(); ++index) {
                    const auto label = std::string(tr(slotAreaLabel(areas[index]).data())) + "###SlotArea" +
                        std::to_string(index);
                    const auto flags = forcedArea == areas[index]
                        ? ImGuiMCP::ImGuiTabItemFlags_SetSelected
                        : ImGuiMCP::ImGuiTabItemFlags_None;
                    if (ui::BeginTabItem(label.c_str(), nullptr, flags)) {
                        if ((!forcedArea || forcedArea == areas[index]) &&
                            areas[index] != workflow.selectedArea()) {
                            workflow.selectArea(areas[index]);
                        }
                        ImGuiMCP::EndTabItem();
                    }
                }
                ImGuiMCP::BeginDisabled(!targetActionsEnabled);
                if (ui::TabItemButton("Refresh##SlotAreaRefresh")) {
                    workflow.refreshSelectedArea();
                }
                ImGuiMCP::EndDisabled();
                ImGuiMCP::EndTabBar();
            }

            // Read the new area's snapshot only after processing tab selection.
            const auto* slots = workflow.slots();
            const auto resources = slots
                ? collectVisibleSlotResources(
                      *slots, workflow.slotPageIndex(), NativeSlotWorkflowModel::kPageSize)
                : std::vector<core::TextureResource>{};
            thumbnails.synchronizeResources(workflow.slotThumbnailEpoch(), resources);
            thumbnails.pump();
            const auto thumbnailViews = thumbnails.views();
            page = slots
                ? calculateSlotPage(slots->slots.size(), workflow.slotPageIndex(),
                      NativeSlotWorkflowModel::kPageSize)
                : SlotPageRange{};

            if (const auto* error = workflow.error()) {
                ui::TextUnformatted(error->message.c_str());
            }

            const auto gridLayout = calculateCatalogBrowserGridLayout(
                ImGuiMCP::GetContentRegionAvail().y,
                footerHeight,
                0.0F,
                3);

            if (!slots) {
                if (ImGuiMCP::BeginChild(
                        "SlotLoadingState",
                        {0.0F, gridLayout.gridHeight},
                        ImGuiMCP::ImGuiChildFlags_None,
                        ImGuiMCP::ImGuiWindowFlags_NoScrollbar |
                            ImGuiMCP::ImGuiWindowFlags_NoScrollWithMouse)) {
                    const auto status = actorTargetStatusLabel(
                        workflow.isActorTargetResolutionInFlight(), workflow.actorTarget());
                    ui::TextUnformatted(
                        tr(status.empty() ? "Loading tattoo slots..." : status.data()));
                }
                ImGuiMCP::EndChild();
            } else if (ImGuiMCP::BeginTable(
                           "CurrentSlotCards",
                           4,
                           ImGuiMCP::ImGuiTableFlags_SizingStretchSame |
                               ImGuiMCP::ImGuiTableFlags_BordersInner |
                               ImGuiMCP::ImGuiTableFlags_NoPadOuterX |
                               ImGuiMCP::ImGuiTableFlags_NoPadInnerX,
                           {0.0F, gridLayout.gridHeight})) {
                for (std::size_t index = page.begin; index < page.end; ++index) {
                    const auto gridPosition = catalogCardGridPosition(index - page.begin, 4);
                    if (gridPosition.column == 0) {
                        ImGuiMCP::TableNextRow(0, gridLayout.rowHeight);
                    }
                    ImGuiMCP::TableSetColumnIndex(static_cast<int>(gridPosition.column));
                    const auto& slot = slots->slots[index];
                    const auto widgetId = std::string("SlotCard##") + std::to_string(slot.index);
                    const bool disabled = !targetActionsEnabled || slotCardTreatment(slot.occupancy) ==
                        SlotCardTreatment::disabled;
                    ImGuiMCP::BeginDisabled(disabled);
                    ImGuiMCP::PushStyleColor(
                        ImGuiMCP::ImGuiCol_ChildBg,
                        ImGuiMCP::ImVec4(0.08F, 0.08F, 0.08F, 1.0F));
                    if (ImGuiMCP::BeginChild(
                            widgetId.c_str(),
                            {0.0F, std::max(1.0F, gridLayout.rowHeight)},
                            ImGuiMCP::ImGuiChildFlags_Border,
                            ImGuiMCP::ImGuiWindowFlags_NoScrollbar |
                                ImGuiMCP::ImGuiWindowFlags_NoScrollWithMouse)) {
                        const auto cardOrigin = ImGuiMCP::GetCursorScreenPos();
                        const float cardWidth = ImGuiMCP::GetContentRegionAvail().x;
                        ui::Text("Slot %d", slot.index);
                        if (const auto dot = calculateSlotReadOnlyIndicator(
                                slot.occupancy, cardWidth, ImGuiMCP::GetTextLineHeight())) {
                            ImGuiMCP::ImDrawListManager::AddCircleFilled(
                                ImGuiMCP::GetWindowDrawList(),
                                {cardOrigin.x + dot->x, cardOrigin.y + dot->y},
                                dot->radius, dot->color, 16);
                        }
                        ImGuiMCP::SetCursorScreenPos({
                            cardOrigin.x, cardOrigin.y + ImGuiMCP::GetFrameHeightWithSpacing()});
                        const auto status = slotCardStatusLabel(slot.occupancy);
                        if (!status.empty()) {
                            ui::TextWrapped("%s", status.data());
                        }
                        const auto imageRegion = ImGuiMCP::GetContentRegionAvail();
                        const auto imageScreenOrigin = ImGuiMCP::GetCursorScreenPos();
                        renderSlotImage(slot, thumbnailViews, imageRegion, backgroundMode);
                        if (const auto swatch = calculateSlotColorSwatch(
                                slot, imageRegion.x, imageRegion.y, 16.0F, 6.0F)) {
                            auto* drawList = ImGuiMCP::GetWindowDrawList();
                            const ImGuiMCP::ImVec2 minimum{
                                imageScreenOrigin.x + swatch->x,
                                imageScreenOrigin.y + swatch->y,
                            };
                            const ImGuiMCP::ImVec2 maximum{
                                minimum.x + swatch->size,
                                minimum.y + swatch->size,
                            };
                            ImGuiMCP::ImDrawListManager::AddRectFilled(
                                drawList,
                                minimum,
                                maximum,
                                swatch->fillColor,
                                0.0F,
                                0);
                            ImGuiMCP::ImDrawListManager::AddRect(
                                drawList,
                                minimum,
                                maximum,
                                swatch->borderColor,
                                0.0F,
                                0,
                                1.0F);
                        }
                    }
                    ImGuiMCP::EndChild();
                    ImGuiMCP::PopStyleColor();
                    ImGuiMCP::EndDisabled();
                    if (!disabled && ImGuiMCP::IsItemClicked()) {
                        (void)workflow.selectSlot(slot.index);
                    }
                    if (ImGuiMCP::IsItemHovered(ImGuiMCP::ImGuiHoveredFlags_AllowWhenDisabled)) {
                        if (slot.occupancy == core::SlotOccupancy::external) {
                            ui::SetTooltip(
                                "Slot %d - Read Only: managed by another overlay mod. Thumbnail shows the source image.", slot.index);
                        } else if (slot.tattoo) {
                            ui::SetTooltip("Slot %d - %s", slot.index, slot.tattoo->name.c_str());
                        } else {
                            ui::SetTooltip("Add a tattoo to Slot %d", slot.index);
                        }
                    }
                }
                ImGuiMCP::EndTable();
            }
            ImGuiMCP::EndTabItem();
        }
        if (ui::BeginTabItem("Loadouts")) {
            renderLoadoutControls(workflow);
            ImGuiMCP::EndTabItem();
        }
        ImGuiMCP::EndTabBar();
    }

    ImGuiMCP::SetCursorPosY(calculatePinnedFooterY(
        ImGuiMCP::GetCursorPosY(),
        ImGuiMCP::GetContentRegionAvail().y,
        footerHeight));
    const float closeButtonWidth = ui::CalcTextSize("Close").x +
        (style ? style->FramePadding.x * 2.0F : 16.0F);
    if (ImGuiMCP::BeginTable(
            "SlotFooter",
            2,
            ImGuiMCP::ImGuiTableFlags_SizingStretchProp |
                ImGuiMCP::ImGuiTableFlags_NoPadOuterX)) {
        ImGuiMCP::TableSetupColumn("SlotPagination", ImGuiMCP::ImGuiTableColumnFlags_WidthStretch);
        ImGuiMCP::TableSetupColumn(
            "SlotCloseAction", ImGuiMCP::ImGuiTableColumnFlags_WidthFixed, closeButtonWidth);
        ImGuiMCP::TableNextRow();
        ImGuiMCP::TableSetColumnIndex(0);
        if (tattoosTab) {
            ImGuiMCP::BeginDisabled(page.pageCount == 0 || page.pageIndex == 0);
            if (ui::Button("Prev##Slots")) {
                workflow.previousSlotPage();
            }
            ImGuiMCP::EndDisabled();
            ImGuiMCP::SameLine();
            ui::TextUnformatted(tr("Page"));
            ImGuiMCP::SameLine();
            static CatalogBrowserPageInputState slotPageInputState;
            slotPageInputState.synchronize(page.pageIndex, page.pageCount);
            ImGuiMCP::SetNextItemWidth(56.0F);
            ImGuiMCP::InputInt(
                "##SlotPageNumber",
                &slotPageInputState.pendingPageNumber(),
                0,
                0);
            if (const auto requestedPage = slotPageInputState.finishFrame(
                    ImGuiMCP::IsItemActive(),
                    false,
                    ImGuiMCP::IsItemDeactivatedAfterEdit())) {
                workflow.setSlotPageNumber(*requestedPage);
            }
            ImGuiMCP::SameLine();
            ui::Text("/ %zu", page.pageCount);
            ImGuiMCP::SameLine();
            ImGuiMCP::BeginDisabled(page.pageCount == 0 || page.pageIndex + 1 >= page.pageCount);
            if (ui::Button("Next##Slots")) {
                workflow.nextSlotPage();
            }
            ImGuiMCP::EndDisabled();
        }

        ImGuiMCP::TableSetColumnIndex(1);
        if (ui::Button("Close")) {
            open = false;
        }
        ImGuiMCP::EndTable();
    }
    ImGuiMCP::End();
    ImGuiMCP::PopStyleVar();
    if (!open && close) {
        close();
    }
}

const core::TattooSlot* selectedWorkflowSlot(
    const NativeSlotWorkflowModel& workflow) noexcept {
    const auto target = workflow.targetSlot();
    const auto* slots = workflow.slots();
    if (!target || !slots) {
        return nullptr;
    }

    const auto found = std::ranges::find_if(
        slots->slots,
        [target](const core::TattooSlot& slot) { return slot.index == *target; });
    return found == slots->slots.end() ? nullptr : &*found;
}

void renderSlotActions(
    NativeSlotWorkflowModel& workflow,
    NativeThumbnailRuntime& thumbnails,
    ThumbnailBackgroundMode backgroundMode,
    const std::function<void()>& close) {
    const auto* viewport = ImGuiMCP::GetMainViewport();
    if (!viewport) {
        return;
    }
    const auto layout = OfficialMenuFrameworkAdapter::calculateFoundationLayout(
        {viewport->Pos.x, viewport->Pos.y},
        {viewport->Size.x, viewport->Size.y}, g_renderMenuSide);
    ImGuiMCP::SetNextWindowPos(
        {layout.position.x, layout.position.y}, ImGuiMCP::ImGuiCond_Appearing, {0.0F, 0.0F});
    ImGuiMCP::SetNextWindowSize(
        {layout.size.width, layout.size.height}, ImGuiMCP::ImGuiCond_Appearing);
    bool open = true;
    ImGuiMCP::PushStyleVar(ImGuiMCP::ImGuiStyleVar_WindowBorderSize, 0.0F);
    ui::Begin(
        "Tattoo Browser##SlaveTatsUI",
        &open,
        ImGuiMCP::ImGuiWindowFlags_NoCollapse |
            ImGuiMCP::ImGuiWindowFlags_NoScrollbar |
            ImGuiMCP::ImGuiWindowFlags_NoScrollWithMouse);

    if (renderActorTargetHeader(workflow)) {
        ImGuiMCP::End();
        ImGuiMCP::PopStyleVar();
        return;
    }
    const bool targetActionsEnabled = actorTargetActionsEnabled(
        workflow.isActorTargetResolutionInFlight(), workflow.actorTarget());
    const auto target = workflow.targetSlot();
    const auto* slot = selectedWorkflowSlot(workflow);
    std::vector<std::string> paths;
    if (slot && slot->tattoo && !slot->tattoo->texturePath.empty()) {
        paths.push_back(slot->tattoo->texturePath);
    }
    thumbnails.synchronize(slotThumbnailEpoch(workflow.selectedArea()), paths);
    thumbnails.pump();
    const auto thumbnailViews = thumbnails.views();
    const bool confirming =
        workflow.screen() == SlotWorkflowScreen::removeConfirmation;
    const bool removing = workflow.screen() == SlotWorkflowScreen::removing;
    ui::TextUnformatted(
        tr(confirming || removing ? "Remove Tattoo?" : "Tattoo Slot Actions"));
    if (target) {
        const auto targetLabel = formatSlotTargetLabel(
            workflow.actorTarget(), workflow.selectedArea(), *target);
        ui::TextUnformatted(targetLabel.c_str());
    }
    if (slot && slot->tattoo) {
        ui::Text("%s / %s",
            slot->tattoo->section.c_str(),
            slot->tattoo->name.c_str());
        ui::Text("Domain: %s", domainPresentationLabel(slot->tattoo->domain).data());
    }
    if (const auto* error = workflow.error()) {
        ui::TextUnformatted(error->message.c_str());
    } else if (removing) {
        ui::TextUnformatted(tr("Removing tattoo..."));
    } else if (confirming) {
        ui::TextUnformatted(tr("This will clear the selected SlaveTats slot."));
    }

    const float footerHeight = ImGuiMCP::GetFrameHeightWithSpacing();
    const float imageHeight = std::max(
        1.0F,
        ImGuiMCP::GetContentRegionAvail().y - footerHeight);
    ImGuiMCP::PushStyleColor(
        ImGuiMCP::ImGuiCol_ChildBg,
        ImGuiMCP::ImVec4(0.08F, 0.08F, 0.08F, 1.0F));
    if (ImGuiMCP::BeginChild(
            "SlotActionImage",
            {0.0F, imageHeight},
            ImGuiMCP::ImGuiChildFlags_Border,
            ImGuiMCP::ImGuiWindowFlags_NoScrollbar |
                ImGuiMCP::ImGuiWindowFlags_NoScrollWithMouse)) {
        if (slot) {
            renderSlotImage(
                *slot, thumbnailViews, ImGuiMCP::GetContentRegionAvail(), backgroundMode);
        }
    }
    ImGuiMCP::EndChild();
    ImGuiMCP::PopStyleColor();

    ImGuiMCP::SetCursorPosY(calculatePinnedFooterY(
        ImGuiMCP::GetCursorPosY(),
        ImGuiMCP::GetContentRegionAvail().y,
        footerHeight));
    const auto* style = ImGuiMCP::GetStyle();
    const float cancelButtonWidth = ui::CalcTextSize("Cancel").x +
        (style ? style->FramePadding.x * 2.0F : 16.0F);
    const float closeButtonWidth = ui::CalcTextSize("Close").x +
        (style ? style->FramePadding.x * 2.0F : 16.0F);
    if (ImGuiMCP::BeginTable(
            "SlotActionsFooter",
            3,
            ImGuiMCP::ImGuiTableFlags_SizingStretchProp |
                ImGuiMCP::ImGuiTableFlags_NoPadOuterX)) {
        ImGuiMCP::TableSetupColumn(
            "SlotWorkflowActions", ImGuiMCP::ImGuiTableColumnFlags_WidthStretch);
        ImGuiMCP::TableSetupColumn(
            "SlotWorkflowCancel",
            ImGuiMCP::ImGuiTableColumnFlags_WidthFixed,
            cancelButtonWidth);
        ImGuiMCP::TableSetupColumn(
            "SlotWorkflowClose",
            ImGuiMCP::ImGuiTableColumnFlags_WidthFixed,
            closeButtonWidth);
        ImGuiMCP::TableNextRow();
        ImGuiMCP::TableSetColumnIndex(0);
        if (confirming || removing) {
            const bool canRemove = targetActionsEnabled && isRemoveConfirmationEnabled(
                workflow.screen(), target.has_value());
            RemoveButtonState buttonState = RemoveButtonState::initial;
            if (const auto* error = workflow.error()) {
                buttonState = error->code == core::ServiceErrorCode::synchronizeFailed
                    ? RemoveButtonState::retrySynchronization
                    : RemoveButtonState::retryRemove;
            }
            const auto removeLabel = removeButtonLabel(target.value_or(-1), buttonState);
            ImGuiMCP::BeginDisabled(!canRemove);
            if (ui::Button((removeLabel + "###RemoveTattooAction").c_str())) {
                (void)workflow.confirmRemove();
            }
            ImGuiMCP::EndDisabled();
        } else {
            const bool locked = slot && slot->tattoo && slot->tattoo->locked;
            const auto lockPresentation = slotLockActionPresentation(locked);
            const bool lockStateChangeInFlight = workflow.isLockStateChangeInFlight();
            if (ui::Button("Back")) {
                workflow.backToSlots();
            }
            ImGuiMCP::SameLine();
            ImGuiMCP::BeginDisabled(!targetActionsEnabled ||
                !lockPresentation.mutationsEnabled || lockStateChangeInFlight);
            if (ui::Button("Replace")) {
                (void)workflow.replaceSelectedSlot();
            }
            ImGuiMCP::EndDisabled();
            const bool canEditAppearance = slot &&
                slot->occupancy == core::SlotOccupancy::slaveTats && slot->tattoo &&
                slot->tattoo->runtimeHandle != 0;
            if (canEditAppearance) {
                ImGuiMCP::SameLine();
                ImGuiMCP::BeginDisabled(!targetActionsEnabled || lockStateChangeInFlight);
                if (ui::Button("Edit Appearance")) {
                    (void)workflow.beginEditAppearance();
                }
                ImGuiMCP::EndDisabled();
            }
            ImGuiMCP::SameLine();
            ImGuiMCP::BeginDisabled(!targetActionsEnabled ||
                !lockPresentation.mutationsEnabled || lockStateChangeInFlight);
            if (ui::Button("Remove")) {
                (void)workflow.requestRemove();
            }
            ImGuiMCP::EndDisabled();
        }
        ImGuiMCP::TableSetColumnIndex(1);
        if (confirming || removing) {
            ImGuiMCP::BeginDisabled(removing);
            if (ui::Button("Cancel")) {
                workflow.cancelRemove();
            }
            ImGuiMCP::EndDisabled();
        }
        ImGuiMCP::TableSetColumnIndex(2);
        if (ui::Button("Close")) {
            open = false;
        }
        ImGuiMCP::EndTable();
    }

    ImGuiMCP::End();
    ImGuiMCP::PopStyleVar();
    if (!open && close) {
        close();
    }
}

void renderPreview(
    NativeSlotWorkflowModel& workflow,
    NativeCatalogBrowserModel& catalog,
    NativeThumbnailRuntime& thumbnails,
    ThumbnailBackgroundMode backgroundMode,
    const std::function<void()>& close) {
    const auto* viewport = ImGuiMCP::GetMainViewport();
    if (!viewport) {
        return;
    }
    const auto layout = OfficialMenuFrameworkAdapter::calculateFoundationLayout(
        {viewport->Pos.x, viewport->Pos.y},
        {viewport->Size.x, viewport->Size.y}, g_renderMenuSide);
    ImGuiMCP::SetNextWindowPos(
        {layout.position.x, layout.position.y}, ImGuiMCP::ImGuiCond_Appearing, {0.0F, 0.0F});
    ImGuiMCP::SetNextWindowSize(
        {layout.size.width, layout.size.height}, ImGuiMCP::ImGuiCond_Appearing);
    bool open = true;
    ImGuiMCP::PushStyleVar(ImGuiMCP::ImGuiStyleVar_WindowBorderSize, 0.0F);
    ui::Begin(
        "Tattoo Browser##SlaveTatsUI",
        &open,
        ImGuiMCP::ImGuiWindowFlags_NoCollapse |
            ImGuiMCP::ImGuiWindowFlags_NoScrollbar |
            ImGuiMCP::ImGuiWindowFlags_NoScrollWithMouse);

    if (renderActorTargetHeader(workflow)) {
        ImGuiMCP::End();
        ImGuiMCP::PopStyleVar();
        return;
    }
    const bool targetActionsEnabled = actorTargetActionsEnabled(
        workflow.isActorTargetResolutionInFlight(), workflow.actorTarget());
    const auto* preview = workflow.previewTattoo();
    const auto* appearance = workflow.previewAppearance();
    const auto target = workflow.targetSlot();
    std::vector<std::string> paths;
    if (preview && !preview->texturePath.empty()) {
        paths.push_back(preview->texturePath);
    }
    NativeThumbnailEpoch epoch = catalog.snapshot();
    if (!epoch) {
        static const NativeThumbnailEpoch fallbackEpoch = std::make_shared<int>(4);
        epoch = fallbackEpoch;
    }
    thumbnails.synchronize(std::move(epoch), paths);
    thumbnails.pump();
    const auto thumbnailViews = thumbnails.views();
    ui::TextUnformatted(tr("Preview Tattoo"));
    if (target) {
        const auto targetLabel = formatSlotTargetLabel(
            workflow.actorTarget(), workflow.selectedArea(), *target);
        ui::TextUnformatted(targetLabel.c_str());
    }
    if (preview) {
        ui::Text("%s / %s", preview->section.c_str(), preview->name.c_str());
    }
    const bool applying = workflow.screen() == SlotWorkflowScreen::applying;
    if (const auto* error = workflow.error()) {
        ui::TextUnformatted(error->message.c_str());
    } else if (applying) {
        ui::TextUnformatted(tr("Applying tattoo..."));
    }

    TattooColorComponents colorComponents =
        tattooColorComponents(appearance ? appearance->color : 0x000000);
    float pickerColor[3]{
        colorComponents.red,
        colorComponents.green,
        colorComponents.blue,
    };
    float alpha = appearance ? appearance->alpha : 1.0F;
    ImGuiMCP::BeginDisabled(!targetActionsEnabled || applying || !appearance);
    const bool colorChanged = ui::ColorEdit3(
        "Color",
        pickerColor,
        ImGuiMCP::ImGuiColorEditFlags_DisplayHex |
            ImGuiMCP::ImGuiColorEditFlags_Uint8);
    const bool alphaChanged =
        ui::SliderFloat("Alpha", &alpha, 0.0F, 1.0F, "%.2f");
    if (colorChanged || alphaChanged) {
        colorComponents = TattooColorComponents{
            .red = pickerColor[0],
            .green = pickerColor[1],
            .blue = pickerColor[2],
        };
        workflow.setPreviewAppearance(tattooColorValue(colorComponents), alpha);
    }
    ImGuiMCP::EndDisabled();

    const float footerHeight = ImGuiMCP::GetFrameHeightWithSpacing();
    const float imageHeight = std::max(
        1.0F,
        ImGuiMCP::GetContentRegionAvail().y - footerHeight);
    ImGuiMCP::PushStyleColor(
        ImGuiMCP::ImGuiCol_ChildBg,
        ImGuiMCP::ImVec4(0.08F, 0.08F, 0.08F, 1.0F));
    if (ImGuiMCP::BeginChild(
            "PreviewImage",
            {0.0F, imageHeight},
            ImGuiMCP::ImGuiChildFlags_Border,
            ImGuiMCP::ImGuiWindowFlags_NoScrollbar |
                ImGuiMCP::ImGuiWindowFlags_NoScrollWithMouse)) {
        if (preview) {
            core::TattooSlot previewSlot{
                .index = target.value_or(-1),
                .occupancy = core::SlotOccupancy::slaveTats,
                .tattoo = core::TattooEntry{
                    .section = preview->section,
                    .name = preview->name,
                    .texturePath = preview->texturePath,
                },
            };
            const auto tintColor = tattooColorComponents(
                appearance ? appearance->color : 0x000000);
            renderSlotImage(
                previewSlot,
                thumbnailViews,
                ImGuiMCP::GetContentRegionAvail(),
                backgroundMode,
                {
                    tintColor.red,
                    tintColor.green,
                    tintColor.blue,
                    appearance ? appearance->alpha : 1.0F,
                });
        }
    }
    ImGuiMCP::EndChild();
    ImGuiMCP::PopStyleColor();

    ImGuiMCP::SetCursorPosY(calculatePinnedFooterY(
        ImGuiMCP::GetCursorPosY(),
        ImGuiMCP::GetContentRegionAvail().y,
        footerHeight));
    const auto* style = ImGuiMCP::GetStyle();
    const float horizontalButtonPadding = style ? style->FramePadding.x * 2.0F : 16.0F;
    const float backButtonWidth = ui::CalcTextSize("Back").x + horizontalButtonPadding;
    const float cancelButtonWidth = ui::CalcTextSize("Cancel").x + horizontalButtonPadding;
    const float closeButtonWidth = ui::CalcTextSize("Close").x +
        horizontalButtonPadding;
    if (ImGuiMCP::BeginTable(
            "PreviewFooter",
            4,
            ImGuiMCP::ImGuiTableFlags_SizingStretchProp |
                ImGuiMCP::ImGuiTableFlags_NoPadOuterX)) {
        ImGuiMCP::TableSetupColumn(
            "PreviewBack", ImGuiMCP::ImGuiTableColumnFlags_WidthFixed, backButtonWidth);
        ImGuiMCP::TableSetupColumn(
            "PreviewPrimary", ImGuiMCP::ImGuiTableColumnFlags_WidthStretch);
        ImGuiMCP::TableSetupColumn(
            "PreviewCancel", ImGuiMCP::ImGuiTableColumnFlags_WidthFixed, cancelButtonWidth);
        ImGuiMCP::TableSetupColumn(
            "PreviewClose", ImGuiMCP::ImGuiTableColumnFlags_WidthFixed, closeButtonWidth);
        ImGuiMCP::TableNextRow();
        ImGuiMCP::TableSetColumnIndex(0);
        ImGuiMCP::BeginDisabled(applying);
        if (ui::Button("Back")) {
            workflow.backToPicker();
        }
        ImGuiMCP::EndDisabled();
        ImGuiMCP::TableSetColumnIndex(1);
        const bool canApply = targetActionsEnabled && isPreviewApplyEnabled(
            workflow.screen(), target.has_value(), preview != nullptr);
        const auto applyLabel = previewApplyButtonLabel(
            target.value_or(-1), workflow.error() != nullptr);
        ImGuiMCP::BeginDisabled(!canApply);
        if (ui::Button((applyLabel + "###ApplyTattooAction").c_str())) {
            (void)workflow.confirmApply();
        }
        ImGuiMCP::EndDisabled();
        ImGuiMCP::TableSetColumnIndex(2);
        ImGuiMCP::BeginDisabled(applying);
        if (ui::Button("Cancel")) {
            workflow.cancelPreview();
        }
        ImGuiMCP::EndDisabled();
        ImGuiMCP::TableSetColumnIndex(3);
        if (ui::Button("Close")) {
            open = false;
        }
        ImGuiMCP::EndTable();
    }

    ImGuiMCP::End();
    ImGuiMCP::PopStyleVar();
    if (!open && close) {
        close();
    }
}

void renderEditAppearance(
    NativeSlotWorkflowModel& workflow,
    NativeCatalogBrowserModel& catalog,
    NativeThumbnailRuntime& thumbnails,
    ThumbnailBackgroundMode backgroundMode,
    const std::function<void()>& close,
    reactive::ReactiveTattooCoordinator* reactiveCoordinator = nullptr) {
    const auto* viewport = ImGuiMCP::GetMainViewport();
    if (!viewport) {
        return;
    }
    const auto layout = OfficialMenuFrameworkAdapter::calculateFoundationLayout(
        {viewport->Pos.x, viewport->Pos.y},
        {viewport->Size.x, viewport->Size.y}, g_renderMenuSide);
    ImGuiMCP::SetNextWindowPos(
        {layout.position.x, layout.position.y}, ImGuiMCP::ImGuiCond_Appearing, {0.0F, 0.0F});
    ImGuiMCP::SetNextWindowSize(
        {layout.size.width, layout.size.height}, ImGuiMCP::ImGuiCond_Appearing);
    bool open = true;
    ImGuiMCP::PushStyleVar(ImGuiMCP::ImGuiStyleVar_WindowBorderSize, 0.0F);
    ui::Begin(
        "Tattoo Browser##SlaveTatsUI",
        &open,
        ImGuiMCP::ImGuiWindowFlags_NoCollapse |
            ImGuiMCP::ImGuiWindowFlags_NoScrollbar |
            ImGuiMCP::ImGuiWindowFlags_NoScrollWithMouse);

    // The title-bar close follows the same rollback intent as the footer Close.
    if (!open) {
        ImGuiMCP::End();
        ImGuiMCP::PopStyleVar();
        (void)applyEditAppearanceIntent(workflow, EditAppearanceIntent::close);
        (void)dispatchMenuCloseRequest(workflow, close);
        return;
    }

    if (renderActorTargetHeader(workflow, workflow.livePreviewStatus(), false)) {
        ImGuiMCP::End();
        ImGuiMCP::PopStyleVar();
        return;
    }
    const bool targetActionsEnabled = actorTargetActionsEnabled(
        workflow.isActorTargetResolutionInFlight(), workflow.actorTarget());
    const auto* session = workflow.editAppearance();
    const auto initialFramePresentation =
        editAppearanceFramePresentation(workflow.screen(), session);
    if (!initialFramePresentation.shouldContinue) {
        ImGuiMCP::End();
        ImGuiMCP::PopStyleVar();
        return;
    }
    std::vector<std::string> paths;
    if (initialFramePresentation.thumbnail &&
        !initialFramePresentation.thumbnail->texturePath.empty()) {
        paths.emplace_back(initialFramePresentation.thumbnail->texturePath);
    }
    thumbnails.synchronize(slotThumbnailEpoch(workflow.selectedArea()), paths);
    thumbnails.pump();
    const auto thumbnailViews = thumbnails.views();
    const bool saving = workflow.screen() == SlotWorkflowScreen::savingAppearance;
    ui::TextUnformatted(tr(workflowBreadcrumb(
        workflow.screen(), workflow.tattooLoadoutScreen()).data()));
    if (session) {
        ImGuiMCP::SameLine();
        ui::TextUnformatted(tr(" - "));
        ImGuiMCP::SameLine();
        const auto slotLabel = translatedFormat(
            "{} / Slot {}", tr(slotAreaLabel(session->area).data()), session->slot);
        ui::TextUnformatted(slotLabel.c_str());
        if (session->favoriteDefinition) {
            const auto& favoriteTattoo = *session->favoriteDefinition;
            const bool favorited = catalog.isFavorite(favoriteTattoo);
            ImGuiMCP::SameLine();
            ImGuiMCP::BeginDisabled(workflow.favoritePending());
            if (ui::Button(favorited ? "Favorited" : "Favorite")) {
                (void)workflow.requestFavorite(favoriteTattoo, !favorited);
            }
            ImGuiMCP::EndDisabled();
        }
    }
    if (const auto* favoriteError = workflow.favoriteError()) {
        ui::Text("Favorites: %s", favoriteError->message.c_str());
        if (ui::Button("Retry favorite save")) {
            (void)workflow.retryFavorite();
        }
    }
    if (const auto* error = workflow.error()) {
        ui::TextUnformatted(error->message.c_str());
    } else if (saving) {
        ui::TextUnformatted(tr("Saving appearance..."));
    }

    TattooColorComponents colorComponents =
        tattooColorComponents(session ? session->edited.color : 0x000000);
    float colorValues[3]{
        colorComponents.red,
        colorComponents.green,
        colorComponents.blue,
    };
    float alpha = session ? session->edited.alpha : 1.0F;
    TattooColorComponents glowComponents =
        tattooColorComponents(session ? session->edited.glow : 0);
    float glowValues[3]{
        glowComponents.red,
        glowComponents.green,
        glowComponents.blue,
    };
    float emissiveMult = session ? session->edited.emissiveMult : 1.0F;
    float glossiness = session ? session->edited.glossiness : 0.0F;
    float specularStrength = session ? session->edited.specularStrength : 0.0F;

    const auto& appearancePresets = workflow.appearancePresets();
    const auto selectedAppearancePreset = workflow.selectedAppearancePreset();
    const bool appearancePresetPending = workflow.appearancePresetPending();
    const bool hasSelectedAppearancePreset = selectedAppearancePreset &&
        *selectedAppearancePreset < appearancePresets.size();
    const auto* appearancePresetError = workflow.appearancePresetError();
    const auto presetState = appearancePresetPending
        ? AppearancePresetUiState::pending
        : appearancePresetError && appearancePresets.empty()
            ? AppearancePresetUiState::unavailable
        : appearancePresets.empty()
            ? AppearancePresetUiState::empty
            : appearancePresets.size() >= runtime::kAppearancePresetLimit
                ? AppearancePresetUiState::limitReached
                : AppearancePresetUiState::ready;

    static std::string presetName;
    static std::string renamedPresetName;
    static bool pendingSavePresetPopup = false;
    static bool pendingManagePresetPopup = false;
    if (pendingSavePresetPopup) {
        ui::OpenPopup("Save Appearance Preset");
        pendingSavePresetPopup = false;
    }
    if (pendingManagePresetPopup) {
        ui::OpenPopup("Manage Appearance Preset");
        pendingManagePresetPopup = false;
    }

    if (ui::BeginPopupModal("Save Appearance Preset")) {
        ui::TextUnformatted(tr("Save the current appearance values as:"));
        ImGuiMCP::SetNextItemWidth(320.0F);
        (void)inputTextString("Name##SaveAppearancePreset", presetName);
        auto candidateName = std::string_view(presetName);
        while (!candidateName.empty() &&
            (candidateName.front() == ' ' || candidateName.front() == '\t' ||
                candidateName.front() == '\r' || candidateName.front() == '\n')) {
            candidateName.remove_prefix(1);
        }
        while (!candidateName.empty() &&
            (candidateName.back() == ' ' || candidateName.back() == '\t' ||
                candidateName.back() == '\r' || candidateName.back() == '\n')) {
            candidateName.remove_suffix(1);
        }
        const bool overwritesExisting = std::ranges::any_of(
            appearancePresets, [&](const runtime::AppearancePreset& preset) {
                return equalsFoldedASCII(preset.name, candidateName);
            });
        const bool createEnabled = !candidateName.empty() &&
            (overwritesExisting || canCreateAppearancePreset(
                appearancePresets.size(), appearancePresetPending));
        ImGuiMCP::BeginDisabled(!createEnabled);
        if (ui::Button("Save##ConfirmAppearancePreset")) {
            if (workflow.requestCreateAppearancePreset(presetName)) {
                ImGuiMCP::CloseCurrentPopup();
            }
        }
        ImGuiMCP::EndDisabled();
        ImGuiMCP::SameLine();
        if (ui::Button("Cancel##SaveAppearancePreset")) {
            ImGuiMCP::CloseCurrentPopup();
        }
        ImGuiMCP::EndPopup();
    }

    if (ui::BeginPopupModal("Manage Appearance Preset")) {
        if (hasSelectedAppearancePreset) {
            ImGuiMCP::TextUnformatted(
                appearancePresets[*selectedAppearancePreset].name.c_str());
            ImGuiMCP::SetNextItemWidth(320.0F);
            (void)inputTextString("Name##RenameAppearancePreset", renamedPresetName);
            if (appearancePresetError &&
                !workflow.appearancePresetRetryAvailable()) {
                ui::TextUnformatted(appearancePresetError->message.c_str());
            }
            ImGuiMCP::BeginDisabled(renamedPresetName.empty());
            if (ui::Button("Rename")) {
                if (workflow.requestRenameAppearancePreset(renamedPresetName)) {
                    ImGuiMCP::CloseCurrentPopup();
                }
            }
            ImGuiMCP::EndDisabled();
            ImGuiMCP::SameLine();
            if (ui::Button("Delete")) {
                if (workflow.requestDeleteAppearancePreset()) {
                    ImGuiMCP::CloseCurrentPopup();
                }
            }
            ImGuiMCP::SameLine();
        }
        if (ui::Button("Cancel##ManageAppearancePreset")) {
            ImGuiMCP::CloseCurrentPopup();
        }
        ImGuiMCP::EndPopup();
    }

    if (workflow.appearancePresetOverwriteConfirmation() &&
        !ui::IsPopupOpen("Overwrite Appearance Preset")) {
        ui::OpenPopup("Overwrite Appearance Preset");
    }
    if (ui::BeginPopupModal("Overwrite Appearance Preset")) {
        const auto* overwrite = workflow.appearancePresetOverwriteConfirmation();
        const auto message = translatedFormat(
            "Overwrite '{}' with the current appearance?",
            overwrite ? overwrite->name : std::string{});
        ui::TextUnformatted(message.c_str());
        if (ui::Button("Overwrite")) {
            (void)workflow.confirmAppearancePresetOverwrite();
            ImGuiMCP::CloseCurrentPopup();
        }
        ImGuiMCP::SameLine();
        if (ui::Button("Cancel##OverwriteAppearancePreset")) {
            workflow.cancelAppearancePresetConfirmation();
            ImGuiMCP::CloseCurrentPopup();
        }
        ImGuiMCP::EndPopup();
    }

    if (workflow.appearancePresetDeleteConfirmation() &&
        !ui::IsPopupOpen("Delete Appearance Preset")) {
        ui::OpenPopup("Delete Appearance Preset");
    }
    if (ui::BeginPopupModal("Delete Appearance Preset")) {
        const auto message = translatedFormat(
            "Delete '{}' permanently?",
            hasSelectedAppearancePreset
                ? appearancePresets[*selectedAppearancePreset].name
                : std::string{});
        ui::TextUnformatted(message.c_str());
        if (ui::Button("Delete##ConfirmAppearancePreset")) {
            (void)workflow.confirmAppearancePresetDelete();
            ImGuiMCP::CloseCurrentPopup();
        }
        ImGuiMCP::SameLine();
        if (ui::Button("Cancel##DeleteAppearancePreset")) {
            workflow.cancelAppearancePresetConfirmation();
            ImGuiMCP::CloseCurrentPopup();
        }
        ImGuiMCP::EndPopup();
    }

    const bool showReactiveTab = session && reactiveCoordinator &&
        workflow.actorTarget() && workflow.actorTarget()->kind == ActorTargetKind::player;
    reactive::ReactiveSlotKey reactiveSlotKey{};
    reactive::ReactiveTattooBinding reactiveBinding{};
    reactive::ReactiveVisualState reactiveBaseline{};
    reactive::ReactiveTattooProfile reactiveProfile{};
    if (showReactiveTab) {
        reactiveSlotKey = reactive::ReactiveSlotKey{
            .area = session->area,
            .slot = session->slot,
        };
        reactiveBinding.texturePath = session->texturePath;
        bool hasSlotMetadata = false;
        if (const auto* areaSlots = workflow.slots();
            areaSlots && areaSlots->area == session->area) {
            for (const auto& entry : areaSlots->slots) {
                if (entry.index == session->slot &&
                    entry.occupancy == core::SlotOccupancy::slaveTats &&
                    entry.tattoo) {
                    reactiveBinding.domain = entry.tattoo->domain;
                    reactiveBinding.section = entry.tattoo->section;
                    reactiveBinding.name = entry.tattoo->name;
                    reactiveBinding.texturePath = entry.tattoo->texturePath;
                    hasSlotMetadata = true;
                    break;
                }
            }
        }
        if (!hasSlotMetadata && session->favoriteDefinition) {
            reactiveBinding.domain = session->favoriteDefinition->domain;
            reactiveBinding.section = session->favoriteDefinition->section;
            reactiveBinding.name = session->favoriteDefinition->name;
            if (reactiveBinding.texturePath.empty()) {
                reactiveBinding.texturePath = session->favoriteDefinition->texturePath;
            }
        }
        reactiveBaseline = reactive::ReactiveVisualState{
            .tint = session->edited.color,
            .alpha = session->edited.alpha,
            .glow = session->edited.glow,
            .emissiveMult = session->edited.emissiveMult,
        };
        reactiveProfile = reactive::makeDefaultReactiveProfile(reactiveBaseline);
        if (const auto existing = reactiveCoordinator->ruleForSlot(reactiveSlotKey);
            existing && reactive::bindingsMatch(existing->binding, reactiveBinding)) {
            reactiveProfile = existing->profile;
        }
    }

    EditAppearanceFrameInteraction frameInteraction{
        .appearanceChanged = false,
        .color = session ? session->edited.color : 0x000000,
        .alpha = alpha,
        .glow = session ? session->edited.glow : 0,
        .glossiness = glossiness,
        .specularStrength = specularStrength,
        .emissiveMult = emissiveMult,
    };

    const float footerHeight = ImGuiMCP::GetFrameHeightWithSpacing();
    const float tabHostHeight = std::max(0.0F, ImGuiMCP::GetContentRegionAvail().y - footerHeight);
    if (ImGuiMCP::BeginChild(
            "EditAppearanceTabHost",
            {0.0F, tabHostHeight},
            ImGuiMCP::ImGuiChildFlags_None,
            ImGuiMCP::ImGuiWindowFlags_NoScrollbar |
                ImGuiMCP::ImGuiWindowFlags_NoScrollWithMouse)) {
        if (ImGuiMCP::BeginTabBar("EditAppearanceTabs", ImGuiMCP::ImGuiTabBarFlags_None)) {
            if (ui::BeginTabItem("Appearance##EditAppearanceTab")) {
                if (ImGuiMCP::BeginChild(
                        "EditAppearanceAppearanceScroll",
                        {0.0F, 0.0F},
                        ImGuiMCP::ImGuiChildFlags_None,
                        ImGuiMCP::ImGuiWindowFlags_None)) {
                    const float appearanceAvailWidth = ImGuiMCP::GetContentRegionAvail().x;
                    constexpr float kAppearanceInputWidth = 72.0F;
                    const auto appearanceSliderWithInput =
                        [](float sliderWidth,
                            const char* sliderId,
                            const char* inputLabel,
                            float& value,
                            float minVal,
                            float maxVal,
                            const char* sliderFormat,
                            const char* inputFormat,
                            ImGuiMCP::ImGuiSliderFlags flags = 0) {
                            ImGuiMCP::SetNextItemWidth(sliderWidth);
                            const bool sliderChanged =
                                ui::SliderFloat(sliderId, &value, minVal, maxVal, sliderFormat, flags);
                            ImGuiMCP::SameLine();
                            ImGuiMCP::SetNextItemWidth(kAppearanceInputWidth);
                            const bool inputChanged =
                                ui::InputFloat(inputLabel, &value, 0.0F, 0.0F, inputFormat);
                            if (sliderChanged || inputChanged) {
                                value = std::clamp(value, minVal, maxVal);
                                return true;
                            }
                            return false;
                        };
                    const bool hasTopThumbnail = session && initialFramePresentation.thumbnail;
                    const float topThumbSize = std::clamp(appearanceAvailWidth * 0.24F, 72.0F, 112.0F);
                    bool colorChanged = false;
                    bool alphaChanged = false;
                    if (hasTopThumbnail &&
                        ImGuiMCP::BeginTable(
                            "EditAppearanceTopLayout",
                            2,
                            ImGuiMCP::ImGuiTableFlags_SizingStretchProp |
                                ImGuiMCP::ImGuiTableFlags_NoPadOuterX)) {
                        ImGuiMCP::TableSetupColumn(
                            "EditAppearanceBasicCol", ImGuiMCP::ImGuiTableColumnFlags_WidthStretch);
                        ImGuiMCP::TableSetupColumn(
                            "EditAppearanceThumbCol",
                            ImGuiMCP::ImGuiTableColumnFlags_WidthFixed,
                            topThumbSize + 6.0F);
                        ImGuiMCP::TableNextRow();
                        ImGuiMCP::TableSetColumnIndex(0);
                        ImGuiMCP::BeginDisabled(!targetActionsEnabled ||
                            !isAppearanceEditingEnabled(workflow.screen(), session));
                        ui::SeparatorText("Basic");
                        colorChanged = ui::ColorEdit3(
                            "Color", colorValues, ImGuiMCP::ImGuiColorEditFlags_NoInputs);
                        const float basicSliderWidth =
                            std::max(84.0F, ImGuiMCP::GetContentRegionAvail().x * 0.45F);
                        alphaChanged = appearanceSliderWithInput(
                            basicSliderWidth,
                            "##AppearanceAlphaSlider",
                            "Alpha",
                            alpha,
                            0.0F,
                            1.0F,
                            "%.2f",
                            "%.2f");
                        ImGuiMCP::EndDisabled();

                        ImGuiMCP::TableSetColumnIndex(1);
                        ImGuiMCP::PushStyleColor(
                            ImGuiMCP::ImGuiCol_ChildBg,
                            ImGuiMCP::ImVec4(0.08F, 0.08F, 0.08F, 1.0F));
                        if (ImGuiMCP::BeginChild(
                                "EditAppearanceImage",
                                {topThumbSize, topThumbSize},
                                ImGuiMCP::ImGuiChildFlags_Border,
                                ImGuiMCP::ImGuiWindowFlags_NoScrollbar |
                                    ImGuiMCP::ImGuiWindowFlags_NoScrollWithMouse)) {
                            const core::TattooSlot editSlot{
                                .index = session->slot,
                                .occupancy = core::SlotOccupancy::slaveTats,
                                .tattoo = core::TattooEntry{
                                    .texturePath = std::string(initialFramePresentation.thumbnail->texturePath)},
                            };
                            renderSlotImage(
                                editSlot,
                                thumbnailViews,
                                ImGuiMCP::GetContentRegionAvail(),
                                backgroundMode,
                                {
                                    colorValues[0],
                                    colorValues[1],
                                    colorValues[2],
                                    alpha,
                                });
                        }
                        ImGuiMCP::EndChild();
                        ImGuiMCP::PopStyleColor();
                        ImGuiMCP::EndTable();
                    } else {
                        ImGuiMCP::BeginDisabled(!targetActionsEnabled ||
                            !isAppearanceEditingEnabled(workflow.screen(), session));
                        ui::SeparatorText("Basic");
                        colorChanged = ui::ColorEdit3(
                            "Color", colorValues, ImGuiMCP::ImGuiColorEditFlags_NoInputs);
                        const float basicSliderWidth =
                            std::max(96.0F, appearanceAvailWidth * 0.40F);
                        alphaChanged = appearanceSliderWithInput(
                            basicSliderWidth,
                            "##AppearanceAlphaSlider",
                            "Alpha",
                            alpha,
                            0.0F,
                            1.0F,
                            "%.2f",
                            "%.2f");
                        ImGuiMCP::EndDisabled();
                    }

                    const float materialSliderWidth =
                        std::max(96.0F, appearanceAvailWidth * 0.40F);
                    ImGuiMCP::PushItemWidth(
                        std::max(120.0F, appearanceAvailWidth * 0.52F));

    ImGuiMCP::BeginDisabled(!targetActionsEnabled ||
        !isAppearanceEditingEnabled(workflow.screen(), session));
    ui::SeparatorText("Material / Emission");
    const bool glowChanged = ui::ColorEdit3(
        "Glow Color", glowValues, ImGuiMCP::ImGuiColorEditFlags_NoInputs);
    const bool emissiveChanged = appearanceSliderWithInput(
        materialSliderWidth,
        "##AppearanceEmissiveSlider",
        "Emission Strength",
        emissiveMult,
        0.0F,
        10.0F,
        "%.2f",
        "%.3f");
    const auto controlRanges = editAppearanceControlRanges();
    const bool glossinessChanged = appearanceSliderWithInput(
        materialSliderWidth,
        "##AppearanceGlossinessSlider",
        "Glossiness",
        glossiness,
        0.0F,
        controlRanges.glossinessMax,
        "%.2f",
        "%.3f",
        ImGuiMCP::ImGuiSliderFlags_Logarithmic);
    const bool specularChanged = appearanceSliderWithInput(
        materialSliderWidth,
        "##AppearanceSpecularSlider",
        "Specular Strength",
        specularStrength,
        0.0F,
        controlRanges.specularStrengthMax,
        "%.2f",
        "%.3f",
        ImGuiMCP::ImGuiSliderFlags_Logarithmic);
    frameInteraction = EditAppearanceFrameInteraction{
        .appearanceChanged = colorChanged || alphaChanged || glowChanged ||
            emissiveChanged || glossinessChanged || specularChanged,
        .color = tattooColorValue({
                .red = colorValues[0],
                .green = colorValues[1],
                .blue = colorValues[2],
            }),
        .alpha = alpha,
        .glow = tattooColorValue({
            .red = glowValues[0],
            .green = glowValues[1],
            .blue = glowValues[2],
        }),
        .glossiness = glossiness,
        .specularStrength = specularStrength,
        .emissiveMult = emissiveMult,
    };
    ImGuiMCP::EndDisabled();

    if (session) {
        const auto renderTextureSelector = [&workflow, targetActionsEnabled](
                                               const char* label,
                                               const std::vector<repository::TattooTextureOption>& options,
                                               const std::string& selectedPath,
                                               bool glow,
                                               auto select) {
            const auto presentation = materialTextureSelectorPresentation(options, selectedPath, glow);
            if (!presentation.visible) return;
            ui::TextUnformatted(tr(label));
            ImGuiMCP::SameLine();
            ImGuiMCP::BeginDisabled(!targetActionsEnabled ||
                !isAppearanceEditingEnabled(workflow.screen(), workflow.editAppearance()));
            if (ui::BeginCombo(presentation.widgetId.data(),
                    presentation.currentLabel.data())) {
                for (std::size_t index = 0; index < options.size(); ++index) {
                    const bool selected = options[index].path == selectedPath;
                    ImGuiMCP::PushID(static_cast<int>(index));
                    if (ImGuiMCP::Selectable(options[index].label.c_str(), selected)) {
                        (void)(workflow.*select)(index);
                    }
                    if (ImGuiMCP::IsItemHovered()) {
                        ui::SetTooltip("%s", options[index].path.c_str());
                    }
                    if (selected) ImGuiMCP::SetItemDefaultFocus();
                    ImGuiMCP::PopID();
                }
                ImGuiMCP::EndCombo();
            }
            ImGuiMCP::EndDisabled();
        };
        renderTextureSelector("Glow Texture", session->glowTextureOptions,
            session->edited.glowTexture, true,
            &NativeSlotWorkflowModel::selectGlowTexture);
        renderTextureSelector("Bump Texture", session->bumpOptions,
            session->edited.bump, false,
            &NativeSlotWorkflowModel::selectBumpTexture);
        const bool showGlowBadge = session->edited.glow != 0 ||
            !session->edited.glowTexture.empty() || session->edited.emissiveMult != 1.0F;
        const bool showBumpBadge = !session->edited.bump.empty();
        if (showGlowBadge) {
            ui::TextUnformatted(tr("Glow"));
        }
        if (showBumpBadge) {
            if (showGlowBadge) ImGuiMCP::SameLine();
            ui::TextUnformatted(tr("Bump"));
        }
        if (shouldShowAppearanceTextureMetadata(session->edited.glowTexture)) {
            ui::TextUnformatted(tr("Glow Texture:"));
            ImGuiMCP::SameLine();
            ImGuiMCP::TextUnformatted(appearanceTextureMetadata(*session, true).data());
        }
        if (shouldShowAppearanceTextureMetadata(session->edited.bump)) {
            ui::TextUnformatted(tr("Bump Texture:"));
            ImGuiMCP::SameLine();
            ImGuiMCP::TextUnformatted(appearanceTextureMetadata(*session, false).data());
        }
    }
                    ImGuiMCP::PopItemWidth();
                }
                ImGuiMCP::EndChild();
                ImGuiMCP::EndTabItem();
            }

            if (showReactiveTab) {
                const char* reactiveTabLabel = reactiveProfile.enabled
                    ? "Reactive (On)###EditAppearanceReactiveTab"
                    : "Reactive###EditAppearanceReactiveTab";
                if (ui::BeginTabItem(reactiveTabLabel)) {
                    if (ImGuiMCP::BeginChild(
                            "EditAppearanceReactiveScroll",
                            {0.0F, 0.0F},
                            ImGuiMCP::ImGuiChildFlags_None,
                            ImGuiMCP::ImGuiWindowFlags_None)) {
                        ImGuiMCP::PushItemWidth(
                            std::max(120.0F, ImGuiMCP::GetContentRegionAvail().x * 0.52F));
                        ui::SeparatorText("Reactive / Arousal (SLO Aroused NG)");
                        if (!reactiveCoordinator->isAvailable()) {
                            ui::TextUnformatted(tr("SLO Aroused NG not detected (optional)."));
                        } else {
                            const auto currentArousal = reactiveCoordinator->playerArousal();
                            if (!currentArousal) {
                                reactiveCoordinator->requestArousalRefresh();
                            }

                            bool reactiveChanged = false;
                            ImGuiMCP::BeginDisabled(!targetActionsEnabled ||
                                !isAppearanceEditingEnabled(workflow.screen(), session));
                            if (ui::Checkbox("React to SLO Aroused NG", &reactiveProfile.enabled)) {
                                reactiveChanged = true;
                            }
                            if (currentArousal) {
                                const float clampedArousal = std::clamp(*currentArousal, 0.0F, 100.0F);
                                const float responsePct = reactive::normalizeArousal(
                                    *currentArousal,
                                    reactiveProfile.minArousal,
                                    reactiveProfile.maxArousal) * 100.0F;
                                ui::Text("Current arousal: %.1f | Response: %.0f%%",
                                    clampedArousal, responsePct);
                            } else {
                                ui::TextUnformatted(tr("Current arousal: --"));
                            }

                            if (reactiveProfile.enabled) {
                                const float reactiveAvailWidth = ImGuiMCP::GetContentRegionAvail().x;
                                const float sliderWidth = std::max(96.0F, reactiveAvailWidth * 0.40F);
                                constexpr float kCompactInputWidth = 72.0F;
                                const auto reactiveSliderWithInput =
                                    [sliderWidth](const char* sliderId,
                                        const char* inputLabel,
                                        float& value,
                                        float minVal,
                                        float maxVal,
                                        const char* format) {
                                        ImGuiMCP::SetNextItemWidth(sliderWidth);
                                        const bool sliderChanged =
                                            ui::SliderFloat(sliderId, &value, minVal, maxVal, format);
                                        ImGuiMCP::SameLine();
                                        ImGuiMCP::SetNextItemWidth(kCompactInputWidth);
                                        const bool inputChanged =
                                            ui::InputFloat(inputLabel, &value, 0.0F, 0.0F, format);
                                        if (sliderChanged || inputChanged) {
                                            value = std::clamp(value, minVal, maxVal);
                                            return true;
                                        }
                                        return false;
                                    };

                                if (reactiveSliderWithInput(
                                        "##ReactiveMinArousalSlider",
                                        "Min Arousal",
                                        reactiveProfile.minArousal,
                                        0.0F,
                                        100.0F,
                                        "%.0f")) {
                                    if (reactiveProfile.maxArousal < reactiveProfile.minArousal) {
                                        reactiveProfile.maxArousal = reactiveProfile.minArousal;
                                    }
                                    reactiveChanged = true;
                                }
                                if (reactiveSliderWithInput(
                                        "##ReactiveMaxArousalSlider",
                                        "Max Arousal",
                                        reactiveProfile.maxArousal,
                                        0.0F,
                                        100.0F,
                                        "%.0f")) {
                                    if (reactiveProfile.minArousal > reactiveProfile.maxArousal) {
                                        reactiveProfile.minArousal = reactiveProfile.maxArousal;
                                    }
                                    reactiveChanged = true;
                                }
                                if (reactiveCoordinator->supportsArousalGain()) {
                                    ImGuiMCP::SetNextItemWidth(sliderWidth);
                                    const bool rateSliderChanged = ui::SliderFloat(
                                        "##ReactiveArousalPerHourSlider",
                                        &reactiveProfile.arousalPerHour,
                                        0.0F,
                                        50.0F,
                                        "%.1f");
                                    ImGuiMCP::SameLine();
                                    ImGuiMCP::SetNextItemWidth(kCompactInputWidth);
                                    const bool rateInputChanged = ui::InputFloat(
                                        "Arousal / hour",
                                        &reactiveProfile.arousalPerHour,
                                        0.0F,
                                        0.0F,
                                        "%.1f");
                                    if (rateSliderChanged || rateInputChanged) {
                                        reactiveProfile.arousalPerHour = std::clamp(
                                            reactiveProfile.arousalPerHour,
                                            0.0F,
                                            reactive::kMaxReactiveArousalPerHour);
                                        reactiveChanged = true;
                                    }
                                }

                                if (ui::Checkbox("Affect Color##Reactive", &reactiveProfile.affectColor)) {
                                    reactiveChanged = true;
                                }
                                if (reactiveProfile.affectColor) {
                                    const auto lowCol = tattooColorComponents(reactiveProfile.lowColor);
                                    float lowColRgb[3]{lowCol.red, lowCol.green, lowCol.blue};
                                    if (ui::ColorEdit3("Low Color##Reactive", lowColRgb,
                                            ImGuiMCP::ImGuiColorEditFlags_NoInputs)) {
                                        reactiveProfile.lowColor = tattooColorValue({
                                            .red = lowColRgb[0], .green = lowColRgb[1], .blue = lowColRgb[2]});
                                        reactiveChanged = true;
                                    }
                                    const auto highCol = tattooColorComponents(reactiveProfile.highColor);
                                    float highColRgb[3]{highCol.red, highCol.green, highCol.blue};
                                    if (ui::ColorEdit3("High Color##Reactive", highColRgb,
                                            ImGuiMCP::ImGuiColorEditFlags_NoInputs)) {
                                        reactiveProfile.highColor = tattooColorValue({
                                            .red = highColRgb[0], .green = highColRgb[1], .blue = highColRgb[2]});
                                        reactiveChanged = true;
                                    }
                                }

                                if (ui::Checkbox("Affect Alpha##Reactive", &reactiveProfile.affectAlpha)) {
                                    reactiveChanged = true;
                                }
                                if (reactiveProfile.affectAlpha) {
                                    if (reactiveSliderWithInput(
                                            "##ReactiveLowAlphaSlider",
                                            "Low Alpha##Reactive",
                                            reactiveProfile.lowAlpha,
                                            0.0F,
                                            1.0F,
                                            "%.2f")) {
                                        reactiveChanged = true;
                                    }
                                    if (reactiveSliderWithInput(
                                            "##ReactiveHighAlphaSlider",
                                            "High Alpha##Reactive",
                                            reactiveProfile.highAlpha,
                                            0.0F,
                                            1.0F,
                                            "%.2f")) {
                                        reactiveChanged = true;
                                    }
                                }

                                if (ui::Checkbox("Affect Glow##Reactive", &reactiveProfile.affectGlow)) {
                                    reactiveChanged = true;
                                }
                                if (reactiveProfile.affectGlow) {
                                    const auto lowGlow = tattooColorComponents(reactiveProfile.lowGlowColor);
                                    float lowGlowRgb[3]{lowGlow.red, lowGlow.green, lowGlow.blue};
                                    if (ui::ColorEdit3("Low Glow Color##Reactive", lowGlowRgb,
                                            ImGuiMCP::ImGuiColorEditFlags_NoInputs)) {
                                        reactiveProfile.lowGlowColor = tattooColorValue({
                                            .red = lowGlowRgb[0], .green = lowGlowRgb[1], .blue = lowGlowRgb[2]});
                                        reactiveChanged = true;
                                    }
                                    const auto highGlow = tattooColorComponents(reactiveProfile.highGlowColor);
                                    float highGlowRgb[3]{highGlow.red, highGlow.green, highGlow.blue};
                                    if (ui::ColorEdit3("High Glow Color##Reactive", highGlowRgb,
                                            ImGuiMCP::ImGuiColorEditFlags_NoInputs)) {
                                        reactiveProfile.highGlowColor = tattooColorValue({
                                            .red = highGlowRgb[0], .green = highGlowRgb[1], .blue = highGlowRgb[2]});
                                        reactiveChanged = true;
                                    }
                                    if (reactiveSliderWithInput(
                                            "##ReactiveLowEmissionSlider",
                                            "Low Emission##Reactive",
                                            reactiveProfile.lowEmissiveMult,
                                            0.0F,
                                            reactive::kMaxReactiveEmissiveMult,
                                            "%.2f")) {
                                        reactiveChanged = true;
                                    }
                                    if (reactiveSliderWithInput(
                                            "##ReactiveHighEmissionSlider",
                                            "High Emission##Reactive",
                                            reactiveProfile.highEmissiveMult,
                                            0.0F,
                                            reactive::kMaxReactiveEmissiveMult,
                                            "%.2f")) {
                                        reactiveChanged = true;
                                    }
                                }

                                if (ui::Button("Reset Reactive Defaults")) {
                                    reactiveProfile = reactive::makeDefaultReactiveProfile(reactiveBaseline);
                                    reactiveProfile.enabled = true;
                                    reactiveChanged = true;
                                }
                                ui::TextWrapped("Updates live in-game once Edit Appearance closes.");
                            }
                            ImGuiMCP::EndDisabled();

                            if (reactiveChanged) {
                                (void)reactiveCoordinator->setRule(reactive::ReactiveSlotRule{
                                    .key = reactiveSlotKey,
                                    .binding = reactiveBinding,
                                    .profile = reactive::sanitizeReactiveProfile(reactiveProfile),
                                });
                            }
                        }
                        ImGuiMCP::PopItemWidth();
                    }
                    ImGuiMCP::EndChild();
                    ImGuiMCP::EndTabItem();
                }
            }

            if (ui::BeginTabItem("Presets##EditAppearanceTab")) {
                if (ImGuiMCP::BeginChild(
                        "EditAppearancePresetsScroll",
                        {0.0F, 0.0F},
                        ImGuiMCP::ImGuiChildFlags_None,
                        ImGuiMCP::ImGuiWindowFlags_None)) {
                    ui::SeparatorText("Appearance Preset");
                    const char* selectedPresetLabel = hasSelectedAppearancePreset
                        ? appearancePresets[*selectedAppearancePreset].name.c_str()
                        : tr("Select preset");
                    ImGuiMCP::BeginDisabled(appearancePresetPending || appearancePresets.empty());
                    if (ui::BeginCombo("Preset", selectedPresetLabel)) {
                        for (std::size_t index = 0; index < appearancePresets.size(); ++index) {
                            const bool selected = selectedAppearancePreset == index;
                            if (ImGuiMCP::Selectable(appearancePresets[index].name.c_str(), selected)) {
                                workflow.selectAppearancePreset(index);
                            }
                            if (selected) {
                                ImGuiMCP::SetItemDefaultFocus();
                            }
                        }
                        ImGuiMCP::EndCombo();
                    }
                    ImGuiMCP::EndDisabled();

                    ImGuiMCP::BeginDisabled(
                        appearancePresetPending || !hasSelectedAppearancePreset || !targetActionsEnabled);
                    if (ui::Button("Load")) {
                        (void)workflow.loadAppearancePreset(
                            appearancePresets[*selectedAppearancePreset]);
                    }
                    ImGuiMCP::EndDisabled();

                    ImGuiMCP::SameLine();
                    ImGuiMCP::BeginDisabled(appearancePresetPending || !targetActionsEnabled || !session);
                    if (ui::Button("Save Preset")) {
                        presetName.clear();
                        pendingSavePresetPopup = true;
                    }
                    ImGuiMCP::EndDisabled();
                    ImGuiMCP::SameLine();
                    ImGuiMCP::BeginDisabled(
                        appearancePresetPending || !hasSelectedAppearancePreset || !targetActionsEnabled);
                    if (ui::Button("Manage")) {
                        renamedPresetName = appearancePresets[*selectedAppearancePreset].name;
                        pendingManagePresetPopup = true;
                    }
                    ImGuiMCP::EndDisabled();

                    const auto statusMessage = appearancePresetStatusMessage(presetState);
                    if (!statusMessage.empty()) {
                        ui::TextUnformatted(tr(statusMessage.data()));
                    }
                    if (appearancePresetError) {
                        const auto message = translatedFormat(
                            "Appearance Presets: {}", appearancePresetError->message);
                        ui::TextUnformatted(message.c_str());
                        if (workflow.appearancePresetRetryAvailable()) {
                            ImGuiMCP::SameLine();
                            if (ui::Button("Retry##AppearancePreset")) {
                                (void)workflow.retryAppearancePreset();
                            }
                        }
                    }
                }
                ImGuiMCP::EndChild();
                ImGuiMCP::EndTabItem();
            }

            ImGuiMCP::EndTabBar();
        }
    }
    ImGuiMCP::EndChild();

    const auto teardown = [] {
        ImGuiMCP::End();
        ImGuiMCP::PopStyleVar();
    };
    orchestrateEditAppearanceFrame(
        workflow,
        frameInteraction,
        teardown,
        [&](const AppearanceThumbnailPresentation&) {
            ImGuiMCP::SetCursorPosY(calculatePinnedFooterY(
                ImGuiMCP::GetCursorPosY(),
                ImGuiMCP::GetContentRegionAvail().y,
                footerHeight));
            const auto* style = ImGuiMCP::GetStyle();
            const float cancelButtonWidth = ui::CalcTextSize("Cancel").x +
                (style ? style->FramePadding.x * 2.0F : 16.0F);
            const float closeButtonWidth = ui::CalcTextSize("Close").x +
                (style ? style->FramePadding.x * 2.0F : 16.0F);
            const auto actions = livePreviewPresentation(
                workflow.screen(), workflow.editAppearance());
            EditAppearanceIntent intent = EditAppearanceIntent::none;
            if (ImGuiMCP::BeginTable(
                    "EditAppearanceFooter",
                    3,
                    ImGuiMCP::ImGuiTableFlags_SizingStretchProp |
                        ImGuiMCP::ImGuiTableFlags_NoPadOuterX)) {
                ImGuiMCP::TableSetupColumn(
                    "EditAppearancePrimary", ImGuiMCP::ImGuiTableColumnFlags_WidthStretch);
                ImGuiMCP::TableSetupColumn(
                    "EditAppearanceCancel",
                    ImGuiMCP::ImGuiTableColumnFlags_WidthFixed,
                    cancelButtonWidth);
                ImGuiMCP::TableSetupColumn(
                    "EditAppearanceClose",
                    ImGuiMCP::ImGuiTableColumnFlags_WidthFixed,
                    closeButtonWidth);
                ImGuiMCP::TableNextRow();
                ImGuiMCP::TableSetColumnIndex(0);
                ImGuiMCP::BeginDisabled(!targetActionsEnabled || !actions.save.enabled);
                if (ui::Button("Save") && intent == EditAppearanceIntent::none) {
                    intent = EditAppearanceIntent::save;
                }
                ImGuiMCP::EndDisabled();
                if (actions.retry.visible) {
                    ImGuiMCP::SameLine();
                    ImGuiMCP::BeginDisabled(!targetActionsEnabled || !actions.retry.enabled);
                    if (ui::Button(actions.retryLabel.data()) && intent == EditAppearanceIntent::none) {
                        intent = EditAppearanceIntent::retry;
                    }
                    ImGuiMCP::EndDisabled();
                }
                ImGuiMCP::TableSetColumnIndex(1);
                ImGuiMCP::BeginDisabled(!actions.cancel.enabled);
                if (ui::Button("Cancel") && intent == EditAppearanceIntent::none) {
                    intent = EditAppearanceIntent::cancel;
                }
                ImGuiMCP::EndDisabled();
                ImGuiMCP::TableSetColumnIndex(2);
                ImGuiMCP::BeginDisabled(!actions.close.enabled);
                if (ui::Button("Close") && intent == EditAppearanceIntent::none) {
                    intent = EditAppearanceIntent::close;
                }
                ImGuiMCP::EndDisabled();
                ImGuiMCP::EndTable();
            }

            ImGuiMCP::End();
            ImGuiMCP::PopStyleVar();
            // All actor-scoped rendering ends before an intent can reset the session.
            (void)applyEditAppearanceIntent(workflow, intent);
            (void)dispatchMenuCloseRequest(workflow, close);
        });
}

}  // namespace

std::string_view launcherModVersionLabel() noexcept {
    return "SlaveTats UI v" SLAVETATSUI_VERSION " (" SLAVETATSUI_GIT_REVISION ")";
}

namespace {

struct KeyTileColors {
    ImGuiMCP::ImVec4 button;
    ImGuiMCP::ImVec4 hovered;
    ImGuiMCP::ImVec4 active;
    ImGuiMCP::ImVec4 text;
    bool highlightBorder{false};
};

KeyTileColors resolveKeyTileColors(const KeyTilePresentation& tile) noexcept {
    switch (tile.role) {
    case KeyTileVisualRole::ActiveCurrent:
        return KeyTileColors{
            .button = {0.16F, 0.36F, 0.68F, 1.0F},
            .hovered = {0.22F, 0.46F, 0.80F, 1.0F},
            .active = {0.12F, 0.28F, 0.56F, 1.0F},
            .text = {0.95F, 0.98F, 1.0F, 1.0F},
            .highlightBorder = true,
        };
    case KeyTileVisualRole::Free:
        return KeyTileColors{
            .button = {0.16F, 0.45F, 0.24F, 1.0F},
            .hovered = {0.22F, 0.58F, 0.32F, 1.0F},
            .active = {0.12F, 0.35F, 0.18F, 1.0F},
            .text = {0.92F, 1.0F, 0.94F, 1.0F},
        };
    case KeyTileVisualRole::Caution:
        return KeyTileColors{
            .button = {0.55F, 0.46F, 0.12F, tile.dimmed ? 0.35F : 1.0F},
            .hovered = {0.68F, 0.58F, 0.18F, 1.0F},
            .active = {0.45F, 0.38F, 0.10F, 1.0F},
            .text = {1.0F, 0.96F, 0.82F, tile.dimmed ? 0.45F : 1.0F},
        };
    case KeyTileVisualRole::ModUsed:
        return KeyTileColors{
            .button = {0.62F, 0.34F, 0.12F, tile.dimmed ? 0.35F : 1.0F},
            .hovered = {0.76F, 0.42F, 0.16F, 1.0F},
            .active = {0.50F, 0.28F, 0.10F, 1.0F},
            .text = {1.0F, 0.94F, 0.88F, tile.dimmed ? 0.45F : 1.0F},
        };
    case KeyTileVisualRole::VanillaOrConflict:
        return KeyTileColors{
            .button = {0.60F, 0.16F, 0.16F, tile.dimmed ? 0.35F : 1.0F},
            .hovered = {0.74F, 0.22F, 0.22F, 1.0F},
            .active = {0.48F, 0.12F, 0.12F, 1.0F},
            .text = {1.0F, 0.90F, 0.90F, tile.dimmed ? 0.45F : 1.0F},
        };
    case KeyTileVisualRole::DisabledSystem:
    default:
        return KeyTileColors{
            .button = {0.22F, 0.23F, 0.25F, 0.55F},
            .hovered = {0.22F, 0.23F, 0.25F, 0.55F},
            .active = {0.22F, 0.23F, 0.25F, 0.55F},
            .text = {0.62F, 0.64F, 0.68F, 0.70F},
        };
    }
}

ImGuiMCP::ImVec4 resolveBannerColor(HotkeyBannerTone tone) noexcept {
    switch (tone) {
    case HotkeyBannerTone::Free:
        return {0.42F, 0.90F, 0.52F, 1.0F};
    case HotkeyBannerTone::Warning:
        return {0.96F, 0.84F, 0.32F, 1.0F};
    case HotkeyBannerTone::OrangeUsed:
        return {1.0F, 0.64F, 0.28F, 1.0F};
    case HotkeyBannerTone::Critical:
    case HotkeyBannerTone::Failed:
        return {1.0F, 0.40F, 0.40F, 1.0F};
    case HotkeyBannerTone::Scanning:
        return {0.58F, 0.82F, 1.0F, 1.0F};
    case HotkeyBannerTone::Unbound:
    default:
        return {0.75F, 0.78F, 0.82F, 1.0F};
    }
}

const keybind::KeyStatusSummary* findKeyStatusSummary(
    const integrations::HotkeyConflictSnapshot& snapshot,
    std::uint32_t dxScanCode) noexcept {
    for (const auto& item : snapshot.keyboardMap) {
        if (item.dxScanCode == dxScanCode) {
            return &item;
        }
    }
    return nullptr;
}

void renderConflictGuardModal(
    LauncherHotkeyController& controller,
    const LauncherHotkeyController::CommitKeyFn& commitKey) {
    if (controller.conflictGuardOpen() && !ui::IsPopupOpen("Hotkey Conflict Detected")) {
        ui::OpenPopup("Hotkey Conflict Detected");
    }
    if (!ui::IsPopupOpen("Hotkey Conflict Detected")) {
        return;
    }

    const auto* viewport = ImGuiMCP::GetMainViewport();
    const auto modalLayout = viewport
        ? calculateConfirmationModalLayout(
              {viewport->Pos.x, viewport->Pos.y},
              {viewport->Size.x, viewport->Size.y})
        : calculateConfirmationModalLayout({0.0F, 0.0F}, {1920.0F, 1080.0F});
    if (viewport) {
        ImGuiMCP::SetNextWindowPos(
            {modalLayout.center.x, modalLayout.center.y},
            ImGuiMCP::ImGuiCond_Appearing,
            {0.5F, 0.5F});
    }
    ImGuiMCP::SetNextWindowSizeConstraints(
        {std::max(modalLayout.minWidth, 460.0F), 0.0F},
        {std::max(modalLayout.maxWidth, 640.0F), modalLayout.maxHeight});

    if (ui::BeginPopupModal("Hotkey Conflict Detected", nullptr,
            ImGuiMCP::ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiMCP::ImGuiWindowFlags_NoSavedSettings)) {
        const auto candidateName = formatKeyDisplayName(controller.pendingCandidateKey());
        const auto& eval = controller.pendingEvaluation();
        const auto keyCode = controller.pendingCandidateKey().value_or(0);
        const auto keyHeader = std::format("{} (0x{:02X})", candidateName, keyCode);
        const auto headerLine = translatedFormat("Selected key: {}", keyHeader);
        ui::TextUnformatted(headerLine.c_str());

        if (keybind::isReservedSystemKey(keyCode)) {
            ImGuiMCP::TextColored(
                resolveBannerColor(HotkeyBannerTone::Critical), "%s",
                tr("Warning: This key is a reserved Skyrim or system control key."));
        } else {
            ImGuiMCP::TextColored(
                resolveBannerColor(HotkeyBannerTone::OrangeUsed), "%s",
                tr("This key already overlaps one or more detected bindings:"));
        }

        ImGuiMCP::Spacing();
        constexpr std::size_t kMaxGuardRows = 6;
        if (!eval.conflicts.empty()) {
            const std::size_t shown = std::min(eval.conflicts.size(), kMaxGuardRows);
            for (std::size_t i = 0; i < shown; ++i) {
                const auto line = std::string("- ") + formatConflictSummaryLine(eval.conflicts[i]);
                ui::TextUnformatted(line.c_str());
            }
            if (eval.conflicts.size() > shown) {
                ui::Text("... and %zu more", eval.conflicts.size() - shown);
            }
        }
        ImGuiMCP::Spacing();
        ImGuiMCP::Separator();
        ImGuiMCP::Spacing();

        if (ui::Button("Pick a Free Key")) {
            controller.choosePickFreeKeyFromGuard();
            ImGuiMCP::CloseCurrentPopup();
        }
        ImGuiMCP::SameLine();
        if (ui::Button("Use Anyway")) {
            (void)controller.confirmUseAnyway(commitKey);
            ImGuiMCP::CloseCurrentPopup();
        }
        ImGuiMCP::SameLine();
        if (ui::Button("Cancel")) {
            controller.cancelConflictGuard();
            ImGuiMCP::CloseCurrentPopup();
        }
        ImGuiMCP::EndPopup();
    }
}

void renderVisualKeyboardModal(
    LauncherHotkeyController& controller,
    const integrations::HotkeyConflictSnapshot& snapshot,
    std::optional<std::uint32_t> currentHotkey,
    const LauncherHotkeyController::EvaluateKeyFn& evaluateKey,
    const LauncherHotkeyController::CommitKeyFn& commitKey) {
    if (controller.visualKeyboardOpen() && !ui::IsPopupOpen("Select Hotkey")) {
        ui::OpenPopup("Select Hotkey");
    }
    if (!ui::IsPopupOpen("Select Hotkey")) {
        return;
    }

    const auto* viewport = ImGuiMCP::GetMainViewport();
    const float vpW = viewport ? viewport->Size.x : 1920.0F;
    const float vpH = viewport ? viewport->Size.y : 1080.0F;
    const float modalW = std::clamp(vpW * 0.72F, 680.0F, 980.0F);
    const float modalH = std::clamp(vpH * 0.62F, 430.0F, 620.0F);
    if (viewport) {
        ImGuiMCP::SetNextWindowPos(
            {viewport->Pos.x + vpW * 0.5F, viewport->Pos.y + vpH * 0.5F},
            ImGuiMCP::ImGuiCond_Appearing,
            {0.5F, 0.5F});
    }
    ImGuiMCP::SetNextWindowSize({modalW, modalH}, ImGuiMCP::ImGuiCond_Appearing);

    if (ui::BeginPopupModal("Select Hotkey", nullptr,
            ImGuiMCP::ImGuiWindowFlags_NoSavedSettings |
            ImGuiMCP::ImGuiWindowFlags_NoCollapse)) {
        bool highlightFreeOnly = controller.highlightFreeOnly();
        if (ui::Checkbox("Highlight Free Only", &highlightFreeOnly)) {
            controller.setHighlightFreeOnly(highlightFreeOnly);
        }
        ImGuiMCP::SameLine(0.0F, 20.0F);
        ImGuiMCP::TextColored({0.42F, 0.90F, 0.52F, 1.0F}, "%s", tr("Free"));
        ImGuiMCP::SameLine();
        ImGuiMCP::TextColored({0.96F, 0.84F, 0.32F, 1.0F}, "%s", tr("Caution"));
        ImGuiMCP::SameLine();
        ImGuiMCP::TextColored({1.0F, 0.64F, 0.28F, 1.0F}, "%s", tr("Mod Used"));
        ImGuiMCP::SameLine();
        ImGuiMCP::TextColored({1.0F, 0.40F, 0.40F, 1.0F}, "%s", tr("Vanilla / Conflict"));
        ImGuiMCP::SameLine();
        ImGuiMCP::TextColored({0.45F, 0.72F, 1.0F, 1.0F}, "%s", tr("Current"));

        if (!snapshot.recommendedFreeKeys.empty()) {
            ImGuiMCP::Spacing();
            ui::TextUnformatted(tr("Recommended free keys:"));
            const std::size_t maxChips = std::min<std::size_t>(snapshot.recommendedFreeKeys.size(), 8);
            for (std::size_t i = 0; i < maxChips; ++i) {
                ImGuiMCP::SameLine();
                const auto scanCode = snapshot.recommendedFreeKeys[i];
                const auto chipLabel = formatKeyDisplayName(scanCode) + "##RecChip_" + std::to_string(scanCode);
                ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_Button, {0.16F, 0.45F, 0.24F, 1.0F});
                ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_ButtonHovered, {0.22F, 0.58F, 0.32F, 1.0F});
                if (ImGuiMCP::Button(chipLabel.c_str())) {
                    (void)controller.selectCandidateKey(scanCode, evaluateKey, commitKey);
                }
                ImGuiMCP::PopStyleColor(2);
            }
        }

        ImGuiMCP::Spacing();
        ImGuiMCP::Separator();
        ImGuiMCP::Spacing();

        const float availWidth = std::max(ImGuiMCP::GetContentRegionAvail().x, 480.0F);
        const float unitPx = std::clamp(availWidth / 23.0F, 22.0F, 42.0F);
        const float keyHeight = std::clamp(unitPx * 0.92F, 24.0F, 38.0F);
        const float rowStep = keyHeight + 4.0F;
        const auto gridOrigin = ImGuiMCP::GetCursorPos();

        for (const auto& layout : keybind::keyboardLayoutRows()) {
            const auto* summary = findKeyStatusSummary(snapshot, layout.dxScanCode);
            const auto tile = classifyKeyboardTile(
                layout.dxScanCode, summary, currentHotkey, controller.highlightFreeOnly());
            const auto colors = resolveKeyTileColors(tile);

            ImGuiMCP::SetCursorPos({
                gridOrigin.x + layout.col * unitPx,
                gridOrigin.y + static_cast<float>(layout.row) * rowStep,
            });

            ImGuiMCP::BeginDisabled(!tile.interactive);
            ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_Button, colors.button);
            ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_ButtonHovered, colors.hovered);
            ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_ButtonActive, colors.active);
            ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_Text, colors.text);
            int styleVarCount = 0;
            int extraColorCount = 0;
            if (colors.highlightBorder) {
                ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_Border, {0.55F, 0.85F, 1.0F, 1.0F});
                ImGuiMCP::PushStyleVar(ImGuiMCP::ImGuiStyleVar_FrameBorderSize, 2.0F);
                extraColorCount = 1;
                styleVarCount = 1;
            }

            const std::string btnId =
                std::string(layout.label) + "##KB_" + std::to_string(layout.dxScanCode);
            const float btnWidth = std::max(layout.widthUnits * unitPx - 3.0F, 16.0F);
            if (ImGuiMCP::Button(btnId.c_str(), {btnWidth, keyHeight})) {
                (void)controller.selectCandidateKey(layout.dxScanCode, evaluateKey, commitKey);
            }
            if (ImGuiMCP::BeginItemTooltip()) {
                const auto name = formatKeyDisplayName(layout.dxScanCode);
                const auto title = std::format("{} (0x{:02X})", name, layout.dxScanCode);
                ui::TextUnformatted(title.c_str());
                ui::TextUnformatted(tr(tile.statusKey.c_str()));
                if (summary && !summary->bindings.empty()) {
                    ImGuiMCP::Separator();
                    const std::size_t maxTipBindings = std::min<std::size_t>(summary->bindings.size(), 5);
                    for (std::size_t i = 0; i < maxTipBindings; ++i) {
                        const auto& b = summary->bindings[i];
                        const auto line = b.actionName.empty()
                            ? b.modName
                            : (b.modName + " - " + b.actionName);
                        ui::TextUnformatted(line.c_str());
                    }
                    if (summary->bindings.size() > maxTipBindings) {
                        ui::Text("... and %zu more", summary->bindings.size() - maxTipBindings);
                    }
                }
                ImGuiMCP::EndTooltip();
            }

            if (styleVarCount > 0) {
                ImGuiMCP::PopStyleVar(styleVarCount);
            }
            ImGuiMCP::PopStyleColor(4 + extraColorCount);
            ImGuiMCP::EndDisabled();
        }

        ImGuiMCP::SetCursorPos({gridOrigin.x, gridOrigin.y + 6.0F * rowStep + 8.0F});
        ImGuiMCP::Dummy({1.0F, 2.0F});
        ImGuiMCP::Separator();
        ImGuiMCP::Spacing();
        if (ui::Button("Close")) {
            controller.closeVisualKeyboard();
            ImGuiMCP::CloseCurrentPopup();
        }

        if (controller.conflictGuardOpen()) {
            renderConflictGuardModal(controller, commitKey);
        }
        if (!controller.visualKeyboardOpen()) {
            ImGuiMCP::CloseCurrentPopup();
        }
        ImGuiMCP::EndPopup();
    } else {
        controller.closeVisualKeyboard();
    }
}

}  // namespace

bool OfficialMenuFrameworkAdapter::renderLauncher(
    runtime::HotkeyBinding& hotkey, runtime::MenuSideSetting& menuSide,
    runtime::ThumbnailCacheSetting& cacheSetting,
    NativeThumbnailRuntime& thumbnails, NativeCatalogBrowserModel& catalog,
    const std::function<bool()>& clearSavedCameraViews, runtime::LanguageSetting* language,
    runtime::TattoosPerRowSetting* tattoosPerRow,
    runtime::ThumbnailTierSetting* thumbnailTier,
    runtime::LivePreviewSetting* livePreview,
    NativeSlotWorkflowRuntime* slotRuntime,
    NativeAssetAuditRuntime* assetAudit,
    integrations::KeybindConflictBridge* keybindBridge,
    HotkeyCaptureSession* hotkeyCaptureSession,
    const LauncherIntegrationStatus* integrationsStatus) {
    static LauncherHotkeyController hotkeyController;
    if (keybindBridge) {
        keybindBridge->ensureStarted(hotkey.key());
    }

    auto evaluateCandidate = [keybindBridge](std::uint32_t dxScanCode) {
        if (keybindBridge) {
            return keybindBridge->evaluateKey(dxScanCode);
        }
        integrations::KeyEvaluation eval{};
        eval.dxScanCode = dxScanCode;
        return eval;
    };
    auto commitHotkey = [&hotkey, keybindBridge](std::optional<std::uint32_t> nextKey) {
        if (!hotkey.select(nextKey)) {
            return false;
        }
        if (keybindBridge) {
            keybindBridge->notifyHotkeyChanged(nextKey);
        }
        return true;
    };

    if (hotkeyCaptureSession && hotkeyController.capturingKey()) {
        if (const auto captured = hotkeyCaptureSession->consumePendingScanCode()) {
            (void)hotkeyController.handleCapturedKey(
                *captured, evaluateCandidate, commitHotkey, hotkeyCaptureSession);
        }
    }

    const integrations::HotkeyConflictSnapshot conflictSnapshot = keybindBridge
        ? keybindBridge->snapshot()
        : integrations::HotkeyConflictSnapshot{
              .currentHotkey = hotkey.key(),
          };
    const auto hotkeyBanner = buildHotkeyStatusBanner(conflictSnapshot);

    if (language) {
        localization::selectLanguage(language->language());
    }
    ui::TextUnformatted(tr("Open SlaveTatsUI when you are ready to browse tattoos."));
    ImGuiMCP::SameLine();
    ImGuiMCP::TextDisabled("%s", launcherModVersionLabel().data());
    ImGuiMCP::Spacing();

    // Keep Build Thumbnail Cache aligned with the size the browser will ask for.
    // Recompute when viewport / per-row / tier changes, or until a non-empty catalog
    // count is observed (async catalog load can briefly report zero).
    thumbnails.pumpDiskCacheBuild();
    auto buildStatus = thumbnails.diskCacheBuildStatus();
    auto clearState = thumbnails.diskCacheClearState();
    auto limitState = thumbnails.diskCacheLimitState();
    const bool cacheOpsBusy = buildStatus.active ||
        clearState == ThumbnailCacheClearState::pending ||
        limitState == ThumbnailCacheClearState::pending;

    static std::size_t cachedTextureCount = 0;
    static std::size_t lastAppliedTextureCount = static_cast<std::size_t>(-1);
    static bool textureCountKnown = false;
    auto refreshTextureCount = [&] {
        cachedTextureCount = catalog.totalTextureCount();
        textureCountKnown = true;
        return cachedTextureCount;
    };
    if (const auto* viewport = ImGuiMCP::GetMainViewport()) {
        const auto panel = calculateFoundationLayout(
            {viewport->Pos.x, viewport->Pos.y},
            {viewport->Size.x, viewport->Size.y},
            menuSide.side());
        const auto perRow = tattoosPerRow
            ? tattoosPerRow->count()
            : runtime::TattoosPerRowSetting::defaultCount;
        const auto manual = thumbnailTier ? thumbnailTier->manualTier() : std::nullopt;
        static float lastPanelWidth = -1.0F;
        static float lastPanelHeight = -1.0F;
        static std::uint32_t lastPerRow = 0;
        static std::optional<std::uint32_t> lastManual;
        const bool structuralChanged = lastPanelWidth != panel.size.width ||
            lastPanelHeight != panel.size.height || lastPerRow != perRow ||
            lastManual != manual;
        const bool awaitingCatalog = !textureCountKnown || cachedTextureCount == 0;
        if (!cacheOpsBusy && (structuralChanged || awaitingCatalog)) {
            lastPanelWidth = panel.size.width;
            lastPanelHeight = panel.size.height;
            lastPerRow = perRow;
            lastManual = manual;
            const auto textureCount = refreshTextureCount();
            if (structuralChanged || textureCount != lastAppliedTextureCount) {
                lastAppliedTextureCount = textureCount;
                (void)resolveAndApplyThumbnailTier(
                    thumbnails, &cacheSetting, thumbnailTier, tattoosPerRow, textureCount,
                    panel.size.width, panel.size.height);
                limitState = thumbnails.diskCacheLimitState();
            }
        }
    }

    if (ImGuiMCP::BeginTabBar("SlaveTatsLauncherTabs")) {
        if (ui::BeginTabItem("General & Hotkey")) {
            if (language) {
                static bool languageSaveFailed = false;
                const char* selectedLanguageName = language->language().c_str();
                for (const auto& option : localization::catalog().languages())
                    if (option.code == language->language()) selectedLanguageName = option.name.c_str();
                if (ui::BeginCombo("Language", selectedLanguageName)) {
                    for (const auto& candidate : localization::catalog().languages()) {
                        const bool selected = language->language() == candidate.code;
                        ImGuiMCP::PushID(candidate.code.c_str());
                        if (ImGuiMCP::Selectable(candidate.name.c_str(), selected))
                            languageSaveFailed = !language->select(candidate.code);
                        if (selected) ImGuiMCP::SetItemDefaultFocus();
                        ImGuiMCP::PopID();
                    }
                    ImGuiMCP::EndCombo();
                }
                if (languageSaveFailed) ui::TextUnformatted(tr("Could not save the language setting."));
                ui::TextWrapped("Enable Chinese, Korean and Japanese glyphs and choose a compatible font in SKSE Menu Framework settings.");
                ImGuiMCP::Spacing();
            }

            ui::SeparatorText("Hotkey");
            const auto currentKeyName = formatKeyDisplayName(hotkey.key());
            const auto currentKeyText = hotkey.key()
                ? std::format("{} (0x{:02X})", currentKeyName, *hotkey.key())
                : std::string(tr("None"));
            const auto hotkeySummaryLine = translatedFormat("Current Hotkey: {}", currentKeyText);
            ui::TextUnformatted(hotkeySummaryLine.c_str());

            if (hotkeyController.capturingKey()) {
                ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_Button, {0.20F, 0.48F, 0.85F, 1.0F});
                ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_ButtonHovered, {0.26F, 0.56F, 0.94F, 1.0F});
                if (ui::Button("Press any key... (Esc: Cancel, Del: Clear)")) {
                    hotkeyController.cancelCapture(hotkeyCaptureSession);
                }
                ImGuiMCP::PopStyleColor(2);
            } else {
                if (ui::Button("Bind Key")) {
                    hotkeyController.startCapture(hotkeyCaptureSession);
                }
            }
            ImGuiMCP::SameLine();
            if (ui::Button("Browse Free Keys...")) {
                hotkeyController.cancelCapture(hotkeyCaptureSession);
                hotkeyController.openVisualKeyboard(false);
            }
            ImGuiMCP::SameLine();
            ImGuiMCP::BeginDisabled(!hotkey.key().has_value());
            if (ui::Button("Clear")) {
                (void)hotkeyController.clearHotkey(commitHotkey, hotkeyCaptureSession);
            }
            ImGuiMCP::EndDisabled();

            if (hotkeyController.saveFailed()) {
                ui::TextUnformatted(tr("Could not save the hotkey setting."));
            }

            if (keybindBridge) {
                ImGuiMCP::Spacing();
                ImGuiMCP::TextDisabled("[%s]", tr(hotkeyBanner.backendKey.c_str()));
                ImGuiMCP::TextColored(
                    resolveBannerColor(hotkeyBanner.tone), "%s",
                    tr(hotkeyBanner.headlineKey.c_str()));
                if (!hotkeyBanner.primaryTarget.empty()) {
                    const auto targetLine = translatedFormat(
                        "Overlap: {}", hotkeyBanner.primaryTarget);
                    ui::TextUnformatted(targetLine.c_str());
                } else if (hotkeyBanner.tone == HotkeyBannerTone::Free) {
                    const auto scanSummary = translatedFormat(
                        "Scanned bindings: {}", hotkeyBanner.totalBindings);
                    ImGuiMCP::TextDisabled("%s", scanSummary.c_str());
                } else if (hotkeyBanner.tone == HotkeyBannerTone::Failed &&
                    !hotkeyBanner.errorDetail.empty()) {
                    ui::TextUnformatted(hotkeyBanner.errorDetail.c_str());
                }

                ImGuiMCP::BeginDisabled(!hotkeyBanner.canRescan);
                if (ui::Button("Rescan")) {
                    keybindBridge->requestRescanAsync(hotkey.key());
                }
                ImGuiMCP::EndDisabled();

                if (!conflictSnapshot.currentHotkeyEvaluation.conflicts.empty()) {
                    constexpr std::size_t kMaxInlineConflicts = 3;
                    const std::size_t shown = std::min(
                        conflictSnapshot.currentHotkeyEvaluation.conflicts.size(),
                        kMaxInlineConflicts);
                    for (std::size_t i = 0; i < shown; ++i) {
                        const auto line = std::string("  - ") +
                            formatConflictSummaryLine(
                                conflictSnapshot.currentHotkeyEvaluation.conflicts[i]);
                        ui::TextUnformatted(line.c_str());
                    }
                }
            }
            ImGuiMCP::EndTabItem();
        }

        if (ui::BeginTabItem("Display & Camera")) {
            static bool menuSideSaveFailed = false;
            const auto selectedSide = menuSide.side();
            if (ui::BeginCombo(
                    "Browser position", selectedSide == runtime::MenuSide::left ? tr("Left") : tr("Right"))) {
                for (const auto side : {runtime::MenuSide::left, runtime::MenuSide::right}) {
                    const char* label = side == runtime::MenuSide::left ? "Left" : "Right";
                    const bool selected = side == selectedSide;
                    if (ui::Selectable(label, selected)) {
                        menuSideSaveFailed = !menuSide.select(side);
                    }
                    if (selected) ImGuiMCP::SetItemDefaultFocus();
                }
                ImGuiMCP::EndCombo();
            }
            if (menuSideSaveFailed) {
                ui::TextUnformatted(tr("Could not save the browser position."));
            }
            if (livePreview) {
                static bool livePreviewSaveFailed = false;
                bool enabled = livePreview->enabled();
                if (ui::Checkbox("Live Preview", &enabled)) {
                    livePreviewSaveFailed = !livePreview->select(enabled);
                    if (!livePreviewSaveFailed && slotRuntime) {
                        slotRuntime->setCatalogPreviewEnabled(enabled);
                        if (!enabled &&
                            (slotRuntime->catalogPreviewActive() ||
                                slotRuntime->catalogPreviewStarting())) {
                            (void)slotRuntime->closeCatalogPreview(false);
                        }
                    }
                }
                if (slotRuntime) slotRuntime->setCatalogPreviewEnabled(livePreview->enabled());
                if (livePreviewSaveFailed) {
                    ui::TextUnformatted(tr("Could not save the live preview setting."));
                }
            }
            ImGuiMCP::Spacing();
            ui::SeparatorText("Camera");
            {
                static bool rememberViewSaveFailed = false;
                bool rememberView = menuSide.rememberCameraView();
                if (ui::Checkbox("Remember last camera view", &rememberView)) {
                    rememberViewSaveFailed = !menuSide.setRememberCameraView(rememberView);
                }
                if (rememberViewSaveFailed) {
                    ui::TextUnformatted(tr("Could not save the camera view memory setting."));
                }
            }
            if (clearSavedCameraViews) {
                static std::optional<bool> savedCameraViewsCleared;
                if (ui::Button("Reset saved Player views"))
                    savedCameraViewsCleared = clearSavedCameraViews();
                if (savedCameraViewsCleared.has_value()) {
                    ui::TextUnformatted(tr(*savedCameraViewsCleared
                        ? "Saved Player views cleared. Initial framing applies next opening."
                        : "Unable to clear saved Player views."));
                }
            }
            ImGuiMCP::Spacing();
            if (ui::CollapsingHeader("Advanced Initial Framing")) {
                static bool cameraOffsetSaveFailed = false;
                for (const auto side : {runtime::MenuSide::left, runtime::MenuSide::right}) {
                    float offset = menuSide.initialCameraOffset(side);
                    const char* label = side == runtime::MenuSide::left
                        ? "Opening frame X offset (Left)"
                        : "Opening frame X offset (Right)";
                    if (ui::SliderFloat(label, &offset, -0.15F, 0.15F, "%.2f")) {
                        cameraOffsetSaveFailed = !menuSide.setInitialCameraOffset(side, offset);
                    }
                }
                if (cameraOffsetSaveFailed) {
                    ui::TextUnformatted(tr("Could not save the initial camera position."));
                }
                static bool cameraPanSaveFailed = false;
                for (const auto side : {runtime::MenuSide::left, runtime::MenuSide::right}) {
                    auto pan = menuSide.initialCameraPan(side);
                    const char* xLabel = side == runtime::MenuSide::left
                        ? "Initial Pan X (Left)" : "Initial Pan X (Right)";
                    const char* yLabel = side == runtime::MenuSide::left
                        ? "Initial Pan Y (Left)" : "Initial Pan Y (Right)";
                    bool changed = ui::InputFloat(xLabel, &pan.x, 0.0F, 0.0F, "%.1f");
                    changed = ui::InputFloat(yLabel, &pan.y, 0.0F, 0.0F, "%.1f") || changed;
                    if (changed) cameraPanSaveFailed = !menuSide.setInitialCameraPan(side, pan);
                }
                if (cameraPanSaveFailed) {
                    ui::TextUnformatted(tr("Could not save the initial camera Pan."));
                }
            }
            ImGuiMCP::EndTabItem();
        }

        if (ui::BeginTabItem("Thumbnails & Cache")) {
            if (tattoosPerRow) {
                static bool tattoosPerRowSaveFailed = false;
                int count = static_cast<int>(tattoosPerRow->count());
                ImGuiMCP::BeginDisabled(cacheOpsBusy);
                if (ui::SliderInt(
                        "Tattoos per row",
                        &count,
                        static_cast<int>(runtime::TattoosPerRowSetting::minimumCount),
                        static_cast<int>(runtime::TattoosPerRowSetting::maximumCount))) {
                    tattoosPerRowSaveFailed =
                        !tattoosPerRow->select(static_cast<std::uint32_t>(count));
                }
                ImGuiMCP::EndDisabled();
                if (tattoosPerRowSaveFailed) {
                    ui::TextUnformatted(tr("Could not save the tattoos per row setting."));
                }
            }
            if (thumbnailTier) {
                static bool thumbnailTierSaveFailed = false;
                static std::string selectedTierLabel;
                if (thumbnailTier->automatic()) selectedTierLabel = tr("Automatic");
                else selectedTierLabel = std::to_string(*thumbnailTier->manualTier());
                ImGuiMCP::BeginDisabled(cacheOpsBusy);
                if (ui::BeginCombo("Thumbnail size", selectedTierLabel.c_str())) {
                    const bool automaticSelected = thumbnailTier->automatic();
                    if (ui::Selectable("Automatic", automaticSelected)) {
                        thumbnailTierSaveFailed = !thumbnailTier->selectAutomatic();
                    }
                    if (automaticSelected) ImGuiMCP::SetItemDefaultFocus();
                    for (const auto tier : runtime::ThumbnailTierPolicy::tiers) {
                        const auto label = std::to_string(tier);
                        const bool selected = thumbnailTier->manualTier() == tier;
                        if (ImGuiMCP::Selectable(label.c_str(), selected)) {
                            thumbnailTierSaveFailed = !thumbnailTier->selectManual(tier);
                        }
                        if (selected) ImGuiMCP::SetItemDefaultFocus();
                    }
                    ImGuiMCP::EndCombo();
                }
                ImGuiMCP::EndDisabled();
                if (thumbnailTierSaveFailed) {
                    ui::TextUnformatted(tr("Could not save the thumbnail size setting."));
                }
            }
            ImGuiMCP::Spacing();
            ui::TextWrapped(
                "Thumbnail size follows the game resolution and tattoos per row. Choose Automatic, or pick a size from 64 to 512 in 64-pixel steps. Disk cache limit is automatic up to 1024 MiB, or set manually up to 4096 MiB. Use Build Thumbnail Cache to rebuild; Cancel stops an in-progress build so you can change size; Clear Thumbnail Cache resets files.");
            ImGuiMCP::Spacing();
            const auto appliedLimit = thumbnails.diskCacheLimitMiB();
            static bool cacheLimitSaveFailed = false;
            static std::string cacheLimitLabel;
            if (cacheSetting.automatic()) {
                cacheLimitLabel = std::string(tr("Automatic")) + " (" +
                    std::to_string(appliedLimit) + " MiB)";
            } else {
                cacheLimitLabel = std::to_string(cacheSetting.limitMiB()) + " MiB";
            }
            auto applyManualDiskLimit = [&](std::uint32_t limit) {
                if (!cacheSetting.select(limit)) {
                    cacheLimitSaveFailed = true;
                    return;
                }
                cacheLimitSaveFailed = false;
                (void)thumbnails.requestDiskCacheLimit(limit, {});
            };
            auto applyAutomaticDiskLimit = [&] {
                if (!cacheSetting.selectAutomatic()) {
                    cacheLimitSaveFailed = true;
                    return;
                }
                cacheLimitSaveFailed = false;
                if (const auto* viewport = ImGuiMCP::GetMainViewport()) {
                    const auto panel = calculateFoundationLayout(
                        {viewport->Pos.x, viewport->Pos.y},
                        {viewport->Size.x, viewport->Size.y},
                        menuSide.side());
                    const auto textureCount = refreshTextureCount();
                    (void)resolveAndApplyThumbnailTier(
                        thumbnails, &cacheSetting, thumbnailTier, tattoosPerRow, textureCount,
                        panel.size.width, panel.size.height);
                }
            };
            ImGuiMCP::BeginDisabled(cacheOpsBusy);
            if (ui::BeginCombo("Thumbnail disk cache limit", cacheLimitLabel.c_str())) {
                const bool automaticSelected = cacheSetting.automatic();
                if (ui::Selectable("Automatic", automaticSelected)) {
                    applyAutomaticDiskLimit();
                }
                if (automaticSelected) ImGuiMCP::SetItemDefaultFocus();
                for (const auto limit : runtime::ThumbnailCacheSetting::limitsMiB) {
                    const auto label = std::to_string(limit) + " MiB";
                    const bool selected = cacheSetting.manualLimitMiB() == limit;
                    if (ImGuiMCP::Selectable(label.c_str(), selected)) {
                        applyManualDiskLimit(limit);
                    }
                    if (selected) ImGuiMCP::SetItemDefaultFocus();
                }
                for (std::uint32_t limit = 1024U + 128U;
                     limit <= runtime::ThumbnailCacheSetting::maximumManualLimitMiB;
                     limit += 128U) {
                    const auto label = std::to_string(limit) + " MiB";
                    const bool selected = cacheSetting.manualLimitMiB() == limit;
                    if (ImGuiMCP::Selectable(label.c_str(), selected)) {
                        applyManualDiskLimit(limit);
                    }
                    if (selected) ImGuiMCP::SetItemDefaultFocus();
                }
                ImGuiMCP::EndCombo();
            }
            ImGuiMCP::EndDisabled();
            if (cacheLimitSaveFailed) {
                ui::TextUnformatted(tr("Could not save the disk cache limit."));
            }
            if (limitState == ThumbnailCacheClearState::pending)
                ui::TextUnformatted(tr("Applying thumbnail disk cache limit..."));
            else if (limitState == ThumbnailCacheClearState::failed)
                ui::TextUnformatted(tr("Could not apply or save the disk cache limit."));
            static bool cacheBuildUnavailable = false;
            if (!cacheOpsBusy && ui::Button("Build Thumbnail Cache")) {
                auto paths = catalog.diskCacheBuildPaths();
                cachedTextureCount = paths.size();
                textureCountKnown = true;
                cacheBuildUnavailable = paths.empty();
                if (!cacheBuildUnavailable) {
                    thumbnails.startDiskCacheBuild(std::move(paths));
                    buildStatus = thumbnails.diskCacheBuildStatus();
                }
            }
            if (buildStatus.active) {
                ui::Text("Building Thumbnail Cache: %zu / %zu", buildStatus.completed,
                    buildStatus.total);
                ui::TextUnformatted(tr("Please keep this menu open until the build is complete."));
                if (ui::Button("Cancel Thumbnail Cache Build")) {
                    thumbnails.cancelDiskCacheBuild();
                    buildStatus = thumbnails.diskCacheBuildStatus();
                }
            } else if (buildStatus.cancelled) {
                ui::Text("Thumbnail Cache build cancelled: %zu / %zu",
                    buildStatus.completed, buildStatus.total);
                ui::TextUnformatted(tr("Size and cache controls are unlocked. Build again after changing settings."));
            } else if (buildStatus.total > 0) {
                if (buildStatus.failed == 0)
                    ui::TextUnformatted(tr("Thumbnail Cache ready. You can open the Tattoo Browser."));
                else
                    ui::Text("Thumbnail Cache build complete: %zu / %zu (%zu failed)",
                        buildStatus.completed, buildStatus.total, buildStatus.failed);
            }
            if (cacheBuildUnavailable)
                ui::TextUnformatted(tr("No tattoo textures found. Thumbnail Cache was not built."));
            ui::Text("Thumbnail Cache: %.1f / %u MiB used",
                static_cast<double>(thumbnails.diskCacheBytes()) / (1024.0 * 1024.0),
                thumbnails.diskCacheLimitMiB());
            const bool opsBusyAfterBuild = buildStatus.active ||
                clearState == ThumbnailCacheClearState::pending ||
                limitState == ThumbnailCacheClearState::pending;
            if (!opsBusyAfterBuild && ui::Button("Clear Thumbnail Cache"))
                ui::OpenPopup("Clear Thumbnail Cache?");
            if (ui::IsPopupOpen("Clear Thumbnail Cache?")) {
                const auto* modalViewport = ImGuiMCP::GetMainViewport();
                const auto modalLayout = modalViewport
                    ? calculateConfirmationModalLayout(
                          {modalViewport->Pos.x, modalViewport->Pos.y},
                          {modalViewport->Size.x, modalViewport->Size.y})
                    : calculateConfirmationModalLayout({0.0F, 0.0F}, {1920.0F, 1080.0F});
                if (modalViewport) {
                    ImGuiMCP::SetNextWindowPos(
                        {modalLayout.center.x, modalLayout.center.y},
                        ImGuiMCP::ImGuiCond_Appearing,
                        {0.5F, 0.5F});
                }
                ImGuiMCP::SetNextWindowSizeConstraints(
                    {modalLayout.minWidth, 0.0F},
                    {modalLayout.maxWidth, modalLayout.maxHeight});
                if (ui::BeginPopupModal("Clear Thumbnail Cache?", nullptr,
                        ImGuiMCP::ImGuiWindowFlags_AlwaysAutoResize |
                        ImGuiMCP::ImGuiWindowFlags_NoSavedSettings)) {
                    ImGuiMCP::PushTextWrapPos(modalLayout.wrapWidth);
                    ui::TextUnformatted(tr(
                        "Remove all cached thumbnail files from disk and clear in-memory thumbnails? Source tattoos are not deleted."));
                    ImGuiMCP::PopTextWrapPos();
                    ImGuiMCP::Spacing();
                    if (ui::Button("Clear Cache")) {
                        if (!thumbnails.requestDiskCacheClear())
                            clearState = ThumbnailCacheClearState::failed;
                        else
                            clearState = thumbnails.diskCacheClearState();
                        ImGuiMCP::CloseCurrentPopup();
                    }
                    ImGuiMCP::SameLine();
                    if (ui::Button("Keep Cache")) ImGuiMCP::CloseCurrentPopup();
                    ImGuiMCP::EndPopup();
                }
            }
            if (clearState == ThumbnailCacheClearState::pending)
                ui::TextUnformatted(tr("Clearing thumbnail cache..."));
            else if (clearState == ThumbnailCacheClearState::failed)
                ui::TextUnformatted(tr("Could not clear the thumbnail cache."));
            else if (clearState == ThumbnailCacheClearState::succeeded)
                ui::TextUnformatted(tr("Thumbnail cache cleared."));
            ImGuiMCP::EndTabItem();
        }

        if (ui::BeginTabItem("Tools & Status")) {
            if (integrationsStatus) {
                ui::SeparatorText("Integrations Status");
                const auto renderIntegrationRow =
                    [](const char* labelKey, bool active, const char* activeKey, const char* inactiveKey) {
                        ui::Text("%s:", tr(labelKey));
                        ImGuiMCP::SameLine();
                        if (active) {
                            ImGuiMCP::TextColored({0.42F, 0.90F, 0.52F, 1.0F}, "%s", tr(activeKey));
                        } else {
                            ImGuiMCP::TextDisabled("%s", tr(inactiveKey));
                        }
                    };
                renderIntegrationRow(
                    "SKEE / RaceMenu Override",
                    integrationsStatus->skeeOverrideReady,
                    "Detected",
                    "Not detected");
                renderIntegrationRow(
                    "SmoothCam",
                    integrationsStatus->smoothCamReady,
                    "Detected",
                    "Not detected");
                renderIntegrationRow(
                    "SLO Aroused NG",
                    integrationsStatus->sloArousedReady,
                    "Detected",
                    "Not detected");
                renderIntegrationRow(
                    "KeybindInspector",
                    integrationsStatus->keybindInspectorLinked,
                    "Tier 2: KeybindInspector Live",
                    "Tier 1: Embedded Passive");
                ImGuiMCP::Spacing();
            }

            if (assetAudit) {
                ui::SeparatorText("Tattoo Pack Verification");
        if (ui::Button("Verify Tattoo Packs (JSON & DDS)")) {
            catalog.refresh();
            const auto currentAudit = assetAudit->snapshot();
            if (currentAudit.state != NativeAssetAuditState::running && !currentAudit.report) {
                (void)assetAudit->start(catalog.snapshot());
            }
            ui::OpenPopup("Verify Tattoo Packs");
        }
        if (ui::IsPopupOpen("Verify Tattoo Packs")) {
            static std::string auditFilter;
            const auto* modalViewport = ImGuiMCP::GetMainViewport();
            const auto modalLayout = modalViewport
                ? calculateAssetAuditModalLayout(
                      {modalViewport->Pos.x, modalViewport->Pos.y},
                      {modalViewport->Size.x, modalViewport->Size.y})
                : calculateAssetAuditModalLayout({0.0F, 0.0F}, {1920.0F, 1080.0F});
            if (modalViewport) {
                ImGuiMCP::SetNextWindowPos(
                    {modalLayout.center.x, modalLayout.center.y},
                    ImGuiMCP::ImGuiCond_Appearing,
                    {0.5F, 0.5F});
            }
            ImGuiMCP::SetNextWindowSize(
                {modalLayout.size.width, modalLayout.size.height},
                ImGuiMCP::ImGuiCond_Appearing);
            if (ui::BeginPopupModal("Verify Tattoo Packs", nullptr,
                    ImGuiMCP::ImGuiWindowFlags_NoSavedSettings |
                    ImGuiMCP::ImGuiWindowFlags_NoCollapse)) {
                const auto audit = assetAudit->snapshot();
                constexpr std::size_t kMaxDisplayedRows = 500;

                if (audit.state == NativeAssetAuditState::running) {
                    ui::TextUnformatted(tr("Scanning SlaveTats folder and checking JSON references..."));
                    ImGuiMCP::Spacing();
                    if (ui::Button("Cancel")) {
                        assetAudit->cancel();
                    }
                    ImGuiMCP::SameLine();
                    if (ui::Button("Close")) {
                        ImGuiMCP::CloseCurrentPopup();
                    }
                } else {
                    if (audit.state == NativeAssetAuditState::cancelled) {
                        ui::TextUnformatted(tr("Tattoo pack verification was cancelled."));
                    } else if (audit.state == NativeAssetAuditState::failed) {
                        ui::TextUnformatted(tr("Tattoo pack verification failed."));
                        if (!audit.errorMessage.empty()) {
                            ui::TextUnformatted(audit.errorMessage.c_str());
                        }
                    }

                    if (audit.report) {
                        const auto& rep = *audit.report;
                        ui::Text(
                            "JSON sources: %zu | Entries: %zu | Unique .dds referenced: %zu (Loose: %zu, BSA: %zu, Missing: %zu)",
                            rep.jsonSourceCount, rep.totalEntries, rep.uniqueReferencedDds,
                            rep.matchedLooseCount, rep.matchedBsaCount, rep.missingUniqueCount);
                        ui::Text(
                            "Loose .dds in SlaveTats folder: %zu (Referenced: %zu, Unreferenced: %zu) | %.0f ms",
                            rep.totalLooseDdsOnDisk, rep.referencedLooseDdsCount,
                            rep.orphanLooseDdsCount, rep.durationMs);
                        if (rep.looseRootMissing) {
                            ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_Text, {1.0F, 0.45F, 0.45F, 1.0F});
                            ui::TextUnformatted(tr("Loose SlaveTats texture folder was not found on disk."));
                            ImGuiMCP::PopStyleColor();
                        } else if (!rep.hasProblems() && audit.state == NativeAssetAuditState::completed) {
                            ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_Text, {0.45F, 0.95F, 0.55F, 1.0F});
                            ui::TextUnformatted(tr("All checked JSON references and loose .dds files look healthy."));
                            ImGuiMCP::PopStyleColor();
                        }

                        ImGuiMCP::Separator();
                        inputTextString("Search##AssetAudit", auditFilter);
                        if (!auditFilter.empty()) {
                            ImGuiMCP::SameLine();
                            if (ui::Button("Clear##AssetAuditFilter")) {
                                auditFilter.clear();
                            }
                        }

                        if (ImGuiMCP::BeginTabBar("AssetAuditTabs")) {
                            const auto missingTab = std::format("{} ({})###AssetAuditMissing",
                                tr("Missing .dds"), rep.missingTextures.size());
                            if (ImGuiMCP::BeginTabItem(missingTab.c_str())) {
                                if (ImGuiMCP::BeginChild("AssetAuditMissingList",
                                        {0.0F, modalLayout.listHeight},
                                        ImGuiMCP::ImGuiChildFlags_Border)) {
                                    std::size_t shown = 0;
                                    std::size_t matched = 0;
                                    for (const auto& item : rep.missingTextures) {
                                        if (!assetAuditMatchesFilter(auditFilter,
                                                item.sourceId, item.tattooName, item.normalizedPath)) {
                                            continue;
                                        }
                                        ++matched;
                                        if (shown >= kMaxDisplayedRows) continue;
                                        ++shown;
                                        const auto header = std::format("[{}] {} ({}) [{}]",
                                            item.sourceId, item.tattooName, item.area, item.field);
                                        ui::TextUnformatted(header.c_str());
                                        ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_Text, {1.0F, 0.55F, 0.55F, 1.0F});
                                        const auto pathLine = std::string("  ") + item.normalizedPath;
                                        ui::TextUnformatted(pathLine.c_str());
                                        ImGuiMCP::PopStyleColor();
                                        for (const auto& hint : item.suggestedPaths) {
                                            ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_Text, {1.0F, 0.90F, 0.45F, 1.0F});
                                            ui::Text("Hint: found on disk -> %s", hint.c_str());
                                            ImGuiMCP::PopStyleColor();
                                        }
                                        ImGuiMCP::Separator();
                                    }
                                    if (matched == 0) {
                                        ui::TextUnformatted(tr("No missing .dds references found."));
                                    } else if (matched > shown) {
                                        ui::Text("... and %zu more (see SlaveTatsUI-AssetAudit.txt)",
                                            matched - shown);
                                    }
                                }
                                ImGuiMCP::EndChild();
                                ImGuiMCP::EndTabItem();
                            }

                            const auto invalidTab = std::format("{} ({})###AssetAuditInvalid",
                                tr("Invalid Paths"), rep.invalidPaths.size());
                            if (ImGuiMCP::BeginTabItem(invalidTab.c_str())) {
                                if (ImGuiMCP::BeginChild("AssetAuditInvalidList",
                                        {0.0F, modalLayout.listHeight},
                                        ImGuiMCP::ImGuiChildFlags_Border)) {
                                    std::size_t shown = 0;
                                    std::size_t matched = 0;
                                    for (const auto& item : rep.invalidPaths) {
                                        if (!assetAuditMatchesFilter(auditFilter,
                                                item.sourceId, item.tattooName, item.rawPath)) {
                                            continue;
                                        }
                                        ++matched;
                                        if (shown >= kMaxDisplayedRows) continue;
                                        ++shown;
                                        const auto line = std::format("[{}] {} ({}) [{}] -> '{}'",
                                            item.sourceId, item.tattooName, item.area, item.field, item.rawPath);
                                        ui::TextUnformatted(line.c_str());
                                    }
                                    if (matched == 0) {
                                        ui::TextUnformatted(tr("No invalid texture paths found."));
                                    } else if (matched > shown) {
                                        ui::Text("... and %zu more (see SlaveTatsUI-AssetAudit.txt)",
                                            matched - shown);
                                    }
                                }
                                ImGuiMCP::EndChild();
                                ImGuiMCP::EndTabItem();
                            }

                            const auto jsonTab = std::format("{} ({})###AssetAuditJson",
                                tr("JSON Issues"), rep.jsonIssues.size());
                            if (ImGuiMCP::BeginTabItem(jsonTab.c_str())) {
                                if (ImGuiMCP::BeginChild("AssetAuditJsonList",
                                        {0.0F, modalLayout.listHeight},
                                        ImGuiMCP::ImGuiChildFlags_Border)) {
                                    std::size_t shown = 0;
                                    std::size_t matched = 0;
                                    for (const auto& issue : rep.jsonIssues) {
                                        if (!assetAuditMatchesFilter(auditFilter,
                                                issue.sourceId, issue.message)) {
                                            continue;
                                        }
                                        ++matched;
                                        if (shown >= kMaxDisplayedRows) continue;
                                        ++shown;
                                        const auto line = issue.entryIndex
                                            ? std::format("[{}] #{} : {}", issue.sourceId, *issue.entryIndex, issue.message)
                                            : std::format("[{}] : {}", issue.sourceId, issue.message);
                                        ui::TextUnformatted(line.c_str());
                                    }
                                    if (matched == 0) {
                                        ui::TextUnformatted(tr("No JSON parse issues found."));
                                    } else if (matched > shown) {
                                        ui::Text("... and %zu more (see SlaveTatsUI-AssetAudit.txt)",
                                            matched - shown);
                                    }
                                }
                                ImGuiMCP::EndChild();
                                ImGuiMCP::EndTabItem();
                            }

                            const auto orphanTab = std::format("{} ({})###AssetAuditOrphan",
                                tr("Unreferenced .dds"), rep.orphanLooseFiles.size());
                            if (ImGuiMCP::BeginTabItem(orphanTab.c_str())) {
                                ui::TextUnformatted(tr(
                                    "Only loose .dds files under Data/textures/actors/character/SlaveTats/ are listed."));
                                if (ImGuiMCP::BeginChild("AssetAuditOrphanList",
                                        {0.0F, std::max(100.0F, modalLayout.listHeight - 24.0F)},
                                        ImGuiMCP::ImGuiChildFlags_Border)) {
                                    std::size_t shown = 0;
                                    std::size_t matched = 0;
                                    for (const auto& path : rep.orphanLooseFiles) {
                                        if (!assetAuditMatchesFilter(auditFilter, path)) {
                                            continue;
                                        }
                                        ++matched;
                                        if (shown >= kMaxDisplayedRows) continue;
                                        ++shown;
                                        ui::TextUnformatted(path.c_str());
                                    }
                                    if (matched == 0) {
                                        ui::TextUnformatted(tr("No unreferenced loose .dds files found."));
                                    } else if (matched > shown) {
                                        ui::Text("... and %zu more (see SlaveTatsUI-AssetAudit.txt)",
                                            matched - shown);
                                    }
                                }
                                ImGuiMCP::EndChild();
                                ImGuiMCP::EndTabItem();
                            }
                            ImGuiMCP::EndTabBar();
                        }
                    }

                    ImGuiMCP::Spacing();
                    if (audit.state == NativeAssetAuditState::completed) {
                        if (audit.reportSaved) {
                            ui::TextUnformatted(tr("Report saved: SlaveTatsUI-AssetAudit.txt"));
                        } else {
                            ui::TextUnformatted(tr("Could not save verification report file."));
                        }
                    }
                    if (ui::Button("Re-scan")) {
                        catalog.refresh();
                        (void)assetAudit->start(catalog.snapshot());
                    }
                    ImGuiMCP::SameLine();
                    if (ui::Button("Close")) {
                        ImGuiMCP::CloseCurrentPopup();
                    }
                }
                ImGuiMCP::EndPopup();
            }
        }
    }
            ImGuiMCP::EndTabItem();
        }
        ImGuiMCP::EndTabBar();
    }

    if (hotkeyController.visualKeyboardOpen()) {
        renderVisualKeyboardModal(
            hotkeyController, conflictSnapshot, hotkey.key(), evaluateCandidate, commitHotkey);
    } else if (hotkeyController.conflictGuardOpen()) {
        renderConflictGuardModal(hotkeyController, commitHotkey);
    }

    ImGuiMCP::Spacing();
    ImGuiMCP::Separator();
    ImGuiMCP::Spacing();
    return !buildStatus.active && clearState != ThumbnailCacheClearState::pending &&
        limitState != ThumbnailCacheClearState::pending && ui::Button("Open Tattoo Browser");
}

void OfficialMenuFrameworkAdapter::renderFoundation(
    NativeSlotWorkflowModel& workflow,
    NativeSlotWorkflowRuntime& slotRuntime,
    NativeCatalogBrowserModel& model,
    NativeThumbnailRuntime& thumbnails,
    runtime::MenuSide side,
    const std::function<void(std::uint32_t, BrowserCameraPointerInput)>& cameraIntent,
    const std::function<void()>& close,
    runtime::MenuSideSetting* panSettings,
    const std::function<std::optional<BrowserCameraPan>()>& currentPan,
    runtime::ThumbnailBackgroundSetting* backgroundSetting,
    runtime::TattoosPerRowSetting* tattoosPerRow,
    runtime::ThumbnailTierSetting* thumbnailTier,
    runtime::ThumbnailCacheSetting* cacheSetting,
    reactive::ReactiveTattooCoordinator* reactiveCoordinator) {
    g_renderMenuSide = side;
    static ThumbnailBackgroundMode sessionBackgroundMode = ThumbnailBackgroundMode::black;
    auto backgroundMode = backgroundSetting
        ? (backgroundSetting->white() ? ThumbnailBackgroundMode::white : ThumbnailBackgroundMode::black)
        : sessionBackgroundMode;
    static bool backgroundSaveFailed = false;
    slotRuntime.pump();
    if (dispatchMenuCloseRequest(workflow, close)) {
        return;
    }
    const auto dispatchCameraIntent = [&] {
        if (!cameraIntent) return;
        const auto* io = ImGuiMCP::GetIO();
        const auto* viewport = ImGuiMCP::GetMainViewport();
        const auto* target = workflow.actorTarget();
        const auto cameraTarget = browserCameraTargetFormId(target);
        BrowserCameraPointerInput input;
        if (io && viewport) {
            static BrowserCameraGestureState gesture;
            const auto frame = calculateBrowserCameraControlFrame(
                {viewport->Pos.x, viewport->Pos.y},
                {viewport->Size.x, viewport->Size.y}, side);
            const bool insideFrame = cameraTarget != 0 && browserCameraFrameContains(
                frame, {io->MousePos.x, io->MousePos.y});
            const bool hoveredWindow = ImGuiMCP::IsWindowHovered(ImGuiMCP::ImGuiHoveredFlags_AnyWindow);
            const bool activeItem = ImGuiMCP::IsAnyItemActive();
            const bool overUi =
                !insideFrame || hoveredWindow || activeItem;
            if (cameraTarget != 0 && frame.size.width > 0.0F && frame.size.height > 0.0F) {
                auto* drawList = ImGuiMCP::GetBackgroundDrawList();
                const ImGuiMCP::ImVec2 minimum{frame.position.x, frame.position.y};
                const ImGuiMCP::ImVec2 maximum{
                    frame.position.x + frame.size.width, frame.position.y + frame.size.height};
                ImGuiMCP::ImDrawListManager::AddRect(drawList, minimum, maximum,
                    overUi ? 0x70FFFFFF : 0xCCFFFFFF, 4.0F, 0, 1.5F);
                const char* hint = io->KeyAlt
                    ? "Alt+Drag: Pan | Alt+A/D: Orbit | Alt+W/S: Up/Down"
                    : "Drag: Rotate | Alt+Drag: Pan | Wheel: Zoom";
                if (ui::CalcTextSize(hint).x * 0.65F + 16.0F <= frame.size.width) {
                    ImGuiMCP::ImDrawListManager::AddText(drawList,
                        ImGuiMCP::GetFont(), ImGuiMCP::GetFontSize() * 0.65F,
                        {minimum.x + 8.0F, minimum.y + 8.0F}, 0xB0FFFFFF, tr(hint));
                }
            }
            const bool down = ImGuiMCP::IsMouseDown(0);
            const bool dragging = ImGuiMCP::IsMouseDragging(0);
            input = browserCameraPointerInput(
                gesture, overUi || io->WantTextInput, down, dragging,
                io->MouseDelta.x, io->MouseDelta.y, io->MouseWheel, io->KeyAlt,
                static_cast<float>(ImGuiMCP::IsKeyDown(ImGuiMCP::ImGuiKey_D)) -
                    static_cast<float>(ImGuiMCP::IsKeyDown(ImGuiMCP::ImGuiKey_A)),
                static_cast<float>(ImGuiMCP::IsKeyDown(ImGuiMCP::ImGuiKey_W)) -
                    static_cast<float>(ImGuiMCP::IsKeyDown(ImGuiMCP::ImGuiKey_S)),
                io->DeltaTime);
            input.frameCenterX = viewport->Size.x > 0
                ? (frame.position.x + frame.size.width / 2 - viewport->Pos.x) / viewport->Size.x
                : 0.5F;
            if (cameraTarget != 0 && frame.size.width >= 300.0F && frame.size.height >= 100.0F) {
                ImGuiMCP::SetNextWindowPos(
                    {frame.position.x + 8, frame.position.y + frame.size.height - 8},
                    ImGuiMCP::ImGuiCond_Always, {0, 1});
                ImGuiMCP::SetNextWindowBgAlpha(0.6F);
                const auto flags = ImGuiMCP::ImGuiWindowFlags_NoTitleBar |
                    ImGuiMCP::ImGuiWindowFlags_AlwaysAutoResize | ImGuiMCP::ImGuiWindowFlags_NoMove |
                    ImGuiMCP::ImGuiWindowFlags_NoSavedSettings;
                if (ui::Begin("##SlaveTatsCameraTools", nullptr, flags)) {
                    ImGuiMCP::SetWindowFontScale(0.7F);
                    static BrowserCameraFocus activeFocus = BrowserCameraFocus::wholeBody;
                    struct FocusZoneOption {
                        const char* label;
                        BrowserCameraFocus zone;
                    };
                    constexpr std::array<FocusZoneOption, 7> kFocusZones{{
                        {"All", BrowserCameraFocus::wholeBody},
                        {"Face", BrowserCameraFocus::face},
                        {"Chest", BrowserCameraFocus::chest},
                        {"Belly", BrowserCameraFocus::belly},
                        {"Hip", BrowserCameraFocus::hip},
                        {"Hands", BrowserCameraFocus::hands},
                        {"Feet", BrowserCameraFocus::feet},
                    }};
                    for (std::size_t i = 0; i < kFocusZones.size(); ++i) {
                        if (i > 0) ImGuiMCP::SameLine(0.0F, 4.0F);
                        const auto& option = kFocusZones[i];
                        const bool selected = activeFocus == option.zone;
                        if (selected) {
                            ImGuiMCP::PushStyleColor(
                                ImGuiMCP::ImGuiCol_Button, {0.20F, 0.48F, 0.85F, 1.0F});
                            ImGuiMCP::PushStyleColor(
                                ImGuiMCP::ImGuiCol_ButtonHovered, {0.26F, 0.56F, 0.94F, 1.0F});
                        }
                        if (ui::Button(option.label)) {
                            activeFocus = option.zone;
                            input = {.focus = option.zone, .frameCenterX = input.frameCenterX};
                        }
                        if (selected) {
                            ImGuiMCP::PopStyleColor(2);
                        }
                    }
                    if (ui::Button("Flip 180")) {
                        input = {.flip180 = true, .frameCenterX = input.frameCenterX};
                    }
                    ImGuiMCP::SameLine(0.0F, 4.0F);
                    if (ui::Button("Center")) {
                        input = {.focus = activeFocus, .frameCenterX = input.frameCenterX};
                    }
                    ImGuiMCP::SameLine(0.0F, 4.0F);
                    if (ui::Button("Reset View")) {
                        input = {.reset = true, .frameCenterX = input.frameCenterX};
                        activeFocus = BrowserCameraFocus::wholeBody;
                    }
                    if (panSettings && currentPan) {
                        static bool panSaveFailed = false;
                        const auto pan = currentPan();
                        const auto initial = panSettings->initialCameraPan(side);
                        if (pan) {
                            ui::Text("Current Pan X %.1f  Y %.1f", pan->x, pan->y);
                            ui::Text("Initial Pan X %.1f  Y %.1f", initial.x, initial.y);
                            if (ui::Button("Use current Pan as initial")) {
                                panSaveFailed = !panSettings->setInitialCameraPan(
                                    side, {pan->x, pan->y});
                            }
                            if (ImGuiMCP::IsItemHovered()) {
                                ui::SetTooltip("Applies when this side has no remembered session view.");
                            }
                            if (panSaveFailed) {
                                ui::TextUnformatted(tr("Could not save initial Pan."));
                            }
                        }
                    }
                }
                ImGuiMCP::End();
            }
        }
        cameraIntent(cameraTarget, input);
    };
    if (workflow.tattooLoadoutScreen() != TattooLoadoutScreen::none) {
        renderLoadoutScreen(workflow, close);
        dispatchCameraIntent();
        return;
    }
    if (workflow.screen() == SlotWorkflowScreen::currentSlots) {
        renderCurrentSlots(workflow, thumbnails, backgroundMode, close);
        dispatchCameraIntent();
        return;
    }
    if (workflow.screen() == SlotWorkflowScreen::slotActions ||
        workflow.screen() == SlotWorkflowScreen::removeConfirmation ||
        workflow.screen() == SlotWorkflowScreen::removing) {
        renderSlotActions(workflow, thumbnails, backgroundMode, close);
        dispatchCameraIntent();
        return;
    }
    if (workflow.screen() == SlotWorkflowScreen::editAppearance ||
        workflow.screen() == SlotWorkflowScreen::savingAppearance) {
        renderEditAppearance(
            workflow, model, thumbnails, backgroundMode, close, reactiveCoordinator);
        dispatchCameraIntent();
        return;
    }
    if (workflow.screen() == SlotWorkflowScreen::preview ||
        workflow.screen() == SlotWorkflowScreen::applying) {
        renderPreview(workflow, model, thumbnails, backgroundMode, close);
        dispatchCameraIntent();
        return;
    }

    const auto* viewport = ImGuiMCP::GetMainViewport();
    if (!viewport) {
        return;
    }
    const auto layout = calculateFoundationLayout(
        {viewport->Pos.x, viewport->Pos.y},
        {viewport->Size.x, viewport->Size.y}, g_renderMenuSide);
    ImGuiMCP::SetNextWindowPos(
        {layout.position.x, layout.position.y}, ImGuiMCP::ImGuiCond_Appearing, {0.0F, 0.0F});
    ImGuiMCP::SetNextWindowSize(
        {layout.size.width, layout.size.height}, ImGuiMCP::ImGuiCond_Appearing);
    bool open = true;
    ImGuiMCP::PushStyleVar(ImGuiMCP::ImGuiStyleVar_WindowBorderSize, 0.0F);
    ui::Begin(
        "Tattoo Browser##SlaveTatsUI",
        &open,
        ImGuiMCP::ImGuiWindowFlags_NoCollapse |
            ImGuiMCP::ImGuiWindowFlags_NoScrollbar |
            ImGuiMCP::ImGuiWindowFlags_NoScrollWithMouse);

    // Recompute tier/limit when the browser appears — not every frame.
    // Never clear or rebuild the disk cache here; Build and scroll preload own that.
    if (ImGuiMCP::IsWindowAppearing()) {
        const auto textureCount = model.totalTextureCount();
        (void)resolveAndApplyThumbnailTier(
            thumbnails, cacheSetting, thumbnailTier, tattoosPerRow, textureCount,
            layout.size.width, layout.size.height);
    }
    thumbnails.pumpDiskCacheBuild();

    // The actor is fixed for this Browse session. Target selection belongs on Current Slots.
    const bool targetActionsEnabled = actorTargetActionsEnabled(
        workflow.isActorTargetResolutionInFlight(), workflow.actorTarget());
    model.refresh();
    const auto targetArea = slotAreaLabel(workflow.selectedArea());
    if (model.filter().area != targetArea) {
        model.setArea(std::string(targetArea));
    }
    const auto targetLabel = formatSlotTargetLabel(
        workflow.actorTarget(), workflow.selectedArea(), workflow.targetSlot().value_or(-1));
    ui::Text("Target: %s", targetLabel.c_str());

    if (ui::Button("Filters")) {
        const auto filterButtonMin = ImGuiMCP::GetItemRectMin();
        const auto filterButtonMax = ImGuiMCP::GetItemRectMax();
        ImGuiMCP::SetNextWindowPos({filterButtonMin.x, filterButtonMax.y + 4.0F});
        ui::OpenPopup("CatalogFilters");
    }
    ImGuiMCP::SameLine();
    if (ui::Button(backgroundMode == ThumbnailBackgroundMode::black
                ? "Thumbnail BG: Black"
                : "Thumbnail BG: White")) {
        const auto nextMode = toggledThumbnailBackgroundMode(backgroundMode);
        backgroundSaveFailed = backgroundSetting &&
            !backgroundSetting->select(nextMode == ThumbnailBackgroundMode::white);
        if (!backgroundSaveFailed) {
            backgroundMode = nextMode;
            if (!backgroundSetting) sessionBackgroundMode = nextMode;
        }
    }
    ImGuiMCP::SameLine();
    ui::Text("%zu tattoos", model.scrollPage().matchedEntries);

    if (backgroundSaveFailed)
        ui::TextUnformatted(tr("Could not save the thumbnail background."));

    constexpr std::size_t searchCapacity = 256;
    std::array<char, searchCapacity> searchBuffer{};
    const auto& filter = model.filter();
    const std::size_t searchLength = std::min(filter.search.size(), searchBuffer.size() - 1);
    std::copy_n(filter.search.data(), searchLength, searchBuffer.data());
    const auto snapshot = model.snapshot();
    if (ui::BeginPopup("CatalogFilters")) {
    std::vector<CatalogBrowserSourceOption> sourceOptions;
    std::vector<std::string> domainOptions;
    std::vector<const char*> domainLabels;
    std::vector<const char*> sectionLabels{tr("All sections")};
    int domainIndex = 0;
    int sourceIndex = 0;
    int sectionIndex = 0;
    // Keep widget label pointers valid if a filter mutates the model in this frame.
    const auto contextualFacets = model.contextualFacets();

    if (snapshot) {
        sourceOptions = buildCatalogBrowserSourceOptions(contextualFacets.sources);
        domainOptions = buildCatalogBrowserDomainOptions(contextualFacets.domains);
        domainLabels.reserve(domainOptions.size());
        for (const auto& option : domainOptions) {
            domainLabels.push_back(domainLabels.empty() ? tr(option.c_str()) : option.c_str());
        }
        for (std::size_t index = 0; index < contextualFacets.domains.size(); ++index) {
            if (contextualFacets.domains[index] == filter.domain) {
                domainIndex = static_cast<int>(index + 1);
            }
        }
        for (std::size_t index = 0; index < contextualFacets.sources.size(); ++index) {
            if (contextualFacets.sources[index].sourceId == filter.sourceId) {
                sourceIndex = static_cast<int>(index + 1);
            }
        }
        for (std::size_t index = 0; index < contextualFacets.sections.size(); ++index) {
            sectionLabels.push_back(contextualFacets.sections[index].c_str());
            if (contextualFacets.sections[index] == filter.section) {
                sectionIndex = static_cast<int>(index + 1);
            }
        }
    }
    if (domainLabels.empty()) {
        domainOptions = buildCatalogBrowserDomainOptions({});
        domainLabels.push_back(tr(domainOptions.front().c_str()));
    }

    std::vector<const char*> sourceLabels{tr("All sources")};
    sourceLabels.reserve(sourceOptions.size() + 1);
    for (const auto& source : sourceOptions) {
        sourceLabels.push_back(source.label.c_str());
    }

        if (ImGuiMCP::BeginTable(
                "FilterControls",
                2,
                ImGuiMCP::ImGuiTableFlags_SizingStretchProp)) {
        ImGuiMCP::TableSetupColumn(
            "FilterLabel", ImGuiMCP::ImGuiTableColumnFlags_WidthFixed, 72.0F);
        ImGuiMCP::TableSetupColumn(
            "FilterControl", ImGuiMCP::ImGuiTableColumnFlags_WidthStretch);

        ImGuiMCP::TableNextRow();
        ImGuiMCP::TableSetColumnIndex(0);
        ImGuiMCP::AlignTextToFramePadding();
        ui::TextUnformatted(tr("Applied"));
        ImGuiMCP::TableSetColumnIndex(1);
        bool appliedOnly = workflow.appliedOnly();
        if (ui::Checkbox("Applied only", &appliedOnly)) {
            workflow.setAppliedOnly(appliedOnly);
        }

        ImGuiMCP::TableNextRow();
        ImGuiMCP::TableSetColumnIndex(0);
        ImGuiMCP::AlignTextToFramePadding();
        ui::TextUnformatted(tr("Favorites"));
        ImGuiMCP::TableSetColumnIndex(1);
        bool favoritesOnly = workflow.favoritesOnly();
        if (ui::Checkbox("Favorites only", &favoritesOnly)) {
            workflow.setFavoritesOnly(favoritesOnly);
        }

        ImGuiMCP::TableNextRow();
        ImGuiMCP::TableSetColumnIndex(0);
        ImGuiMCP::AlignTextToFramePadding();
        ui::TextUnformatted(tr("Recent"));
        ImGuiMCP::TableSetColumnIndex(1);
        bool recentlyUsedOnly = workflow.recentlyUsedOnly();
        if (ui::Checkbox("Recently used only", &recentlyUsedOnly)) {
            workflow.setRecentlyUsedOnly(recentlyUsedOnly);
        }

        ImGuiMCP::TableNextRow();
        ImGuiMCP::TableSetColumnIndex(0);
        ImGuiMCP::AlignTextToFramePadding();
        ui::TextUnformatted(tr("Material"));
        ImGuiMCP::TableSetColumnIndex(1);
        const float materialRowRight =
            ImGuiMCP::GetCursorScreenPos().x + ImGuiMCP::GetContentRegionAvail().x;
        const auto* materialStyle = ImGuiMCP::GetStyle();
        const float materialSpacing =
            materialStyle ? materialStyle->ItemSpacing.x : 8.0F;
        const auto materialControlWidth = [](const char* label) {
            return ImGuiMCP::GetFrameHeightWithSpacing() +
                ui::CalcTextSize(label).x;
        };
        bool glowOnly = workflow.glowOnly();
        if (ui::Checkbox("Glow only", &glowOnly)) {
            workflow.setGlowOnly(glowOnly);
        }
        if (catalogControlFitsOnSameLine(
                materialRowRight,
                ImGuiMCP::GetItemRectMax().x,
                materialSpacing,
                materialControlWidth("Bump only"))) {
            ImGuiMCP::SameLine();
        }
        bool bumpOnly = workflow.bumpOnly();
        if (ui::Checkbox("Bump only", &bumpOnly)) {
            workflow.setBumpOnly(bumpOnly);
        }
        if (catalogControlFitsOnSameLine(
                materialRowRight,
                ImGuiMCP::GetItemRectMax().x,
                materialSpacing,
                materialControlWidth("Gloss only"))) {
            ImGuiMCP::SameLine();
        }
        bool glossOnly = workflow.glossOnly();
        if (ui::Checkbox("Gloss only", &glossOnly)) {
            workflow.setGlossOnly(glossOnly);
        }

        ImGuiMCP::TableNextRow();
        ImGuiMCP::TableSetColumnIndex(0);
        ImGuiMCP::AlignTextToFramePadding();
        ui::TextUnformatted(tr("Domain"));
        ImGuiMCP::TableSetColumnIndex(1);
        ImGuiMCP::SetNextItemWidth(-1.0F);
        if (ui::Combo(
                "##Domain",
                &domainIndex,
                domainLabels.data(),
                static_cast<int>(domainLabels.size()))) {
            model.setDomain(domainIndex == 0 ? "" : contextualFacets.domains[domainIndex - 1]);
        }

        ImGuiMCP::TableNextRow();
        ImGuiMCP::TableSetColumnIndex(0);
        ImGuiMCP::AlignTextToFramePadding();
        ui::TextUnformatted(tr("Search"));
        ImGuiMCP::TableSetColumnIndex(1);
        ImGuiMCP::SetNextItemWidth(-1.0F);
        if (ui::InputText("##Search", searchBuffer.data(), searchBuffer.size())) {
            model.setSearch(searchBuffer.data());
        }

        ImGuiMCP::TableNextRow();
        ImGuiMCP::TableSetColumnIndex(0);
        ImGuiMCP::AlignTextToFramePadding();
        ui::TextUnformatted(tr("Source"));
        ImGuiMCP::TableSetColumnIndex(1);
        ImGuiMCP::SetNextItemWidth(-1.0F);
        if (ui::Combo(
                "##Source",
                &sourceIndex,
                sourceLabels.data(),
                static_cast<int>(sourceLabels.size()))) {
            model.setSourceId(
                sourceIndex == 0 ? "" : sourceOptions[sourceIndex - 1].sourceId);
        }

        ImGuiMCP::TableNextRow();
        ImGuiMCP::TableSetColumnIndex(0);
        ImGuiMCP::AlignTextToFramePadding();
        ui::TextUnformatted(tr("Section"));
        ImGuiMCP::TableSetColumnIndex(1);
        ImGuiMCP::SetNextItemWidth(-1.0F);
        if (ui::Combo(
                "##Section",
                &sectionIndex,
                sectionLabels.data(),
                static_cast<int>(sectionLabels.size()))) {
            model.setSection(
                sectionIndex == 0 ? "" : contextualFacets.sections[sectionIndex - 1]);
        }
            ImGuiMCP::EndTable();
        }
        ImGuiMCP::EndPopup();
    }

    const auto& page = model.scrollPage();
    const auto emptyState = classifyCatalogBrowserEmptyState(
        snapshot != nullptr,
        page,
        workflow.appliedOnly(),
        workflow.favoritesOnly(),
        workflow.recentlyUsedOnly());
    if (const auto* favoriteError = workflow.favoriteError()) {
        ui::Text("Favorites: %s", favoriteError->message.c_str());
        ImGuiMCP::SameLine();
        if (ui::Button("Retry favorite save")) {
            (void)workflow.retryFavorite();
        }
    }
    if (const auto* recentError = workflow.recentlyUsedError()) {
        ui::Text("Recently Used: %s", recentError->message.c_str());
        ImGuiMCP::SameLine();
        if (ui::Button("Retry recent history")) {
            (void)workflow.retryRecentTattoo();
        }
    }
    const auto* style = ImGuiMCP::GetStyle();
    const float itemSpacing = style ? style->ItemSpacing.y : 4.0F;
    const float metadataHeight = ImGuiMCP::GetTextLineHeightWithSpacing() + itemSpacing;
    const float footerHeight = catalogBrowseFooterHeight(
        ImGuiMCP::GetFrameHeightWithSpacing(), slotRuntime.catalogPreviewActive());
    const float cellPadding = style ? style->CellPadding.y * 2.0F : 8.0F;
    const std::size_t tattoosPerRowCount = tattoosPerRow
        ? static_cast<std::size_t>(tattoosPerRow->count())
        : static_cast<std::size_t>(runtime::TattoosPerRowSetting::defaultCount);
    const auto gridMetrics = catalogGridMetrics(
        ImGuiMCP::GetContentRegionAvail().x,
        tattoosPerRowCount,
        metadataHeight,
        cellPadding);
    const CatalogBrowserGridLayout gridLayout{
        .gridHeight = std::max(0.0F, ImGuiMCP::GetContentRegionAvail().y - footerHeight),
        .rowHeight = gridMetrics.rowHeight,
        .thumbnailHeight = std::max(1.0F, gridMetrics.thumbnailHeight),
    };
    if (emptyState != CatalogBrowserEmptyState::none) {
        thumbnails.synchronize(model.snapshot(), std::vector<std::string>{});
        if (ImGuiMCP::BeginChild(
                "CatalogEmptyState",
                {0.0F, gridLayout.gridHeight},
                ImGuiMCP::ImGuiChildFlags_None,
                ImGuiMCP::ImGuiWindowFlags_NoScrollbar |
                    ImGuiMCP::ImGuiWindowFlags_NoScrollWithMouse)) {
            ui::TextUnformatted(tr(catalogBrowserEmptyMessage(emptyState).data()));
        }
        ImGuiMCP::EndChild();
    } else {
        const std::size_t columnCount = gridMetrics.columnCount;
        constexpr auto tableFlags =
            ImGuiMCP::ImGuiTableFlags_SizingStretchSame |
            ImGuiMCP::ImGuiTableFlags_BordersInner |
            ImGuiMCP::ImGuiTableFlags_NoPadOuterX |
            ImGuiMCP::ImGuiTableFlags_NoPadInnerX |
            ImGuiMCP::ImGuiTableFlags_ScrollY |
            ImGuiMCP::ImGuiTableFlags_NoSavedSettings;
        if (ImGuiMCP::BeginTable(
                "TattooCards",
                static_cast<int>(columnCount),
                tableFlags,
                {0.0F, gridLayout.gridHeight})) {
            static std::size_t lastScrollRevision{};
            static std::size_t lastTattoosPerRow{};
            if (lastScrollRevision != model.scrollRevision() ||
                lastTattoosPerRow != columnCount) {
                ImGuiMCP::SetScrollY(0.0F);
                lastScrollRevision = model.scrollRevision();
                lastTattoosPerRow = columnCount;
            }
            const auto visibleRange = catalogVisibleCardRange(
                ImGuiMCP::GetScrollY(), gridLayout.gridHeight,
                gridLayout.rowHeight, columnCount, page.entries.size());
            thumbnails.synchronize(model.snapshot(),
                collectPickerTexturePaths(page, visibleRange.begin, visibleRange.end));
            thumbnails.pump();
            const auto thumbnailViews = thumbnails.views();
            const auto rowCount = (page.entries.size() + columnCount - 1) / columnCount;
            auto* clipper = ImGuiMCP::ImGuiListClipperManager::Create();
            ImGuiMCP::ImGuiListClipperManager::Begin(
                clipper, static_cast<int>(rowCount), gridLayout.rowHeight);
            while (ImGuiMCP::ImGuiListClipperManager::Step(clipper)) {
                for (int row = clipper->DisplayStart; row < clipper->DisplayEnd; ++row) {
                    ImGuiMCP::TableNextRow(0, gridLayout.rowHeight);
                    const auto rowBegin = static_cast<std::size_t>(row) * columnCount;
                    const auto rowEnd = std::min(page.entries.size(), rowBegin + columnCount);
                    for (std::size_t index = rowBegin; index < rowEnd; ++index) {
                const auto gridPosition = catalogCardGridPosition(index, columnCount);
                ImGuiMCP::TableSetColumnIndex(static_cast<int>(gridPosition.column));
                const auto& tattoo = page.entries[index];
                const auto domainLabel = domainThumbnailBadgeLabel(tattoo.domain);
                const auto inUseSlots = workflow.inUseSlots(tattoo);
                const auto thumbnailIndex = findCatalogThumbnailViewIndex(
                    tattoo.texturePath,
                    thumbnailViews);
                const NativeThumbnailView* thumbnail = thumbnailIndex
                    ? &thumbnailViews[*thumbnailIndex]
                    : nullptr;

                const auto thumbnailWidgetId = catalogCardWidgetId(
                    "Thumbnail", tattoo.sourceId, tattoo.sourceIndex);

                ImGuiMCP::PushStyleColor(
                    ImGuiMCP::ImGuiCol_ChildBg,
                    ImGuiMCP::ImVec4(0.08F, 0.08F, 0.08F, 1.0F));
                if (ImGuiMCP::BeginChild(
                        thumbnailWidgetId.c_str(),
                        {0.0F, std::max(1.0F, gridLayout.thumbnailHeight)},
                        ImGuiMCP::ImGuiChildFlags_Border,
                            ImGuiMCP::ImGuiWindowFlags_NoScrollbar |
                            ImGuiMCP::ImGuiWindowFlags_NoScrollWithMouse)) {
                    const auto imageRegion = ImGuiMCP::GetContentRegionAvail();
                    const auto imageOrigin = ImGuiMCP::GetCursorPos();
                    const auto imageScreenOrigin = ImGuiMCP::GetCursorScreenPos();
                    if (thumbnail && thumbnail->status == NativeThumbnailStatus::ready &&
                        thumbnail->texture && thumbnail->texture->shaderResourceView) {
                        const auto texture = thumbnail->texture;
                        const auto& bounds = texture->visibleBounds;
                        const auto fit = fitVisibleThumbnail(
                            texture->width, texture->height,
                            bounds.left, bounds.top, bounds.right, bounds.bottom,
                            imageRegion.x,
                            imageRegion.y);
                        ImGuiMCP::SetCursorPos({
                            imageOrigin.x + (imageRegion.x - fit.width) / 2.0F,
                            imageOrigin.y + (imageRegion.y - fit.height) / 2.0F,
                        });
                        const auto fittedOrigin = ImGuiMCP::GetCursorScreenPos();
                        ImGuiMCP::ImDrawListManager::AddRectFilled(
                            ImGuiMCP::GetWindowDrawList(),
                            fittedOrigin,
                            {fittedOrigin.x + fit.width, fittedOrigin.y + fit.height},
                            thumbnailBackgroundFillColor(backgroundMode),
                            0.0F,
                            0);
                        ImGuiMCP::Image(
                            static_cast<ImGuiMCP::ImTextureID>(
                                texture->shaderResourceView.get()),
                            {fit.width, fit.height},
                            {bounds.left, bounds.top},
                            {bounds.right, bounds.bottom});
                    } else if (thumbnail) {
                        const auto label = catalogThumbnailStatusLabel(thumbnail->status);
                        if (!label.empty()) {
                            ui::TextUnformatted(tr(label.data()));
                        }
                    }

                    const auto materialLabels = catalogMaterialBadgeLabels(tattoo);
                    std::vector<std::pair<std::string_view, float>> materialLabelWidths;
                    materialLabelWidths.reserve(materialLabels.size());
                    for (const auto label : materialLabels) {
                        materialLabelWidths.emplace_back(
                            label,
                            ui::CalcTextSize(label.data()).x);
                    }
                    const float materialTextHeight = materialLabels.empty()
                        ? 0.0F
                        : ui::CalcTextSize(materialLabels.front().data()).y;
                    const auto materialBadges = calculateCatalogMaterialBadgeLayouts(
                        materialLabelWidths,
                        imageRegion.x,
                        imageRegion.y,
                        materialTextHeight,
                        4.0F,
                        2.0F,
                        4.0F,
                        4.0F,
                        4.0F);
                    if (!materialBadges.empty()) {
                        auto* drawList = ImGuiMCP::GetWindowDrawList();
                        for (const auto& materialBadge : materialBadges) {
                            const auto& badge = materialBadge.bounds;
                            ImGuiMCP::ImDrawListManager::AddRectFilled(
                                drawList,
                                {
                                    imageScreenOrigin.x + badge.x,
                                    imageScreenOrigin.y + badge.y,
                                },
                                {
                                    imageScreenOrigin.x + badge.x + badge.width,
                                    imageScreenOrigin.y + badge.y + badge.height,
                                },
                                0xB8000000,
                                3.0F,
                                0);
                            ImGuiMCP::ImDrawListManager::AddText(
                                drawList,
                                {
                                    imageScreenOrigin.x + badge.textX,
                                    imageScreenOrigin.y + badge.textY,
                                },
                                0xFFFFFFFF,
                                tr(materialBadge.label.data()));
                        }
                    }
                    if (!domainLabel.empty()) {
                        const auto domainTextSize = ImGuiMCP::CalcTextSize(domainLabel.data());
                        auto* drawList = ImGuiMCP::GetWindowDrawList();
                        ImGuiMCP::ImDrawListManager::AddRectFilled(
                            drawList,
                            {
                                imageScreenOrigin.x + 4.0F,
                                imageScreenOrigin.y + 4.0F,
                            },
                            {
                                imageScreenOrigin.x + domainTextSize.x + 16.0F,
                                imageScreenOrigin.y + domainTextSize.y + 14.0F,
                            },
                            0xB8000000,
                            3.0F,
                            0);
                        ImGuiMCP::ImDrawListManager::AddText(
                            drawList,
                            {imageScreenOrigin.x + 10.0F, imageScreenOrigin.y + 8.0F},
                            0xFFFFFFFF,
                            domainLabel.data());
                    }
                    if (!inUseSlots.empty()) {
                        ImGuiMCP::ImDrawListManager::AddCircleFilled(
                            ImGuiMCP::GetWindowDrawList(),
                            {imageScreenOrigin.x + imageRegion.x - 9.0F,
                                imageScreenOrigin.y + 9.0F},
                            4.5F, 0xFF48CF63, 16);
                    }
                }
                ImGuiMCP::EndChild();
                ImGuiMCP::PopStyleColor();
                const auto cardMin = ImGuiMCP::GetItemRectMin();
                const auto cardMax = ImGuiMCP::GetItemRectMax();
                const bool hovered = ImGuiMCP::IsItemHovered();
                const bool pinned = slotRuntime.catalogPreviewIsPinned(tattoo);
                auto* cardDrawList = ImGuiMCP::GetWindowDrawList();
                if (pinned || hovered) {
                    ImGuiMCP::ImDrawListManager::AddRect(
                        cardDrawList, cardMin, cardMax,
                        pinned ? 0xFF3298EB : 0xCCFFFFFF,
                        3.0F, 0, pinned ? 3.0F : 1.5F);
                }
                if (hovered) {
                    const auto tooltip = formatCatalogTattooTooltip(tattoo.name, inUseSlots);
                    ui::SetTooltip("%s", tooltip.c_str());
                }
                if ((targetActionsEnabled || slotRuntime.catalogPreviewActive()) &&
                    ImGuiMCP::IsItemClicked()) {
                    if (slotRuntime.catalogPreviewActive()) {
                        slotRuntime.selectCatalogPreview(tattoo);
                    } else if (!slotRuntime.catalogPreviewStarting()) {
                        workflow.selectTattoo(tattoo);
                    }
                }
                const auto nameWidgetId = catalogCardWidgetId(
                    "Name", tattoo.sourceId, tattoo.sourceIndex);
                if (ImGuiMCP::BeginChild(
                        nameWidgetId.c_str(),
                        {0.0F, ImGuiMCP::GetTextLineHeightWithSpacing()},
                        ImGuiMCP::ImGuiChildFlags_None,
                        ImGuiMCP::ImGuiWindowFlags_NoScrollbar |
                            ImGuiMCP::ImGuiWindowFlags_NoScrollWithMouse)) {
                    const auto displayName = fitCatalogCardName(
                        tattoo.name, ImGuiMCP::GetContentRegionAvail().x,
                        [](std::string_view text) {
                            return ImGuiMCP::CalcTextSize(
                                text.data(), text.data() + text.size()).x;
                        });
                    ImGuiMCP::TextUnformatted(displayName.c_str());
                    if (ImGuiMCP::IsItemHovered()) {
                        ui::SetTooltip("%s", tattoo.name.c_str());
                    }
                }
                ImGuiMCP::EndChild();
                    }
                }
            }
            ImGuiMCP::ImGuiListClipperManager::End(clipper);
            ImGuiMCP::ImGuiListClipperManager::Destroy(clipper);
            ImGuiMCP::EndTable();
        }
    }

    ImGuiMCP::SetCursorPosY(calculatePinnedFooterY(
        ImGuiMCP::GetCursorPosY(),
        ImGuiMCP::GetContentRegionAvail().y,
        footerHeight));
    if (slotRuntime.catalogPreviewActive()) {
        const auto selected = slotRuntime.catalogPreviewSelection();
        if (const auto* error = slotRuntime.catalogPreviewError()) {
            ui::TextWrapped("Preview: %s", error->message.c_str());
        } else if (selected) {
            ui::Text("Selected: %s - not saved", selected->name.c_str());
        } else {
            ui::TextUnformatted(tr("Click a tattoo to preview and select."));
        }
        const auto displayed = slotRuntime.catalogPreviewDisplay();
        const auto ink = tattooColorComponents(displayed ? displayed->color : 0x000000);
        const auto glow = tattooColorComponents(displayed ? displayed->glow : 0x000000);
        float inkValues[3]{ink.red, ink.green, ink.blue};
        float glowValues[3]{glow.red, glow.green, glow.blue};
        bool glossy = displayed &&
            (displayed->glossiness > 0.0F || displayed->specularStrength > 0.0F);
        ImGuiMCP::SetNextItemWidth(105.0F);
        if (ui::ColorEdit3("Ink##CatalogPreview", inkValues,
                ImGuiMCP::ImGuiColorEditFlags_NoInputs)) {
            slotRuntime.setCatalogPreviewInk(tattooColorValue(
                {inkValues[0], inkValues[1], inkValues[2]}));
        }
        ImGuiMCP::SameLine();
        ImGuiMCP::SetNextItemWidth(105.0F);
        if (ui::ColorEdit3("Glow##CatalogPreview", glowValues,
                ImGuiMCP::ImGuiColorEditFlags_NoInputs)) {
            slotRuntime.setCatalogPreviewGlow(tattooColorValue(
                {glowValues[0], glowValues[1], glowValues[2]}));
        }
        ImGuiMCP::SameLine();
        if (ui::Checkbox("Glossy##CatalogPreview", &glossy)) {
            slotRuntime.setCatalogPreviewGlossy(glossy);
        }
    } else if (slotRuntime.catalogPreviewStarting()) {
        ui::TextUnformatted(tr("Preparing live preview..."));
    } else if (const auto* error = slotRuntime.catalogPreviewError()) {
        ui::Text("Live preview unavailable: %s", error->message.c_str());
    }
    const float horizontalButtonPadding =
        style ? style->FramePadding.x * 2.0F : 16.0F;
    const float cancelButtonWidth =
        ui::CalcTextSize("Cancel").x + horizontalButtonPadding;
    const float closeButtonWidth =
        ui::CalcTextSize("Close").x + horizontalButtonPadding;
    const float actionSpacing = style ? style->ItemSpacing.x : 8.0F;
    const float footerActionWidth =
        cancelButtonWidth + actionSpacing + closeButtonWidth;
    if (ImGuiMCP::BeginTable(
            "CatalogFooter",
            2,
            ImGuiMCP::ImGuiTableFlags_SizingStretchProp |
                ImGuiMCP::ImGuiTableFlags_NoPadOuterX)) {
        ImGuiMCP::TableSetupColumn(
            "MatchCount", ImGuiMCP::ImGuiTableColumnFlags_WidthStretch);
        ImGuiMCP::TableSetupColumn(
            "PickerActions",
            ImGuiMCP::ImGuiTableColumnFlags_WidthFixed,
            footerActionWidth);
        ImGuiMCP::TableNextRow();
        ImGuiMCP::TableSetColumnIndex(0);

        if (slotRuntime.catalogPreviewActive()) {
            const auto selected = slotRuntime.catalogPreviewSelection();
            ImGuiMCP::BeginDisabled(!selected);
            if (ui::Button("Save Tattoo")) (void)slotRuntime.saveCatalogPreview();
            ImGuiMCP::EndDisabled();
            ImGuiMCP::SameLine();
            if (ui::Button("Undo##CatalogPreview")) slotRuntime.undoCatalogPreview();
            if (slotRuntime.catalogPreviewError()) {
                ImGuiMCP::SameLine();
                if (ui::Button("Retry##CatalogPreview"))
                    slotRuntime.retryCatalogPreview();
            }
        } else if (!slotRuntime.catalogPreviewStarting() &&
                   slotRuntime.catalogPreviewError()) {
            if (ui::Button("Retry Preview##CatalogPreviewBegin"))
                slotRuntime.retryCatalogPreview();
        }

        ImGuiMCP::TableSetColumnIndex(1);
        const auto actionLayout = calculatePickerFooterActionLayout(
            ImGuiMCP::GetContentRegionAvail().x,
            cancelButtonWidth,
            closeButtonWidth,
            actionSpacing);
        const float actionOriginX = ImGuiMCP::GetCursorPosX();
        ImGuiMCP::SetCursorPosX(actionOriginX + actionLayout.cancelX);
        if (ui::Button("Cancel")) {
            if (!slotRuntime.closeCatalogPreview(false)) workflow.backToSlots();
        }
        ImGuiMCP::SameLine();
        ImGuiMCP::SetCursorPosX(actionOriginX + actionLayout.closeX);
        if (ui::Button("Close")) {
            if (!slotRuntime.closeCatalogPreview(true)) open = false;
        }
        ImGuiMCP::EndTable();
    }
    ImGuiMCP::End();
    ImGuiMCP::PopStyleVar();
    if (!open && close && !slotRuntime.closeCatalogPreview(true)) {
        close();
    }
    dispatchCameraIntent();
}

}  // namespace stui::native
