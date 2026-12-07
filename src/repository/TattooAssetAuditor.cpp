#include "repository/TattooAssetAuditor.h"

#include "textures/TextureResolver.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace stui::repository {
namespace {

constexpr std::string_view kTattooResourcePrefix =
    "textures\\actors\\character\\slavetats\\";
constexpr std::size_t kMaxSuggestedPaths = 3;

std::string foldAsciiLower(std::string_view value) {
    std::string folded(value);
    for (char& ch : folded) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return folded;
}

std::string normalizeBackslashes(std::string value) {
    for (char& ch : value) {
        if (ch == '/') ch = '\\';
    }
    return value;
}

std::string lowercaseFilename(std::string_view relativePath) {
    const auto slash = relativePath.find_last_of("\\/");
    const auto base = slash == std::string_view::npos
        ? relativePath
        : relativePath.substr(slash + 1);
    return foldAsciiLower(base);
}

bool endsWithDds(std::string_view path) noexcept {
    if (path.size() < 4) return false;
    const auto tail = path.substr(path.size() - 4);
    return tail[0] == '.' &&
        (tail[1] == 'd' || tail[1] == 'D') &&
        (tail[2] == 'd' || tail[2] == 'D') &&
        (tail[3] == 's' || tail[3] == 'S');
}

bool isCancelled(const std::atomic_bool* cancelFlag) noexcept {
    return cancelFlag && cancelFlag->load(std::memory_order_acquire);
}

struct LooseFileEntry {
    std::string displayPath;
    bool referenced{};
};

struct PendingReference {
    std::string sourceId;
    std::string packName;
    std::string tattooName;
    std::string area;
    std::string field;
    std::string normalizedPath;
    std::string canonicalKey;
};

}  // namespace

