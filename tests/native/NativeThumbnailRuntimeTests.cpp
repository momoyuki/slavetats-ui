#include "native/CacheBuildPerfLog.h"
#include "native/NativeThumbnailRuntime.h"
#include "textures/TextureResolver.h"

#include "repository/TattooCatalogLoader.h"

#include <chrono>
#include <exception>
#include <future>
#include <thread>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using namespace std::chrono_literals;
using stui::native::CacheBuildPerfLog;
using stui::native::NativeThumbnailBuildHooks;
using stui::native::NativeThumbnailCancellationCheck;
using stui::native::NativeThumbnailFailure;
using stui::native::NativeThumbnailEpoch;
using stui::native::NativeThumbnailLoadResult;
using stui::native::NativeThumbnailRuntime;
using stui::native::NativeThumbnailStatus;
using stui::native::NativeThumbnailTask;
using stui::native::NativeThumbnailTextureSource;
using stui::native::NativeThumbnailTimingStage;
using stui::native::ThumbnailCacheBuildStatus;
using stui::repository::TattooCatalog;
using stui::repository::TattooCatalogSnapshot;
using stui::repository::TattooDefinition;
using stui::repository::TattooPage;
using stui::textures::D3D11Texture;
using stui::textures::TextureCacheTimePoint;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        throw std::runtime_error(std::string(message));
    }
}

TattooDefinition tattoo(std::string texturePath, std::size_t sourceIndex) {
    return TattooDefinition{
        .sourceId = "fixture.json",
        .sourceFile = "fixture.json",
        .packName = "Fixture Pack",
        .sourceIndex = sourceIndex,
        .name = "Entry " + std::to_string(sourceIndex),
        .section = "Marks",
        .texturePath = std::move(texturePath),
        .area = "Body",
    };
}

TattooPage pageOfSix(std::string_view prefix = "page-") {
    TattooPage page;
    page.entries.reserve(6);
    for (std::size_t index = 0; index < 6; ++index) {
        page.entries.push_back(tattoo(
            std::string(prefix) + std::to_string(index) + ".dds", index));
    }
    page.totalEntries = page.entries.size();
    page.matchedEntries = page.entries.size();
    page.pageSize = page.entries.size();
    page.pageCount = 1;
    return page;
}

TattooCatalogSnapshot snapshot(const TattooPage& page) {
    return std::make_shared<const TattooCatalog>(TattooCatalog{
        .repository = stui::repository::TattooRepository(page.entries),
        .sourceCount = 1,
    });
}

std::shared_ptr<D3D11Texture> readyTexture() {
    return std::make_shared<D3D11Texture>(D3D11Texture{.width = 64, .height = 64});
}

class FakeTextureSource final : public NativeThumbnailTextureSource {
public:
    std::shared_ptr<D3D11Texture> find(
        std::string_view texturePath,
        TextureCacheTimePoint now) override {
        findPaths.emplace_back(texturePath);
        findTimes.push_back(now);
        const auto found = cached.find(std::string(texturePath));
        return found == cached.end() ? nullptr : found->second;
    }

    NativeThumbnailLoadResult load(
        std::string_view texturePath,
        const NativeThumbnailCancellationCheck& isCurrent,
        TextureCacheTimePoint now) override {
        loadPaths.emplace_back(texturePath);
        loadTimes.push_back(now);
        if (throwOnLoad) {
            throwOnLoad = false;
            throw std::runtime_error("source failure");
        }
        const bool current = isCurrent();
        cancellationResults.push_back(current);
        if (!current) {
            return std::unexpected(NativeThumbnailFailure::cancelled);
        }
        return readyTexture();
    }

    NativeThumbnailLoadResult load(const stui::core::TextureResource& resource,
        const NativeThumbnailCancellationCheck& current, TextureCacheTimePoint) override {
        typedPaths.push_back(resource.path());
        return current() ? NativeThumbnailLoadResult(readyTexture()) : std::unexpected(NativeThumbnailFailure::cancelled);
    }
    std::vector<std::string> typedPaths;
    void pruneExpired(TextureCacheTimePoint now) override {
        pruneTimes.push_back(now);
    }

    void clear() override {
        ++clearCount;
        cached.clear();
    }

    bool clearDiskCache() override {
        ++diskClearCount;
        if (throwOnDiskClear) throw std::runtime_error("disk clear failure");
        return diskClearSucceeds;
    }

    bool prepareDiskCache(std::string_view path) override {
        preparedPaths.emplace_back(path);
        if (onPrepareDiskCache) return onPrepareDiskCache(path);
        return true;
    }
    std::uintmax_t diskCacheBytes() const override { return 65536; }

    void reportTiming(std::string_view path, NativeThumbnailTimingStage stage,
        double elapsedMs) override {
        timingPaths.emplace_back(path);
        timingStages.push_back(stage);
        timingMs.push_back(elapsedMs);
        if (onReportTiming) onReportTiming(path, stage, elapsedMs);
    }

    bool available() const noexcept override {
        return isAvailable;
    }

    bool setDiskCacheLimit(std::uintmax_t bytes) override {
        limitRequests.push_back(bytes);
        if (throwOnLimit) throw std::runtime_error("limit failure");
        return limitSucceeds;
    }
    bool limitSucceeds{true};
    bool throwOnLimit{};
    std::vector<std::uintmax_t> limitRequests;
    bool isAvailable{true};
    bool throwOnLoad{};
    bool throwOnDiskClear{};
    bool diskClearSucceeds{true};
    std::unordered_map<std::string, std::shared_ptr<D3D11Texture>> cached;
    std::vector<std::string> findPaths;
    std::vector<TextureCacheTimePoint> findTimes;
    std::vector<std::string> loadPaths;
    std::vector<TextureCacheTimePoint> loadTimes;
    std::vector<bool> cancellationResults;
    std::vector<TextureCacheTimePoint> pruneTimes;
    std::size_t clearCount{};
    std::size_t diskClearCount{};
    std::vector<std::string> preparedPaths;
    std::vector<std::string> timingPaths;
    std::vector<NativeThumbnailTimingStage> timingStages;
    std::vector<double> timingMs;
    std::function<bool(std::string_view)> onPrepareDiskCache;
    std::function<void(std::string_view, NativeThumbnailTimingStage, double)> onReportTiming;
};

