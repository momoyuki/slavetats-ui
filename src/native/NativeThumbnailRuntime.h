#pragma once

#include "native/NativeThumbnailController.h"
#include "native/NativeThumbnailWorker.h"
#include "textures/TextureCache.h"
#include "core/TextureResource.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace stui::native {

using NativeThumbnailTask = std::function<void()>;
using NativeThumbnailScheduler = std::function<void(NativeThumbnailTask)>;
using NativeThumbnailNow = std::function<textures::TextureCacheTimePoint()>;
using NativeThumbnailCancellationCheck = std::function<bool()>;

// Stage timings for browse load and disk-cache prepare. Prefer extending this
// seam over a parallel metrics pipeline.
enum class NativeThumbnailTimingStage {
    queueWait,
    diskLookup,
    resolve,
    decode,
    resize,
    encode,
    prepare,
    upload,
    store,
};

using NativeThumbnailTimingObserver =
    std::function<void(std::string_view, NativeThumbnailTimingStage, double)>;

class NativeThumbnailTextureSource {
public:
    virtual ~NativeThumbnailTextureSource() = default;
    virtual std::shared_ptr<textures::D3D11Texture> find(
        std::string_view texturePath,
        textures::TextureCacheTimePoint now) = 0;
    virtual NativeThumbnailLoadResult load(
        std::string_view texturePath,
        const NativeThumbnailCancellationCheck& isCurrent,
        textures::TextureCacheTimePoint now) = 0;
    virtual NativeThumbnailLoadResult load(const core::TextureResource&, const NativeThumbnailCancellationCheck&,
        textures::TextureCacheTimePoint) { return std::unexpected(NativeThumbnailFailure::broken); }
    virtual void pruneExpired(textures::TextureCacheTimePoint now) = 0;
    virtual void clear() = 0;
    [[nodiscard]] virtual bool setDiskCacheLimit(std::uintmax_t) { return false; }
    [[nodiscard]] virtual bool clearDiskCache() { return false; }
    [[nodiscard]] virtual bool prepareDiskCache(std::string_view) { return false; }
    [[nodiscard]] virtual std::uintmax_t diskCacheBytes() const { return 0; }
    [[nodiscard]] virtual textures::TextureCacheStats cacheStats() const { return {}; }
    virtual void setThumbnailMaxSize(std::size_t) {}
    [[nodiscard]] virtual std::size_t thumbnailMaxSize() const noexcept { return 192; }
    // Forwards prepare/build timings that originate outside the source (e.g. queue wait).
    virtual void reportTiming(std::string_view, NativeThumbnailTimingStage, double) {}
    virtual bool available() const noexcept = 0;
};

struct ThumbnailCacheBuildStatus {
    std::size_t completed{};
    std::size_t total{};
    std::size_t failed{};
    bool active{};
    bool cancelled{};
};

struct NativeThumbnailBuildItemContext {
    std::uint64_t generation{};
    std::string_view path{};
};

// Returns the active build item executing on the current thread, if any.
// Lets shared timing observers separate cache-build work from browse loads.
[[nodiscard]] std::optional<NativeThumbnailBuildItemContext>
currentNativeThumbnailBuildItem() noexcept;

struct NativeThumbnailBuildHooks {
    std::function<void(std::uint64_t generation)> onBuildStarted;
    std::function<void(std::uint64_t generation, std::string_view path)> onItemFinished;
    std::function<void(std::uint64_t generation, const ThumbnailCacheBuildStatus&)> onBuildFinished;
    std::function<void(std::uint64_t generation)> onBuildReset;
};

enum class ThumbnailCacheClearState {
    idle,
    pending,
    succeeded,
    failed,
};

struct NativeThumbnailMemoryStats {
    textures::TextureCacheStats gpuCache;
    NativeThumbnailPinnedStats pinnedViews;
    std::uintmax_t diskCacheBytes{};
};

class NativeThumbnailRuntime {
public:
    NativeThumbnailRuntime(
        std::unique_ptr<NativeThumbnailTextureSource> source,
        NativeThumbnailScheduler scheduler,
        NativeThumbnailNow now,
        bool background = false,
        NativeThumbnailBuildHooks buildHooks = {});
    ~NativeThumbnailRuntime();

    void synchronize(
        repository::TattooCatalogSnapshot snapshot,
        const repository::TattooPage& page);
    void synchronize(
        NativeThumbnailEpoch epoch,
        std::span<const std::string> texturePaths);
    void synchronizeResources(NativeThumbnailEpoch epoch, std::span<const core::TextureResource> resources);
    void pump();
    [[nodiscard]] std::vector<NativeThumbnailView> views() const;
    void reset();
    // Releases GPU-resident thumbnails and pinned controller views without
    // cancelling an active disk-cache build or deleting disk cache files.
    void releaseGpuCache();
    [[nodiscard]] NativeThumbnailMemoryStats memoryStats() const;
    [[nodiscard]] bool requestDiskCacheLimit(
        std::uint32_t limitMiB, std::function<bool(std::uint32_t)> persist = {});
    [[nodiscard]] ThumbnailCacheClearState diskCacheLimitState() const;
    [[nodiscard]] std::uint32_t diskCacheLimitMiB() const;
    [[nodiscard]] bool requestDiskCacheClear();
    [[nodiscard]] ThumbnailCacheClearState diskCacheClearState() const;
    void startDiskCacheBuild(std::vector<std::string> texturePaths);
    // Stops a running build: invalidates in-flight work, clears the queue, and
    // unlocks size / limit controls. Completed disk files already written stay.
    void cancelDiskCacheBuild();
    void pumpDiskCacheBuild();
    [[nodiscard]] ThumbnailCacheBuildStatus diskCacheBuildStatus() const;
    [[nodiscard]] std::uintmax_t diskCacheBytes() const;
    // Applies the active thumbnail pixel tier. Changes the disk-cache key space.
    // Clears GPU-resident thumbnails immediately; disk clear stays on the worker path.
    bool applyThumbnailMaxSize(std::size_t maxThumbnailSize);
    [[nodiscard]] std::size_t thumbnailMaxSize() const noexcept;

private:
    void dispatch(NativeThumbnailTask task);
    [[nodiscard]] bool clearDiskCacheNow();
    void finishDiskCacheBuildItem(std::uint64_t generation, bool success);
    std::unique_ptr<NativeThumbnailTextureSource> m_source;
    NativeThumbnailScheduler m_scheduler;
    NativeThumbnailNow m_now;
    NativeThumbnailBuildHooks m_buildHooks;
    NativeThumbnailController m_controller;
    std::optional<textures::TextureCacheTimePoint> m_lastPrune;
    mutable std::mutex m_buildMutex;
    std::vector<std::string> m_buildPaths;
    ThumbnailCacheBuildStatus m_buildStatus;
    ThumbnailCacheClearState m_clearState{ThumbnailCacheClearState::idle};
    ThumbnailCacheClearState m_limitState{ThumbnailCacheClearState::idle};
    std::uint32_t m_diskCacheLimitMiB{256};
    std::size_t m_thumbnailMaxSize{192};
    bool m_buildInFlight{};
    std::uint64_t m_buildGeneration{};
    std::atomic_bool m_stopping{};
    // Must join before controller/source members are destroyed.
    std::unique_ptr<NativeThumbnailWorker> m_worker;
};

}  // namespace stui::native
