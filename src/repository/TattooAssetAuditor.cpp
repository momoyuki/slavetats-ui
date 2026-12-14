#include "repository/TattooAssetAuditor.h"

#include "repository/AsciiFold.h"
#include "textures/TextureResolver.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace stui::repository {
namespace {

constexpr std::string_view kTattooResourcePrefix =
    "textures\\actors\\character\\slavetats\\";
constexpr std::size_t kMaxSuggestedPaths = 3;
constexpr std::uint32_t kNoCandidateIdx = std::numeric_limits<std::uint32_t>::max();

void normalizeBackslashesInPlace(std::string& value) noexcept {
    for (char& ch : value) {
        if (ch == '/') ch = '\\';
    }
}

std::string_view extractFilenameView(std::string_view relativePath) noexcept {
    const auto slash = relativePath.find_last_of("\\/");
    return slash == std::string_view::npos
        ? relativePath
        : relativePath.substr(slash + 1);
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
    std::size_t defIndex{};
    std::string_view field;
    std::string normalizedPath;
    std::uint32_t bsaCandidateIdx{};
};

// Open-addressed flat table for unique referenced texture paths without per-node heap allocations.
struct FlatUniquePathTable {
    static constexpr std::uint32_t kEmpty = std::numeric_limits<std::uint32_t>::max();
    static constexpr std::uint32_t kLooseTag = 0x80000000u;

    std::vector<std::uint32_t> slots;
    // Stores the index into nonLooseRefs of the first reference for each unique non-loose path.
    std::vector<std::uint32_t> bsaFirstRefIdx;
    std::vector<std::string> looseKeys;
    std::size_t count{};

    void reserve(const std::size_t expected) {
        const std::size_t cap = std::bit_ceil(std::max<std::size_t>(16, expected * 2));
        slots.assign(cap, kEmpty);
        bsaFirstRefIdx.reserve(expected);
    }

    void rehash(const std::vector<PendingReference>& refs) {
        const std::size_t newCap = slots.empty() ? 32 : slots.size() * 2;
        std::vector<std::uint32_t> next(newCap, kEmpty);
        const std::size_t mask = newCap - 1;
        for (const std::uint32_t tag : slots) {
            if (tag == kEmpty) continue;
            const std::string_view key = (tag & kLooseTag)
                ? std::string_view(looseKeys[tag & ~kLooseTag])
                : std::string_view(refs[bsaFirstRefIdx[tag]].normalizedPath);
            std::size_t pos = detail::hashFoldedAscii(key) & mask;
            while (next[pos] != kEmpty) {
                pos = (pos + 1) & mask;
            }
            next[pos] = tag;
        }
        slots = std::move(next);
    }

    // Returns {found, isLoose, bsaIdx}.
    struct Lookup {
        bool found{};
        bool isLoose{};
        std::uint32_t bsaIdx{kNoCandidateIdx};
    };

    [[nodiscard]] Lookup find(
        const std::string_view path,
        const std::size_t hash,
        const std::vector<PendingReference>& refs) const noexcept {
        if (slots.empty()) return {};
        const std::size_t mask = slots.size() - 1;
        std::size_t pos = hash & mask;
        while (true) {
            const std::uint32_t tag = slots[pos];
            if (tag == kEmpty) return {};
            const bool isLoose = (tag & kLooseTag) != 0;
            const std::string_view key = isLoose
                ? std::string_view(looseKeys[tag & ~kLooseTag])
                : std::string_view(refs[bsaFirstRefIdx[tag]].normalizedPath);
            if (detail::equalsFoldedAscii(key, path)) {
                return Lookup{.found = true, .isLoose = isLoose, .bsaIdx = isLoose ? kNoCandidateIdx : tag};
            }
            pos = (pos + 1) & mask;
        }
    }