struct RuntimeFixture {
    RuntimeFixture() {
        auto ownedSource = std::make_unique<FakeTextureSource>();
        source = ownedSource.get();
        runtime = std::make_unique<NativeThumbnailRuntime>(
            std::move(ownedSource),
            [this](NativeThumbnailTask task) {
                if (schedulerThrows) {
                    schedulerThrows = false;
                    throw std::runtime_error("scheduler failure");
                }
                scheduled.push_back(std::move(task));
            },
            [this] { return now; },
            false,
            NativeThumbnailBuildHooks{
                .onBuildFinished = [this](std::uint64_t,
                                       const ThumbnailCacheBuildStatus& status) {
                    finishedStatuses.push_back(status);
                },
            });
    }

    TextureCacheTimePoint now{};
    FakeTextureSource* source{};
    std::vector<NativeThumbnailTask> scheduled;
    std::vector<ThumbnailCacheBuildStatus> finishedStatuses;
    bool schedulerThrows{};
    std::unique_ptr<NativeThumbnailRuntime> runtime;
};

void synchronizesPresentationNeutralVisiblePaths() {
    RuntimeFixture fixture;
    const NativeThumbnailEpoch epoch = std::make_shared<int>(1);
    const std::vector<std::string> paths{
        "slot/a.dds", "slot/b.dds", "slot/c.dds", "slot/d.dds",
        "slot/e.dds", "slot/f.dds", "slot/ignored.dds"};

    fixture.runtime->synchronize(epoch, paths);

    const auto views = fixture.runtime->views();
    expect(views.size() == paths.size() && views.front().texturePath == "slot/a.dds" &&
            views.back().texturePath == "slot/ignored.dds",
        "expected generic runtime synchronization to cover multiple visible gallery rows");
    expect(fixture.source->findPaths.size() == paths.size(),
        "expected generic runtime to share the existing texture source");
}

void schedulesOnlyOneRequestAtATime() {
    RuntimeFixture fixture;
    const auto page = pageOfSix();

    fixture.runtime->synchronize(snapshot(page), page);
    fixture.runtime->pump();
    expect(fixture.scheduled.size() == 1, "expected one scheduled thumbnail task");

    fixture.runtime->pump();
    expect(fixture.scheduled.size() == 1, "expected no second task while one is active");

    fixture.scheduled.front()();
    fixture.runtime->pump();
    expect(fixture.scheduled.size() == 2, "expected next request after completion");
}

void doesNotScheduleCacheHits() {
    RuntimeFixture fixture;
    const auto page = pageOfSix("cached-");
    const auto texture = readyTexture();
    for (const auto& entry : page.entries) {
        fixture.source->cached.emplace(entry.texturePath, texture);
    }

    fixture.runtime->synchronize(snapshot(page), page);
    fixture.runtime->pump();

    expect(fixture.scheduled.empty(), "expected no work for cache hits");
    const auto views = fixture.runtime->views();
    expect(views.size() == 6, "expected six cache-hit views");
    for (const auto& view : views) {
        expect(view.status == NativeThumbnailStatus::ready && view.texture == texture,
            "expected cache hit to publish ready texture");
    }
}

void prunesAtMostOncePerSecond() {
    RuntimeFixture fixture;

    fixture.runtime->pump();
    expect(fixture.source->pruneTimes.size() == 1, "expected initial expiry prune");

    fixture.now += 999ms;
    fixture.runtime->pump();
    expect(fixture.source->pruneTimes.size() == 1, "expected no prune before one second");

    fixture.now += 1ms;
    fixture.runtime->pump();
    expect(fixture.source->pruneTimes.size() == 2, "expected prune at one second");
}

void resetClearsControllerAndSource() {
    RuntimeFixture fixture;
    const auto page = pageOfSix("reset-");
    fixture.runtime->synchronize(snapshot(page), page);
    fixture.runtime->pump();
    expect(fixture.source->pruneTimes.size() == 1, "expected initial expiry prune");

    fixture.runtime->reset();

    expect(fixture.source->clearCount == 1, "expected reset to clear texture source");
    expect(fixture.runtime->views().empty(), "expected reset to clear thumbnail views");
    fixture.runtime->pump();
    expect(fixture.source->pruneTimes.size() == 2,
        "expected expiry prune after reset without waiting one second");
}

void leavesPlaceholdersWhenSourceIsUnavailable() {
    RuntimeFixture fixture;
    fixture.source->isAvailable = false;
    const auto page = pageOfSix("unavailable-");

    fixture.runtime->synchronize(snapshot(page), page);
    fixture.runtime->pump();

    expect(fixture.scheduled.empty(), "expected no scheduled work without a device");
    expect(fixture.source->findPaths.empty(), "expected no cache access without a device");
    for (const auto& view : fixture.runtime->views()) {
        expect(view.status == NativeThumbnailStatus::placeholder && !view.texture,
            "expected unavailable source placeholder");
    }
}

void passesStaleCancellationToSource() {
    RuntimeFixture fixture;
    const auto firstPage = pageOfSix("first-");
    const auto secondPage = pageOfSix("second-");
    const auto catalog = snapshot(firstPage);

    fixture.runtime->synchronize(catalog, firstPage);
    fixture.runtime->pump();
    fixture.runtime->synchronize(catalog, secondPage);
    fixture.scheduled.front()();

    expect(fixture.source->cancellationResults.size() == 1 &&
            !fixture.source->cancellationResults.front(),
        "expected source cancellation check to reject stale request");
    for (const auto& view : fixture.runtime->views()) {
        expect(view.texturePath.starts_with("second-") && !view.texture,
            "expected stale completion hidden from current page");
    }
}

void schedulerFailureCompletesRequestAndAllowsQueueProgress() {
    RuntimeFixture fixture;
    const auto page = pageOfSix("scheduler-");
    fixture.schedulerThrows = true;

    fixture.runtime->synchronize(snapshot(page), page);
    try {
        fixture.runtime->pump();
    } catch (...) {
        throw std::runtime_error("expected scheduler failure contained by runtime");
    }

    const auto failedViews = fixture.runtime->views();
    expect(failedViews.front().status == NativeThumbnailStatus::placeholder,
        "expected scheduler/queue reject to stay placeholder (cancelled), not sticky broken");

    fixture.runtime->pump();
    expect(fixture.scheduled.size() == 1,
        "expected cancelled submit to requeue so browsing can retry");
    expect(fixture.scheduled.front() != nullptr,
        "expected a retryable task after transient submit failure");
}

void sourceFailureInTaskCompletesRequestAndAllowsQueueProgress() {
    RuntimeFixture fixture;
    const auto page = pageOfSix("source-");
    fixture.source->throwOnLoad = true;

    fixture.runtime->synchronize(snapshot(page), page);
    fixture.runtime->pump();
    try {
        fixture.scheduled.front()();
    } catch (...) {
        throw std::runtime_error("expected source failure contained by runtime task");
    }

    const auto failedViews = fixture.runtime->views();
    expect(failedViews.front().status == NativeThumbnailStatus::broken,
        "expected source failure to mark first request broken");

    fixture.runtime->pump();
    expect(fixture.scheduled.size() == 2,
        "expected queue to advance after source failure");
}

