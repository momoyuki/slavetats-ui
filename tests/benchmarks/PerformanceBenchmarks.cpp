#include "core/TattooLoadoutPlanner.h"
#include "localization/TranslationCatalog.h"
#include "native/NativeCatalogBrowserModel.h"
#include "native/NativeSlotWorkflowModel.h"
#include "native/NativeThumbnailController.h"
#include "reactive/ReactiveSlotStore.h"
#include "reactive/ReactiveTattooEvaluator.h"
#include "repository/TattooAssetAuditor.h"
#include "repository/TattooRepository.h"
#include "repository/TattooSourceParser.h"
#include "runtime/FavoriteStore.h"
#include "runtime/PluginConfigFile.h"
#include "runtime/RecentTattooStore.h"
#include "textures/TextureCache.h"
#include "textures/TextureResolver.h"
#include "textures/ThumbnailDiskCache.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

volatile std::uint64_t g_sink = 0;

template <class T>
inline void doNotOptimize(const T& value) noexcept {
    if constexpr (std::is_integral_v<T> || std::is_enum_v<T>) {
        g_sink = g_sink ^ static_cast<std::uint64_t>(value);
    } else if constexpr (std::is_floating_point_v<T>) {
        g_sink = g_sink ^ static_cast<std::uint64_t>(value * 1000.0);
    } else if constexpr (std::is_pointer_v<T>) {
        g_sink = g_sink ^ reinterpret_cast<std::uintptr_t>(value);
    } else {
        g_sink = g_sink ^ sizeof(T);
    }
}

struct BenchResult {
    std::string suite;
    std::string name;
    std::size_t iterations{};
    double totalMs{};
    double nsPerOp{};
    double opsPerSec{};
    std::uint64_t checksum{};
};

template <class Fn>
BenchResult runBench(
    std::string suite,
    std::string name,
    std::size_t warmupIters,
    std::size_t measureIters,
    Fn&& fn) {
    for (std::size_t i = 0; i < warmupIters; ++i) {
        fn(i);
    }
    const std::uint64_t startSink = g_sink;
    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < measureIters; ++i) {
        fn(i);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double totalNs =
        std::chrono::duration<double, std::nano>(t1 - t0).count();
    const double totalMs = totalNs / 1e6;
    const double nsPerOp = measureIters > 0 ? totalNs / static_cast<double>(measureIters) : 0.0;
    const double opsPerSec = nsPerOp > 0.0 ? 1e9 / nsPerOp : 0.0;
    return BenchResult{
        .suite = std::move(suite),
        .name = std::move(name),
        .iterations = measureIters,
        .totalMs = totalMs,
        .nsPerOp = nsPerOp,
        .opsPerSec = opsPerSec,
        .checksum = g_sink ^ startSink,
    };
}

