#include "pch.h"
#include "SlaveTatsNG_Interface.h"
#include "repository/TattooCatalogStore.h"
#include "native/NativeMenu.h"
#include "native/CatalogPreviewProbe.h"
#include "native/BrowserCameraCoordinator.h"
#include "native/SkyrimBrowserCameraPort.h"
#include "native/FlickLauncher.h"
#include "native/OfficialFlickPort.h"
#include "native/NativeCatalogBrowserModel.h"
#include "native/NativeSlotWorkflowModel.h"
#include "native/NativeSlotWorkflowRuntime.h"
#include "native/NearbyActorProvider.h"
#include "native/D3D11NativeThumbnailSource.h"
#include "native/CacheBuildPerfLog.h"
#include "native/NativeThumbnailRuntime.h"
#include "native/NativeAssetAuditRuntime.h"
#include "native/OfficialMenuFrameworkAdapter.h"
#include "native/LauncherHotkeyPresentation.h"
#include "integrations/SLOArousedProvider.h"
#include "integrations/KeybindConflictBridge.h"
#include "integrations/SkyrimKeybindRuntime.h"
#include "reactive/ReactiveTattooCoordinator.h"
#include "runtime/ApplicationRuntime.h"
#include "runtime/SlaveTatsNgInterface.h"
#include "runtime/SkeeCapabilityProbe.h"
#include "runtime/SkyrimCatalogPreviewBindings.h"
#include "runtime/AppearancePresetStore.h"
#include "runtime/TattooLoadoutStore.h"
#include "runtime/HotkeyBinding.h"
#include "runtime/LanguageSetting.h"
#include "runtime/MenuSideSetting.h"
#include "runtime/ThumbnailCacheSetting.h"
#include "runtime/ThumbnailTierSetting.h"
#include "runtime/TattoosPerRowSetting.h"
#include "runtime/ThumbnailBackgroundSetting.h"
#include "runtime/LivePreviewSetting.h"
#include "native/BrowserCameraPreferenceStore.h"
#include "runtime/PluginConfigFile.h"
#include "runtime/FavoriteStore.h"
#include "runtime/RecentTattooStore.h"
#include "SKSEMenuFramework.h"
#define SMOOTHCAM_API_COMMONLIB
#include "SmoothCamAPI.h"
#include "textures/ExactStreamReader.h"
#include "textures/ScheduledTextureArchiveReader.h"

#define interface __STRUCT__
#include <dxgi1_4.h>
#undef interface
#include <psapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>

using namespace stui;