void buildsDiskCacheOneEntryPerPump() {
    RuntimeFixture fixture;
    fixture.runtime->startDiskCacheBuild({"a.dds", "a.dds", "A.DDS",
        "b\\part.dds", "B/part.dds"});
    expect(fixture.runtime->diskCacheBuildStatus().total == 2,
        "build should deduplicate texture paths");
    fixture.runtime->pumpDiskCacheBuild();
    fixture.runtime->pumpDiskCacheBuild();
    expect(fixture.scheduled.size() == 1,
        "only one cache build task should be in flight");
    fixture.scheduled.front()();
    fixture.runtime->pumpDiskCacheBuild();
    expect(fixture.scheduled.size() == 2,
        "second entry should schedule after first completes");
    fixture.scheduled.back()();
    const auto status = fixture.runtime->diskCacheBuildStatus();
    expect(status.completed == 2 && !status.active && status.failed == 0 &&
            !status.cancelled,
        "build should report completed progress");
    expect(fixture.source->preparedPaths ==
            std::vector<std::string>{"a.dds", "b\\part.dds"},
        "build should process each unique path once");
    expect(fixture.runtime->diskCacheBytes() == 65536,
        "runtime should expose disk usage");
    expect(fixture.source->timingStages.size() == 2 &&
            fixture.source->timingStages.front() == NativeThumbnailTimingStage::queueWait &&
            fixture.source->timingStages.back() == NativeThumbnailTimingStage::queueWait &&
            fixture.source->timingMs.front() >= 0.0 &&
            fixture.source->timingPaths ==
                std::vector<std::string>{"a.dds", "b\\part.dds"},
        "each prepare should report nonnegative queue wait before running");
    expect(fixture.finishedStatuses.size() == 1 &&
            fixture.finishedStatuses.front().completed == 2 &&
            !fixture.finishedStatuses.front().active &&
            !fixture.finishedStatuses.front().cancelled,
        "build completion should notify the finished observer once");
}

void cancelDiskCacheBuildStopsQueueAndUnlocksControls() {
    RuntimeFixture fixture;
    fixture.runtime->startDiskCacheBuild({"a.dds", "b.dds", "c.dds"});
    expect(fixture.runtime->diskCacheBuildStatus().active,
        "build should start for cancel fixture");
    expect(!fixture.runtime->requestDiskCacheLimit(128),
        "active build must keep locking limit changes");
    fixture.runtime->pumpDiskCacheBuild();
    expect(fixture.scheduled.size() == 1, "cancel fixture should schedule first path");
    fixture.runtime->cancelDiskCacheBuild();
    const auto cancelled = fixture.runtime->diskCacheBuildStatus();
    expect(!cancelled.active && cancelled.cancelled && cancelled.total == 3 &&
            cancelled.completed == 0,
        "cancel should stop the build without counting unfinished work");
    expect(fixture.finishedStatuses.size() == 1 &&
            fixture.finishedStatuses.front().cancelled &&
            !fixture.finishedStatuses.front().active,
        "cancel should notify the finished observer");
    fixture.scheduled.front()();
    expect(fixture.source->preparedPaths.empty(),
        "in-flight work from a cancelled generation must not mutate progress");
    expect(fixture.runtime->requestDiskCacheLimit(128),
        "cancel must unlock size and limit controls");
    fixture.scheduled.back()();
    expect(fixture.runtime->diskCacheLimitMiB() == 128,
        "limit change after cancel should apply");
    fixture.runtime->pumpDiskCacheBuild();
    expect(fixture.scheduled.size() == 2,
        "cancelled build must not schedule further prepare work");
}

void clearDiskCacheRunsAfterRenderCallback() {
    RuntimeFixture fixture;
    expect(fixture.runtime->requestDiskCacheClear(),
        "clear request should be accepted");
    expect(fixture.scheduled.size() == 1 && fixture.source->clearCount == 0 &&
        fixture.source->diskClearCount == 0,
        "request must schedule work without clearing in the render callback");
    expect(fixture.runtime->diskCacheClearState() ==
            stui::native::ThumbnailCacheClearState::pending,
        "launcher should observe pending clear work");
    expect(!fixture.runtime->requestDiskCacheClear() && fixture.scheduled.size() == 1,
        "a pending clear must not be queued twice");
    fixture.runtime->startDiskCacheBuild({"a.dds"});
    expect(!fixture.runtime->diskCacheBuildStatus().active,
        "a cache build must not start while clearing");
    fixture.scheduled.front()();
    expect(fixture.source->clearCount == 1 && fixture.source->diskClearCount == 1 &&
        fixture.runtime->diskCacheClearState() ==
            stui::native::ThumbnailCacheClearState::succeeded,
        "scheduled task should clear memory and disk and publish success");
}

void clearDiskCacheReportsSchedulerAndSourceFailures() {
    RuntimeFixture fixture;
    fixture.schedulerThrows = true;
    expect(!fixture.runtime->requestDiskCacheClear() &&
        fixture.runtime->diskCacheClearState() ==
            stui::native::ThumbnailCacheClearState::failed &&
        fixture.source->diskClearCount == 0,
        "scheduler rejection should fail without touching the disk");
    fixture.source->throwOnDiskClear = true;
    expect(fixture.runtime->requestDiskCacheClear() && fixture.scheduled.size() == 1,
        "failed request should be retryable");
    fixture.scheduled.front()();
    expect(fixture.runtime->diskCacheClearState() ==
            stui::native::ThumbnailCacheClearState::failed &&
        fixture.source->diskClearCount == 1,
        "source exception should report failure without escaping the task");
}

void failedRollbackReportsActualAppliedBudget() {
    RuntimeFixture fixture;
    expect(fixture.runtime->requestDiskCacheLimit(128, [&](auto) {
        fixture.source->limitSucceeds = false;
        return false;
    }), "rollback failure fixture should schedule");
    fixture.scheduled.back()();
    expect(fixture.runtime->diskCacheLimitState() == stui::native::ThumbnailCacheClearState::failed &&
        fixture.runtime->diskCacheLimitMiB() == 128,
        "failed rollback must report actual source budget even though persistence failed");
}

