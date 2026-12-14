#include "textures/TextureCache.h"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace {

void expect(bool condition, std::string_view message) {
    if (!condition) {
        throw std::runtime_error(std::string(message));
    }
}

void run(std::string_view name, void (*test)()) {
    try {
        test();
        std::cout << "PASS " << name << '\n';
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        std::exit(1);
    }
}

void reusesCachedTextureWithoutLoadingAgain() {
    stui::textures::TextureCache<int> cache(2);
    int loadCount = 0;
    const auto loader = [&]() {
        ++loadCount;
        return std::make_shared<int>(42);
    };

    const auto first = cache.getOrLoad("pack\\tattoo.dds", loader);
    const auto second = cache.getOrLoad("pack\\tattoo.dds", loader);

    expect(first == second, "expected the cached resource instance");
    expect(loadCount == 1, "expected one resource load");
    expect(cache.size() == 1, "expected one cache entry");
}

void evictsLeastRecentlyUsedTextureAtCapacity() {
    stui::textures::TextureCache<int> cache(2);
    int nextValue = 0;
    const auto load = [&]() {
        return std::make_shared<int>(++nextValue);
    };

    const auto firstA = cache.getOrLoad("a.dds", load);
    const auto firstB = cache.getOrLoad("b.dds", load);
    const auto recentA = cache.getOrLoad("a.dds", load);
    cache.getOrLoad("c.dds", load);
    const auto secondB = cache.getOrLoad("b.dds", load);

    expect(firstA == recentA, "expected cache hit to refresh recency");
    expect(firstB != secondB, "expected least recently used texture eviction");
    expect(nextValue == 4, "expected evicted texture to load again");
    expect(cache.size() == 2, "expected cache to remain within capacity");
}

void doesNotCacheFailedTextureLoad() {
    stui::textures::TextureCache<int> cache(2);
    int loadCount = 0;
    const auto fail = [&]() -> std::shared_ptr<int> {
        ++loadCount;
        return nullptr;
    };

    const auto first = cache.getOrLoad("broken.dds", fail);
    const auto second = cache.getOrLoad("broken.dds", fail);
    expect(!first && !second, "expected texture load failure to reach caller");

    expect(loadCount == 2, "expected failed texture load to be retried");
    expect(cache.size() == 0, "expected failed texture to stay out of cache");
}

void expiresIdleEntryAtTtlWhileVisibleReferenceRetainsResource() {
    using namespace std::chrono_literals;
    const auto start = stui::textures::TextureCacheTimePoint{};
    stui::textures::TextureCache<int> cache(2, 2min);
    auto visible = cache.getOrLoad(
        "visible.dds", [] { return std::make_shared<int>(7); }, start);
    std::weak_ptr<int> resource = visible;

    cache.pruneExpired(start + 2min);
    expect(cache.size() == 0, "expected idle entry removed at TTL");
    expect(!resource.expired(), "expected visible reference to retain resource");

    visible.reset();
    expect(resource.expired(), "expected final visible release to destroy resource");
}

void refreshesIdleExpiryWhenTextureIsAccessed() {
    using namespace std::chrono_literals;
    const auto start = stui::textures::TextureCacheTimePoint{};
    stui::textures::TextureCache<int> cache(2, 2min);
    cache.getOrLoad("visible.dds", [] { return std::make_shared<int>(7); }, start);

    const auto refreshed = cache.get("visible.dds", start + 90s);
    cache.pruneExpired(start + 3min + 29s);

    expect(refreshed != nullptr, "expected cache access to return resource");
    expect(cache.size() == 1, "expected access to refresh idle expiry");

    cache.pruneExpired(start + 3min + 30s);
    expect(cache.size() == 0, "expected entry to expire from refreshed access time");
}

