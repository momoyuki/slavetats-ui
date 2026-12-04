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
#include <unordered_map>
#include <utility>

namespace stui::native {

inline constexpr std::size_t kMaxSanitizedLogLength = 260;

// Neutralizes ASCII control characters (< 0x20, 0x7F) and single quotes so
// untrusted catalog/texture paths cannot forge log lines or break path='...'
// framing, and caps length for bounded SKSE diagnostics.
[[nodiscard]] inline std::string sanitizeForLog(
    std::string_view input,
    std::size_t maxLength = kMaxSanitizedLogLength) {
    const bool truncated = input.size() > maxLength;
    const std::size_t copyLen = truncated
        ? (maxLength >= 3 ? maxLength - 3 : maxLength)
        : input.size();
    std::string result;
    result.reserve(truncated ? maxLength : copyLen);
    for (std::size_t i = 0; i < copyLen; ++i) {
        const auto byte = static_cast<unsigned char>(input[i]);
        if (byte < 0x20 || byte == 0x7F || byte == '\'') {
            result.push_back('?');
        } else {
            result.push_back(input[i]);
        }
    }
    if (truncated && maxLength >= 3) {
        result.append("...");
    }
    return result;
}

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
            auto it = m_builds.find(activeItem->generation);
            if (it == m_builds.end()) {
                if (activeItem->generation < m_highestGeneration) return true;
                m_highestGeneration = activeItem->generation;
                it = m_builds.emplace(activeItem->generation, BuildState{}).first;
            }
            auto& state = it->second;
            using Stage = NativeThumbnailTimingStage;
            if (stage == Stage::queueWait) {
                toLog = takeOpenSampleLocked(state);
                state.current = ItemSample{.path = std::string(activeItem->path),
                    .queueWait = elapsedMs, .hasQueueWait = true};
                ++state.itemsStarted;
                state.sampleOpen =
                    state.itemsStarted == 1 || (state.itemsStarted % kSampleEvery) == 0;
                accumulateLocked(state, Stage::queueWait, elapsedMs);
            } else {
                if (!state.current || state.current->path != path ||
                    state.current->path != activeItem->path) {
                    return true;
                }
                switch (stage) {
                case Stage::diskLookup:
                    state.current->diskLookup += elapsedMs;
                    state.current->hasDiskLookup = true;
                    break;
                case Stage::resolve:
                    state.current->resolve += elapsedMs;
                    state.current->hasResolve = true;
                    break;
                case Stage::decode:
                    state.current->decode += elapsedMs;
                    state.current->hasDecode = true;
                    break;
                case Stage::resize:
                    state.current->resize += elapsedMs;
                    state.current->hasResize = true;
                    break;
                case Stage::encode:
                    state.current->encode += elapsedMs;
                    state.current->hasEncode = true;
                    break;
                case Stage::store:
                    state.current->store += elapsedMs;
                    state.current->hasStore = true;
                    break;
                default:
                    return true;
                }
                accumulateLocked(state, stage, elapsedMs);
            }
        }
        if (toLog && m_onSample) m_onSample(*toLog);
        return true;
    }

    void onBuildStarted(std::uint64_t generation) {
        std::scoped_lock lock(m_mutex);
        if (generation <= m_retiredGeneration) return;
        if (generation < m_highestGeneration && !m_builds.contains(generation)) return;
        m_highestGeneration = std::max(m_highestGeneration, generation);
        m_builds.try_emplace(generation);
    }

    void onItemFinished(std::uint64_t generation, std::string_view path) {
        std::optional<ItemSample> toLog;
        {
            std::scoped_lock lock(m_mutex);
            if (generation <= m_retiredGeneration) return;
            const auto it = m_builds.find(generation);
            if (it == m_builds.end()) return;
            if (it->second.current && it->second.current->path == path) {
                toLog = takeOpenSampleLocked(it->second);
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
            if (const auto it = m_builds.find(generation); it != m_builds.end()) {
                toLog = takeOpenSampleLocked(it->second);
                summary = makeSummaryLocked(it->second, status);
                m_builds.erase(it);
            } else {
                summary = makeSummaryLocked(BuildState{}, status);
            }
            m_retiredGeneration = std::max(m_retiredGeneration, generation);
            retireUpToLocked(m_retiredGeneration);
        }
        if (toLog && m_onSample) m_onSample(*toLog);
        if (summary && m_onSummary) m_onSummary(*summary);
    }

    void onBuildReset(std::uint64_t generation) {
        std::scoped_lock lock(m_mutex);
        if (generation <= m_retiredGeneration) return;
        m_retiredGeneration = std::max(m_retiredGeneration, generation);
        retireUpToLocked(m_retiredGeneration);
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

    struct BuildState {
        std::optional<ItemSample> current;
        bool sampleOpen{};
        std::uint64_t itemsStarted{};
        StageSums sums;
    };

    static void accumulateLocked(
        BuildState& state, NativeThumbnailTimingStage stage, double ms) {
        using Stage = NativeThumbnailTimingStage;
        switch (stage) {
        case Stage::queueWait: state.sums.queueWait += ms; ++state.sums.nQueueWait; break;
        case Stage::diskLookup: state.sums.diskLookup += ms; ++state.sums.nDiskLookup; break;
        case Stage::resolve: state.sums.resolve += ms; ++state.sums.nResolve; break;
        case Stage::decode: state.sums.decode += ms; ++state.sums.nDecode; break;
        case Stage::resize: state.sums.resize += ms; ++state.sums.nResize; break;
        case Stage::encode: state.sums.encode += ms; ++state.sums.nEncode; break;
        case Stage::store: state.sums.store += ms; ++state.sums.nStore; break;
        default: break;
        }
    }

    static std::optional<ItemSample> takeOpenSampleLocked(BuildState& state) {
        std::optional<ItemSample> result;
        if (state.sampleOpen && state.current) {
            result = std::move(state.current);
        }
        state.current.reset();
        state.sampleOpen = false;
        return result;
    }

    static BuildSummary makeSummaryLocked(
        const BuildState& state, const ThumbnailCacheBuildStatus& status) {
        const auto avg = [](double sum, std::size_t n) {
            return n == 0 ? 0.0 : sum / static_cast<double>(n);
        };
        return {
            .status = status,
            .itemsTimed = state.itemsStarted,
            .avgQueueWait = avg(state.sums.queueWait, state.sums.nQueueWait),
            .avgDiskLookup = avg(state.sums.diskLookup, state.sums.nDiskLookup),
            .avgResolve = avg(state.sums.resolve, state.sums.nResolve),
            .avgDecode = avg(state.sums.decode, state.sums.nDecode),
            .avgResize = avg(state.sums.resize, state.sums.nResize),
            .avgEncode = avg(state.sums.encode, state.sums.nEncode),
            .avgStore = avg(state.sums.store, state.sums.nStore),
        };
    }

    void retireUpToLocked(std::uint64_t retiredGeneration) {
        std::erase_if(m_builds, [retiredGeneration](const auto& entry) {
            return entry.first <= retiredGeneration;
        });
    }

    SampleLogger m_onSample;
    SummaryLogger m_onSummary;
    std::mutex m_mutex;
    std::unordered_map<std::uint64_t, BuildState> m_builds;
    std::uint64_t m_retiredGeneration{};
    std::uint64_t m_highestGeneration{};
};

}  // namespace stui::native