void limitChangesAreScheduledExclusiveAndRetryable() {
    RuntimeFixture fixture;
    using State = stui::native::ThumbnailCacheClearState;
    unsigned saved = 0;
    expect(fixture.runtime->requestDiskCacheLimit(128, [&](auto value) {
        saved = value; return true;
    }), "limit request should be accepted");
    expect(fixture.scheduled.size() == 1 && fixture.source->limitRequests.empty() && saved == 0 &&
        fixture.runtime->diskCacheLimitMiB() == 256 && fixture.runtime->diskCacheLimitState() == State::pending,
        "render intent must not write config or delete cache files");
    expect(!fixture.runtime->requestDiskCacheClear() && !fixture.runtime->requestDiskCacheLimit(512),
        "pending limit must block clear and duplicate limits");
    fixture.runtime->startDiskCacheBuild({"a.dds"});
    expect(!fixture.runtime->diskCacheBuildStatus().active, "pending limit blocks build");
    fixture.scheduled.back()();
    expect(saved == 128 && fixture.runtime->diskCacheLimitMiB() == 128 &&
        fixture.source->limitRequests.back() == 128ULL * 1024 * 1024 &&
        fixture.runtime->diskCacheLimitState() == State::succeeded,
        "scheduled limit must publish applied value after source and save succeed");
    expect(fixture.runtime->requestDiskCacheLimit(512, [](auto) { return false; }),
        "save failure fixture should schedule");
    fixture.scheduled.back()();
    expect(fixture.runtime->diskCacheLimitMiB() == 128 &&
        fixture.runtime->diskCacheLimitState() == State::failed &&
        fixture.source->limitRequests.back() == 128ULL * 1024 * 1024,
        "save failure must restore previous source budget and report failure");
    fixture.source->limitSucceeds = false;
    saved = 0;
    expect(fixture.runtime->requestDiskCacheLimit(512, [&](auto value) { saved = value; return true; }),
        "source failure fixture should schedule");
    fixture.scheduled.back()();
    expect(saved == 0 && fixture.runtime->diskCacheLimitState() == State::failed,
        "source failure must not persist desired value");
    fixture.source->limitSucceeds = true;
    fixture.source->throwOnLimit = true;
    expect(fixture.runtime->requestDiskCacheLimit(512), "source exception fixture should schedule");
    fixture.scheduled.back()();
    expect(fixture.runtime->diskCacheLimitState() == State::failed, "source exception releases guard");
    fixture.source->throwOnLimit = false;
    fixture.schedulerThrows = true;
    expect(!fixture.runtime->requestDiskCacheLimit(512) &&
        fixture.runtime->diskCacheLimitState() == State::failed, "scheduler exception reports failure");
    expect(fixture.runtime->requestDiskCacheLimit(512), "failed operation should allow retry");
    fixture.scheduled.back()();
    expect(fixture.runtime->diskCacheLimitMiB() == 512, "startup/no-save operation applies loaded budget");
    expect(!fixture.runtime->requestDiskCacheLimit(257), "invalid limit must not schedule");
    fixture.runtime->startDiskCacheBuild({"a.dds"});
    expect(!fixture.runtime->requestDiskCacheLimit(128), "active build blocks limit");
    fixture.runtime->reset();
    expect(fixture.runtime->requestDiskCacheClear(), "clear fixture should schedule");
    expect(!fixture.runtime->requestDiskCacheLimit(128), "pending clear blocks limit");
}

void schedulesTypedExternalResource() {
    RuntimeFixture fixture;
    const auto image = stui::textures::TextureResolver::resource(stui::core::TextureResourceKind::external, "textures/other/mark.dds");
    expect(image.has_value(), "expected valid image");
    const std::vector<stui::core::TextureResource> resources{*image};
    fixture.runtime->synchronizeResources(std::make_shared<int>(1), resources);
    fixture.runtime->pump();
    expect(fixture.scheduled.size() == 1, "typed request must be scheduled");
    fixture.scheduled.back()();
    expect(fixture.source->typedPaths == std::vector<std::string>{image->path()}, "source must receive the typed identity");
    expect(fixture.runtime->views().front().status == NativeThumbnailStatus::ready, "completion must publish the image");
}
void backgroundRuntimeUsesOwnedWorker() {
    struct State { std::promise<std::thread::id> loaded; };
    struct Source final : NativeThumbnailTextureSource {
        std::shared_ptr<State> state;
        explicit Source(std::shared_ptr<State> value) : state(std::move(value)) {}
        std::shared_ptr<D3D11Texture> find(std::string_view, TextureCacheTimePoint) override { return {}; }
        NativeThumbnailLoadResult load(std::string_view, const NativeThumbnailCancellationCheck& current,
            TextureCacheTimePoint) override {
            if (!current()) return std::unexpected(NativeThumbnailFailure::cancelled);
            state->loaded.set_value(std::this_thread::get_id()); return readyTexture();
        }
        void pruneExpired(TextureCacheTimePoint) override {}
        void clear() override {}
        bool available() const noexcept override { return true; }
    };
    auto state = std::make_shared<State>();
    auto loaded = state->loaded.get_future();
    int schedulerCalls = 0;
    NativeThumbnailRuntime runtime(std::make_unique<Source>(state),
        [&](auto) { ++schedulerCalls; }, [] { return TextureCacheTimePoint{}; }, true);
    const NativeThumbnailEpoch epoch = std::make_shared<int>(1);
    const std::vector<std::string> paths{"one.dds"};
    runtime.synchronize(epoch, paths);
    runtime.pump();
    expect(loaded.wait_for(2s) == std::future_status::ready,
        "background runtime must run thumbnail work without invoking engine scheduler");
    expect(loaded.get() != std::this_thread::get_id() && schedulerCalls == 0,
        "thumbnail source work must be on the owned worker");
}

