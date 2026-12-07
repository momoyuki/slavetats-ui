#pragma once

#include "repository/TattooCatalogStore.h"

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace stui::repository {

struct TattooAssetMissingFinding {
    std::string sourceId;
    std::string packName;
    std::string tattooName;
    std::string area;
    std::string field;
    std::string normalizedPath;
    std::vector<std::string> suggestedPaths;

    bool operator==(const TattooAssetMissingFinding&) const = default;
};

struct TattooAssetInvalidPathFinding {
    std::string sourceId;
    std::string packName;
    std::string tattooName;
    std::string area;
    std::string field;
    std::string rawPath;

    bool operator==(const TattooAssetInvalidPathFinding&) const = default;
};

struct TattooAssetAuditReport {
    std::size_t jsonSourceCount{};
    std::size_t totalEntries{};
    std::size_t uniqueReferencedDds{};
    std::size_t matchedLooseCount{};
    std::size_t matchedBsaCount{};
    std::size_t missingUniqueCount{};
    std::size_t totalLooseDdsOnDisk{};
    std::size_t referencedLooseDdsCount{};
    std::size_t orphanLooseDdsCount{};
    bool looseRootMissing{};
    bool cancelled{};
    double durationMs{};

    std::vector<TattooAssetMissingFinding> missingTextures;
    std::vector<TattooAssetInvalidPathFinding> invalidPaths;
    std::vector<TattooCatalogIssue> jsonIssues;
    std::vector<std::string> orphanLooseFiles;

    [[nodiscard]] bool hasProblems() const noexcept {
        return looseRootMissing ||
            !missingTextures.empty() ||
            !invalidPaths.empty() ||
            !jsonIssues.empty() ||
            !orphanLooseFiles.empty();
    }
};

// Probes whether each Skyrim resource path (e.g. "textures\\actors\\character\\slavetats\\...")
// exists in BSA / VFS. Returns one bool per input path (shorter/empty vector treated as false).
using TattooArchiveExistsBatch =
    std::function<std::vector<bool>(std::span<const std::string> resourcePaths)>;

[[nodiscard]] TattooAssetAuditReport auditTattooAssets(
    const TattooCatalogSnapshot& snapshot,
    const std::filesystem::path& looseRoot,
    const TattooArchiveExistsBatch& archiveExistsBatch = {},
    const std::atomic_bool* cancelFlag = nullptr);

[[nodiscard]] std::string formatTattooAssetAuditReport(
    const TattooAssetAuditReport& report);

}  // namespace stui::repository