void clearsLookupState() {
    stui::textures::TextureCache<int> cache(2);
    cache.getOrLoad("first.dds", [] { return std::make_shared<int>(1); });
    cache.getOrLoad("second.dds", [] { return std::make_shared<int>(2); });

    cache.clear();

    expect(cache.size() == 0, "expected clear to empty lookup state");
    expect(cache.get("first.dds") == nullptr, "expected cleared entry lookup to miss");
}

void preservesLegacyNoExpiryBehaviorByDefault() {
    using namespace std::chrono_literals;
    const auto start = stui::textures::TextureCacheTimePoint{};
    stui::textures::TextureCache<int> cache(2, stui::textures::TextureCacheDuration::max());
    cache.getOrLoad("legacy.dds", [] { return std::make_shared<int>(7); }, start);

    cache.pruneExpired(start + std::chrono::hours(24 * 365));

    expect(cache.size() == 1, "expected maximum TTL to preserve legacy no-expiry behavior");
}

void limitsCachedBytesAndKeepsRecentEntries() {
    stui::textures::TextureCache<int> cache(10,
        stui::textures::TextureCacheDuration::max(), 7,
        [](const int& value) { return static_cast<std::size_t>(value); });
    cache.getOrLoad("a", [] { return std::make_shared<int>(3); });
    cache.getOrLoad("b", [] { return std::make_shared<int>(4); });
    expect(cache.get("a") != nullptr, "recent entry should be readable");
    cache.getOrLoad("c", [] { return std::make_shared<int>(3); });
    expect(cache.get("b") == nullptr, "byte budget should evict least recent entry");
    expect(cache.bytes() == 6 && cache.size() == 2,
        "cached bytes should account for retained entries only");
}

void doesNotRetainOversizedEntryAndResetsByteAccounting() {
    using namespace std::chrono_literals;
    const auto start = stui::textures::TextureCacheTimePoint{};
    stui::textures::TextureCache<int> cache(10, 2min, 7,
        [](const int& value) { return static_cast<std::size_t>(value); });
    auto large = cache.getOrLoad("large", [] { return std::make_shared<int>(8); }, start);
    expect(large && cache.size() == 0 && cache.bytes() == 0,
        "oversized image should be available without entering cache");
    cache.getOrLoad("small", [] { return std::make_shared<int>(4); }, start);
    cache.pruneExpired(start + 2min);
    expect(cache.bytes() == 0, "expiry should release byte accounting");
    cache.getOrLoad("small", [] { return std::make_shared<int>(4); }, start);
    cache.clear();
    expect(cache.bytes() == 0, "clear should reset byte accounting");
}

void tracksStatsAcrossHitsMissesEvictionsExpiryAndClear() {
    using namespace std::chrono_literals;
    const auto start = stui::textures::TextureCacheTimePoint{};
    stui::textures::TextureCache<int> cache(2, 2min, 10,
        [](const int& value) { return static_cast<std::size_t>(value); });

    const auto initial = cache.stats();
    expect(initial.entries == 0 && initial.capacity == 2 && initial.bytes == 0 &&
            initial.maxBytes == 10 && initial.peakBytes == 0 && initial.hits == 0 &&
            initial.misses == 0 && initial.evictions == 0 && initial.expiredPrunes == 0 &&
            initial.clears == 0,
        "initial stats should be zeroed with configured capacity and byte budget");

    expect(cache.get("absent", start) == nullptr, "absent lookup should miss");
    cache.getOrLoad("a", [] { return std::make_shared<int>(6); }, start);
    cache.getOrLoad("b", [] { return std::make_shared<int>(4); }, start);
    expect(cache.get("a", start + 10s) != nullptr, "cached lookup should hit");
    // Loading 5 bytes evicts "b" (4 bytes) to fit within maxBytes=10? Wait: 6+4+5=15 -> evicts b (4) -> 11 > 10 -> evicts a (6) -> 5.
    cache.getOrLoad("c", [] { return std::make_shared<int>(5); }, start + 20s);
    cache.pruneExpired(start + 3min);
    cache.getOrLoad("d", [] { return std::make_shared<int>(3); }, start + 3min);
    cache.clear();

    const auto s = cache.stats();
    expect(s.entries == 0 && s.bytes == 0, "cleared cache should hold zero entries and bytes");
    expect(s.peakBytes == 10, "peak bytes should preserve high-water mark");
    expect(s.hits == 1, "expected exactly one hit");
    expect(s.misses == 5, "expected five misses (absent + 4 initial getOrLoad calls)");
    expect(s.evictions == 2, "expected two LRU/budget evictions");
    expect(s.expiredPrunes == 1, "expected one TTL prune");
    expect(s.clears == 1, "expected one clear");
}