void cacheBuildPerfLogIgnoresBrowseTimingsBetweenBuildItems() {
    std::vector<CacheBuildPerfLog::ItemSample> samples;
    std::vector<CacheBuildPerfLog::BuildSummary> summaries;
    CacheBuildPerfLog perfLog(
        [&](const CacheBuildPerfLog::ItemSample& sample) { samples.push_back(sample); },
        [&](const CacheBuildPerfLog::BuildSummary& summary) { summaries.push_back(summary); });
    auto ownedSource = std::make_unique<FakeTextureSource>();
    auto* source = ownedSource.get();
    std::vector<NativeThumbnailTask> scheduled;
    NativeThumbnailRuntime runtime(
        std::move(ownedSource),
        [&](NativeThumbnailTask task) { scheduled.push_back(std::move(task)); },
        [] { return TextureCacheTimePoint{}; },
        false,
        perfLog.makeBuildHooks());
    source->onReportTiming = [&](std::string_view path, NativeThumbnailTimingStage stage,
                                 double elapsedMs) {
        expect(perfLog.noteStage(path, stage, elapsedMs),
            "build stage should be consumed by CacheBuildPerfLog");
    };
    source->onPrepareDiskCache = [&](std::string_view path) {
        source->reportTiming(path, NativeThumbnailTimingStage::diskLookup, 2.0);
        source->reportTiming(path, NativeThumbnailTimingStage::resolve, 4.0);
        source->reportTiming(path, NativeThumbnailTimingStage::store, 6.0);
        return true;
    };

    runtime.startDiskCacheBuild({"a.dds", "b.dds"});
    runtime.pumpDiskCacheBuild();
    scheduled.back()();
    expect(samples.size() == 1 && samples.front().path == "a.dds" &&
            samples.front().diskLookup == 2.0 && samples.front().resolve == 4.0 &&
            samples.front().store == 6.0,
        "first build item should flush its sample immediately on item finish");

    expect(!perfLog.noteStage("a.dds", NativeThumbnailTimingStage::diskLookup, 999.0) &&
            !perfLog.noteStage("browse.dds", NativeThumbnailTimingStage::resolve, 888.0) &&
            !perfLog.noteStage("browse.dds", NativeThumbnailTimingStage::store, 777.0),
        "browse timings outside an active build item must not be absorbed");

    runtime.pumpDiskCacheBuild();
    scheduled.back()();
    expect(summaries.size() == 1 && summaries.front().itemsTimed == 2 &&
            summaries.front().avgDiskLookup == 2.0 &&
            summaries.front().avgResolve == 4.0 &&
            summaries.front().avgStore == 6.0,
        "build summary averages must exclude browse timings");
}

void cacheBuildPerfLogSuppressesLateStagesAfterCancel() {
    std::vector<CacheBuildPerfLog::ItemSample> samples;
    std::vector<CacheBuildPerfLog::BuildSummary> summaries;
    CacheBuildPerfLog perfLog(
        [&](const CacheBuildPerfLog::ItemSample& sample) { samples.push_back(sample); },
        [&](const CacheBuildPerfLog::BuildSummary& summary) { summaries.push_back(summary); });
    auto ownedSource = std::make_unique<FakeTextureSource>();
    auto* source = ownedSource.get();
    std::vector<NativeThumbnailTask> scheduled;
    NativeThumbnailRuntime runtime(
        std::move(ownedSource),
        [&](NativeThumbnailTask task) { scheduled.push_back(std::move(task)); },
        [] { return TextureCacheTimePoint{}; },
        false,
        perfLog.makeBuildHooks());

    bool noteReturnedFalse = false;
    source->onReportTiming = [&](std::string_view path, NativeThumbnailTimingStage stage,
                                 double elapsedMs) {
        if (!perfLog.noteStage(path, stage, elapsedMs)) noteReturnedFalse = true;
    };
    source->onPrepareDiskCache = [&](std::string_view path) {
        source->reportTiming(path, NativeThumbnailTimingStage::diskLookup, 3.0);
        runtime.cancelDiskCacheBuild();
        source->reportTiming(path, NativeThumbnailTimingStage::resolve, 50.0);
        source->reportTiming(path, NativeThumbnailTimingStage::decode, 60.0);
        source->reportTiming(path, NativeThumbnailTimingStage::store, 70.0);
        return true;
    };

    runtime.startDiskCacheBuild({"a.dds", "b.dds"});
    runtime.pumpDiskCacheBuild();
    scheduled.back()();
    expect(!noteReturnedFalse,
        "stages emitted after mid-item cancel must not fall through to browse logs");
    expect(summaries.size() == 1 && summaries.front().status.cancelled &&
            summaries.front().itemsTimed == 1 &&
            summaries.front().avgDiskLookup == 3.0 &&
            summaries.front().avgResolve == 0.0 &&
            summaries.front().avgDecode == 0.0 &&
            summaries.front().avgStore == 0.0,
        "cancel summary must record only stages emitted before cancellation");

    source->onPrepareDiskCache = [&](std::string_view path) {
        source->reportTiming(path, NativeThumbnailTimingStage::diskLookup, 5.0);
        source->reportTiming(path, NativeThumbnailTimingStage::resolve, 7.0);
        source->reportTiming(path, NativeThumbnailTimingStage::store, 9.0);
        return true;
    };
    runtime.startDiskCacheBuild({"c.dds"});
    runtime.pumpDiskCacheBuild();
    scheduled.back()();
    expect(summaries.size() == 2 && !summaries.back().status.cancelled &&
            summaries.back().itemsTimed == 1 &&
            summaries.back().avgDiskLookup == 5.0 &&
            summaries.back().avgResolve == 7.0 &&
            summaries.back().avgStore == 9.0,
        "cancelled build timings must not leak into the next build");
}

void cacheBuildPerfLogResetRetiresActiveGeneration() {
    std::vector<CacheBuildPerfLog::BuildSummary> summaries;
    CacheBuildPerfLog perfLog(
        {},
        [&](const CacheBuildPerfLog::BuildSummary& summary) { summaries.push_back(summary); });
    auto ownedSource = std::make_unique<FakeTextureSource>();
    auto* source = ownedSource.get();
    std::vector<NativeThumbnailTask> scheduled;
    NativeThumbnailRuntime runtime(
        std::move(ownedSource),
        [&](NativeThumbnailTask task) { scheduled.push_back(std::move(task)); },
        [] { return TextureCacheTimePoint{}; },
        false,
        perfLog.makeBuildHooks());

    bool noteReturnedFalse = false;
    source->onReportTiming = [&](std::string_view path, NativeThumbnailTimingStage stage,
                                 double elapsedMs) {
        if (!perfLog.noteStage(path, stage, elapsedMs)) noteReturnedFalse = true;
    };
    source->onPrepareDiskCache = [&](std::string_view path) {
        source->reportTiming(path, NativeThumbnailTimingStage::diskLookup, 4.0);
        runtime.reset();
        source->reportTiming(path, NativeThumbnailTimingStage::resolve, 100.0);
        return true;
    };

    runtime.startDiskCacheBuild({"a.dds"});
    runtime.pumpDiskCacheBuild();
    scheduled.back()();
    expect(!noteReturnedFalse && summaries.empty(),
        "reset should suppress post-reset build stages without logging a summary");

    source->onPrepareDiskCache = [&](std::string_view path) {
        source->reportTiming(path, NativeThumbnailTimingStage::diskLookup, 8.0);
        return true;
    };
    runtime.startDiskCacheBuild({"b.dds"});
    runtime.pumpDiskCacheBuild();
    scheduled.back()();
    expect(summaries.size() == 1 && summaries.front().itemsTimed == 1 &&
            summaries.front().avgDiskLookup == 8.0 &&
            summaries.front().avgResolve == 0.0,
        "reset build timings must not leak into subsequent builds");
}