TattooAssetAuditReport auditTattooAssets(
    const TattooCatalogSnapshot& snapshot,
    const std::filesystem::path& looseRoot,
    const TattooArchiveExistsBatch& archiveExistsBatch,
    const std::atomic_bool* cancelFlag) {
    const auto startedAt = std::chrono::steady_clock::now();
    TattooAssetAuditReport report{};

    const auto finish = [&]() -> TattooAssetAuditReport {
        report.durationMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - startedAt).count();
        return report;
    };

    if (snapshot) {
        report.jsonSourceCount = snapshot->sourceCount;
        report.jsonIssues = snapshot->issues;
    }

    // 1. Enumerate loose .dds files under Data/textures/actors/character/SlaveTats/.
    std::unordered_map<std::string, LooseFileEntry> looseFiles;
    std::error_code fsError;
    const bool rootExists = !looseRoot.empty() &&
        std::filesystem::is_directory(looseRoot, fsError) && !fsError;
    if (!rootExists) {
        report.looseRootMissing = true;
    } else {
        std::filesystem::recursive_directory_iterator it(
            looseRoot,
            std::filesystem::directory_options::skip_permission_denied,
            fsError);
        const std::filesystem::recursive_directory_iterator end;
        while (!fsError && it != end) {
            if (isCancelled(cancelFlag)) {
                report.cancelled = true;
                return finish();
            }
            const auto& entry = *it;
            std::error_code entryError;
            const bool symlink = entry.is_symlink(entryError);
            if (!entryError && symlink) {
                if (entry.is_directory(entryError)) {
                    it.disable_recursion_pending();
                }
            } else if (!entryError && entry.is_regular_file(entryError) && !entryError) {
                const auto relative = std::filesystem::relative(
                    entry.path(), looseRoot, entryError);
                if (!entryError && !relative.empty() && !relative.is_absolute()) {
                    std::string displayPath = normalizeBackslashes(relative.string());
                    if (endsWithDds(displayPath)) {
                        const auto normalized = textures::TextureResolver::normalize(displayPath);
                        if (normalized) {
                            const auto key = foldAsciiLower(*normalized);
                            looseFiles.try_emplace(key, LooseFileEntry{
                                .displayPath = std::move(displayPath),
                                .referenced = false,
                            });
                        }
                    }
                }
            }
            it.increment(fsError);
        }
    }
    report.totalLooseDdsOnDisk = looseFiles.size();

    if (isCancelled(cancelFlag)) {
        report.cancelled = true;
        return finish();
    }

    // 2. Collect every texture reference from all catalog entries.
    std::unordered_set<std::string> uniqueReferencedKeys;
    std::unordered_set<std::string> matchedLooseKeys;
    std::vector<PendingReference> nonLooseRefs;
    std::vector<std::string> bsaCandidateKeys;
    std::unordered_set<std::string> seenBsaCandidateKeys;

    if (snapshot) {
        TattooFilter allFilter;
        allFilter.pageSize = std::numeric_limits<std::size_t>::max();
        const auto all = snapshot->repository.query(allFilter);
        report.totalEntries = all.entries.size();

        const auto inspectField = [&](const TattooDefinition& entry,
                                      std::string_view fieldName,
                                      std::string_view rawPath,
                                      bool required) {
            if (rawPath.empty()) {
                if (required) {
                    report.invalidPaths.push_back(TattooAssetInvalidPathFinding{
                        .sourceId = entry.sourceId,
                        .packName = entry.packName,
                        .tattooName = entry.name,
                        .area = entry.area,
                        .field = std::string(fieldName),
                        .rawPath = std::string(rawPath),
                    });
                }
                return;
            }
            const auto normalized = textures::TextureResolver::normalize(rawPath);
            if (!normalized) {
                report.invalidPaths.push_back(TattooAssetInvalidPathFinding{
                    .sourceId = entry.sourceId,
                    .packName = entry.packName,
                    .tattooName = entry.name,
                    .area = entry.area,
                    .field = std::string(fieldName),
                    .rawPath = std::string(rawPath),
                });
                return;
            }

            const std::string key = foldAsciiLower(*normalized);
            uniqueReferencedKeys.insert(key);
            if (auto found = looseFiles.find(key); found != looseFiles.end()) {
                found->second.referenced = true;
                matchedLooseKeys.insert(key);
                return;
            }

            nonLooseRefs.push_back(PendingReference{
                .sourceId = entry.sourceId,
                .packName = entry.packName,
                .tattooName = entry.name,
                .area = entry.area,
                .field = std::string(fieldName),
                .normalizedPath = *normalized,
                .canonicalKey = key,
            });
            if (seenBsaCandidateKeys.insert(key).second) {
                bsaCandidateKeys.push_back(key);
            }
        };

        for (const auto& entry : all.entries) {
            if (isCancelled(cancelFlag)) {
                report.cancelled = true;
                return finish();
            }
            inspectField(entry, "texture", entry.texturePath, true);
            if (entry.bump) {
                inspectField(entry, "bump", *entry.bump, false);
            }
            if (entry.glowTexture) {
                inspectField(entry, "glowTexture", *entry.glowTexture, false);
            }
            for (const auto& opt : entry.bumpOptions) {
                inspectField(entry, "bumpOptions", opt.path, false);
            }
            for (const auto& opt : entry.glowTextureOptions) {
                inspectField(entry, "glowTextureOptions", opt.path, false);
            }
        }
    }

    // 3. Probe non-loose unique candidates in BSA archives (single batched call).
    std::unordered_set<std::string> matchedBsaKeys;
    if (!bsaCandidateKeys.empty() && archiveExistsBatch) {
        if (isCancelled(cancelFlag)) {
            report.cancelled = true;
            return finish();
        }
        std::vector<std::string> resourcePaths;
        resourcePaths.reserve(bsaCandidateKeys.size());
        for (const auto& key : bsaCandidateKeys) {
            resourcePaths.push_back(std::string(kTattooResourcePrefix) + key);
        }
        const auto results = archiveExistsBatch(resourcePaths);
        const std::size_t count = std::min(results.size(), bsaCandidateKeys.size());
        for (std::size_t i = 0; i < count; ++i) {
            if (results[i]) {
                matchedBsaKeys.insert(bsaCandidateKeys[i]);
            }
        }
    }

    if (isCancelled(cancelFlag)) {
        report.cancelled = true;
        return finish();
    }

    // 4. Identify orphan loose .dds files and build filename hint indexes.
    std::unordered_map<std::string, std::vector<std::string>> orphanByFilename;
    std::unordered_map<std::string, std::vector<std::string>> allLooseByFilename;
    report.orphanLooseFiles.reserve(looseFiles.size());
    for (const auto& [key, entry] : looseFiles) {
        const auto filename = lowercaseFilename(entry.displayPath);
        allLooseByFilename[filename].push_back(entry.displayPath);
        if (entry.referenced) {
            ++report.referencedLooseDdsCount;
        } else {
            report.orphanLooseFiles.push_back(entry.displayPath);
            orphanByFilename[filename].push_back(entry.displayPath);
        }
    }
    std::ranges::sort(report.orphanLooseFiles, [](const std::string& a, const std::string& b) {
        return foldAsciiLower(a) < foldAsciiLower(b);
    });
    for (auto& [name, paths] : orphanByFilename) {
        std::ranges::sort(paths);
    }
    for (auto& [name, paths] : allLooseByFilename) {
        std::ranges::sort(paths);
    }
    report.orphanLooseDdsCount = report.orphanLooseFiles.size();

    // 5. Build missing findings with moved/renamed filename hints.
    std::unordered_set<std::string> missingUniqueKeys;
    for (auto& ref : nonLooseRefs) {
        if (matchedBsaKeys.contains(ref.canonicalKey)) continue;
        missingUniqueKeys.insert(ref.canonicalKey);

        std::vector<std::string> hints;
        const auto filename = lowercaseFilename(ref.normalizedPath);
        if (const auto orphanIt = orphanByFilename.find(filename);
            orphanIt != orphanByFilename.end()) {
            for (const auto& candidate : orphanIt->second) {
                if (hints.size() >= kMaxSuggestedPaths) break;
                hints.push_back(candidate);
            }
        }
        if (hints.empty()) {
            if (const auto allIt = allLooseByFilename.find(filename);
                allIt != allLooseByFilename.end()) {
                for (const auto& candidate : allIt->second) {
                    if (hints.size() >= kMaxSuggestedPaths) break;
                    hints.push_back(candidate);
                }
            }
        }

        report.missingTextures.push_back(TattooAssetMissingFinding{
            .sourceId = std::move(ref.sourceId),
            .packName = std::move(ref.packName),
            .tattooName = std::move(ref.tattooName),
            .area = std::move(ref.area),
            .field = std::move(ref.field),
            .normalizedPath = std::move(ref.normalizedPath),
            .suggestedPaths = std::move(hints),
        });
    }

    report.uniqueReferencedDds = uniqueReferencedKeys.size();
    report.matchedLooseCount = matchedLooseKeys.size();
    report.matchedBsaCount = matchedBsaKeys.size();
    report.missingUniqueCount = missingUniqueKeys.size();

    // 6. Deterministic sort for stable UI presentation, reports, and tests.
    std::ranges::sort(report.missingTextures,
        [](const TattooAssetMissingFinding& a, const TattooAssetMissingFinding& b) {
            return std::tie(a.sourceId, a.tattooName, a.field, a.normalizedPath) <
                std::tie(b.sourceId, b.tattooName, b.field, b.normalizedPath);
        });
    std::ranges::sort(report.invalidPaths,
        [](const TattooAssetInvalidPathFinding& a, const TattooAssetInvalidPathFinding& b) {
            return std::tie(a.sourceId, a.tattooName, a.field, a.rawPath) <
                std::tie(b.sourceId, b.tattooName, b.field, b.rawPath);
        });
    std::ranges::sort(report.jsonIssues,
        [](const TattooCatalogIssue& a, const TattooCatalogIssue& b) {
            return std::tie(a.sourceId, a.entryIndex, a.message) <
                std::tie(b.sourceId, b.entryIndex, b.message);
        });

    return finish();
}