    void insertLoose(
        std::string foldedOrNormalized,
        const std::size_t hash,
        const std::vector<PendingReference>& refs) {
        if ((count + 1) * 10 >= slots.size() * 7) rehash(refs);
        const auto idx = static_cast<std::uint32_t>(looseKeys.size());
        looseKeys.push_back(std::move(foldedOrNormalized));
        const std::size_t mask = slots.size() - 1;
        std::size_t pos = hash & mask;
        while (slots[pos] != kEmpty) pos = (pos + 1) & mask;
        slots[pos] = idx | kLooseTag;
        ++count;
    }

    std::uint32_t insertBsaCandidate(
        const std::uint32_t firstRefIdx,
        const std::size_t hash,
        const std::vector<PendingReference>& refs) {
        if ((count + 1) * 10 >= slots.size() * 7) rehash(refs);
        const auto idx = static_cast<std::uint32_t>(bsaFirstRefIdx.size());
        bsaFirstRefIdx.push_back(firstRefIdx);
        const std::size_t mask = slots.size() - 1;
        std::size_t pos = hash & mask;
        while (slots[pos] != kEmpty) pos = (pos + 1) & mask;
        slots[pos] = idx;
        ++count;
        return idx;
    }
};

using FoldedLooseMap = std::unordered_map<
    std::string,
    LooseFileEntry,
    detail::TransparentFoldedHash,
    detail::TransparentFoldedEqual>;

using FoldedFilenameMap = std::unordered_map<
    std::string,
    std::vector<const std::string*>,
    detail::TransparentFoldedHash,
    detail::TransparentFoldedEqual>;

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
    FoldedLooseMap looseFiles;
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
                const auto relative = entry.path().lexically_relative(looseRoot);
                if (!relative.empty() && !relative.is_absolute()) {
                    std::string displayPath = relative.string();
                    normalizeBackslashesInPlace(displayPath);
                    if (endsWithDds(displayPath)) {
                        const auto normalized = textures::TextureResolver::normalize(displayPath);
                        if (normalized) {
                            looseFiles.try_emplace(
                                *normalized,
                                LooseFileEntry{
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

    // 2. Collect every texture reference from all catalog entries (zero-copy repo iteration).
    FlatUniquePathTable uniquePaths;
    std::vector<PendingReference> nonLooseRefs;
    std::size_t matchedLooseUniqueCount = 0;

    if (snapshot) {
        const auto& repo = snapshot->repository;
        const std::size_t entryCount = repo.size();
        report.totalEntries = entryCount;
        uniquePaths.reserve(entryCount * 2);
        nonLooseRefs.reserve(entryCount * 2);

        const auto inspectField = [&](const std::size_t defIndex,
                                      const TattooDefinition& entry,
                                      const std::string_view fieldName,
                                      const std::string_view rawPath,
                                      const bool required) {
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
            auto normalized = textures::TextureResolver::normalize(rawPath);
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

            const std::size_t pathHash = detail::hashFoldedAscii(*normalized);
            const auto foundUnique = uniquePaths.find(*normalized, pathHash, nonLooseRefs);
            if (foundUnique.found) {
                if (foundUnique.isLoose) {
                    return;
                }
                nonLooseRefs.push_back(PendingReference{
                    .defIndex = defIndex,
                    .field = fieldName,
                    .normalizedPath = std::move(*normalized),
                    .bsaCandidateIdx = foundUnique.bsaIdx,
                });
                return;
            }

            if (!looseFiles.empty()) {
                if (auto foundLoose = looseFiles.find(*normalized); foundLoose != looseFiles.end()) {
                    foundLoose->second.referenced = true;
                    uniquePaths.insertLoose(std::move(*normalized), pathHash, nonLooseRefs);
                    ++matchedLooseUniqueCount;
                    return;
                }
            }

            const auto refIdx = static_cast<std::uint32_t>(nonLooseRefs.size());
            nonLooseRefs.push_back(PendingReference{
                .defIndex = defIndex,
                .field = fieldName,
                .normalizedPath = std::move(*normalized),
                .bsaCandidateIdx = 0,
            });
            const std::uint32_t bsaIdx = uniquePaths.insertBsaCandidate(
                refIdx, pathHash, nonLooseRefs);
            nonLooseRefs.back().bsaCandidateIdx = bsaIdx;
        };

        for (std::size_t i = 0; i < entryCount; ++i) {
            if ((i & 63) == 0 && isCancelled(cancelFlag)) {
                report.cancelled = true;
                return finish();
            }
            const auto& entry = repo.definitionAt(i);
            inspectField(i, entry, "texture", entry.texturePath, true);
            if (entry.bump) {
                inspectField(i, entry, "bump", *entry.bump, false);
            }
            if (entry.glowTexture) {
                inspectField(i, entry, "glowTexture", *entry.glowTexture, false);
            }
            for (const auto& opt : entry.bumpOptions) {
                inspectField(i, entry, "bumpOptions", opt.path, false);
            }
            for (const auto& opt : entry.glowTextureOptions) {
                inspectField(i, entry, "glowTextureOptions", opt.path, false);
            }
        }
    }

    // 3. Probe non-loose unique candidates in BSA archives (single batched call).
    const std::size_t bsaCandidateCount = uniquePaths.bsaFirstRefIdx.size();
    std::vector<std::uint8_t> bsaMatched(bsaCandidateCount, 0);
    std::size_t matchedBsaCount = 0;
    if (bsaCandidateCount > 0 && archiveExistsBatch) {
        if (isCancelled(cancelFlag)) {
            report.cancelled = true;
            return finish();
        }
        std::vector<std::string> resourcePaths;
        resourcePaths.reserve(bsaCandidateCount);
        for (const std::uint32_t refIdx : uniquePaths.bsaFirstRefIdx) {
            const auto& normPath = nonLooseRefs[refIdx].normalizedPath;
            std::string fullPath;
            fullPath.reserve(kTattooResourcePrefix.size() + normPath.size());
            fullPath.append(kTattooResourcePrefix);
            for (const char ch : normPath) {
                fullPath.push_back(detail::foldAsciiChar(ch));
            }
            resourcePaths.push_back(std::move(fullPath));
        }
        const auto results = archiveExistsBatch(resourcePaths);
        const std::size_t count = std::min(results.size(), bsaCandidateCount);
        for (std::size_t i = 0; i < count; ++i) {
            if (results[i]) {
                bsaMatched[i] = 1;
                ++matchedBsaCount;
            }
        }
    }

    if (isCancelled(cancelFlag)) {
        report.cancelled = true;
        return finish();
    }

    // 4. Identify orphan loose .dds files and build filename hint indexes.
    FoldedFilenameMap orphanByFilename;
    FoldedFilenameMap allLooseByFilename;
    if (!looseFiles.empty()) {
        report.orphanLooseFiles.reserve(looseFiles.size());
        orphanByFilename.reserve(looseFiles.size());
        allLooseByFilename.reserve(looseFiles.size());
        for (const auto& [key, entry] : looseFiles) {
            const auto filenameView = extractFilenameView(entry.displayPath);
            auto allIt = allLooseByFilename.find(filenameView);
            if (allIt == allLooseByFilename.end()) {
                allIt = allLooseByFilename.emplace(
                    std::string(filenameView), std::vector<const std::string*>{}).first;
            }
            allIt->second.push_back(&entry.displayPath);
            if (entry.referenced) {
                ++report.referencedLooseDdsCount;
            } else {
                report.orphanLooseFiles.push_back(entry.displayPath);
                auto orphIt = orphanByFilename.find(filenameView);
                if (orphIt == orphanByFilename.end()) {
                    orphIt = orphanByFilename.emplace(
                        std::string(filenameView), std::vector<const std::string*>{}).first;
                }
                orphIt->second.push_back(&entry.displayPath);
            }
        }
        std::ranges::sort(report.orphanLooseFiles, [](const std::string& a, const std::string& b) {
            return detail::lessFoldedAscii(a, b);
        });
        const auto ptrLess = [](const std::string* a, const std::string* b) { return *a < *b; };
        for (auto& [name, paths] : orphanByFilename) {
            std::ranges::sort(paths, ptrLess);
        }
        for (auto& [name, paths] : allLooseByFilename) {
            std::ranges::sort(paths, ptrLess);
        }
    }
    report.orphanLooseDdsCount = report.orphanLooseFiles.size();

    // 5. Sort compact integer indices (avoids swapping PendingReference strings),
    //    then build findings with moved/renamed filename hints.
    if (snapshot && !nonLooseRefs.empty()) {
        const auto& repo = snapshot->repository;
        std::vector<std::uint32_t> sortedOrder;
        sortedOrder.reserve(nonLooseRefs.size());
        for (std::uint32_t idx = 0; idx < static_cast<std::uint32_t>(nonLooseRefs.size()); ++idx) {
            if (!bsaMatched[nonLooseRefs[idx].bsaCandidateIdx]) {
                sortedOrder.push_back(idx);
            }
        }
        std::ranges::sort(sortedOrder,
            [&repo, &nonLooseRefs](const std::uint32_t ia, const std::uint32_t ib) {
                const auto& a = nonLooseRefs[ia];
                const auto& b = nonLooseRefs[ib];
                if (a.defIndex == b.defIndex) {
                    return std::tie(a.field, a.normalizedPath) <
                        std::tie(b.field, b.normalizedPath);
                }
                const auto& da = repo.definitionAt(a.defIndex);
                const auto& db = repo.definitionAt(b.defIndex);
                return std::tie(da.sourceId, da.name, a.field, a.normalizedPath) <
                    std::tie(db.sourceId, db.name, b.field, b.normalizedPath);
            });

        std::vector<std::uint8_t> missingUniqueSeen(bsaCandidateCount, 0);
        std::size_t missingUniqueCount = 0;
        report.missingTextures.reserve(sortedOrder.size());
        const bool hasHints = !looseFiles.empty();

        for (const std::uint32_t idx : sortedOrder) {
            auto& ref = nonLooseRefs[idx];
            if (!missingUniqueSeen[ref.bsaCandidateIdx]) {
                missingUniqueSeen[ref.bsaCandidateIdx] = 1;
                ++missingUniqueCount;
            }

            std::vector<std::string> hints;
            if (hasHints) {
                const auto filenameView = extractFilenameView(ref.normalizedPath);
                if (const auto orphanIt = orphanByFilename.find(filenameView);
                    orphanIt != orphanByFilename.end()) {
                    const std::size_t take = std::min(orphanIt->second.size(), kMaxSuggestedPaths);
                    hints.reserve(take);
                    for (std::size_t h = 0; h < take; ++h) {
                        hints.push_back(*orphanIt->second[h]);
                    }
                }
                if (hints.empty()) {
                    if (const auto allIt = allLooseByFilename.find(filenameView);
                        allIt != allLooseByFilename.end()) {
                        const std::size_t take = std::min(allIt->second.size(), kMaxSuggestedPaths);
                        hints.reserve(take);
                        for (std::size_t h = 0; h < take; ++h) {
                            hints.push_back(*allIt->second[h]);
                        }
                    }
                }
            }

            const auto& entry = repo.definitionAt(ref.defIndex);
            report.missingTextures.push_back(TattooAssetMissingFinding{
                .sourceId = entry.sourceId,
                .packName = entry.packName,
                .tattooName = entry.name,
                .area = entry.area,
                .field = std::string(ref.field),
                .normalizedPath = std::move(ref.normalizedPath),
                .suggestedPaths = std::move(hints),
            });
        }
        report.missingUniqueCount = missingUniqueCount;
    }

    report.uniqueReferencedDds = uniquePaths.count;
    report.matchedLooseCount = matchedLooseUniqueCount;
    report.matchedBsaCount = matchedBsaCount;

    // 6. Deterministic sort for remaining finding lists.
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