void cacheBuildPerfLogSamplesFirstAndEvery25thItem() {
    std::vector<CacheBuildPerfLog::ItemSample> samples;
    std::vector<CacheBuildPerfLog::BuildSummary> summaries;
    CacheBuildPerfLog perfLog(
        [&](const CacheBuildPerfLog::ItemSample& sample) { samples.push_back(sample); },
        [&](const CacheBuildPerfLog::BuildSummary& summary) { summaries.push_back(summary); });
    auto ownedSource = std::make_unique<FakeTextureSource>();
    auto* source = ownedSource.get();
    std::vector<NativeThumbnailTask> scheduled;
    NativeThumbnailRuntime runtime(
        std::move(ownedSource),
        [&](NativeThumbnailTask task) { scheduled.push_back(std::move(task)); },
        [] { return TextureCacheTimePoint{}; },
        false,
        perfLog.makeBuildHooks());
    source->onReportTiming = [&](std::string_view path, NativeThumbnailTimingStage stage,
                                 double elapsedMs) {
        (void)perfLog.noteStage(path, stage, elapsedMs);
    };
    source->onPrepareDiskCache = [&](std::string_view path) {
        source->reportTiming(path, NativeThumbnailTimingStage::diskLookup, 1.5);
        return true;
    };

    std::vector<std::string> paths;
    for (int i = 1; i <= 26; ++i) {
        paths.push_back("item-" + std::to_string(i) + ".dds");
    }
    runtime.startDiskCacheBuild(std::move(paths));
    for (int i = 0; i < 26; ++i) {
        runtime.pumpDiskCacheBuild();
        scheduled.back()();
    }
    expect(samples.size() == 2 &&
            samples[0].path == "item-1.dds" &&
            samples[1].path == "item-25.dds",
        "sampler should log item 1 and every 25th item");
    expect(summaries.size() == 1 && summaries.front().itemsTimed == 26 &&
            summaries.front().avgDiskLookup == 1.5,
        "summary should average across all 26 timed items");
}

void cacheBuildPerfLogNextBuildStartDoesNotClobberFinishingGeneration() {
    std::vector<CacheBuildPerfLog::ItemSample> samples;
    std::vector<CacheBuildPerfLog::BuildSummary> summaries;
    CacheBuildPerfLog perfLog(
        [&](const CacheBuildPerfLog::ItemSample& sample) { samples.push_back(sample); },
        [&](const CacheBuildPerfLog::BuildSummary& summary) { summaries.push_back(summary); });
    auto rawHooks = perfLog.makeBuildHooks();
    std::function<void()> deferredFinishGen1;
    NativeThumbnailBuildHooks interceptedHooks{
        .onBuildStarted = rawHooks.onBuildStarted,
        .onItemFinished = rawHooks.onItemFinished,
        .onBuildFinished = [&](std::uint64_t generation,
                               const ThumbnailCacheBuildStatus& status) {
            if (generation == 1) {
                deferredFinishGen1 = [&, generation, status] {
                    rawHooks.onBuildFinished(generation, status);
                };
                return;
            }
            rawHooks.onBuildFinished(generation, status);
        },
        .onBuildReset = rawHooks.onBuildReset,
    };

    auto ownedSource = std::make_unique<FakeTextureSource>();
    auto* source = ownedSource.get();
    std::vector<NativeThumbnailTask> scheduled;
    NativeThumbnailRuntime runtime(
        std::move(ownedSource),
        [&](NativeThumbnailTask task) { scheduled.push_back(std::move(task)); },
        [] { return TextureCacheTimePoint{}; },
        false,
        std::move(interceptedHooks));
    source->onReportTiming = [&](std::string_view path, NativeThumbnailTimingStage stage,
                                 double elapsedMs) {
        expect(perfLog.noteStage(path, stage, elapsedMs),
            "build stage should be consumed by CacheBuildPerfLog");
    };
    source->onPrepareDiskCache = [&](std::string_view path) {
        if (path == "gen1.dds") {
            source->reportTiming(path, NativeThumbnailTimingStage::diskLookup, 2.0);
            source->reportTiming(path, NativeThumbnailTimingStage::resolve, 4.0);
        } else {
            source->reportTiming(path, NativeThumbnailTimingStage::diskLookup, 7.0);
            source->reportTiming(path, NativeThumbnailTimingStage::resolve, 9.0);
        }
        return true;
    };

    runtime.startDiskCacheBuild({"gen1.dds"});
    runtime.pumpDiskCacheBuild();
    scheduled.back()();
    expect(static_cast<bool>(deferredFinishGen1),
        "gen 1 finish callback should be captured to simulate thread preemption");

    // Generation 2 starts before generation 1 finishes delivering onBuildFinished(1).
    runtime.startDiskCacheBuild({"gen2.dds"});
    deferredFinishGen1();

    expect(summaries.size() == 1 && summaries.front().itemsTimed == 1 &&
            summaries.front().avgDiskLookup == 2.0 &&
            summaries.front().avgResolve == 4.0,
        "onBuildStarted(2) racing ahead of onBuildFinished(1) must not zero gen 1 summary");

    runtime.pumpDiskCacheBuild();
    scheduled.back()();
    expect(summaries.size() == 2 && summaries.back().itemsTimed == 1 &&
            summaries.back().avgDiskLookup == 7.0 &&
            summaries.back().avgResolve == 9.0,
        "delayed onBuildFinished(1) must not clobber gen 2 build state");
}