// ── Config (SlaveTatsUI.json) ─────────────────────────────────────────────────
namespace {

repository::TattooCatalogStore g_tattooCatalogStore;
// Declared after the store so pending scans join before store destruction.
std::unique_ptr<native::NativeThumbnailWorker> g_catalogWorker;
runtime::ApplicationRuntime g_applicationRuntime;
runtime::skee::OverrideInterface* g_externalProbeInterface{};
native::NativeCatalogBrowserModel g_nativeCatalogBrowser(
    [] { return g_tattooCatalogStore.snapshot(); });
native::NativeSlotWorkflowModel g_nativeSlotWorkflow(g_nativeCatalogBrowser);
std::shared_ptr<runtime::PluginConfigFile> g_pluginConfig;
std::filesystem::path g_thumbnailDiskCacheDirectory;
std::filesystem::path g_assetAuditReportPath;
std::unique_ptr<native::NativeAssetAuditRuntime> g_nativeAssetAuditRuntime;
std::unique_ptr<runtime::FavoriteStore> g_favoriteStore;
std::unique_ptr<runtime::RecentTattooStore> g_recentTattooStore;
std::unique_ptr<runtime::AppearancePresetStore> g_appearancePresetStore;
std::unique_ptr<runtime::TattooLoadoutStore> g_tattooLoadoutStore;
integrations::SkyrimSloArousedProvider g_sloArousedProvider;
std::unique_ptr<integrations::KeybindConflictBridge> g_keybindConflictBridge;
std::unique_ptr<reactive::ReactiveTattooCoordinator> g_reactiveCoordinator;
std::atomic_bool g_reactiveEditOrPreviewPaused{};
constexpr std::uint32_t kCoSaveUniqueId = 0x53545549u;            // 'STUI'
constexpr std::uint32_t kCoSaveReactiveRecordType = 0x52454143u;  // 'REAC'
constexpr std::uint32_t kCoSaveReactiveRecordVersion = 1u;

void notifyReactivePlayerMutation(std::uint32_t actorFormId) {
    if (actorFormId == reactive::kPlayerActorFormId && g_reactiveCoordinator) {
        g_reactiveCoordinator->invalidateBaselines();
    }
}
native::NativeSlotWorkflowRuntime g_nativeSlotWorkflowRuntime(
    g_nativeSlotWorkflow,
    native::NearbyActorRuntimeTag{},
    [] { return native::scanNearbyActors(); },
    [](std::uint32_t actorFormId, core::TattooArea area) {
        auto result = g_applicationRuntime.service().querySlots(actorFormId, area);
        if (result) {
            native::logCatalogPreviewNodeCapabilities(*result);
            try {
                runtime::collectExternalTextures(*result, g_externalProbeInterface);
            } catch (...) {
                for (auto& slot : result->slots) slot.externalThumbnail.reset();
                logger::warn("SlaveTatsUI: external thumbnail metadata unavailable");
            }
        }
        return result;
    },
    [](const core::ApplyTattooRequest& request) {
        auto result = g_applicationRuntime.service().applyToSlot(request);
        if (result) notifyReactivePlayerMutation(request.actorFormId);
        return result;
    },
    [](const core::RemoveTattooRequest& request) {
        auto result = g_applicationRuntime.service().removeFromSlot(request);
        if (result) notifyReactivePlayerMutation(request.actorFormId);
        return result;
    },
    [](const core::UpdateTattooAppearanceRequest& request) {
        auto result = g_applicationRuntime.service().updateAppearance(request);
        if (result) notifyReactivePlayerMutation(request.actorFormId);
        return result;
    },
    [](const core::SetTattooLockedRequest& request) {
        return g_applicationRuntime.service().setTattooLocked(request);
    },
    [](native::NativeSlotTask task) {
        auto* taskInterface = SKSE::GetTaskInterface();
        if (!taskInterface) {
            throw std::runtime_error("SKSE task interface unavailable");
        }
        taskInterface->AddTask(std::move(task));
    },
    [] { return std::chrono::steady_clock::now(); },
    [](const repository::FavoriteIdentity& identity, bool enabled) {
        if (!g_favoriteStore) {
            return runtime::FavoriteResult(std::unexpected(runtime::ConfigError{
                .message = "Favorite storage is unavailable."}));
        }
        return g_favoriteStore->setFavorite(identity, enabled);
    },
    [] {
        if (!g_recentTattooStore) {
            return runtime::RecentTattooResult(std::unexpected(runtime::ConfigError{
                .message = "Recent tattoo storage is unavailable."}));
        }
        return g_recentTattooStore->load();
    },
    [](const repository::RecentTattooIdentity& identity) {
        if (!g_recentTattooStore) {
            return runtime::RecentTattooResult(std::unexpected(runtime::ConfigError{
                .message = "Recent tattoo storage is unavailable."}));
        }
        return g_recentTattooStore->record(identity);
    },
    [](const native::AppearancePresetTicket& ticket) {
        if (!g_appearancePresetStore) {
            return runtime::AppearancePresetResult(std::unexpected(runtime::ConfigError{
                .message = "Appearance preset storage is unavailable."}));
        }
        switch (ticket.kind) {
        case native::AppearancePresetRequestKind::load:
            return g_appearancePresetStore->load();
        case native::AppearancePresetRequestKind::create:
            if (ticket.preset) return g_appearancePresetStore->create(*ticket.preset);
            break;
        case native::AppearancePresetRequestKind::overwrite:
            if (ticket.preset) return g_appearancePresetStore->overwrite(*ticket.preset);
            break;
        case native::AppearancePresetRequestKind::rename:
            if (ticket.preset) {
                return g_appearancePresetStore->rename(
                    ticket.existingName, ticket.preset->name);
            }
            break;
        case native::AppearancePresetRequestKind::erase:
            return g_appearancePresetStore->erase(ticket.existingName);
        }
        return runtime::AppearancePresetResult(std::unexpected(runtime::ConfigError{
            .message = "Appearance preset request is incomplete."}));
    },
    [](const native::TattooLoadoutStoreTicket& ticket) {
        if (!g_tattooLoadoutStore) {
            return runtime::TattooLoadoutResult(std::unexpected(runtime::ConfigError{
                .message = "Loadout storage is unavailable."}));
        }
        switch (ticket.kind) {
        case native::TattooLoadoutRequestKind::load: return g_tattooLoadoutStore->load();
        case native::TattooLoadoutRequestKind::create:
            if (ticket.loadout) return g_tattooLoadoutStore->create(*ticket.loadout);
            break;
        case native::TattooLoadoutRequestKind::overwrite:
            if (ticket.loadout) return g_tattooLoadoutStore->overwrite(*ticket.loadout);
            break;
        case native::TattooLoadoutRequestKind::rename:
            if (ticket.loadout) return g_tattooLoadoutStore->rename(ticket.existingName, ticket.loadout->name);
            break;
        case native::TattooLoadoutRequestKind::erase: return g_tattooLoadoutStore->erase(ticket.existingName);
        }
        return runtime::TattooLoadoutResult(std::unexpected(runtime::ConfigError{
            .message = "Loadout request is incomplete."}));
    },
    [](const core::CaptureTattooLoadoutRequest& request) {
        return g_applicationRuntime.service().captureLoadout(request);
    },
    [](const core::PreviewTattooLoadoutRequest& request) {
        return g_applicationRuntime.service().previewLoadout(request);
    },
    [](const core::RestoreTattooLoadoutRequest& request) {
        auto result = g_applicationRuntime.service().restoreLoadout(request);
        if (result) notifyReactivePlayerMutation(request.actorFormId);
        return result;
    },
    [](const core::RetryTattooLoadoutSynchronizationRequest& request) {
        return g_applicationRuntime.service().retryLoadoutSynchronization(request);
    },
    [] { return native::scanLoadedActors(); },
    [](const core::CatalogPreviewBeginRequest& request) {
        return g_applicationRuntime.service().beginCatalogPreview(request);
    },
    [](const core::CatalogPreviewPaintRequest& request) {
        auto result = g_applicationRuntime.service().paintCatalogPreview(request);
        logger::debug("[CatalogPreviewTrace] paint actor={:08X} slot={} candidate='{}' result={}",
            request.context.actorFormId, request.context.slot,
            request.candidate ? request.candidate->name : std::string("<restore>"),
            result ? "ok" : "failed");
        if (!result) {
            logger::warn(
                "SlaveTatsUI: catalog preview failed (actor={:08X} slot={} candidate='{}' texture='{}'): {}",
                request.context.actorFormId,
                request.context.slot,
                native::sanitizeForLog(
                    request.candidate ? request.candidate->name : std::string("<restore>")),
                native::sanitizeForLog(
                    request.candidate ? request.candidate->texturePath : std::string{}),
                native::sanitizeForLog(result.error().message));
        }
        return result;
    },
    [](const core::CatalogPreviewRestoreRequest& request) {
        auto result = g_applicationRuntime.service().restoreCatalogPreview(request);
        if (!result) {
            logger::warn("SlaveTatsUI: catalog preview restore failed: {}", result.error().message);
        }
        return result;
    },
    [](const core::CatalogPreviewCommitRequest& request) {
        auto result = g_applicationRuntime.service().commitCatalogPreview(request);
        if (result) notifyReactivePlayerMutation(request.context.actorFormId);
        return result;
    });

void logMemoryStats(std::string_view event);

namespace {
struct LatentApplyHookInstaller {
    LatentApplyHookInstaller() {
        g_nativeSlotWorkflowRuntime.setCatalogPreviewInvalidateHook(
            [] { g_applicationRuntime.runtime().invalidateCatalogPreview(); });
        g_nativeSlotWorkflowRuntime.setApplyLatentHooks(
            [] { return g_applicationRuntime.runtime().hasLatentApply(); },
            [] { return g_applicationRuntime.runtime().pollLatentApply(); });
        g_nativeSlotWorkflowRuntime.setLoadoutLatentHooks(
            [] { return g_applicationRuntime.runtime().hasLatentLoadoutRestore(); },
            [] { return g_applicationRuntime.runtime().pollLatentLoadoutRestore(); });
    }
} g_latentApplyHookInstaller;

native::CacheBuildPerfLog g_cacheBuildPerfLog(
    [](const native::CacheBuildPerfLog::ItemSample& sample) {
        logger::info(
            "SlaveTatsUI cache-build sample path='{}' ms queue={:.1f} diskLookup={:.1f} "
            "resolve={:.1f} decode={:.1f} resize={:.1f} encode={:.1f} store={:.1f}",
            native::sanitizeForLog(sample.path),
            sample.hasQueueWait ? sample.queueWait : -1.0,
            sample.hasDiskLookup ? sample.diskLookup : -1.0,
            sample.hasResolve ? sample.resolve : -1.0,
            sample.hasDecode ? sample.decode : -1.0,
            sample.hasResize ? sample.resize : -1.0,
            sample.hasEncode ? sample.encode : -1.0,
            sample.hasStore ? sample.store : -1.0);
    },
    [](const native::CacheBuildPerfLog::BuildSummary& summary) {
        logger::info(
            "SlaveTatsUI cache-build summary completed={} failed={} cancelled={} "
            "items_timed={} avg_ms queue={:.1f} diskLookup={:.1f} resolve={:.1f} "
            "decode={:.1f} resize={:.1f} encode={:.1f} store={:.1f}",
            summary.status.completed,
            summary.status.failed,
            summary.status.cancelled,
            summary.itemsTimed,
            summary.avgQueueWait,
            summary.avgDiskLookup,
            summary.avgResolve,
            summary.avgDecode,
            summary.avgResize,
            summary.avgEncode,
            summary.avgStore);
        logMemoryStats("cache-build-summary");
        if (auto log = spdlog::default_logger()) {
            log->flush();
        }
    });
}

std::unique_ptr<native::NativeThumbnailRuntime> makeUnavailableNativeThumbnailRuntime(
    std::filesystem::path textureRoot = {}) {
    auto source = std::make_unique<native::D3D11NativeThumbnailSource>(
        std::move(textureRoot),
        nullptr,
        12,
        std::chrono::minutes(2),
        textures::TextureArchiveReader{});
    return std::make_unique<native::NativeThumbnailRuntime>(
        std::move(source),
        [](native::NativeThumbnailTask) {},
        [] { return textures::TextureCacheClock::now(); });
}

std::unique_ptr<native::NativeThumbnailRuntime> g_nativeThumbnailRuntime =
    makeUnavailableNativeThumbnailRuntime();

struct ProcessMemorySnapshot {
    bool ramAvailable{};
    std::uint64_t ramWorkingSetBytes{};
    std::uint64_t ramPrivateBytes{};
    bool vramAvailable{};
    std::uint64_t vramUsedBytes{};
    std::uint64_t vramBudgetBytes{};
};

ProcessMemorySnapshot queryProcessMemorySnapshot() noexcept {
    ProcessMemorySnapshot snapshot{};
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        snapshot.ramAvailable = true;
        snapshot.ramWorkingSetBytes = pmc.WorkingSetSize;
        snapshot.ramPrivateBytes = pmc.PrivateUsage;
    }
    auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
    auto* const device = renderer
        ? reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder)
        : nullptr;
    if (device && (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) == 0) {
        IDXGIDevice* dxgiDevice = nullptr;
        if (SUCCEEDED(device->QueryInterface(__uuidof(IDXGIDevice),
                reinterpret_cast<void**>(&dxgiDevice))) && dxgiDevice) {
            IDXGIAdapter* adapter = nullptr;
            if (SUCCEEDED(dxgiDevice->GetAdapter(&adapter)) && adapter) {
                IDXGIAdapter3* adapter3 = nullptr;
                if (SUCCEEDED(adapter->QueryInterface(__uuidof(IDXGIAdapter3),
                        reinterpret_cast<void**>(&adapter3))) && adapter3) {
                    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
                    if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(
                            0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
                        snapshot.vramAvailable = true;
                        snapshot.vramUsedBytes = info.CurrentUsage;
                        snapshot.vramBudgetBytes = info.Budget;
                    }
                    adapter3->Release();
                }
                adapter->Release();
            }
            dxgiDevice->Release();
        }
    }
    return snapshot;
}