void handlesReentrantInsertWithoutByteLeakOrCrash() {
    stui::textures::TextureCache<int> cache(
        2,
        stui::textures::TextureCacheDuration::max(),
        10,
        [](const int& value) { return static_cast<std::size_t>(value); });

    const auto result = cache.getOrLoad("dup.dds", [&]() {
        // Simulate re-entrant insert of the same key while loader is running.
        cache.getOrLoad("dup.dds", [] { return std::make_shared<int>(3); });
        return std::make_shared<int>(5);
    });
    expect(result && *result == 5, "expected outer loaded resource returned");
    expect(cache.size() == 1 && cache.bytes() == 5,
        "re-entrant insert must replace without leaking bytes or duplicating LRU nodes");

    // Trigger eviction to confirm no stale duplicate node causes crash or underflow.
    cache.getOrLoad("b.dds", [] { return std::make_shared<int>(4); });
    cache.getOrLoad("c.dds", [] { return std::make_shared<int>(4); });
    expect(cache.size() == 2 && cache.bytes() == 8,
        "subsequent evictions after re-entrant insert must keep exact size and bytes");
}

void prunesExpiredEntriesEvenWithNonMonotonicTimestamps() {
    using namespace std::chrono_literals;
    const auto t0 = stui::textures::TextureCacheTimePoint{} + 10min;
    stui::textures::TextureCache<int> cache(4, 2min);
    cache.getOrLoad("newer", [] { return std::make_shared<int>(1); }, t0 + 1min);
    cache.getOrLoad("older", [] { return std::make_shared<int>(2); }, t0);

    cache.pruneExpired(t0 + 2min + 30s);
    expect(cache.size() == 1 && cache.get("newer", t0 + 2min + 30s) != nullptr &&
            cache.get("older", t0 + 2min + 30s) == nullptr,
        "non-monotonic access timestamps must still expire old entries accurately");
}

}  // namespace

int main() {
    run("cache hit skips duplicate texture load", reusesCachedTextureWithoutLoadingAgain);
    run("capacity evicts least recently used texture", evictsLeastRecentlyUsedTextureAtCapacity);
    run("failed texture load is not cached", doesNotCacheFailedTextureLoad);
    run("idle TTL removes cache ownership", expiresIdleEntryAtTtlWhileVisibleReferenceRetainsResource);
    run("access refreshes idle TTL", refreshesIdleExpiryWhenTextureIsAccessed);
    run("clear removes cache lookup state", clearsLookupState);
    run("maximum TTL disables idle expiry", preservesLegacyNoExpiryBehaviorByDefault);
    run("cache honors byte budget and recency", limitsCachedBytesAndKeepsRecentEntries);
    run("oversized and expired entries do not consume cache budget",
        doesNotRetainOversizedEntryAndResetsByteAccounting);
    run("tracks cache stats across hits, misses, evictions, expiry, and clear",
        tracksStatsAcrossHitsMissesEvictionsExpiryAndClear);
    run("handles re-entrant insert without byte leak or crash",
        handlesReentrantInsertWithoutByteLeakOrCrash);
    run("prunes expired entries even with non-monotonic timestamps",
        prunesExpiredEntriesEvenWithNonMonotonicTimestamps);
    return 0;
}