void cacheBuildPerfLogDelayedResetDoesNotClobberNewerGeneration() {
    std::vector<CacheBuildPerfLog::BuildSummary> summaries;
    CacheBuildPerfLog perfLog(
        {},
        [&](const CacheBuildPerfLog::BuildSummary& summary) { summaries.push_back(summary); });
    auto rawHooks = perfLog.makeBuildHooks();
    std::function<void()> deferredResetGen1;
    NativeThumbnailBuildHooks interceptedHooks{
        .onBuildStarted = rawHooks.onBuildStarted,
        .onItemFinished = rawHooks.onItemFinished,
        .onBuildFinished = rawHooks.onBuildFinished,
        .onBuildReset = [&](std::uint64_t generation) {
            if (generation == 1) {
                deferredResetGen1 = [&, generation] {
                    rawHooks.onBuildReset(generation);
                };
                return;
            }
            rawHooks.onBuildReset(generation);
        },
    };

    auto ownedSource = std::make_unique<FakeTextureSource>();
    auto* source = ownedSource.get();
    std::vector<NativeThumbnailTask> scheduled;
    NativeThumbnailRuntime runtime(
        std::move(ownedSource),
        [&](NativeThumbnailTask task) { scheduled.push_back(std::move(task)); },
        [] { return TextureCacheTimePoint{}; },
        false,
        std::move(interceptedHooks));
    source->onReportTiming = [&](std::string_view path, NativeThumbnailTimingStage stage,
                                 double elapsedMs) {
        (void)perfLog.noteStage(path, stage, elapsedMs);
    };
    source->onPrepareDiskCache = [&](std::string_view path) {
        if (path == "gen1.dds") {
            source->reportTiming(path, NativeThumbnailTimingStage::diskLookup, 4.0);
            runtime.reset();  // bumps runtime generation to 2 and defers onBuildReset(1)
            return true;
        }
        source->reportTiming(path, NativeThumbnailTimingStage::diskLookup, 6.0);
        if (deferredResetGen1) {
            deferredResetGen1();  // late onBuildReset(1) arrives while gen 3 is active
            deferredResetGen1 = {};
        }
        source->reportTiming(path, NativeThumbnailTimingStage::resolve, 8.0);
        return true;
    };

    runtime.startDiskCacheBuild({"gen1.dds"});
    runtime.pumpDiskCacheBuild();
    scheduled.back()();
    expect(static_cast<bool>(deferredResetGen1),
        "gen 1 reset callback should be captured to simulate delayed delivery");

    runtime.startDiskCacheBuild({"gen3.dds"});  // generation 3
    runtime.pumpDiskCacheBuild();
    scheduled.back()();
    expect(summaries.size() == 1 && summaries.front().itemsTimed == 1 &&
            summaries.front().avgDiskLookup == 6.0 &&
            summaries.front().avgResolve == 8.0,
        "late onBuildReset(1) after onBuildStarted(3) must not wipe gen 3");
}

void cacheBuildPerfLogNoteStageEnforcesMonotonicRetiredGuard() {
    std::vector<CacheBuildPerfLog::BuildSummary> summaries;
    CacheBuildPerfLog perfLog(
        {},
        [&](const CacheBuildPerfLog::BuildSummary& summary) { summaries.push_back(summary); });
    auto ownedSource = std::make_unique<FakeTextureSource>();
    auto* source = ownedSource.get();
    std::vector<NativeThumbnailTask> scheduled;
    NativeThumbnailRuntime runtime(
        std::move(ownedSource),
        [&](NativeThumbnailTask task) { scheduled.push_back(std::move(task)); },
        [] { return TextureCacheTimePoint{}; },
        false);

    // Pre-register a newer generation (3) without registering generation 1.
    perfLog.onBuildStarted(3);

    bool absorbedOld = false;
    bool absorbedRetired = false;
    source->onPrepareDiskCache = [&](std::string_view path) {
        // Active thread-local build item has generation 1 (< highest generation 3).
        absorbedOld =
            perfLog.noteStage(path, NativeThumbnailTimingStage::queueWait, 10.0) &&
            perfLog.noteStage(path, NativeThumbnailTimingStage::diskLookup, 25.0);
        // Retire generation 3, then ensure generation 1 stays ignored and absorbed.
        perfLog.onBuildFinished(3, ThumbnailCacheBuildStatus{.completed = 0, .total = 0});
        absorbedRetired =
            perfLog.noteStage(path, NativeThumbnailTimingStage::queueWait, 50.0) &&
            perfLog.noteStage(path, NativeThumbnailTimingStage::resolve, 60.0);
        return true;
    };

    runtime.startDiskCacheBuild({"stale.dds"});  // generation 1
    runtime.pumpDiskCacheBuild();
    scheduled.back()();

    expect(absorbedOld && absorbedRetired,
        "stale and retired build stages must stay absorbed rather than leaking to browse logs");
    expect(summaries.size() == 1 && summaries.front().itemsTimed == 0 &&
            summaries.front().avgDiskLookup == 0.0,
        "older unstarted generation must not rewind or pollute newer generation 3");

    // Attempting to finish retired generation 1 must be ignored.
    perfLog.onBuildFinished(1, ThumbnailCacheBuildStatus{.completed = 1, .total = 1});
    expect(summaries.size() == 1,
        "onBuildFinished for generation <= retired generation must be ignored");
}

void sanitizeForLogNeutralizesControlCharsSingleQuotesAndCapsLength() {
    using stui::native::kMaxSanitizedLogLength;
    using stui::native::sanitizeForLog;

    expect(sanitizeForLog("Pack\\Folder\\mark 1.dds") == "Pack\\Folder\\mark 1.dds",
        "printable relative texture path should pass through unchanged");

    const std::string_view crafted("a\rb\nc\0d\x1b" "e\x7f'f\tg", 14);
    const std::string sanitized = sanitizeForLog(crafted);
    expect(sanitized.size() == crafted.size(),
        "sanitizing short control-char payload should preserve length");
    for (const char ch : sanitized) {
        const auto byte = static_cast<unsigned char>(ch);
        expect(byte >= 0x20 && byte != 0x7F && ch != '\'',
            "sanitized log value must contain no ASCII control chars, NUL, DEL, or single quotes");
    }
    expect(sanitized == "a?b?c?d?e??f?g",
        "control chars and single quotes should be neutralized deterministically");

    const std::string exactLimit(kMaxSanitizedLogLength, 'x');
    expect(sanitizeForLog(exactLimit) == exactLimit,
        "input at exact max length must not be truncated");

    const std::string overLimit(kMaxSanitizedLogLength + 40, 'y');
    const std::string capped = sanitizeForLog(overLimit);
    expect(capped.size() == kMaxSanitizedLogLength && capped.ends_with("..."),
        "over-long log path must be capped to kMaxSanitizedLogLength with ellipsis");
}