void logMemoryStats(std::string_view event) {
    constexpr double kBytesPerMiB = 1024.0 * 1024.0;
    const auto proc = queryProcessMemorySnapshot();
    const auto thumb = g_nativeThumbnailRuntime
        ? g_nativeThumbnailRuntime->memoryStats()
        : native::NativeThumbnailMemoryStats{};
    const auto ramWs = proc.ramAvailable
        ? std::format("{:.1f}MiB", static_cast<double>(proc.ramWorkingSetBytes) / kBytesPerMiB)
        : std::string("n/a");
    const auto ramPrivate = proc.ramAvailable
        ? std::format("{:.1f}MiB", static_cast<double>(proc.ramPrivateBytes) / kBytesPerMiB)
        : std::string("n/a");
    const auto vramUsed = proc.vramAvailable
        ? std::format("{:.1f}MiB", static_cast<double>(proc.vramUsedBytes) / kBytesPerMiB)
        : std::string("n/a");
    const auto vramBudget = proc.vramAvailable
        ? std::format("{:.1f}MiB", static_cast<double>(proc.vramBudgetBytes) / kBytesPerMiB)
        : std::string("n/a");
    const auto cacheMax = thumb.gpuCache.maxBytes == SIZE_MAX
        ? std::string("unbounded")
        : std::format("{:.1f}MiB", static_cast<double>(thumb.gpuCache.maxBytes) / kBytesPerMiB);
    logger::info(
        "SlaveTatsUI [MemoryStats] event={} ram_ws={} ram_private={} vram_used={} vram_budget={} "
        "gpu_cache={:.2f}MiB/{} (entries={}/{}, peak={:.2f}MiB, hits={}, misses={}, evict={}, prune={}, clears={}) "
        "pinned={:.2f}MiB ({}) disk={:.2f}MiB",
        event,
        ramWs,
        ramPrivate,
        vramUsed,
        vramBudget,
        static_cast<double>(thumb.gpuCache.bytes) / kBytesPerMiB,
        cacheMax,
        thumb.gpuCache.entries,
        thumb.gpuCache.capacity,
        static_cast<double>(thumb.gpuCache.peakBytes) / kBytesPerMiB,
        thumb.gpuCache.hits,
        thumb.gpuCache.misses,
        thumb.gpuCache.evictions,
        thumb.gpuCache.expiredPrunes,
        thumb.gpuCache.clears,
        static_cast<double>(thumb.pinnedViews.bytes) / kBytesPerMiB,
        thumb.pinnedViews.entries,
        static_cast<double>(thumb.diskCacheBytes) / kBytesPerMiB);
}
bool g_nativeThumbnailRuntimeUnavailableLogged{};
native::NativeMenu* g_nativeMenu{};
native::SkyrimBrowserCameraPort g_browserCameraPort;
native::BrowserCameraCoordinator g_browserCameraCoordinator(
    g_browserCameraPort,
    [](native::BrowserCameraCoordinator::Task task) {
        auto* taskInterface = SKSE::GetTaskInterface();
        if (!taskInterface) throw std::runtime_error("SKSE task interface unavailable");
        taskInterface->AddTask(std::move(task));
    });
native::FlickLauncher* g_flickLauncher{};
std::unique_ptr<runtime::HotkeyBinding> g_hotkeyBinding;
std::unique_ptr<runtime::LanguageSetting> g_languageSetting;
std::unique_ptr<runtime::MenuSideSetting> g_menuSideSetting;
std::unique_ptr<runtime::ThumbnailCacheSetting> g_thumbnailCacheSetting;
std::unique_ptr<runtime::ThumbnailTierSetting> g_thumbnailTierSetting;
std::unique_ptr<runtime::TattoosPerRowSetting> g_tattoosPerRowSetting;
std::unique_ptr<runtime::ThumbnailBackgroundSetting> g_thumbnailBackgroundSetting;
std::unique_ptr<runtime::LivePreviewSetting> g_livePreviewSetting;
std::shared_ptr<native::BrowserCameraPreferenceStore> g_browserCameraPreferences;
SKSEMenuFramework::Model::InputEvent* g_hotkeyInputEvent{};
SKSEMenuFramework::Model::Event* g_menuLifecycleEvent{};
native::HotkeyCaptureSession g_hotkeyCaptureSession;
std::atomic<bool> g_smoothCamReady{false};

}  // namespace

// ── Input handler ─────────────────────────────────────────────────────────────

bool __stdcall onMenuHotkeyInput(RE::InputEvent* event) {
    if (g_nativeMenu) g_nativeMenu->syncWindowState();
    if (!event || !g_hotkeyBinding || !g_nativeMenu) {
        return false;
    }
    const auto* button = event->AsButtonEvent();
    if (!button) {
        return false;
    }
    if (g_hotkeyCaptureSession.isCapturing()) {
        if (event->GetDevice() == RE::INPUT_DEVICE::kKeyboard) {
            if (button->IsDown()) {
                g_hotkeyCaptureSession.submitKeyboardScanCode(button->GetIDCode());
            }
            return true;
        }
        return false;
    }
    auto* ui = RE::UI::GetSingleton();
    const bool canOpen = ui &&
        !ui->GameIsPaused() &&
        !ui->IsItemMenuOpen() &&
        !ui->IsModalMenuOpen() &&
        !ui->IsApplicationMenuOpen() &&
        !ui->IsMenuOpen(RE::Console::MENU_NAME) &&
        !ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME);
    return g_nativeMenu->handleFrameworkHotkey(
        event->GetDevice() == RE::INPUT_DEVICE::kKeyboard,
        button->IsDown(),
        g_hotkeyBinding->matches(button->GetIDCode()),
        canOpen);
}