std::string formatTattooAssetAuditReport(const TattooAssetAuditReport& report) {
    std::ostringstream out;
    out << "SlaveTats UI - Tattoo Pack Verification Report (JSON <-> DDS)\n";
    out << "=============================================================\n\n";
    out << "Summary\n";
    out << "-------\n";
    out << "Status: " << (report.cancelled ? "Cancelled" : (report.hasProblems() ? "Issues found" : "All checks passed")) << '\n';
    out << "Duration: " << std::fixed << std::setprecision(1) << report.durationMs << " ms\n";
    out << "JSON sources scanned: " << report.jsonSourceCount << '\n';
    out << "Tattoo entries: " << report.totalEntries << '\n';
    out << "Unique .dds referenced by JSON: " << report.uniqueReferencedDds
        << " (loose: " << report.matchedLooseCount
        << ", BSA: " << report.matchedBsaCount
        << ", missing unique: " << report.missingUniqueCount << ")\n";
    out << "Loose .dds in SlaveTats folder: " << report.totalLooseDdsOnDisk
        << " (referenced: " << report.referencedLooseDdsCount
        << ", unreferenced/orphan: " << report.orphanLooseDdsCount << ")\n";
    out << "Missing texture references: " << report.missingTextures.size() << '\n';
    out << "Invalid texture paths: " << report.invalidPaths.size() << '\n';
    out << "JSON parse issues: " << report.jsonIssues.size() << '\n';
    if (report.looseRootMissing) {
        out << "WARNING: Loose SlaveTats texture folder was not found on disk.\n";
    }
    out << '\n';

    if (!report.missingTextures.empty()) {
        out << "Missing .dds Referenced by JSON (" << report.missingTextures.size() << ")\n";
        out << "-------------------------------------------------------------\n";
        for (const auto& item : report.missingTextures) {
            out << "[" << item.sourceId << "] " << item.tattooName
                << " (" << item.area << ") [" << item.field << "] -> "
                << item.normalizedPath << '\n';
            for (const auto& hint : item.suggestedPaths) {
                out << "    Hint: found on disk at '" << hint << "'\n";
            }
        }
        out << '\n';
    }

    if (!report.invalidPaths.empty()) {
        out << "Invalid Texture Paths in JSON (" << report.invalidPaths.size() << ")\n";
        out << "-------------------------------------------------------------\n";
        for (const auto& item : report.invalidPaths) {
            out << "[" << item.sourceId << "] " << item.tattooName
                << " (" << item.area << ") [" << item.field << "] -> '"
                << item.rawPath << "'\n";
        }
        out << '\n';
    }

    if (!report.jsonIssues.empty()) {
        out << "JSON Parse Issues (" << report.jsonIssues.size() << ")\n";
        out << "-------------------------------------------------------------\n";
        for (const auto& issue : report.jsonIssues) {
            out << "[" << issue.sourceId << "]";
            if (issue.entryIndex) {
                out << " entry #" << *issue.entryIndex;
            }
            out << ": " << issue.message << '\n';
        }
        out << '\n';
    }

    if (!report.orphanLooseFiles.empty()) {
        out << "Unreferenced Loose .dds Files (" << report.orphanLooseFiles.size() << ")\n";
        out << "-------------------------------------------------------------\n";
        out << "(Note: Only loose files under Data/textures/actors/character/SlaveTats/ are listed.)\n";
        for (const auto& path : report.orphanLooseFiles) {
            out << "  " << path << '\n';
        }
        out << '\n';
    }

    return out.str();
}

}  // namespace stui::repository
