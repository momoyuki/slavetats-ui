#pragma once

#include "native/NativeCatalogBrowserModel.h"
#include "native/ActorTarget.h"
#include "native/BrowserCameraPose.h"
#include "native/NearbyActorProvider.h"
#include "native/LoadedActorProvider.h"
#include "native/MenuFrameworkPort.h"
#include "core/TattooModels.h"
#include "core/ITattooRuntime.h"
#include "runtime/MenuSideSetting.h"
#include "runtime/ThumbnailCacheSetting.h"
#include "runtime/ThumbnailBackgroundSetting.h"
#include "runtime/LivePreviewSetting.h"
#include "runtime/ThumbnailTierSetting.h"
#include "runtime/TattoosPerRowSetting.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace stui::runtime {
class HotkeyBinding;
class LanguageSetting;
}

namespace stui::reactive {
class ReactiveTattooCoordinator;
}

namespace stui::integrations {
class KeybindConflictBridge;
}

namespace stui::native {
class HotkeyCaptureSession;

struct LauncherIntegrationStatus {
    bool skeeOverrideReady{false};
    bool smoothCamReady{false};
    bool sloArousedReady{false};
    bool keybindInspectorLinked{false};
};

[[nodiscard]] std::string fitCatalogCardName(
    std::string_view name, float width,
    const std::function<float(std::string_view)>& measure);

struct LoadoutAreaSummary {
    std::size_t add{};
    std::size_t replace{};
    std::size_t remove{};
    std::size_t appearance{};
    std::size_t unchanged{};
    std::size_t preserved{};
};
[[nodiscard]] std::array<LoadoutAreaSummary, 4> summarizeLoadoutPlan(
    const core::TattooLoadoutPlan& plan) noexcept;
enum class TattooLoadoutScreen;
struct LoadoutFooterPresentation {
    bool back{};
    bool cancel{};
    bool close{};
    std::string_view primary;
    bool primaryEnabled{};
};
struct LoadoutContentLayout {
    float contentHeight{};
    float footerOffset{};
};
[[nodiscard]] std::string_view loadoutStatusMessage(std::size_t count, bool pending) noexcept;
[[nodiscard]] bool canCreateLoadout(std::size_t count, bool pending) noexcept;
[[nodiscard]] bool canSaveLoadoutName(const core::TattooLoadoutList& loadouts, std::string_view name, bool pending) noexcept;
[[nodiscard]] std::vector<std::string> loadoutDropdownLabels(const core::TattooLoadoutList& loadouts);
[[nodiscard]] std::array<std::size_t, 4> loadoutCaptureCounts(const core::TattooLoadoutCaptureValue& capture) noexcept;
[[nodiscard]] std::string_view loadoutResultLabel(core::TattooLoadoutRestoreState state) noexcept;
[[nodiscard]] std::string formatLoadoutSlotReason(core::TattooArea area, std::int32_t slot, std::string_view reason);
[[nodiscard]] LoadoutFooterPresentation loadoutFooterPresentation(TattooLoadoutScreen screen, bool primaryEnabled) noexcept;
[[nodiscard]] LoadoutContentLayout calculateLoadoutContentLayout(float availableHeight, float footerHeight) noexcept;

class NativeThumbnailRuntime;
class NativeAssetAuditRuntime;
[[nodiscard]] std::string_view launcherModVersionLabel() noexcept;
class NativeSlotWorkflowModel;
class NativeSlotWorkflowRuntime;
struct AppearanceEditSession;
enum class ActorPickerMode;
enum class SlotWorkflowScreen;
enum class TattooLoadoutScreen;
enum class LivePreviewStatus;
enum class NativeThumbnailStatus;
struct NativeThumbnailView;

struct ActorTargetControlPresentation {
    bool playerEnabled{};
    bool crosshairEnabled{};
    bool refreshVisible{};
    bool refreshEnabled{};
};

enum class ActorTargetHeaderIntent { none, player, crosshair, refresh, npcPicker };

[[nodiscard]] std::string formatActorTargetIdentity(const ActorTarget& target);
[[nodiscard]] std::string formatNearbyActorSelectorLabel(
    const NearbyActorCandidate& candidate, std::size_t index);
[[nodiscard]] std::string formatLoadedActorSelectorLabel(
    const LoadedActorCandidate& candidate, std::size_t index);
[[nodiscard]] std::string_view actorPickerTitle(ActorPickerMode mode) noexcept;
[[nodiscard]] std::string_view loadedActorPickerStatusMessage(
    ActorPickerMode mode, bool resolving, bool hasResults,
    const core::ServiceError* error) noexcept;
[[nodiscard]] std::string actorTargetTitle(const ActorTarget* target);
[[nodiscard]] std::string_view actorTargetStatusLabel(
    bool resolving, const ActorTarget* target) noexcept;
[[nodiscard]] bool actorTargetActionsEnabled(
    bool resolving, const ActorTarget* target) noexcept;
[[nodiscard]] ActorTargetControlPresentation actorTargetControlPresentation(
    ActorTargetKind kind, bool resolving, bool mutationInFlight) noexcept;
// True means actor-scoped presentation was invalidated; end the current frame.
[[nodiscard]] bool applyActorTargetHeaderIntent(
    NativeSlotWorkflowModel& workflow, ActorTargetHeaderIntent intent);

struct MenuFrameworkBindings {
    using GetVersionFunction = float (*)();
    using AddSectionItemFunction = void (*)(const char*, MenuCallback);
    using AddWindowFunction = void* (*)(MenuCallback);
    using SetWindowOpenFunction = void (*)(void*, bool) noexcept;
    using IsWindowOpenFunction = bool (*)(const void*) noexcept;
    using SetWindowBlockingFunction = void (*)(void*, bool) noexcept;