struct TempDirGuard {
    std::filesystem::path path;
    explicit TempDirGuard(std::string_view suffix) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
            ("slavetatsui_bench_" + std::string(suffix) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

std::vector<stui::repository::TattooDefinition> makeSyntheticCatalog(std::size_t count) {
    static constexpr const char* kAreas[] = {"Body", "Face", "Hands", "Feet"};
    static constexpr const char* kDomains[] = {"default", "custom_a", "custom_b"};
    std::vector<stui::repository::TattooDefinition> defs;
    defs.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t packIdx = i % 40;
        const std::size_t secIdx = i % 120;
        stui::repository::TattooDefinition def;
        def.sourceId = "pack_" + std::to_string(packIdx);
        def.sourceFile = "pack_" + std::to_string(packIdx) + ".json";
        def.packName = "Synthetic Pack " + std::to_string(packIdx);
        def.sourceIndex = i;
        def.domain = kDomains[i % 3];
        def.section = "Section_" + std::to_string(secIdx);
        def.name = "Tattoo_" + std::to_string(i);
        def.area = kAreas[i % 4];
        def.texturePath = "pack_" + std::to_string(packIdx) + "/tattoo_" + std::to_string(i) + ".dds";
        if ((i % 3) == 0) {
            def.glow = 0xFF40A0;
            def.emissiveMult = 1.5F;
            def.glowTexture = "pack_" + std::to_string(packIdx) + "/glow_" + std::to_string(i) + ".dds";
            def.glowTextureOptions.push_back({"Default", *def.glowTexture});
            def.glowTextureOptions.push_back({"Bright", "pack_" + std::to_string(packIdx) + "/glow_b_" + std::to_string(i) + ".dds"});
        }
        if ((i % 5) == 0) {
            def.bump = "pack_" + std::to_string(packIdx) + "/bump_" + std::to_string(i) + ".dds";
            def.bumpOptions.push_back({"Normal", *def.bump});
        }
        if ((i % 7) == 0) {
            def.glossiness = 25.0F;
            def.specularStrength = 1.2F;
        }
        defs.push_back(std::move(def));
    }
    return defs;
}

std::string makeSyntheticJsonPack(std::size_t count) {
    static constexpr const char* kAreas[] = {"Body", "Face", "Hands", "Feet"};
    std::string out;
    out.reserve(count * 260);
    out += "[\n";
    for (std::size_t i = 0; i < count; ++i) {
        if (i > 0) {
            out += ",\n";
        }
        out += "  {\"domain\":\"default\",\"section\":\"Section_";
        out += std::to_string(i % 25);
        out += "\",\"name\":\"Tattoo_";
        out += std::to_string(i);
        out += "\",\"area\":\"";
        out += kAreas[i % 4];
        out += "\",\"texture\":\"pack_0\\\\tattoo_";
        out += std::to_string(i);
        out += ".dds\",\"glow\":16728224,\"emissiveMult\":1.5,\"glossiness\":12.5,\"specularStrength\":0.8}";
    }
    out += "\n]\n";
    return out;
}

void runSuite1Repository(std::vector<BenchResult>& results) {
    using namespace stui::repository;
    constexpr std::size_t kCatalogSize = 5000;
    const auto defs = makeSyntheticCatalog(kCatalogSize);
    const TattooRepository repo(defs);

    // 1a. TattooSourceParser
    TempDirGuard jsonDir("parser_json");
    const auto jsonFilePath = jsonDir.path / "bench_pack.json";
    {
        std::ofstream f(jsonFilePath, std::ios::binary);
        const auto jsonContent = makeSyntheticJsonPack(1000);
        f.write(jsonContent.data(), static_cast<std::streamsize>(jsonContent.size()));
    }
    const TattooSourceFile jsonSource{
        .sourceId = "bench_pack",
        .sourceFile = "bench_pack.json",
        .packName = "Bench Pack",
        .effectivePath = jsonFilePath,
    };
    results.push_back(runBench("Suite1_Repository", "TattooSourceParser::parse(1000)", 2, 20, [&](std::size_t) {
        auto report = parseTattooSource(jsonSource);
        doNotOptimize(report.definitions.size());
    }));

    // 1b. TattooRepository::query with applied + favorite + recent + area + material filters
    std::vector<TattooIdentity> applied;
    std::vector<FavoriteIdentity> favorites;
    std::vector<RecentTattooIdentity> recents;
    for (std::size_t i = 0; i < 64; ++i) {
        const auto& d = defs[i * 40];
        applied.push_back({d.section, d.name});
    }
    for (std::size_t i = 0; i < 250; ++i) {
        const auto& d = defs[i * 12];
        favorites.push_back(favoriteIdentity(d));
    }
    for (std::size_t i = 0; i < 24; ++i) {
        const auto& d = defs[i * 60];
        recents.push_back(recentTattooIdentity(d, static_cast<stui::core::TattooArea>(i % 4)));
    }

    TattooFilter filterAll;
    filterAll.domain = "default";
    filterAll.area = "Body";
    filterAll.appliedIdentities = applied;
    filterAll.favoriteIdentities = favorites;
    filterAll.recentIdentities = recents;
    filterAll.glowOnly = true;
    filterAll.pageSize = 24;

    results.push_back(runBench("Suite1_Repository", "TattooRepository::query(5000,multi)", 5, 200, [&](std::size_t) {
        auto page = repo.query(filterAll);
        doNotOptimize(page.matchedEntries);
    }));

    // 1c. TattooRepository::contextualFacets
    TattooFilter facetFilter;
    facetFilter.area = "Body";
    facetFilter.favoriteIdentities = favorites;
    results.push_back(runBench("Suite1_Repository", "TattooRepository::contextualFacets(5000)", 5, 150, [&](std::size_t) {
        auto f = repo.contextualFacets(facetFilter);
        doNotOptimize(f.sections.size() + f.sources.size());
    }));

    // 1d. findUniqueAppliedDefinition
    results.push_back(runBench("Suite1_Repository", "TattooRepository::findUniqueApplied(5000)", 10, 2000, [&](std::size_t i) {
        const auto& d = defs[(i * 37) % kCatalogSize];
        auto found = repo.findUniqueAppliedDefinition(d.domain, d.section, d.name, d.area, d.texturePath);
        doNotOptimize(found.has_value());
    }));

    // 1e. materialTextureOptions
    results.push_back(runBench("Suite1_Repository", "TattooRepository::materialOptions(5000)", 10, 2000, [&](std::size_t i) {
        const auto& d = defs[(i * 53) % kCatalogSize];
        auto found = repo.materialTextureOptions(d.domain, d.section, d.name, d.area);
        doNotOptimize(found.has_value());
    }));

    // 1f. TattooAssetAuditor
    TempDirGuard looseDir("audit_loose");
    for (std::size_t p = 0; p < 5; ++p) {
        std::filesystem::create_directories(looseDir.path / ("pack_" + std::to_string(p)));
        for (std::size_t j = 0; j < 10; ++j) {
            std::ofstream f(looseDir.path / ("pack_" + std::to_string(p)) / ("tattoo_" + std::to_string(j * 40 + p) + ".dds"), std::ios::binary);
            f.write("DDS ", 4);
        }
    }
    auto snapshot = std::make_shared<TattooCatalog>(TattooCatalog{
        .repository = repo,
        .sourceCount = 40,
        .issues = {},
    });
    results.push_back(runBench("Suite1_Repository", "TattooAssetAuditor::audit(5000)", 2, 15, [&](std::size_t) {
        auto report = auditTattooAssets(snapshot, looseDir.path);
        doNotOptimize(report.uniqueReferencedDds + report.missingUniqueCount);
    }));
}

void runSuite2Textures(std::vector<BenchResult>& results) {
    using namespace stui::textures;

    // 2a. TextureResolver::normalize & normalizeExternal
    const std::vector<std::string> samplePaths = {
        "textures/actors/character/slavetats/Pack_A/SubDir/Tattoo_01.DDS",
        "Pack_B\\Nested\\Glow_Mask_42.dds",
        "data\\textures\\actors\\character\\slavetats\\Pack_C\\Tattoo_99.dds",
        "Actors/Character/Character Assets/TintMasks/SkinDetail.dds",
    };
    results.push_back(runBench("Suite2_Textures", "TextureResolver::normalize+External", 100, 100000, [&](std::size_t i) {
        const auto& p = samplePaths[i % samplePaths.size()];
        auto n1 = TextureResolver::normalize(p);
        auto n2 = TextureResolver::normalizeExternal(p);
        doNotOptimize(n1.has_value() + n2.has_value());
    }));

    // 2b. TextureResolver::resolveLoose
    TempDirGuard looseDir("resolver_loose");
    std::filesystem::create_directories(looseDir.path / "pack_a");
    for (std::size_t i = 0; i < 32; ++i) {
        std::ofstream f(looseDir.path / "pack_a" / ("tex_" + std::to_string(i) + ".dds"), std::ios::binary);
        const std::string payload(128, static_cast<char>('A' + (i % 26)));
        f.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    }
    const TextureResolver resolver(looseDir.path);
    std::vector<std::string> loosePaths;
    for (std::size_t i = 0; i < 32; ++i) {
        loosePaths.push_back("pack_a\\tex_" + std::to_string(i) + ".dds");
    }
    results.push_back(runBench("Suite2_Textures", "TextureResolver::resolveLoose", 10, 1000, [&](std::size_t i) {
        auto res = resolver.resolveLoose(loosePaths[i % loosePaths.size()]);
        doNotOptimize(res.has_value() ? res->bytes.size() : 0);
    }));

    // 2c. TextureCache::get (hit path)
    constexpr std::size_t kCacheEntries = 512;
    TextureCache<int> cache(
        kCacheEntries,
        std::chrono::seconds(60),
        64 * 1024 * 1024,
        [](const int&) { return static_cast<std::size_t>(4096); });
    std::vector<std::string> cacheKeys;
    cacheKeys.reserve(kCacheEntries);
    const auto baseTime = TextureCacheClock::now();
    for (std::size_t i = 0; i < kCacheEntries; ++i) {
        cacheKeys.push_back("pack_0/sub_folder/tattoo_texture_" + std::to_string(i) + ".dds");
        (void)cache.getOrLoad(cacheKeys.back(), [&]() { return std::make_shared<int>(static_cast<int>(i)); }, baseTime);
    }
    results.push_back(runBench("Suite2_Textures", "TextureCache::get(512,hit)", 1000, 200000, [&](std::size_t i) {
        auto ptr = cache.get(cacheKeys[i % kCacheEntries], baseTime);
        doNotOptimize(ptr ? *ptr : 0);
    }));

    // 2d. TextureCache::getOrLoad churn + pruneExpired
    TextureCache<int> churnCache(
        256,
        std::chrono::seconds(10),
        4 * 1024 * 1024,
        [](const int&) { return static_cast<std::size_t>(4096); });
    std::vector<std::string> churnKeys;
    for (std::size_t i = 0; i < 512; ++i) {
        churnKeys.push_back("churn/pack/tattoo_" + std::to_string(i) + ".dds");
    }
    auto sharedInt = std::make_shared<int>(7);
    results.push_back(runBench("Suite2_Textures", "TextureCache::getOrLoad+prune", 100, 50000, [&](std::size_t i) {
        const auto now = baseTime + std::chrono::milliseconds(i);
        auto ptr = churnCache.getOrLoad(churnKeys[i % churnKeys.size()], [&]() { return sharedInt; }, now);
        if ((i & 15) == 0) {
            churnCache.pruneExpired(now);
        }
        doNotOptimize(ptr ? *ptr : 0);
    }));

    // 2e. ThumbnailDiskCache::revision + load + setMaxBytes(prune)
    TempDirGuard diskCacheDir("disk_cache");
    ThumbnailDiskCache diskCache(diskCacheDir.path, looseDir.path, 4 * 1024 * 1024);
    std::vector<std::uint8_t> fakeDds(1024, 0x42);
    std::vector<TextureResource> resources;
    for (std::size_t i = 0; i < 32; ++i) {
        auto r = TextureResolver::resource(TextureResourceKind::catalog, loosePaths[i]);
        if (r) {
            resources.push_back(*r);
            diskCache.store(*r, fakeDds);
        }
    }
    results.push_back(runBench("Suite2_Textures", "ThumbnailDiskCache::revision+load", 5, 500, [&](std::size_t i) {
        const auto& r = resources[i % resources.size()];
        auto rev = diskCache.revision(r);
        auto bytes = diskCache.load(r);
        doNotOptimize((rev ? *rev : 0) + (bytes ? bytes->size() : 0));
    }));
}

void runSuite3NativeAndLocalization(
    std::vector<BenchResult>& results,
    const std::filesystem::path& translationsDir) {
    using namespace stui::localization;
    using namespace stui::repository;
    using namespace stui::native;

    // 3a. TranslationCatalog::tr & widgetLabel
    if (!translationsDir.empty() && std::filesystem::exists(translationsDir)) {
        (void)catalog().load(translationsDir);
        selectLanguage("ja");
    }
    static constexpr const char* kUiKeys[] = {
        "Tattoo Browser",
        "Edit Appearance",
        "Current Slots",
        "Save##SaveAppearance",
        "Cancel##CancelAppearance",
        "Favorites only",
        "Glow only",
        "Bump only",
    };
    results.push_back(runBench("Suite3_Native_I18N", "TranslationCatalog::tr+widget", 1000, 200000, [&](std::size_t i) {
        const char* key = kUiKeys[i % 8];
        const char* t = tr(key);
        auto w = widgetLabel(key);
        doNotOptimize(static_cast<std::size_t>(t[0]) + w.size());
    }));

    // 3b. NativeCatalogBrowserModel filter & contextual reconciliation
    constexpr std::size_t kCatalogSize = 5000;
    const auto defs = makeSyntheticCatalog(kCatalogSize);
    auto snapshot = std::make_shared<TattooCatalog>(TattooCatalog{
        .repository = TattooRepository(defs),
        .sourceCount = 40,
        .issues = {},
    });
    NativeCatalogBrowserModel model([snapshot]() { return snapshot; });
    std::vector<FavoriteIdentity> favorites;
    for (std::size_t i = 0; i < 500; ++i) {
        favorites.push_back(favoriteIdentity(defs[i * 8]));
    }
    model.setFavoriteIdentities(favorites);
    model.refresh();

    results.push_back(runBench("Suite3_Native_I18N", "BrowserModel::setArea+reconcile(5000)", 3, 60, [&](std::size_t i) {
        static constexpr const char* kAreas[] = {"Body", "Face", "Hands", "Feet", ""};
        model.setArea(kAreas[i % 5]);
        doNotOptimize(model.page().matchedEntries + model.contextualFacets().sections.size());
    }));

    // 3c. NativeCatalogBrowserModel::isFavorite
    results.push_back(runBench("Suite3_Native_I18N", "BrowserModel::isFavorite(500fav)", 500, 50000, [&](std::size_t i) {
        doNotOptimize(model.isFavorite(defs[i % kCatalogSize]));
    }));

    // 3d. NativeCatalogBrowserModel::diskCacheBuildPaths
    results.push_back(runBench("Suite3_Native_I18N", "BrowserModel::diskCacheBuildPaths(5000)", 3, 50, [&](std::size_t) {
        auto paths = model.diskCacheBuildPaths();
        doNotOptimize(paths.size());
    }));

    // 3e. NativeThumbnailController::synchronize steady-state
    NativeThumbnailController thumbCtrl;
    std::vector<std::string> visiblePaths;
    for (std::size_t i = 0; i < 24; ++i) {
        visiblePaths.push_back(defs[i].texturePath);
    }
    auto epoch = std::make_shared<int>(1);
    const NativeThumbnailCacheLookup nullLookup = [](std::string_view) {
        return std::shared_ptr<stui::textures::D3D11Texture>{};
    };
    results.push_back(runBench("Suite3_Native_I18N", "ThumbnailController::synchronize(24)", 100, 20000, [&](std::size_t) {
        thumbCtrl.synchronize(epoch, visiblePaths, nullLookup);
        doNotOptimize(thumbCtrl.pinnedStats().entries);
    }));
}

void runSuite4CoreRuntimeReactive(std::vector<BenchResult>& results) {
    using namespace stui::core;
    using namespace stui::repository;
    using namespace stui::runtime;
    using namespace stui::reactive;

    // 4a. TattooLoadoutPlanner::planTattooLoadout (64 entries x 5000 available)
    TattooLoadoutPlanningInput planInput;
    planInput.actorFormId = 0x14;
    planInput.loadout.name = "BenchLoadout";
    static constexpr const char* kAreas[] = {"Body", "Face", "Hands", "Feet"};
    planInput.available.reserve(5000);
    for (std::size_t i = 0; i < 5000; ++i) {
        TattooEntry e;
        e.domain = "default";
        e.section = "Section_" + std::to_string(i % 120);
        e.name = "Tattoo_" + std::to_string(i);
        e.area = kAreas[i % 4];
        e.texturePath = "pack/tattoo_" + std::to_string(i) + ".dds";
        planInput.available.push_back(std::move(e));
    }
    for (std::size_t a = 0; a < 4; ++a) {
        planInput.slots[a].actorFormId = 0x14;
        planInput.slots[a].area = static_cast<TattooArea>(a);
        planInput.slots[a].configuredCount = 16;
        for (std::int32_t s = 0; s < 16; ++s) {
            TattooSlot slot;
            slot.index = s;
            slot.occupancy = SlotOccupancy::empty;
            planInput.slots[a].slots.push_back(std::move(slot));
        }
    }
    for (std::size_t i = 0; i < 64; ++i) {
        const std::size_t catIdx = (i * 73) % 5000;
        TattooLoadoutEntry le;
        le.area = static_cast<TattooArea>(catIdx % 4);
        le.slot = static_cast<std::int32_t>((i / 4) % 16);
        // Ensure unique (area, slot) positions
        le.area = static_cast<TattooArea>(i % 4);
        le.slot = static_cast<std::int32_t>(i / 4);
        const std::size_t alignedIdx = ((i * 72) + (i % 4)) % 5000;
        le.domain = "default";
        le.section = planInput.available[alignedIdx].section;
        le.name = planInput.available[alignedIdx].name;
        planInput.loadout.entries.push_back(std::move(le));
    }
    results.push_back(runBench("Suite4_Core_Runtime", "TattooLoadoutPlanner::plan(64x5000)", 5, 100, [&](std::size_t) {
        auto plan = planTattooLoadout(planInput);
        doNotOptimize(plan.has_value() ? plan->actions.size() : 0);
    }));

    // 4b. FavoriteStore + RecentTattooStore load/update
    TempDirGuard configDir("config_store");
    auto configFile = std::make_shared<PluginConfigFile>(configDir.path / "SlaveTatsUI.json");
    FavoriteStore favStore(configFile);
    RecentTattooStore recentStore(configFile);
    for (std::size_t i = 0; i < 40; ++i) {
        (void)favStore.setFavorite({"default", "pack_0", "Sec", "Tat_" + std::to_string(i)}, true);
    }
    results.push_back(runBench("Suite4_Core_Runtime", "Favorite+RecentStore::load+noopUpdate", 5, 200, [&](std::size_t i) {
        auto f = favStore.load();
        auto r = recentStore.load();
        auto noop = favStore.setFavorite({"default", "pack_0", "Sec", "Tat_" + std::to_string(i % 40)}, true);
        doNotOptimize((f ? f->size() : 0) + (r ? r->size() : 0) + (noop ? noop->size() : 0));
    }));

    // 4c. ReactiveSlotStore find + enabledRules + enabledCount
    ReactiveSlotStore store;
    for (std::int32_t s = 0; s < 32; ++s) {
        ReactiveSlotRule rule;
        rule.key = {static_cast<TattooArea>(s % 4), s};
        rule.binding = {"default", "Sec", "Tat_" + std::to_string(s), "pack/tat_" + std::to_string(s) + ".dds"};
        rule.profile.enabled = (s % 2 == 0);
        rule.profile.arousalPerHour = 2.0F;
        (void)store.upsert(std::move(rule));
    }
    results.push_back(runBench("Suite4_Core_Runtime", "ReactiveSlotStore::find+enabledCount", 1000, 200000, [&](std::size_t i) {
        const auto s = static_cast<std::int32_t>(i % 64);
        auto found = store.find({static_cast<TattooArea>(s % 4), s});
        doNotOptimize(store.enabledCount() + (found.has_value() ? 1u : 0u));
    }));

    // 4d. ReactiveSlotStore serialize + deserialize
    const std::string payload = store.serialize();
    results.push_back(runBench("Suite4_Core_Runtime", "ReactiveSlotStore::ser+deser(32)", 10, 1000, [&](std::size_t) {
        ReactiveSlotStore tmp;
        const bool ok = tmp.deserialize(payload);
        auto out = tmp.serialize();
        doNotOptimize(static_cast<std::size_t>(ok) + out.size());
    }));

    // 4e. ReactiveTattooEvaluator::evaluateReactiveVisual
    const ReactiveVisualState baseline{0x112233, 0.9F, 0x220044, 0.5F};
    ReactiveTattooProfile profile{};
    profile.enabled = true;
    profile.affectGlow = true;
    profile.affectAlpha = true;
    profile.affectColor = true;
    profile.minArousal = 20.0F;
    profile.maxArousal = 90.0F;
    results.push_back(runBench("Suite4_Core_Runtime", "ReactiveEvaluator::evaluateVisual", 1000, 500000, [&](std::size_t i) {
        const float arousal = static_cast<float>(i % 101);
        auto v = evaluateReactiveVisual(baseline, profile, arousal);
        doNotOptimize(v.glow ^ v.tint);
    }));
}

}  // namespace