void __stdcall onMenuLifecycleEvent(SKSEMenuFramework::Model::EventType event) {
    if (event == SKSEMenuFramework::Model::kBeforeRender ||
        event == SKSEMenuFramework::Model::kAfterRender ||
        event == SKSEMenuFramework::Model::kCloseMenu) {
        if (g_nativeMenu) g_nativeMenu->syncWindowState();
    }
}

// ── SKSE message handlers ─────────────────────────────────────────────────────

static void onSKSEMessage(SKSE::MessagingInterface::Message* msg) {
    switch (msg->type) {
    case SKSE::MessagingInterface::kPreLoadGame:
    case SKSE::MessagingInterface::kNewGame:
        if (g_nativeMenu) g_nativeMenu->close();
        g_reactiveEditOrPreviewPaused.store(false, std::memory_order_release);
        if (g_reactiveCoordinator) g_reactiveCoordinator->onGameSessionReset();
        if (g_nativeThumbnailRuntime) {
            const auto stats = g_nativeThumbnailRuntime->memoryStats();
            if (stats.gpuCache.entries > 0 || stats.pinnedViews.entries > 0) {
                g_nativeThumbnailRuntime->releaseGpuCache();
                logMemoryStats("game-load-release");
            }
        }
        g_browserCameraCoordinator.resetGameSession();
        g_applicationRuntime.runtime().invalidateCatalogPreview();
        g_nativeSlotWorkflowRuntime.invalidateCatalogPreview();
        break;
    case SKSE::MessagingInterface::kPostLoadGame:
        if (g_reactiveCoordinator) g_reactiveCoordinator->invalidateBaselines();
        break;
    case SKSE::MessagingInterface::kPostLoad:
        if (auto* messaging = SKSE::GetMessagingInterface()) {
            const bool registered = SmoothCamAPI::RegisterInterfaceLoaderCallback(
                messaging, [](void* instance, SmoothCamAPI::InterfaceVersion version) {
                    g_browserCameraPort.setSmoothCamInterface(
                        instance, static_cast<int>(version) + 1);
                    g_smoothCamReady.store(instance != nullptr, std::memory_order_release);
                    logger::info("SlaveTatsUI: SmoothCam camera interface V{} available",
                        static_cast<int>(version) + 1);
                });
            if (!registered) {
                logger::info("SlaveTatsUI: SmoothCam interface unavailable");
            }
        }
        if (g_flickLauncher && g_nativeMenu && g_nativeMenu->isRegistered()) {
            if (g_flickLauncher->registerTool()) {
                logger::info("SlaveTatsUI: FLICK launcher registered");
            } else {
                logger::info("SlaveTatsUI: FLICK unavailable; Menu Framework remains available");
            }
        }
        break;
    case SKSE::MessagingInterface::kPostPostLoad:
        if (auto* messaging = SKSE::GetMessagingInterface()) {
            stui::runtime::skee::InterfaceExchange exchange;
            const bool dispatched = messaging->Dispatch(
                stui::runtime::skee::exchangeMessage,
                &exchange, sizeof(exchange), "skee");
            auto* interface = dispatched
                ? stui::runtime::skee::queryOverrideInterface(exchange.interfaceMap)
                : nullptr;
            const auto capability = !dispatched
                ? stui::runtime::skee::OverrideCapability::dispatchFailed
                : !exchange.interfaceMap
                    ? stui::runtime::skee::OverrideCapability::mapUnavailable
                    : interface
                        ? stui::runtime::skee::OverrideCapability::version2Detected
                        : stui::runtime::skee::OverrideCapability::interfaceUnavailable;
            g_externalProbeInterface = interface;
            if (interface) {
                g_applicationRuntime.runtime().bindCatalogPreview(
                    stui::runtime::makeSkyrimCatalogPreviewBindings(interface));
            }
            logger::info("[CatalogPreview] SKEE Override probe result={} (v2Detected={}); typed nonpersistent backend bound={}",
                static_cast<int>(capability),
                capability == stui::runtime::skee::OverrideCapability::version2Detected,
                interface != nullptr);
            if (g_sloArousedProvider.probe()) {
                logger::info(
                    "SlaveTatsUI [Reactive] SLO Aroused NG detected (interfaceVersion={}, modVersion={}, dynamicEffects={})",
                    g_sloArousedProvider.interfaceVersion(),
                    g_sloArousedProvider.modVersion(),
                    g_sloArousedProvider.supportsDynamicEffects());
            } else {
                logger::info("SlaveTatsUI [Reactive] SLO Aroused NG not detected (optional)");
            }
            if (g_keybindConflictBridge) {
                if (auto* kbiApi = integrations::probeKeybindInspectorApi(messaging);
                    kbiApi && g_keybindConflictBridge->attachExternalApi(kbiApi)) {
                    logger::info(
                        "SlaveTatsUI [Keybind] linked KeybindInspector API v{} (Tier 2)",
                        kbiApi->version);
                    if (g_hotkeyBinding) {
                        g_keybindConflictBridge->notifyHotkeyChanged(g_hotkeyBinding->key());
                    }
                } else {
                    logger::info(
                        "SlaveTatsUI [Keybind] KeybindInspector not detected; using embedded Tier 1 passive scanner");
                }
            }
            (void)SmoothCamAPI::RequestInterface(
                messaging, SmoothCamAPI::InterfaceVersion::V3);
        }
        break;
    case SKSE::MessagingInterface::kDataLoaded:
        // Initialize the thumbnail runtime before starting the async catalog scan so
        // g_nativeThumbnailRuntime is immutable before catalog completion tasks run.
        {
            std::array<wchar_t, 32768> executablePath{};
            const DWORD pathLength = GetModuleFileNameW(
                nullptr, executablePath.data(), static_cast<DWORD>(executablePath.size()));
            const auto textureRoot = pathLength == 0 || pathLength >= executablePath.size()
                ? std::filesystem::path{}
                : std::filesystem::path(
                      executablePath.data(), executablePath.data() + pathLength).parent_path() /
                      L"Data" / L"textures" / L"actors" / L"character" / L"slavetats";
            auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
            auto* taskInterface = SKSE::GetTaskInterface();
            // CommonLib's REX declaration and the DirectX SDK declaration describe the same COM object.
            auto* const device = renderer
                ? reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder)
                : nullptr;

            if (textureRoot.empty() || !device || !taskInterface ||
                (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) != 0) {
                g_nativeThumbnailRuntime = makeUnavailableNativeThumbnailRuntime(textureRoot);
                if (!g_nativeThumbnailRuntimeUnavailableLogged) {
                    logger::warn(
                        "SlaveTatsUI: native thumbnail runtime unavailable; rendering placeholders only");
                    g_nativeThumbnailRuntimeUnavailableLogged = true;
                }
            } else {
                auto archiveReader = std::make_shared<textures::ScheduledTextureArchiveReader>(
                    [taskInterface](auto task) { taskInterface->AddTask(std::move(task)); },
                    [](std::string_view resourcePath) {
                        const std::string path(resourcePath);
                        RE::BSResourceNiBinaryStream stream(path.c_str());
                        if (!stream.good()) {
                            return textures::TextureBytesResult(
                                std::unexpected(textures::TextureResolveError::notFound));
                        }
                        auto bytes = textures::readExactBytes(stream, stream.stream->totalSize);
                        if (!bytes) {
                            return textures::TextureBytesResult(
                                std::unexpected(textures::TextureResolveError::readFailed));
                        }
                        return textures::TextureBytesResult(std::move(*bytes));
                    });
                auto source = std::make_unique<native::D3D11NativeThumbnailSource>(
                    textureRoot,
                    device,
                    64,
                    std::chrono::minutes(2),
                    [archiveReader](std::string_view path) { return archiveReader->read(path); },
                    [](std::string_view texturePath, native::NativeThumbnailFailureStage stage) {
                        std::string_view stageName = "exception";
                        if (stage == native::NativeThumbnailFailureStage::resolve) {
                            stageName = "resolve";
                        } else if (stage == native::NativeThumbnailFailureStage::upload) {
                            stageName = "upload";
                        }
                        logger::warn(
                            "SlaveTatsUI: native thumbnail failed: path='{}', stage={}",
                            native::sanitizeForLog(texturePath),
                            stageName);
                    },
                    g_thumbnailDiskCacheDirectory,
                    [](std::string_view texturePath, native::NativeThumbnailTimingStage stage,
                        double elapsedMs) {
                        // Disk-cache Build samples are grouped under cache-build tags.
                        if (g_cacheBuildPerfLog.noteStage(texturePath, stage, elapsedMs)) {
                            return;
                        }
                        // Sample browse hotspots without flooding the SKSE log.
                        static std::atomic_uint64_t sample{};
                        const auto n = sample.fetch_add(1, std::memory_order_relaxed);
                        const bool interesting = elapsedMs >= 40.0 || (n % 50) == 0;
                        if (!interesting) return;
                        std::string_view stageName = "unknown";
                        switch (stage) {
                        case native::NativeThumbnailTimingStage::queueWait:
                            stageName = "queueWait";
                            break;
                        case native::NativeThumbnailTimingStage::diskLookup:
                            stageName = "diskLookup";
                            break;
                        case native::NativeThumbnailTimingStage::resolve:
                            stageName = "resolve";
                            break;
                        case native::NativeThumbnailTimingStage::decode:
                            stageName = "decode";
                            break;
                        case native::NativeThumbnailTimingStage::resize:
                            stageName = "resize";
                            break;
                        case native::NativeThumbnailTimingStage::encode:
                            stageName = "encode";
                            break;
                        case native::NativeThumbnailTimingStage::prepare:
                            stageName = "prepare";
                            break;
                        case native::NativeThumbnailTimingStage::upload:
                            stageName = "upload";
                            break;
                        case native::NativeThumbnailTimingStage::store:
                            stageName = "store";
                            break;
                        }
                        logger::info(
                            "SlaveTatsUI: thumbnail timing path='{}' stage={} ms={:.1f}",
                            native::sanitizeForLog(texturePath),
                            stageName,
                            elapsedMs);
                    });
                g_nativeThumbnailRuntime = std::make_unique<native::NativeThumbnailRuntime>(
                    std::move(source),
                    [taskInterface](native::NativeThumbnailTask task) {
                        taskInterface->AddTask(std::move(task));
                    },
                    [] { return textures::TextureCacheClock::now(); },
                    true,
                    g_cacheBuildPerfLog.makeBuildHooks());
                if (!g_nativeThumbnailRuntime->requestDiskCacheLimit(g_thumbnailCacheSetting->limitMiB())) {
                    logger::warn("SlaveTatsUI: could not schedule stored thumbnail disk cache limit");
                }
                logger::info(
                    "SlaveTatsUI: native thumbnail runtime initialized (capacity=64, vramCacheBudget=16MiB, requestedDiskCacheBudget={}MiB, ttl=2m)",
                    g_thumbnailCacheSetting->limitMiB());
            }
            native::NativeArchiveExistsBatch archiveExistsBatch;
            if (taskInterface) {
                archiveExistsBatch = [taskInterface](
                    std::span<const std::string> resourcePaths,
                    const std::atomic_bool& cancelRequested) {
                    std::vector<bool> exists(resourcePaths.size(), false);
                    constexpr std::size_t kBatchSize = 32;
                    for (std::size_t offset = 0; offset < resourcePaths.size(); offset += kBatchSize) {
                        if (cancelRequested.load(std::memory_order_acquire)) break;
                        const std::size_t count = std::min(kBatchSize, resourcePaths.size() - offset);
                        std::vector<std::string> chunk(
                            resourcePaths.begin() + static_cast<std::ptrdiff_t>(offset),
                            resourcePaths.begin() + static_cast<std::ptrdiff_t>(offset + count));
                        auto promise = std::make_shared<std::promise<std::vector<bool>>>();
                        auto future = promise->get_future();
                        taskInterface->AddTask([chunk = std::move(chunk), promise]() mutable {
                            std::vector<bool> batchResult(chunk.size(), false);
                            for (std::size_t i = 0; i < chunk.size(); ++i) {
                                RE::BSResourceNiBinaryStream stream(chunk[i].c_str());
                                batchResult[i] = stream.good();
                            }
                            promise->set_value(std::move(batchResult));
                        });
                        constexpr auto kMaxWait = std::chrono::seconds(5);
                        const auto deadline = std::chrono::steady_clock::now() + kMaxWait;
                        while (future.wait_for(std::chrono::milliseconds(50)) !=
                               std::future_status::ready) {
                            if (cancelRequested.load(std::memory_order_acquire) ||
                                std::chrono::steady_clock::now() >= deadline) {
                                return exists;
                            }
                        }
                        const auto batchResult = future.get();
                        for (std::size_t i = 0; i < batchResult.size() && offset + i < exists.size(); ++i) {
                            exists[offset + i] = batchResult[i];
                        }
                    }
                    return exists;
                };
            }
            g_nativeAssetAuditRuntime = std::make_unique<native::NativeAssetAuditRuntime>(
                textureRoot,
                g_assetAuditReportPath,
                std::move(archiveExistsBatch),
                [](const repository::TattooAssetAuditReport& report, bool saved) {
                    logger::info(
                        "SlaveTatsUI [AssetAudit] sources={} entries={} unique_dds={} "
                        "(loose={} bsa={} missing_unique={}) loose_disk={} (ref={} orphan={}) "
                        "missing_refs={} invalid={} json_issues={} ms={:.1f} saved={}",
                        report.jsonSourceCount,
                        report.totalEntries,
                        report.uniqueReferencedDds,
                        report.matchedLooseCount,
                        report.matchedBsaCount,
                        report.missingUniqueCount,
                        report.totalLooseDdsOnDisk,
                        report.referencedLooseDdsCount,
                        report.orphanLooseDdsCount,
                        report.missingTextures.size(),
                        report.invalidPaths.size(),
                        report.jsonIssues.size(),
                        report.durationMs,
                        saved);
                });
        }
        {
            std::array<wchar_t, 32768> executablePath{};
            const DWORD pathLength = GetModuleFileNameW(
                nullptr, executablePath.data(), static_cast<DWORD>(executablePath.size()));

            if (pathLength == 0 || pathLength >= executablePath.size()) {
                logger::warn(
                    "SlaveTatsUI: cannot locate Skyrim executable for effective JSON scan (error={})",
                    GetLastError());
            } else try {
                const auto sourceDirectory = std::filesystem::path(
                    executablePath.data(), executablePath.data() + pathLength).parent_path()
                    / L"Data" / repository::kTattooSourceRelativeDirectory;
                if (!g_catalogWorker) g_catalogWorker = std::make_unique<native::NativeThumbnailWorker>();
                g_tattooCatalogStore.refreshAsync(sourceDirectory,
                    [](auto task) { g_catalogWorker->submit(std::move(task)); },
                    [sourceDirectory](auto catalog) {
                        if (!catalog) {
                            logger::warn(
                                "SlaveTatsUI: effective JSON scan failed for '{}': {}",
                                sourceDirectory.string(),
                                catalog.error().message());
                        } else {
                            logger::info(
                                "SlaveTatsUI: loaded {} tattoo definitions from {} sources ({} issues)",
                                (*catalog)->repository.query().totalEntries,
                                (*catalog)->sourceCount,
                                (*catalog)->issues.size());
                            for (const auto& issue : (*catalog)->issues) {
                                if (issue.entryIndex) {
                                    logger::warn(
                                        "SlaveTatsUI: source '{}' entry {} skipped: {}",
                                        issue.sourceId, *issue.entryIndex, issue.message);
                                } else {
                                    logger::warn(
                                        "SlaveTatsUI: source '{}' skipped: {}",
                                        issue.sourceId, issue.message);
                                }
                            }
                        }
                        if (auto* taskInterface = SKSE::GetTaskInterface()) {
                            taskInterface->AddTask([] {
                                // Free the one-shot startup catalog scan thread off-thread
                                // (destroying from inside its own worker thread would self-join).
                                g_catalogWorker.reset();
                                logMemoryStats("catalog-loaded");
                            });
                        }
                    });
            } catch (const std::exception& error) {
                g_catalogWorker.reset();
                logger::warn(
                    "SlaveTatsUI: effective JSON scan aborted without blocking UI: {}",
                    error.what());
            }
        }
        g_nativeSlotWorkflow.start();
        if (g_reactiveCoordinator && g_reactiveCoordinator->isAvailable()) {
            g_reactiveCoordinator->startBackgroundTimer(std::chrono::milliseconds(1000));
            logger::info("SlaveTatsUI [Reactive] reactive tattoo coordinator ready (1000ms idle-sleeping timer)");
        }
        break;
    }
}