    GetVersionFunction getVersion{};
    AddSectionItemFunction addSectionItem{};
    AddWindowFunction addWindow{};
    SetWindowOpenFunction setWindowOpen{};
    IsWindowOpenFunction isWindowOpen{};
    SetWindowBlockingFunction setWindowBlocking{};
};

struct MenuPosition {
    float x{};
    float y{};
};

struct MenuSize {
    float width{};
    float height{};
};

struct FoundationLayout {
    MenuPosition position;
    MenuSize size;
};

struct ConfirmationModalLayout {
    MenuPosition center{};
    float minWidth{};
    float maxWidth{};
    float maxHeight{};
    float wrapWidth{};
};

[[nodiscard]] ConfirmationModalLayout calculateConfirmationModalLayout(
    MenuPosition viewportPosition, MenuSize viewportSize) noexcept;

struct AssetAuditModalLayout {
    MenuPosition center{};
    MenuSize size{};
    float listHeight{};
};

[[nodiscard]] AssetAuditModalLayout calculateAssetAuditModalLayout(
    MenuPosition viewportPosition, MenuSize viewportSize) noexcept;

[[nodiscard]] bool assetAuditMatchesFilter(
    std::string_view query,
    std::string_view primary,
    std::string_view secondary = {},
    std::string_view tertiary = {}) noexcept;

[[nodiscard]] FoundationLayout calculateBrowserCameraControlFrame(
    MenuPosition viewportPosition, MenuSize viewportSize, runtime::MenuSide side) noexcept;
[[nodiscard]] bool browserCameraFrameContains(
    const FoundationLayout& frame, MenuPosition pointer) noexcept;

using BrowserCameraPointerInput = BrowserCameraMotion;

struct BrowserCameraGestureState {
    bool wasLeftDown{};
    bool dragStartedOutside{};
    bool panDrag{};
};

[[nodiscard]] std::uint32_t browserCameraTargetFormId(const ActorTarget* target) noexcept;

[[nodiscard]] BrowserCameraPointerInput browserCameraPointerInput(
    BrowserCameraGestureState& state, bool overUi, bool leftDown,
    bool dragging, float deltaX, float deltaY, float wheel, bool alt = false,
    float keyboardOrbit = 0, float keyboardPan = 0, float deltaTime = 0) noexcept;

struct CatalogThumbnailFit {
    float width{};
    float height{};
};

enum class ThumbnailBackgroundMode {
    black,
    white,
};

[[nodiscard]] std::uint32_t thumbnailBackgroundFillColor(
    ThumbnailBackgroundMode mode) noexcept;
[[nodiscard]] ThumbnailBackgroundMode toggledThumbnailBackgroundMode(
    ThumbnailBackgroundMode mode) noexcept;

enum class SlotCardTreatment {
    add,
    replace,
    disabled,
};

struct SlotPageRange {
    std::size_t pageIndex{};
    std::size_t pageCount{};
    std::size_t begin{};
    std::size_t end{};
};

class SlotAreaTabSelectionState {
public:
    [[nodiscard]] std::optional<core::TattooArea> synchronize(
        core::TattooArea selectedArea) noexcept;

private:
    std::optional<core::TattooArea> m_selectedArea;
};

struct SlotReadOnlyIndicator {
    float x{};
    float y{};
    float radius{};
    std::uint32_t color{};
};

[[nodiscard]] std::optional<SlotReadOnlyIndicator> calculateSlotReadOnlyIndicator(
    core::SlotOccupancy occupancy, float width, float headerHeight) noexcept;

[[nodiscard]] SlotCardTreatment slotCardTreatment(
    core::SlotOccupancy occupancy) noexcept;
[[nodiscard]] std::string_view slotCardStatusLabel(
    core::SlotOccupancy occupancy) noexcept;
[[nodiscard]] std::string_view workflowBreadcrumb(
    SlotWorkflowScreen screen, TattooLoadoutScreen loadoutScreen) noexcept;
[[nodiscard]] SlotPageRange calculateSlotPage(
    std::size_t slotCount,
    std::size_t requestedPage,
    std::size_t pageSize) noexcept;
[[nodiscard]] std::string_view slotAreaLabel(core::TattooArea area) noexcept;
[[nodiscard]] std::optional<std::size_t> findSlotThumbnailViewIndex(
    const core::TattooSlot& slot, const std::vector<NativeThumbnailView>& views);
[[nodiscard]] std::vector<core::TextureResource> collectVisibleSlotResources(
    const core::TattooSlots& slots, std::size_t pageIndex, std::size_t pageSize);
[[nodiscard]] std::vector<std::string> collectVisibleSlotTexturePaths(
    const core::TattooSlots& slots,
    std::size_t pageIndex,
    std::size_t pageSize);
[[nodiscard]] std::string formatSlotTargetLabel(
    const ActorTarget* actor,
    core::TattooArea area,
    std::int32_t slot);
[[nodiscard]] std::string previewApplyButtonLabel(
    std::int32_t slot,
    bool retry = false);
[[nodiscard]] bool isPreviewApplyEnabled(
    SlotWorkflowScreen screen,
    bool hasTarget,
    bool hasTattoo) noexcept;
[[nodiscard]] bool isAppearanceSaveEnabled(
    SlotWorkflowScreen screen,
    const AppearanceEditSession* session) noexcept;
[[nodiscard]] bool isAppearanceEditingEnabled(
    SlotWorkflowScreen screen,
    const AppearanceEditSession* session) noexcept;
struct AppearanceSavePresentation {
    std::string_view label;
    bool enabled{};
};

[[nodiscard]] AppearanceSavePresentation appearanceSavePresentation(
    SlotWorkflowScreen screen,
    const AppearanceEditSession* session) noexcept;
enum class RemoveButtonState {
    initial,
    retryRemove,
    retrySynchronization,
};

[[nodiscard]] std::string removeButtonLabel(
    std::int32_t slot,
    RemoveButtonState state);
[[nodiscard]] bool isRemoveConfirmationEnabled(
    SlotWorkflowScreen screen,
    bool hasTarget) noexcept;
struct SlotLockActionPresentation {
    unsigned int iconCodepoint{};
    std::string_view tooltip;
    bool mutationsEnabled{};
};

[[nodiscard]] SlotLockActionPresentation slotLockActionPresentation(bool locked) noexcept;
[[nodiscard]] std::string_view domainPresentationLabel(std::string_view domain) noexcept;
[[nodiscard]] std::string_view domainThumbnailBadgeLabel(std::string_view domain) noexcept;
[[nodiscard]] std::vector<std::string> buildCatalogBrowserDomainOptions(
    const std::vector<std::string>& domains);
[[nodiscard]] std::vector<std::string> collectPickerTexturePaths(
    const repository::TattooPage& page);
[[nodiscard]] std::vector<std::string> collectPickerTexturePaths(
    const repository::TattooPage& page,
    std::size_t begin,
    std::size_t end);
[[nodiscard]] std::size_t pickerVisibleCardCount(
    const repository::TattooPage& page) noexcept;

struct CatalogCardGridPosition {
    std::size_t row{};
    std::size_t column{};
};

[[nodiscard]] CatalogCardGridPosition catalogCardGridPosition(
    std::size_t index,
    std::size_t columnCount) noexcept;

[[nodiscard]] std::size_t catalogColumnCount(float availableWidth) noexcept;

struct CatalogGridMetrics {
    std::size_t columnCount{};
    float cardWidth{};
    float thumbnailHeight{};
    float rowHeight{};
};

[[nodiscard]] CatalogGridMetrics catalogGridMetrics(
    float availableWidth,
    std::size_t tattoosPerRow,
    float nameLine,
    float verticalPadding) noexcept;

struct CatalogVisibleCardRange {
    std::size_t begin{};
    std::size_t end{};
};

[[nodiscard]] CatalogVisibleCardRange catalogVisibleCardRange(
    float scrollY,
    float viewportHeight,
    float rowHeight,
    std::size_t columnCount,
    std::size_t entryCount) noexcept;

[[nodiscard]] float catalogBrowseFooterHeight(
    float frameHeightWithSpacing, bool previewActive) noexcept;

[[nodiscard]] std::string catalogCardWidgetId(
    std::string_view role,
    std::string_view sourceId,
    std::size_t sourceIndex);
[[nodiscard]] unsigned int catalogFavoriteButtonIcon(bool favorite) noexcept;
[[nodiscard]] float catalogIconButtonSize(float iconHeight, float verticalPadding) noexcept;

struct CatalogBrowserGridLayout {
    float gridHeight{};
    float rowHeight{};
    float thumbnailHeight{};
};

struct CatalogBadgeLayout {
    float x{};
    float y{};
    float width{};
    float height{};
    float textX{};
    float textY{};
};

[[nodiscard]] CatalogBadgeLayout calculateCatalogBadgeLayout(
    float containerWidth,
    float textWidth,
    float textHeight,
    float horizontalPadding,
    float verticalPadding,
    float margin) noexcept;

struct CatalogMaterialBadgeLayout {
    std::string_view label;
    CatalogBadgeLayout bounds;
};

[[nodiscard]] std::vector<std::string_view> catalogMaterialBadgeLabels(
    const repository::TattooDefinition& tattoo);
[[nodiscard]] std::vector<CatalogMaterialBadgeLayout>
calculateCatalogMaterialBadgeLayouts(
    const std::vector<std::pair<std::string_view, float>>& labelsAndWidths,
    float containerWidth,
    float containerHeight,
    float textHeight,
    float horizontalPadding,
    float verticalPadding,
    float margin,
    float spacing,
    float minimumY);
[[nodiscard]] bool catalogControlFitsOnSameLine(
    float contentRightX,
    float previousItemRightX,
    float spacing,
    float nextControlWidth) noexcept;

[[nodiscard]] float calculateCatalogCardMetadataHeight(
    float textLineHeight,
    float itemSpacing) noexcept;

[[nodiscard]] float calculateRightAlignedControlX(
    float availableWidth,
    float controlWidth) noexcept;

struct UnifiedFooterLayout {
    float actionWidth{};
    float closeWidth{};
    float closeX{};
};

[[nodiscard]] UnifiedFooterLayout calculateUnifiedFooterLayout(
    float availableWidth,
    float closeWidth) noexcept;
[[nodiscard]] float calculatePinnedFooterY(
    float cursorY,
    float availableHeight,
    float footerHeight) noexcept;

struct PickerFooterActionLayout {
    float groupWidth{};
    float cancelX{};
    float closeX{};
};

struct TattooColorComponents {
    float red{};
    float green{};
    float blue{};
};

struct AppearanceThumbnailPresentation {
    std::string_view texturePath;
    TattooColorComponents color;
    float alpha{};
};

struct EditAppearanceFramePresentation {
    bool shouldContinue{};
    std::optional<AppearanceThumbnailPresentation> thumbnail;
};

struct LivePreviewActionPresentation {
    bool visible{};
    bool enabled{};
};

struct LivePreviewPresentation {
    LivePreviewActionPresentation save;
    LivePreviewActionPresentation cancel;
    LivePreviewActionPresentation close;
    LivePreviewActionPresentation retry;
    std::string_view retryLabel;
};

enum class EditAppearanceIntent { none, save, cancel, close, retry };

[[nodiscard]] std::string_view livePreviewStatusLabel(LivePreviewStatus status) noexcept;
[[nodiscard]] std::string formatActorTargetIdentityWithPreviewStatus(
    bool resolving, const ActorTarget* target, LivePreviewStatus previewStatus);
[[nodiscard]] LivePreviewPresentation livePreviewPresentation(
    SlotWorkflowScreen screen, const AppearanceEditSession* session) noexcept;
[[nodiscard]] bool applyEditAppearanceIntent(
    NativeSlotWorkflowModel& workflow, EditAppearanceIntent intent);
// Consume before rendering another actor-scoped frame. True means the menu closed.
[[nodiscard]] bool dispatchMenuCloseRequest(
    NativeSlotWorkflowModel& workflow, const std::function<void()>& close);

struct EditAppearanceFrameInteraction {
    bool appearanceChanged{};
    std::int32_t color{0x000000};
    float alpha{1.0F};
    std::int32_t glow{};
    float glossiness{};
    float specularStrength{};
    float emissiveMult{1.0F};
    EditAppearanceIntent intent{EditAppearanceIntent::none};
};

struct SlotColorSwatchPresentation {
    float x{};
    float y{};
    float size{};
    std::uint32_t fillColor{};
    std::uint32_t borderColor{};
};

struct EditAppearanceThumbnailLayout {
    float xOffset{};
    float size{};
};

struct EditAppearanceControlRanges {
    float glossinessMax{};
    float specularStrengthMax{};
};

enum class AppearancePresetUiState { unavailable, empty, ready, limitReached, pending };

[[nodiscard]] std::string_view appearancePresetStatusMessage(
    AppearancePresetUiState state) noexcept;
[[nodiscard]] bool canCreateAppearancePreset(
    std::size_t count,
    bool pending) noexcept;

[[nodiscard]] TattooColorComponents tattooColorComponents(
    std::int32_t color) noexcept;
[[nodiscard]] std::int32_t tattooColorValue(
    TattooColorComponents components) noexcept;
[[nodiscard]] std::string_view appearanceTextureMetadata(
    std::string_view texturePath) noexcept;
[[nodiscard]] std::string_view appearanceTextureMetadata(
    const AppearanceEditSession& session, bool glow) noexcept;
[[nodiscard]] bool shouldShowAppearanceTextureMetadata(
    std::string_view texturePath) noexcept;
struct MaterialTextureSelectorPresentation {
    bool visible{};
    std::string_view currentLabel;
    std::string_view widgetId;
};
[[nodiscard]] MaterialTextureSelectorPresentation materialTextureSelectorPresentation(
    const std::vector<repository::TattooTextureOption>& options,
    std::string_view currentPath,
    bool glow) noexcept;
[[nodiscard]] EditAppearanceThumbnailLayout calculateEditAppearanceThumbnailLayout(
    float availableWidth,
    float availableHeight,
    float reservedFooterHeight,
    float preferredSize = 160.0F) noexcept;
[[nodiscard]] EditAppearanceControlRanges editAppearanceControlRanges() noexcept;
[[nodiscard]] std::optional<AppearanceThumbnailPresentation> editAppearanceThumbnailPresentation(
    const AppearanceEditSession* session) noexcept;
[[nodiscard]] EditAppearanceFramePresentation editAppearanceFramePresentation(
    SlotWorkflowScreen screen,
    const AppearanceEditSession* postCommandSession) noexcept;
void orchestrateEditAppearanceFrame(
    NativeSlotWorkflowModel& workflow,
    EditAppearanceFrameInteraction interaction,
    const std::function<void()>& teardown,
    const std::function<void(const AppearanceThumbnailPresentation&)>& continueRendering);

[[nodiscard]] std::string formatCatalogTattooTooltip(
    std::string_view tattooName,
    const std::vector<std::int32_t>& inUseSlots);

[[nodiscard]] std::optional<SlotColorSwatchPresentation> calculateSlotColorSwatch(
    const core::TattooSlot& slot,
    float containerWidth,
    float containerHeight,
    float size,
    float margin) noexcept;

[[nodiscard]] PickerFooterActionLayout calculatePickerFooterActionLayout(
    float availableWidth,
    float cancelWidth,
    float closeWidth,
    float itemSpacing) noexcept;

[[nodiscard]] CatalogBrowserGridLayout calculateCatalogBrowserGridLayout(
    float availableHeight,
    float footerHeight,
    float metadataHeight,
    std::size_t rowCount) noexcept;

[[nodiscard]] CatalogThumbnailFit fitCatalogThumbnail(
    std::size_t textureWidth,
    std::size_t textureHeight,
    float maximumWidth,
    float maximumHeight) noexcept;

[[nodiscard]] CatalogThumbnailFit fitVisibleThumbnail(
    std::size_t textureWidth, std::size_t textureHeight,
    float left, float top, float right, float bottom,
    float maximumWidth, float maximumHeight) noexcept;

[[nodiscard]] std::string_view catalogThumbnailStatusLabel(
    NativeThumbnailStatus status) noexcept;

[[nodiscard]] std::optional<std::size_t> findCatalogThumbnailViewIndex(
    std::string_view texturePath,
    const std::vector<NativeThumbnailView>& thumbnailViews) noexcept;

class CatalogBrowserPageInputState {
public:
    void synchronize(std::size_t pageIndex, std::size_t pageCount) noexcept;
    [[nodiscard]] int& pendingPageNumber() noexcept;
    [[nodiscard]] std::optional<std::size_t> finishFrame(
        bool itemActive,
        bool committedOnEnter,
        bool committedOnDeactivate) noexcept;

private:
    int pendingPageNumber_{};
    int committedPageNumber_{};
    std::size_t pageCount_{};
    bool editing_{};
};

enum class CatalogBrowserEmptyState {
    none,
    emptyCatalog,
    noMatches,
    noAppliedMatches,
    noFavoriteMatches,
    noFavoriteAppliedMatches,
    noRecentMatches,
    noFavoriteRecentMatches,
    noAppliedRecentMatches,
    noFavoriteAppliedRecentMatches,
};

[[nodiscard]] CatalogBrowserEmptyState classifyCatalogBrowserEmptyState(
    bool hasSnapshot,
    const repository::TattooPage& page,
    bool appliedOnly = false,
    bool favoritesOnly = false,
    bool recentlyUsedOnly = false) noexcept;
[[nodiscard]] std::string_view catalogBrowserEmptyMessage(
    CatalogBrowserEmptyState state) noexcept;

struct CatalogBrowserSourceOption {
    std::string label;
    std::string sourceId;
};

[[nodiscard]] std::vector<CatalogBrowserSourceOption> buildCatalogBrowserSourceOptions(
    const std::vector<repository::TattooSourceOption>& sources);

class OfficialMenuFrameworkAdapter final : public MenuFrameworkPort {
public:
    OfficialMenuFrameworkAdapter();
    explicit OfficialMenuFrameworkAdapter(MenuFrameworkBindings bindings);

