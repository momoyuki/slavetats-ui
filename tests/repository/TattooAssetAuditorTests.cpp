#include "repository/TattooAssetAuditor.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace {

namespace fs = std::filesystem;
using stui::repository::TattooAssetAuditReport;
using stui::repository::TattooCatalog;
using stui::repository::TattooCatalogIssue;
using stui::repository::TattooCatalogSnapshot;
using stui::repository::TattooDefinition;
using stui::repository::TattooRepository;
using stui::repository::TattooTextureOption;

class TempDir {
public:
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        m_path = fs::temp_directory_path() / ("stui-asset-auditor-" + std::to_string(stamp));
        fs::create_directories(m_path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(m_path, ec);
    }
    void touch(const fs::path& rel) const {
        fs::create_directories((m_path / rel).parent_path());
        std::ofstream out(m_path / rel, std::ios::binary);
        out << "DDS ";
    }
    [[nodiscard]] const fs::path& path() const noexcept { return m_path; }

private:
    fs::path m_path;
};

void expect(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

TattooDefinition makeEntry(
    std::string sourceId,
    std::string name,
    std::string texturePath,
    std::size_t index) {
    return TattooDefinition{
        .sourceId = std::move(sourceId),
        .sourceFile = "pack.json",
        .packName = "Test Pack",
        .sourceIndex = index,
        .name = std::move(name),
        .section = "Marks",
        .texturePath = std::move(texturePath),
        .area = "Body",
    };
}

void verifiesLooseBsaSharedMissingInvalidOrphanAndHints() {
    TempDir dir;
    dir.touch("PackA/tat_one.dds");
    dir.touch("PackA/tat_one_n.DDS");
    dir.touch("PackB/moved_tat.dds");
    dir.touch("PackB/unused_extra.dds");
    dir.touch("PackA/notes.txt");  // non-DDS must be ignored

    auto e1 = makeEntry("pack_a.json", "Alpha", "packa\\TAT_ONE.dds", 0);
    e1.bump = "PackA/tat_one_n.dds";
    e1.glowTexture = "PackA/missing_glow.dds";

    // Shares the exact same diffuse .dds as Alpha (many JSON -> 1 DDS).
    auto e2 = makeEntry("pack_a.json", "Alpha Variant", "PackA/tat_one.dds", 1);
    e2.bumpOptions.push_back(TattooTextureOption{.label = "Alt", .path = "pack_bsa/from_bsa_n.dds"});

    // Points to BSA-only diffuse texture.
    auto e3 = makeEntry("pack_bsa.json", "BSA Tat", "pack_bsa/bsa_only.dds", 2);

    // Points to wrong folder while PackB/moved_tat.dds exists as an orphan -> should generate hint!
    auto e4 = makeEntry("pack_b.json", "Moved Tat", "WrongFolder/moved_tat.dds", 3);

    // Invalid path (path traversal).
    auto e5 = makeEntry("pack_b.json", "Bad Path", "../escape.dds", 4);

    TattooCatalog catalog{
        .repository = TattooRepository({e1, e2, e3, e4, e5}),
        .sourceCount = 3,
        .issues = {
            TattooCatalogIssue{
                .sourceId = "broken.json",
                .entryIndex = 7,
                .message = "missing texture field",
            },
        },
    };
    const auto snapshot = std::make_shared<const TattooCatalog>(std::move(catalog));

    std::vector<std::string> probedBsaPaths;
    const std::unordered_set<std::string> bsaSet{
        "textures\\actors\\character\\slavetats\\pack_bsa\\bsa_only.dds",
        "textures\\actors\\character\\slavetats\\pack_bsa\\from_bsa_n.dds",
    };
    const auto report = stui::repository::auditTattooAssets(
        snapshot,
        dir.path(),
        [&](std::span<const std::string> paths) {
            std::vector<bool> results;
            results.reserve(paths.size());
            for (const auto& p : paths) {
                probedBsaPaths.push_back(p);
                results.push_back(bsaSet.contains(p));
            }
            return results;
        });

    expect(!report.cancelled && !report.looseRootMissing, "audit should complete cleanly");
    expect(report.jsonSourceCount == 3 && report.totalEntries == 5,
        "expected 3 JSON sources and 5 tattoo entries");
    expect(report.totalLooseDdsOnDisk == 4, "expected 4 loose .dds files (ignoring .txt)");
    expect(report.referencedLooseDdsCount == 2 && report.orphanLooseDdsCount == 2,
        "expected 2 referenced loose .dds and 2 orphan loose .dds");
    expect(report.uniqueReferencedDds == 6,
        "expected 6 unique normalized referenced .dds paths (2 loose + 2 BSA + 2 missing)");
    expect(report.matchedLooseCount == 2 && report.matchedBsaCount == 2 &&
            report.missingUniqueCount == 2,
        "expected exact loose/BSA/missing breakdown");
    expect(probedBsaPaths.size() == 4,
        "only non-loose unique paths should be probed against BSA");

    expect(report.missingTextures.size() == 2, "expected 2 missing texture findings");
    bool sawGlowMissing = false;
    bool sawMovedWithHint = false;
    for (const auto& missing : report.missingTextures) {
        if (missing.tattooName == "Alpha" && missing.field == "glowTexture") {
            sawGlowMissing = true;
            expect(missing.suggestedPaths.empty(), "missing glow with no matching filename has no hint");
        }
        if (missing.tattooName == "Moved Tat" && missing.field == "texture") {
            sawMovedWithHint = true;
            expect(missing.suggestedPaths.size() == 1 &&
                    missing.suggestedPaths.front() == "PackB\\moved_tat.dds",
                "moved tattoo should suggest matching orphan filename on disk");
        }
    }
    expect(sawGlowMissing && sawMovedWithHint, "missing findings should include both glow and moved hint");

    expect(report.invalidPaths.size() == 1 && report.invalidPaths.front().rawPath == "../escape.dds",
        "traversal path should be classified as invalid");
    expect(report.jsonIssues.size() == 1 && report.jsonIssues.front().sourceId == "broken.json",
        "catalog JSON parse issues should be included");
    expect(report.orphanLooseFiles.size() == 2 &&
            report.orphanLooseFiles[0] == "PackB\\moved_tat.dds" &&
            report.orphanLooseFiles[1] == "PackB\\unused_extra.dds",
        "orphan loose .dds files should be sorted deterministically");

    const auto text = stui::repository::formatTattooAssetAuditReport(report);
    expect(text.find("Missing .dds Referenced by JSON (2)") != std::string::npos &&
            text.find("Hint: found on disk at 'PackB\\moved_tat.dds'") != std::string::npos &&
            text.find("Unreferenced Loose .dds Files (2)") != std::string::npos,
        "formatted report should contain summary, hints, and orphan list");
}

void healthyPackReportsZeroProblems() {
    TempDir dir;
    dir.touch("clean/tat.dds");
    const auto snapshot = std::make_shared<const TattooCatalog>(TattooCatalog{
        .repository = TattooRepository({makeEntry("clean.json", "Clean", "clean/tat.dds", 0)}),
        .sourceCount = 1,
    });
    const auto report = stui::repository::auditTattooAssets(snapshot, dir.path());
    expect(!report.hasProblems(), "matching pack should report zero problems");
    expect(report.matchedLooseCount == 1 && report.orphanLooseDdsCount == 0,
        "expected 1 loose match and 0 orphans");
}

void handlesMissingLooseRootAndCancellation() {
    const auto snapshot = std::make_shared<const TattooCatalog>(TattooCatalog{
        .repository = TattooRepository({makeEntry("a.json", "A", "a.dds", 0)}),
        .sourceCount = 1,
    });
    const auto missingRoot = fs::temp_directory_path() / "stui-definitely-nonexistent-root-12345";
    const auto reportMissing = stui::repository::auditTattooAssets(snapshot, missingRoot);
    expect(reportMissing.looseRootMissing && reportMissing.missingTextures.size() == 1,
        "missing loose root should set flag and report unfound texture");

    std::atomic_bool cancelled{true};
    const auto reportCancelled = stui::repository::auditTattooAssets(
        snapshot, missingRoot, {}, &cancelled);
    expect(reportCancelled.cancelled, "pre-cancelled audit should abort immediately");
}

void handlesDuplicateMissingReferencesAndEmptyRequiredPath() {
    TempDir dir;
    auto e1 = makeEntry("p.json", "First", "Pack/shared_missing.dds", 0);
    auto e2 = makeEntry("p.json", "Second", "PACK\\SHARED_MISSING.DDS", 1);
    auto e3 = makeEntry("p.json", "Empty", "", 2);
    const auto snapshot = std::make_shared<const TattooCatalog>(TattooCatalog{
        .repository = TattooRepository({e1, e2, e3}),
        .sourceCount = 1,
    });
    const auto report = stui::repository::auditTattooAssets(snapshot, dir.path());
    expect(report.missingTextures.size() == 2 && report.missingUniqueCount == 1,
        "duplicate case-variant missing refs should report 2 findings and 1 unique missing");
    expect(report.invalidPaths.size() == 1 && report.invalidPaths.front().tattooName == "Empty",
        "empty required texture path should report invalid finding");
}

template <class Fn>
void run(std::string_view name, Fn&& fn) {
    try {
        fn();
        std::cout << "PASS " << name << '\n';
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    run("verifies loose, BSA, shared, missing, invalid, orphan, and hints",
        verifiesLooseBsaSharedMissingInvalidOrphanAndHints);
    run("healthy pack reports zero problems", healthyPackReportsZeroProblems);
    run("handles missing loose root and cancellation", handlesMissingLooseRootAndCancellation);
    run("handles duplicate missing references and empty required path",
        handlesDuplicateMissingReferencesAndEmptyRequiredPath);
    return 0;
}