static void onSlaveTatsMessage(SKSE::MessagingInterface::Message* msg) {
    if (msg->type != slavetats::interface::Interface) return;

    const auto bound = runtime::bindSlaveTatsInterface(msg->data, msg->dataLen);
    if (bound.kind == runtime::SlaveTatsInterfaceBindKind::v1) {
        g_applicationRuntime.bindSlaveTats(bound.v1);
        return;
    }
    if (bound.kind == runtime::SlaveTatsInterfaceBindKind::v2) {
        g_applicationRuntime.bindSlaveTatsV2(bound.v2);
        return;
    }
    logger::error(
        "SlaveTatsUI: SlaveTatsNG API version mismatch (got v{}, need v1 or v2)",
        bound.peekedVersion);
    g_applicationRuntime.noteSlaveTatsVersionMismatch(bound.peekedVersion);
}

static void onJContainersMessage(SKSE::MessagingInterface::Message* msg) {
    logger::info("SlaveTatsUI: JContainers message received, type={}", msg->type);

    if (msg->type != jc::message_root_interface) return;

    auto* root = jc::root_interface::from_void(msg->data);
    if (!root) {
        logger::error("SlaveTatsUI: JContainers root_interface version mismatch (got {})",
            msg->data ? static_cast<jc::root_interface*>(msg->data)->current_version : 0u);
        return;
    }
    if (!g_applicationRuntime.bindJContainers(root)) {
        logger::error("SlaveTatsUI: failed to initialize JContainers interface");
    }
}