    [[nodiscard]] bool available() const noexcept override;
    [[nodiscard]] float version() const noexcept override;
    [[nodiscard]] RegistrationResult setSection(std::string_view section) override;
    [[nodiscard]] RegistrationResult addSectionItem(
        std::string_view path, MenuCallback callback) override;
    [[nodiscard]] std::expected<MenuWindow, MenuRegistrationError> addWindow(
        MenuCallback callback, bool pauseGame) override;
    void setWindowOpen(MenuWindow window, bool open) noexcept override;
    [[nodiscard]] bool isWindowOpen(MenuWindow window) const noexcept override;

    [[nodiscard]] static FoundationLayout calculateFoundationLayout(
        MenuPosition viewportPosition, MenuSize viewportSize,
        runtime::MenuSide side = runtime::MenuSide::left) noexcept;
    [[nodiscard]] static bool renderLauncher(
        runtime::HotkeyBinding& hotkey, runtime::MenuSideSetting& menuSide,
        runtime::ThumbnailCacheSetting& cacheSetting,
        NativeThumbnailRuntime& thumbnails, NativeCatalogBrowserModel& catalog,
        const std::function<bool()>& clearSavedCameraViews = {},
        runtime::LanguageSetting* language = nullptr,
        runtime::TattoosPerRowSetting* tattoosPerRow = nullptr,
        runtime::ThumbnailTierSetting* thumbnailTier = nullptr,
        runtime::LivePreviewSetting* livePreview = nullptr,
        NativeSlotWorkflowRuntime* slotRuntime = nullptr,
        NativeAssetAuditRuntime* assetAudit = nullptr,
        integrations::KeybindConflictBridge* keybindBridge = nullptr,
        HotkeyCaptureSession* hotkeyCaptureSession = nullptr,
        const LauncherIntegrationStatus* integrationsStatus = nullptr);
    static void renderFoundation(
        NativeSlotWorkflowModel& workflow,
        NativeSlotWorkflowRuntime& slotRuntime,
        NativeCatalogBrowserModel& catalog,
        NativeThumbnailRuntime& thumbnails,
        runtime::MenuSide side,
        const std::function<void(std::uint32_t, BrowserCameraPointerInput)>& cameraIntent,
        const std::function<void()>& close,
        runtime::MenuSideSetting* panSettings = nullptr,
        const std::function<std::optional<BrowserCameraPan>()>& currentPan = {},
        runtime::ThumbnailBackgroundSetting* backgroundSetting = nullptr,
        runtime::TattoosPerRowSetting* tattoosPerRow = nullptr,
        runtime::ThumbnailTierSetting* thumbnailTier = nullptr,
        runtime::ThumbnailCacheSetting* cacheSetting = nullptr,
        reactive::ReactiveTattooCoordinator* reactiveCoordinator = nullptr);

private:
    MenuFrameworkBindings bindings_;
    std::string section_;
};

}  // namespace stui::native
