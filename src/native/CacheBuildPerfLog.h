#pragma once

#include "native/NativeThumbnailRuntime.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace stui::native {

// Lightweight prepare-path sampler for Build Thumbnail Cache. Scopes stages to
// active build items on the worker thread, retires cancelled/completed
// generations, logs every Nth item, and emits an end-of-build summary.
class CacheBuildPerfLog {
public:
    static constexpr std::uint64_t kSampleEvery = 25;

    struct ItemSample {
        std::string path;
        double queueWait{};
        double diskLookup{};
        double resolve{};
        double decode{};
        double resize{};
        double encode{};
        double store{};
        bool hasQueueWait{};
        bool hasDiskLookup{};
        bool hasResolve{};
        bool hasDecode{};
        bool hasResize{};
        bool hasEncode{};
        bool hasStore{};
    };

    struct BuildSummary {
        ThumbnailCacheBuildStatus status{};
        std::uint64_t itemsTimed{};
        double avgQueueWait{};
        double avgDiskLookup{};
        double avgResolve{};
        double avgDecode{};
        double avgResize{};
        double avgEncode{};
        double avgStore{};
    };

    using SampleLogger = std::function<void(const ItemSample&)>;
    using SummaryLogger = std::function<void(const BuildSummary&)>;

    CacheBuildPerfLog() = default;
    CacheBuildPerfLog(SampleLogger onSample, SummaryLogger onSummary)
        : m_onSample(std::move(onSample)), m_onSummary(std::move(onSummary)) {}

    [[nodiscard]] bool noteStage(std::string_view path,
        NativeThumbnailTimingStage stage, double elapsedMs) {
        const auto activeItem = currentNativeThumbnailBuildItem();
        if (!activeItem) return false;

        std::optional<ItemSample> toLog;
        {
            std::scoped_lock lock(m_mutex);
            if (activeItem->generation <= m_retiredGeneration) return true;
            if (activeItem->generation != m_activeGeneration) {
                resetBuildStateLocked(activeItem->generation);
            }
            using Stage = NativeThumbnailTimingStage;
            if (stage == Stage::queueWait) {
                toLog = takeOpenSampleLocked();
                m_current = ItemSample{.path = std::string(activeItem->path),
                    .queueWait = elapsedMs, .hasQueueWait = true};
                ++m_itemsStarted;
                m_sampleOpen = m_itemsStarted == 1 || (m_itemsStarted % kSampleEvery) == 0;
                accumulateLocked(Stage::queueWait, elapsedMs);
            } else {
                if (!m_current || m_current->path != path || m_current->path != activeItem->path) {
                    return true;
                }
                switch (stage) {
                case Stage::diskLookup:
                    m_current->diskLookup += elapsedMs;
                    m_current->hasDiskLookup = true;
                    break;
                case Stage::resolve:
                    m_current->resolve += elapsedMs;
                    m_current->hasResolve = true;
                    break;
                case Stage::decode:
                    m_current->decode += elapsedMs;
                    m_current->hasDecode = true;
                    break;
                case Stage::resize:
                    m_current->resize += elapsedMs;
                    m_current->hasResize = true;
                    break;
                case Stage::encode:
                    m_current->encode += elapsedMs;
                    m_current->hasEncode = true;
                    break;
                case Stage::store:
                    m_current->store += elapsedMs;
                    m_current->hasStore = true;
                    break;
                default:
                    return true;
                }
                accumulateLocked(stage, elapsedMs);
            }
        }
        if (toLog && m_onSample) m_onSample(*toLog);
        return true;
    }

    void onBuildStarted(std::uint64_t generation) {
        std::scoped_lock lock(m_mutex);
        if (generation <= m_retiredGeneration || generation <= m_activeGeneration) return;
        resetBuildStateLocked(generation);
    }

    void onItemFinished(std::uint64_t generation, std::string_view path) {
        std::optional<ItemSample> toLog;
        {
            std::scoped_lock lock(m_mutex);
            if (generation <= m_retiredGeneration || generation != m_activeGeneration) return;
            if (m_current && m_current->path == path) {
                toLog = takeOpenSampleLocked();
            }
        }
        if (toLog && m_onSample) m_onSample(*toLog);
    }