// ── SKSE Co-Save serialization ────────────────────────────────────────────────

static void onCoSaveSave(SKSE::SerializationInterface* a_intfc) {
    if (!a_intfc || !g_reactiveCoordinator) return;
    if (g_reactiveCoordinator->store().size() == 0) return;
    const auto payload = g_reactiveCoordinator->store().serialize();
    if (payload.empty() || payload.size() > reactive::ReactiveSlotStore::kMaxSerializedBytes) {
        logger::warn("SlaveTatsUI [Reactive] skipped co-save write: payload size {} invalid", payload.size());
        return;
    }
    if (!a_intfc->WriteRecord(
            kCoSaveReactiveRecordType,
            kCoSaveReactiveRecordVersion,
            payload.data(),
            static_cast<std::uint32_t>(payload.size()))) {
        logger::warn("SlaveTatsUI [Reactive] failed to write co-save record");
    }
}

static void onCoSaveLoad(SKSE::SerializationInterface* a_intfc) {
    if (!a_intfc || !g_reactiveCoordinator) return;
    g_reactiveCoordinator->store().clear();
    std::uint32_t type = 0;
    std::uint32_t version = 0;
    std::uint32_t length = 0;
    while (a_intfc->GetNextRecordInfo(type, version, length)) {
        if (type != kCoSaveReactiveRecordType) continue;
        if (version != kCoSaveReactiveRecordVersion ||
            length == 0 ||
            length > reactive::ReactiveSlotStore::kMaxSerializedBytes) {
            logger::warn(
                "SlaveTatsUI [Reactive] ignoring co-save record (version={}, length={})",
                version, length);
            continue;
        }
        std::string payload(length, '\0');
        if (a_intfc->ReadRecordData(payload.data(), length) != length) {
            logger::warn("SlaveTatsUI [Reactive] truncated co-save record (expected {} bytes)", length);
            continue;
        }
        if (!g_reactiveCoordinator->store().deserialize(payload)) {
            logger::warn("SlaveTatsUI [Reactive] failed to parse co-save reactive rules");
        }
    }
    g_reactiveCoordinator->onCoSaveLoaded();
}

static void onCoSaveRevert(SKSE::SerializationInterface*) {
    if (!g_reactiveCoordinator) return;
    g_reactiveCoordinator->store().clear();
    g_reactiveCoordinator->onGameSessionReset();
}

// ── Plugin entry ──────────────────────────────────────────────────────────────

