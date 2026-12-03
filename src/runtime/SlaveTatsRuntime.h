#pragma once

#include "core/ITattooRuntime.h"
#include "runtime/OverlaySlotConfiguration.h"
#include "runtime/TattooLoadoutOrchestration.h"
#include "runtime/CatalogPreviewRuntimeSession.h"
#include "runtime/SlaveTatsNgApiAdapter.h"
#include "JContainers/jc_interface.h"
#include "SlaveTatsNG_Interface.h"

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace stui::runtime {

using AppliedTattooHandleQueryResult =
    std::expected<std::vector<std::int32_t>, core::ServiceError>;

struct SlaveTatsAppearanceBindings {
    std::function<void*(std::uint32_t)> resolveActor;
    std::function<bool(void*)> isActor3DLoaded;
    std::function<AppliedTattooHandleQueryResult(void*)> queryAppliedTattooHandles;
    std::function<void(std::int32_t, const char*, std::int32_t)> setTattooInt;
    std::function<std::int32_t(std::int32_t, const char*, std::int32_t)> getTattooInt;
    std::function<void(std::int32_t, const char*, float)> setTattooFloat;
    std::function<float(std::int32_t, const char*, float)> getTattooFloat;
    std::function<void(std::int32_t, const char*, const char*)> setTattooString;
    std::function<std::string(std::int32_t, const char*, const char*)> getTattooString;
    std::function<void(void*, const char*, std::int32_t)> setActorInt;
    std::function<std::int32_t(void*, const char*, std::int32_t)> getActorInt;
    // Test seam: "synchronize was requested". Not a raw NG signature.
    std::function<bool(void*, bool)> synchronizeTattoos;
};

class SlaveTatsRuntime final :
    public core::ITattooRuntime,
    private ITattooLoadoutBackend {
public:
    static constexpr int latentAddMaxAttempts = 30;

    SlaveTatsRuntime() = default;
    explicit SlaveTatsRuntime(SlaveTatsAppearanceBindings appearanceBindings) :
        m_appearanceBindings(std::move(appearanceBindings)) {}

    void bindSlaveTats(const slavetats::interface::Addresses* api) noexcept;
    void bindSlaveTatsV2(const slavetats::interface_v2::Addresses* api) noexcept;
    void noteSlaveTatsVersionMismatch(std::uint32_t version) noexcept;
    [[nodiscard]] bool bindJContainers(const jc::root_interface* root);
    void bindCatalogPreview(CatalogPreviewVisualBindings bindings);
    void invalidateCatalogPreview() noexcept;

    [[nodiscard]] bool apiAvailable() const noexcept override;
    [[nodiscard]] bool jContainersReady() const noexcept override;
    [[nodiscard]] std::uint32_t apiVersion() const noexcept;
    [[nodiscard]] const slavetats::interface::Addresses* api() const noexcept;
    [[nodiscard]] bool hasLatentApply() const noexcept;
    // nullopt = still waiting; value = finished (success or error).
    [[nodiscard]] std::optional<core::ApplyTattooResult> pollLatentApply();
    [[nodiscard]] bool hasLatentLoadoutRestore() const noexcept;
    // nullopt = still waiting; value = finished (success or error).
    [[nodiscard]] std::optional<core::RestoreTattooLoadoutResult> pollLatentLoadoutRestore();
    void finalizeCatalogPreviewAfterLatent(bool success) noexcept;

    core::TattooQueryResult queryAvailable(std::string_view domain) override;
    core::TattooSlotsResult querySlots(std::uint32_t actorFormId, core::TattooArea area) override;
    core::ApplyTattooResult applyToSlot(const core::ApplyTattooRequest& request) override;
    core::RemoveTattooResult removeFromSlot(const core::RemoveTattooRequest& request) override;
    core::UpdateTattooAppearanceResult updateAppearance(
        const core::UpdateTattooAppearanceRequest& request) override;
    core::SetTattooLockedResult setTattooLocked(
        const core::SetTattooLockedRequest& request) override;
    core::CatalogPreviewBeginResult beginCatalogPreview(
        const core::CatalogPreviewBeginRequest& request) override;
    core::CatalogPreviewPaintResult paintCatalogPreview(
        const core::CatalogPreviewPaintRequest& request) override;
    core::CatalogPreviewRestoreResult restoreCatalogPreview(
        const core::CatalogPreviewRestoreRequest& request) override;
    core::CatalogPreviewCommitResult commitCatalogPreview(
        const core::CatalogPreviewCommitRequest& request) override;
    core::CaptureTattooLoadoutResult captureLoadout(
        const core::CaptureTattooLoadoutRequest& request) override;
    core::PreviewTattooLoadoutResult previewLoadout(
        const core::PreviewTattooLoadoutRequest& request) override;
    core::RestoreTattooLoadoutResult restoreLoadout(
        const core::RestoreTattooLoadoutRequest& request) override;
    core::RestoreTattooLoadoutResult retryLoadoutSynchronization(
        const core::RetryTattooLoadoutSynchronizationRequest& request) override;

private:
    struct LatentApplyState {
        core::ApplyTattooRequest request;
        int attempts{};
        std::string area;
        std::string section;
        std::string name;
        // Keep the queued template alive/unreverted until SlaveTatsNG process_frame runs.
        int appearanceTattoo{};
        int appearanceColor{};
        float appearanceInvertedAlpha{};
        bool ownsApplyAvailablePool{};
        // Reject the pre-queue occupant when re-applying the same section/name.
        std::optional<std::int32_t> priorSlotHandle;
    };

    struct PendingLoadoutAdd {
        core::TattooLoadoutPlanAction action;
        std::string area;
        int attempts{};
        int appearanceTattoo{};
        int appearanceColor{};
        float appearanceInvertedAlpha{};
        bool ownsApplyAvailablePool{};
        std::optional<std::int32_t> priorSlotHandle;
    };

    struct PendingRollback {
        core::TattooLoadoutPlan plan;
        core::TattooLoadoutRollbackSnapshot snapshot;
        std::size_t areaIndex{};
        std::size_t slotIndex{};
        bool finishCurrentSlotMetadata{};
    };

    [[nodiscard]] void* resolveLoadedActor(std::uint32_t actorFormId) const;
    core::TattooSlotsResult querySlotsForActor(
        std::uint32_t actorFormId,
        core::TattooArea area,
        void* actorHandle);
    core::TattooLoadoutPlanResult preflight(
        const core::PreviewTattooLoadoutRequest& request) override;
    std::expected<core::TattooLoadoutRollbackSnapshot, core::ServiceError>
        captureRollback(const core::TattooLoadoutPlan& plan) override;
    std::expected<TattooLoadoutActionProgress, core::ServiceError> applyAction(
        const core::TattooLoadoutPlanAction& action) override;
    std::expected<TattooLoadoutActionProgress, core::ServiceError> resumePausedAction() override;
    void abandonLatentLoadoutWork() override;
    bool synchronize(std::uint32_t actorFormId) override;
    core::TattooLoadoutVerification verifyForward(
        const core::TattooLoadoutPlan& plan) override;
    std::expected<TattooLoadoutActionProgress, core::ServiceError> applyRollback(
        const core::TattooLoadoutPlan& plan,
        const core::TattooLoadoutRollbackSnapshot& snapshot) override;
    core::TattooLoadoutVerification verifyRollback(
        const core::TattooLoadoutRollbackSnapshot& snapshot) override;

    [[nodiscard]] std::optional<std::int32_t> matchingSlotHandle(
        RE::Actor* actor,
        const char* area,
        int slot,
        std::string_view section,
        std::string_view name) const;
    [[nodiscard]] core::ApplyTattooResult finishApplyAfterAdd(
        const core::ApplyTattooRequest& request,
        RE::Actor* actor,
        std::optional<std::int32_t> readyHandle);
    [[nodiscard]] std::expected<void, core::ServiceError> writeLoadoutAppearance(
        RE::Actor* actor,
        std::int32_t runtimeHandle,
        const core::TattooLoadoutEntry& desired);
    void clearLatentApply() noexcept;
    void clearPendingLoadoutAdd() noexcept;
    void clearPendingRollback() noexcept;
    [[nodiscard]] std::optional<core::RestoreTattooLoadoutResult> pollPendingRollback();
    [[nodiscard]] std::expected<TattooLoadoutActionProgress, core::ServiceError>
        applyRollbackFrom(
            const core::TattooLoadoutPlan& plan,
            const core::TattooLoadoutRollbackSnapshot& snapshot,
            std::size_t areaIndex,
            std::size_t slotIndex);

    SlaveTatsNgApiAdapter m_adapter;
    const slavetats::interface::Addresses* m_api{nullptr};
    std::uint32_t m_apiVersion{0};
    bool m_jContainersReady{false};
    OverlaySlotConfiguration m_slotConfiguration;
    std::optional<SlaveTatsAppearanceBindings> m_appearanceBindings;
    std::optional<LatentApplyState> m_latentApply;
    std::optional<PendingLoadoutAdd> m_pendingLoadoutAdd;
    std::optional<PendingRollback> m_pendingRollback;
    std::optional<TattooLoadoutExecution> m_loadoutExecution;
    TattooLoadoutRetryRegistry m_loadoutRetries;
    std::uint32_t m_loadoutActorFormId{};
    std::unique_ptr<CatalogPreviewRuntimeSession> m_catalogPreview;
};

}  // namespace stui::runtime