    void onBuildFinished(std::uint64_t generation, const ThumbnailCacheBuildStatus& status) {
        std::optional<ItemSample> toLog;
        std::optional<BuildSummary> summary;
        {
            std::scoped_lock lock(m_mutex);
            if (generation <= m_retiredGeneration) return;
            if (generation != m_activeGeneration) {
                resetBuildStateLocked(generation);
            }
            toLog = takeOpenSampleLocked();
            summary = makeSummaryLocked(status);
            m_retiredGeneration = std::max(m_retiredGeneration, generation);
            resetBuildStateLocked(0);
        }
        if (toLog && m_onSample) m_onSample(*toLog);
        if (summary && m_onSummary) m_onSummary(*summary);
    }

    void onBuildReset(std::uint64_t generation) {
        std::scoped_lock lock(m_mutex);
        if (generation <= m_retiredGeneration) return;
        m_retiredGeneration = generation;
        resetBuildStateLocked(0);
    }

    [[nodiscard]] NativeThumbnailBuildHooks makeBuildHooks() {
        return {
            .onBuildStarted = [this](std::uint64_t generation) {
                onBuildStarted(generation);
            },
            .onItemFinished = [this](std::uint64_t generation, std::string_view path) {
                onItemFinished(generation, path);
            },
            .onBuildFinished = [this](std::uint64_t generation,
                                   const ThumbnailCacheBuildStatus& status) {
                onBuildFinished(generation, status);
            },
            .onBuildReset = [this](std::uint64_t generation) {
                onBuildReset(generation);
            },
        };
    }

private:
    struct StageSums {
        double queueWait{};
        double diskLookup{};
        double resolve{};
        double decode{};
        double resize{};
        double encode{};
        double store{};
        std::size_t nQueueWait{};
        std::size_t nDiskLookup{};
        std::size_t nResolve{};
        std::size_t nDecode{};
        std::size_t nResize{};
        std::size_t nEncode{};
        std::size_t nStore{};
    };

    void accumulateLocked(NativeThumbnailTimingStage stage, double ms) {
        using Stage = NativeThumbnailTimingStage;
        switch (stage) {
        case Stage::queueWait: m_sums.queueWait += ms; ++m_sums.nQueueWait; break;
        case Stage::diskLookup: m_sums.diskLookup += ms; ++m_sums.nDiskLookup; break;
        case Stage::resolve: m_sums.resolve += ms; ++m_sums.nResolve; break;
        case Stage::decode: m_sums.decode += ms; ++m_sums.nDecode; break;
        case Stage::resize: m_sums.resize += ms; ++m_sums.nResize; break;
        case Stage::encode: m_sums.encode += ms; ++m_sums.nEncode; break;
        case Stage::store: m_sums.store += ms; ++m_sums.nStore; break;
        default: break;
        }
    }

    std::optional<ItemSample> takeOpenSampleLocked() {
        std::optional<ItemSample> result;
        if (m_sampleOpen && m_current) {
            result = std::move(m_current);
        }
        m_current.reset();
        m_sampleOpen = false;
        return result;
    }

    BuildSummary makeSummaryLocked(const ThumbnailCacheBuildStatus& status) const {
        const auto avg = [](double sum, std::size_t n) {
            return n == 0 ? 0.0 : sum / static_cast<double>(n);
        };
        return {
            .status = status,
            .itemsTimed = m_itemsStarted,
            .avgQueueWait = avg(m_sums.queueWait, m_sums.nQueueWait),
            .avgDiskLookup = avg(m_sums.diskLookup, m_sums.nDiskLookup),
            .avgResolve = avg(m_sums.resolve, m_sums.nResolve),
            .avgDecode = avg(m_sums.decode, m_sums.nDecode),
            .avgResize = avg(m_sums.resize, m_sums.nResize),
            .avgEncode = avg(m_sums.encode, m_sums.nEncode),
            .avgStore = avg(m_sums.store, m_sums.nStore),
        };
    }

    void resetBuildStateLocked(std::uint64_t generation) {
        m_activeGeneration = generation;
        m_current.reset();
        m_sampleOpen = false;
        m_itemsStarted = 0;
        m_sums = {};
    }

    SampleLogger m_onSample;
    SummaryLogger m_onSummary;
    std::mutex m_mutex;
    std::uint64_t m_activeGeneration{};
    std::uint64_t m_retiredGeneration{};
    std::optional<ItemSample> m_current;
    bool m_sampleOpen{};
    std::uint64_t m_itemsStarted{};
    StageSums m_sums;
};

}  // namespace stui::native