SKSEPluginLoad(const SKSE::LoadInterface* a_skse) {
    SKSE::Init(a_skse);

    // Try Documents\My Games\Skyrim Special Edition\SKSE\ first,
    // then fall back to Data\SKSE\Plugins\ beside Skyrim.exe.
    auto setupLog = [&]() -> std::filesystem::path {
        if (auto p = SKSE::log::log_directory()) {
            std::error_code ec;
            std::filesystem::create_directories(*p, ec);
            if (!ec) return *p / "SlaveTatsUI.log";
        }
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        auto dir = std::filesystem::path(exe).parent_path() / L"Data" / L"SKSE" / L"Plugins";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return dir / "SlaveTatsUI.log";
    };

    std::filesystem::path pluginDir;
    try {
        auto logPath = setupLog();
        pluginDir = logPath.parent_path();
        g_thumbnailDiskCacheDirectory = pluginDir / "SlaveTatsUI" / "ThumbnailCache";
        g_assetAuditReportPath = pluginDir / "SlaveTatsUI-AssetAudit.txt";
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(logPath.string(), true);
        auto log  = std::make_shared<spdlog::logger>("SlaveTatsUI", std::move(sink));
        log->set_level(spdlog::level::info);
        log->flush_on(spdlog::level::err);
        spdlog::set_default_logger(std::move(log));
    } catch (...) {}

    if (!pluginDir.empty()) {
        std::error_code absoluteError;
        const auto configPath = std::filesystem::absolute(pluginDir / "SlaveTatsUI.json", absoluteError);
        if (!absoluteError) {
            g_pluginConfig = std::make_shared<runtime::PluginConfigFile>(configPath);
            logger::info("SlaveTatsUI: configuration path is '{}'", configPath.string());
        }
    }
    if (!g_pluginConfig) {
        logger::warn("SlaveTatsUI: configuration path unavailable; persistence disabled");
    }
    if (!localization::catalog().load("Data/SKSE/Plugins/SlaveTatsUI/translations")) {
        logger::warn("SlaveTatsUI: missing or invalid translation entries; using English fallback where needed");
    }
    g_languageSetting = std::make_unique<runtime::LanguageSetting>(g_pluginConfig);
    if (!g_languageSetting->load()) {
        logger::warn("SlaveTatsUI: invalid or unavailable language setting; using English");
    }
    localization::selectLanguage(g_languageSetting->language());
    g_hotkeyBinding = std::make_unique<runtime::HotkeyBinding>(g_pluginConfig);
    if (!g_hotkeyBinding->load()) {
        logger::warn("SlaveTatsUI: failed to load hotkey configuration; hotkey disabled");
    }
    g_keybindConflictBridge = std::make_unique<integrations::KeybindConflictBridge>(
        integrations::KeybindBridgeDependencies{
            .makePassiveEnv = [] { return integrations::makeSkyrimPassiveScanEnvironment(); },
            .scanVanillaControls = [] { return integrations::scanSkyrimControlMap(); },
            .onScanError = [](std::string_view message) {
                logger::warn("SlaveTatsUI [Keybind] passive scan failed: {}", message);
            },
        });
    g_keybindConflictBridge->notifyHotkeyChanged(g_hotkeyBinding->key());
    g_thumbnailCacheSetting = std::make_unique<runtime::ThumbnailCacheSetting>(g_pluginConfig);
    if (!g_thumbnailCacheSetting->load()) {
        logger::warn("SlaveTatsUI: invalid/unavailable thumbnail disk cache setting; using automatic");
    }
    g_thumbnailTierSetting = std::make_unique<runtime::ThumbnailTierSetting>(g_pluginConfig);
    if (!g_thumbnailTierSetting->load()) {
        logger::warn("SlaveTatsUI: invalid/unavailable thumbnail tier setting; using automatic");
    }
    g_tattoosPerRowSetting = std::make_unique<runtime::TattoosPerRowSetting>(g_pluginConfig);
    if (!g_tattoosPerRowSetting->load()) {
        logger::warn("SlaveTatsUI: invalid/unavailable tattoos per row setting; using 4");
    }
    g_thumbnailBackgroundSetting = std::make_unique<runtime::ThumbnailBackgroundSetting>(g_pluginConfig);
    if (!g_thumbnailBackgroundSetting->load())
        logger::warn("SlaveTatsUI: invalid/unavailable thumbnail background; using black");
    g_livePreviewSetting = std::make_unique<runtime::LivePreviewSetting>(g_pluginConfig);
    if (!g_livePreviewSetting->load())
        logger::warn("SlaveTatsUI: invalid/unavailable live preview setting; leaving enabled");
    g_nativeSlotWorkflowRuntime.setCatalogPreviewEnabled(g_livePreviewSetting->enabled());
    g_browserCameraPreferences = std::make_shared<native::BrowserCameraPreferenceStore>(g_pluginConfig);
    if (!g_browserCameraPreferences->load())
        logger::warn("SlaveTatsUI: invalid/unavailable saved Player views; using initial framing for invalid sides");
    g_browserCameraPort.setPreferenceStore(g_browserCameraPreferences);
    g_menuSideSetting = std::make_unique<runtime::MenuSideSetting>(g_pluginConfig);
    if (!g_menuSideSetting->load()) {
        logger::warn("SlaveTatsUI: failed to load browser position; defaulting to left");
    }
    g_browserCameraPort.setRememberCameraViewEnabled(g_menuSideSetting->rememberCameraView());
    if (g_pluginConfig) {
        g_favoriteStore = std::make_unique<runtime::FavoriteStore>(g_pluginConfig);
        const auto favorites = g_favoriteStore->load();
        if (favorites) {
            g_nativeCatalogBrowser.setFavoriteIdentities(std::move(*favorites));
        } else {
            logger::warn("SlaveTatsUI: failed to load favorites: {}", favorites.error().message);
        }
        g_recentTattooStore = std::make_unique<runtime::RecentTattooStore>(g_pluginConfig);
        g_appearancePresetStore =
            std::make_unique<runtime::AppearancePresetStore>(g_pluginConfig);
        g_tattooLoadoutStore = std::make_unique<runtime::TattooLoadoutStore>(g_pluginConfig);
    }
    g_nativeSlotWorkflow.initializeRecentTattoos();
    g_nativeSlotWorkflow.initializeAppearancePresets();
    g_nativeSlotWorkflow.initializeTattooLoadouts();

    g_reactiveCoordinator = std::make_unique<reactive::ReactiveTattooCoordinator>(
        g_sloArousedProvider,
        reactive::ReactiveCoordinatorBindings{
            .querySlotBaseline = [](std::uint32_t actorFormId, core::TattooArea area, std::int32_t slot) {
                reactive::ReactiveBaselineLookupResult lookup{};
                const auto slots = g_applicationRuntime.service().querySlots(actorFormId, area);
                if (!slots) {
                    lookup.status = reactive::ReactiveBaselineLookupStatus::unavailable;
                    return lookup;
                }
                for (const auto& entry : slots->slots) {
                    if (entry.index != slot) continue;
                    if (entry.occupancy != core::SlotOccupancy::slaveTats || !entry.tattoo) {
                        lookup.status = reactive::ReactiveBaselineLookupStatus::emptyOrReplaced;
                        return lookup;
                    }
                    lookup.status = reactive::ReactiveBaselineLookupStatus::matched;
                    lookup.binding = reactive::ReactiveTattooBinding{
                        .domain = entry.tattoo->domain,
                        .section = entry.tattoo->section,
                        .name = entry.tattoo->name,
                        .texturePath = entry.tattoo->texturePath,
                    };
                    lookup.visual = reactive::ReactiveVisualState{
                        .tint = entry.tattoo->color,
                        .alpha = entry.tattoo->alpha,
                        .glow = entry.tattoo->glow,
                        .emissiveMult = entry.tattoo->emissiveMult,
                    };
                    return lookup;
                }
                lookup.status = reactive::ReactiveBaselineLookupStatus::emptyOrReplaced;
                return lookup;
            },
            .resolveNode = [](std::uint32_t actorFormId, core::TattooArea area, std::int32_t slot) {
                if (!g_externalProbeInterface) {
                    return std::optional<reactive::ReactiveNodeTarget>{};
                }
                return runtime::resolveReactiveOverlayNode(actorFormId, area, slot);
            },
            .writeScalars = [](const reactive::ReactiveNodeTarget& target,
                                const reactive::ReactiveVisualState& visual) {
                return runtime::writeReactiveOverlayScalars(g_externalProbeInterface, target, visual);
            },
            .isSlotPaused = [](std::uint32_t, core::TattooArea, std::int32_t) {
                return g_reactiveEditOrPreviewPaused.load(std::memory_order_acquire);
            },
            .isVisualBackendReady = [] { return g_externalProbeInterface != nullptr; },
            .isGameActive = [] {
                auto* ui = RE::UI::GetSingleton();
                return ui &&
                    !ui->GameIsPaused() &&
                    !ui->IsMenuOpen(RE::MainMenu::MENU_NAME) &&
                    !ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
            },
            .scheduleOnGameThread = [](std::function<void()> task) {
                if (auto* taskInterface = SKSE::GetTaskInterface()) {
                    taskInterface->AddTask(std::move(task));
                }
            },
        });

    if (auto* serialization = SKSE::GetSerializationInterface()) {
        serialization->SetUniqueID(kCoSaveUniqueId);
        serialization->SetSaveCallback(onCoSaveSave);
        serialization->SetLoadCallback(onCoSaveLoad);
        serialization->SetRevertCallback(onCoSaveRevert);
    } else {
        logger::warn("SlaveTatsUI [Reactive] SKSE serialization interface unavailable; reactive rules will not persist across saves");
    }

    static native::OfficialMenuFrameworkAdapter menuFrameworkAdapter;
    static native::NativeMenu nativeMenu([](native::NativeMenu& menu) {
        static bool wasReactivePaused = false;
        const bool paused =
            g_nativeSlotWorkflow.screen() == native::SlotWorkflowScreen::editAppearance ||
            g_nativeSlotWorkflow.screen() == native::SlotWorkflowScreen::savingAppearance ||
            g_nativeSlotWorkflow.catalogPreviewContext().has_value();
        g_reactiveEditOrPreviewPaused.store(paused, std::memory_order_release);
        if (wasReactivePaused && !paused && g_reactiveCoordinator) {
            g_reactiveCoordinator->invalidateBaselines();
            g_reactiveCoordinator->requestArousalRefresh();
        }
        wasReactivePaused = paused;
        native::OfficialMenuFrameworkAdapter::renderFoundation(
            g_nativeSlotWorkflow,
            g_nativeSlotWorkflowRuntime,
            g_nativeCatalogBrowser,
            *g_nativeThumbnailRuntime,
            g_menuSideSetting->side(),
            [](std::uint32_t formId, native::BrowserCameraPointerInput input) {
                const auto initialPan = g_menuSideSetting->initialCameraPan(g_menuSideSetting->side());
                g_browserCameraCoordinator.setTarget(
                    formId, g_menuSideSetting->side() == runtime::MenuSide::right,
                    std::clamp(input.frameCenterX + g_menuSideSetting->initialCameraOffset(
                        g_menuSideSetting->side()), 0.05F, 0.95F),
                    {initialPan.x, initialPan.y});
                if (!input.empty()) g_browserCameraCoordinator.control(input);
                g_browserCameraCoordinator.refresh();
            },
            [&menu] { menu.close(); },
            g_menuSideSetting.get(),
            [] { return g_browserCameraPort.currentPan(); },
            g_thumbnailBackgroundSetting.get(),
            g_tattoosPerRowSetting.get(),
            g_thumbnailTierSetting.get(),
            g_thumbnailCacheSetting.get(),
            g_reactiveCoordinator.get());
    }, [] {
        if (g_menuSideSetting) {
            g_browserCameraPort.setRememberCameraViewEnabled(
                g_menuSideSetting->rememberCameraView());
        }
        const native::LauncherIntegrationStatus integrationStatus{
            .skeeOverrideReady = g_externalProbeInterface != nullptr,
            .smoothCamReady = g_smoothCamReady.load(std::memory_order_acquire),
            .sloArousedReady = g_sloArousedProvider.isAvailable(),
            .keybindInspectorLinked =
                g_keybindConflictBridge && g_keybindConflictBridge->isTier2Linked(),
        };
        return native::OfficialMenuFrameworkAdapter::renderLauncher(
            *g_hotkeyBinding, *g_menuSideSetting, *g_thumbnailCacheSetting, *g_nativeThumbnailRuntime,
            g_nativeCatalogBrowser, [] {
                const bool cleared = g_browserCameraCoordinator.clearSavedViews([] {
                    return g_browserCameraPreferences->clear();
                });
                if (!cleared) logger::warn("SlaveTatsUI: failed to clear saved Player browser views");
                return cleared;
            }, g_languageSetting.get(), g_tattoosPerRowSetting.get(),
            g_thumbnailTierSetting.get(), g_livePreviewSetting.get(),
            &g_nativeSlotWorkflowRuntime,
            g_nativeAssetAuditRuntime.get(),
            g_keybindConflictBridge.get(),
            &g_hotkeyCaptureSession,
            &integrationStatus);
    });
    nativeMenu.setOpenGuard([] {
        auto* ui = RE::UI::GetSingleton();
        return ui &&
            !ui->IsMenuOpen(RE::Console::MENU_NAME) &&
            !ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME);
    });
    nativeMenu.setOpenCallback([] {
        if (g_menuSideSetting) {
            g_browserCameraPort.setRememberCameraViewEnabled(
                g_menuSideSetting->rememberCameraView());
        }
        g_nativeSlotWorkflow.resetSession();
        g_browserCameraCoordinator.setOpen(true);
        if (g_reactiveCoordinator) g_reactiveCoordinator->requestArousalRefresh();
    });
    nativeMenu.setCloseCallback([] {
        g_reactiveEditOrPreviewPaused.store(false, std::memory_order_release);
        if (g_reactiveCoordinator) g_reactiveCoordinator->invalidateBaselines();
        g_browserCameraCoordinator.setOpen(false);
        if (g_nativeSlotWorkflowRuntime.closeCatalogPreview(false)) {
            g_nativeSlotWorkflowRuntime.pump();
        }
        if (g_nativeThumbnailRuntime) {
            logMemoryStats("browser-close-before");
            g_nativeThumbnailRuntime->releaseGpuCache();
            logMemoryStats("browser-close-after");
        }
    });
    nativeMenu.setCloseRequestCallback([] {
        if (g_nativeSlotWorkflowRuntime.closeCatalogPreview(true)) return true;
        if (g_nativeSlotWorkflow.tattooLoadoutActorPending()) return true;
        if (g_nativeSlotWorkflow.tattooLoadoutScreen() != native::TattooLoadoutScreen::none) {
            return !g_nativeSlotWorkflow.applyTattooLoadoutIntent(native::TattooLoadoutIntent::cancel);
        }
        if (!g_nativeSlotWorkflow.editAppearance()) {
            return false;
        }
        (void)g_nativeSlotWorkflow.requestEditAppearanceClose();
        return true;
    });
    g_nativeMenu = &nativeMenu;
    static native::OfficialFlickPort flickPort;
    static native::FlickLauncher flickLauncher(
        flickPort,
        [](native::FlickLauncher::Task task) {
            auto* taskInterface = SKSE::GetTaskInterface();
            if (!taskInterface) return false;
            taskInterface->AddTask(std::move(task));
            return true;
        },
        [] {
            if (g_nativeMenu && g_nativeMenu->isRegistered() && !g_nativeMenu->isOpen()) {
                g_nativeMenu->open();
            }
        });
    g_flickLauncher = &flickLauncher;
    if (const auto result = nativeMenu.registerMenu(menuFrameworkAdapter); !result) {
        logger::warn(
            "SlaveTatsUI: native menu unavailable: {}",
            native::registrationErrorName(result.error()));
    } else {
        g_hotkeyInputEvent = SKSEMenuFramework::AddInputEvent(&onMenuHotkeyInput);
        g_menuLifecycleEvent = SKSEMenuFramework::AddEvent(&onMenuLifecycleEvent, 0.0F);
        logger::info(
            "SlaveTatsUI: native menu and input callback registered "
            "(frameworkVersion={:.2f}, blocking=true)",
            menuFrameworkAdapter.version());
    }

    auto* msg = SKSE::GetMessagingInterface();
    if (!msg) {
        logger::critical("SlaveTatsUI: messaging interface unavailable");
        return false;
    }

    msg->RegisterListener("SKSE",          onSKSEMessage);
    msg->RegisterListener("SlaveTatsNG",   onSlaveTatsMessage);
    msg->RegisterListener("JContainers64", onJContainersMessage);

    logger::info("SlaveTatsUI: loaded — hotkey={}", g_hotkeyBinding->label());
    return true;
}