int main(int argc, char** argv) {
    std::string suiteArg = "all";
    std::filesystem::path translationsDir;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--suite" && i + 1 < argc) {
            suiteArg = argv[++i];
        } else if (arg == "--translations" && i + 1 < argc) {
            translationsDir = argv[++i];
        }
    }

    std::vector<BenchResult> results;
    if (suiteArg == "all" || suiteArg == "1") {
        runSuite1Repository(results);
    }
    if (suiteArg == "all" || suiteArg == "2") {
        runSuite2Textures(results);
    }
    if (suiteArg == "all" || suiteArg == "3") {
        runSuite3NativeAndLocalization(results, translationsDir);
    }
    if (suiteArg == "all" || suiteArg == "4") {
        runSuite4CoreRuntimeReactive(results);
    }

    std::cout << "| Suite | Benchmark | Iters | Total (ms) | ns/op | ops/sec |\n";
    std::cout << "|---|---|---:|---:|---:|---:|\n";
    double grandTotalMs = 0.0;
    for (const auto& r : results) {
        grandTotalMs += r.totalMs;
        std::cout << "| " << r.suite
                  << " | " << r.name
                  << " | " << r.iterations
                  << " | " << std::fixed << std::setprecision(2) << r.totalMs
                  << " | " << std::fixed << std::setprecision(1) << r.nsPerOp
                  << " | " << std::fixed << std::setprecision(0) << r.opsPerSec
                  << " |\n";
    }
    std::cout << "\nGrand total benchmark time: " << std::fixed << std::setprecision(2)
              << grandTotalMs << " ms (sink=0x" << std::hex << g_sink << std::dec << ")\n";
    return 0;
}