void buildHookExceptionsAreContainedByRuntime() {
    auto ownedSource = std::make_unique<FakeTextureSource>();
    auto* source = ownedSource.get();
    std::vector<NativeThumbnailTask> scheduled;
    NativeThumbnailRuntime runtime(
        std::move(ownedSource),
        [&](NativeThumbnailTask task) { scheduled.push_back(std::move(task)); },
        [] { return TextureCacheTimePoint{}; },
        false,
        NativeThumbnailBuildHooks{
            .onBuildStarted = [](std::uint64_t) { throw std::runtime_error("start hook"); },
            .onItemFinished = [](std::uint64_t, std::string_view) {
                throw std::runtime_error("item hook");
            },
            .onBuildFinished = [](std::uint64_t, const ThumbnailCacheBuildStatus&) {
                throw std::runtime_error("finish hook");
            },
            .onBuildReset = [](std::uint64_t) { throw std::runtime_error("reset hook"); },
        });

    runtime.startDiskCacheBuild({"a.dds"});
    runtime.pumpDiskCacheBuild();
    scheduled.back()();
    expect(!runtime.diskCacheBuildStatus().active && runtime.diskCacheBuildStatus().completed == 1,
        "throwing start/item/finish hooks must not abort build completion");

    runtime.startDiskCacheBuild({"b.dds"});
    runtime.cancelDiskCacheBuild();
    expect(runtime.diskCacheBuildStatus().cancelled,
        "throwing finish hook on cancel must not escape");

    runtime.startDiskCacheBuild({"c.dds"});
    runtime.reset();
    expect(source->clearCount == 1 && !runtime.diskCacheBuildStatus().active,
        "throwing reset hook must not skip clearing source and controller");
}

void releaseGpuCacheClearsViewsAndSourceWithoutStoppingDiskBuild() {
    auto source = std::make_unique<FakeTextureSource>();
    auto* rawSource = source.get();
    auto sharedTex = std::make_shared<D3D11Texture>(D3D11Texture{
        .width = 128, .height = 128, .byteSize = 65536});
    rawSource->cached["a.dds"] = sharedTex;
    rawSource->cached["b.dds"] = sharedTex;

    std::vector<NativeThumbnailTask> scheduled;
    NativeThumbnailRuntime runtime(
        std::move(source),
        [&](NativeThumbnailTask task) { scheduled.push_back(std::move(task)); },
        [] { return TextureCacheTimePoint{}; });

    const auto epoch = std::make_shared<int>(1);
    const std::vector<std::string> visible{"a.dds", "b.dds"};
    runtime.synchronize(epoch, visible);
    const auto before = runtime.memoryStats();
    // Both views point to the exact same D3D11Texture instance, so pinnedStats deduplicates them.
    expect(before.pinnedViews.entries == 1 && before.pinnedViews.bytes == 65536,
        "pinned stats should deduplicate shared textures across views");

    runtime.startDiskCacheBuild({"build-1.dds", "build-2.dds"});
    runtime.pumpDiskCacheBuild();
    expect(runtime.diskCacheBuildStatus().active && runtime.diskCacheBuildStatus().total == 2,
        "disk cache build should be active before GPU release");

    runtime.releaseGpuCache();
    expect(rawSource->clearCount == 1, "releaseGpuCache should clear GPU source cache");
    expect(runtime.views().empty(), "releaseGpuCache should clear pinned controller views");
    const auto after = runtime.memoryStats();
    expect(after.pinnedViews.entries == 0 && after.pinnedViews.bytes == 0,
        "pinned stats should drop to zero after releaseGpuCache");
    expect(runtime.diskCacheBuildStatus().active && !runtime.diskCacheBuildStatus().cancelled,
        "releaseGpuCache must not cancel an active disk cache build");

    scheduled.back()();
    expect(runtime.diskCacheBuildStatus().completed == 1 && runtime.diskCacheBuildStatus().active,
        "in-flight build item must still complete after releaseGpuCache");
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
    failures += run("background runtime owns off-thread loading", backgroundRuntimeUsesOwnedWorker);
    failures += run("schedules typed external resource", schedulesTypedExternalResource);
    failures += run("failed rollback reports actual budget", failedRollbackReportsActualAppliedBudget);
    failures += run("limit changes are scheduled exclusive and retryable", limitChangesAreScheduledExclusiveAndRetryable);
    failures += run("synchronizes presentation-neutral visible paths", synchronizesPresentationNeutralVisiblePaths);
    failures += run("schedules only one request at a time", schedulesOnlyOneRequestAtATime);
    failures += run("does not schedule cache hits", doesNotScheduleCacheHits);
    failures += run("prunes at most once per second", prunesAtMostOncePerSecond);
    failures += run("reset clears controller and source", resetClearsControllerAndSource);
    failures += run("unavailable source leaves placeholders", leavesPlaceholdersWhenSourceIsUnavailable);
    failures += run("stale request is cancelled in source", passesStaleCancellationToSource);
    failures += run(
        "scheduler failure completes request and allows queue progress",
        schedulerFailureCompletesRequestAndAllowsQueueProgress);
    failures += run(
        "source failure in task completes request and allows queue progress",
        sourceFailureInTaskCompletesRequestAndAllowsQueueProgress);
    failures += run("builds disk cache one entry per pump", buildsDiskCacheOneEntryPerPump);
    failures += run("cancel disk cache build stops queue and unlocks controls",
        cancelDiskCacheBuildStopsQueueAndUnlocksControls);
    failures += run("clear disk cache runs after render callback", clearDiskCacheRunsAfterRenderCallback);
    failures += run("clear disk cache reports scheduler and source failures",
        clearDiskCacheReportsSchedulerAndSourceFailures);
    failures += run("cache build perf log ignores browse timings between build items",
        cacheBuildPerfLogIgnoresBrowseTimingsBetweenBuildItems);
    failures += run("cache build perf log suppresses late stages after cancel",
        cacheBuildPerfLogSuppressesLateStagesAfterCancel);
    failures += run("cache build perf log reset retires active generation",
        cacheBuildPerfLogResetRetiresActiveGeneration);
    failures += run("cache build perf log samples first and every 25th item",
        cacheBuildPerfLogSamplesFirstAndEvery25thItem);
    failures += run("cache build perf log next build start does not clobber finishing generation",
        cacheBuildPerfLogNextBuildStartDoesNotClobberFinishingGeneration);
    failures += run("cache build perf log delayed reset does not clobber newer generation",
        cacheBuildPerfLogDelayedResetDoesNotClobberNewerGeneration);
    failures += run("cache build perf log noteStage enforces monotonic retired guard",
        cacheBuildPerfLogNoteStageEnforcesMonotonicRetiredGuard);
    failures += run("sanitizeForLog neutralizes control chars single quotes and caps length",
        sanitizeForLogNeutralizesControlCharsSingleQuotesAndCapsLength);
    failures += run("build hook exceptions are contained by runtime",
        buildHookExceptionsAreContainedByRuntime);
    failures += run("releaseGpuCache clears views and source without stopping disk build",
        releaseGpuCacheClearsViewsAndSourceWithoutStoppingDiskBuild);
    return failures == 0 ? 0 : 1;
}
