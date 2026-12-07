#pragma once

#include "repository/TattooSourceParser.h"
#include "repository/FavoriteIdentity.h"
#include "repository/RecentTattooIdentity.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace stui::repository {

inline constexpr std::size_t kDefaultTattooPageSize = 24;

struct TattooIdentity {
    std::string section;
    std::string name;

    bool operator==(const TattooIdentity&) const = default;
};

struct TattooFilter {
    std::string search;
    std::string domain;
    std::string sourceId;
    std::string section;
    std::string area;
    std::optional<std::vector<TattooIdentity>> appliedIdentities;
    std::optional<std::vector<FavoriteIdentity>> favoriteIdentities;
    std::optional<std::vector<RecentTattooIdentity>> recentIdentities;
    bool glowOnly{};
    bool bumpOnly{};
    bool glossOnly{};
    std::size_t pageIndex{};
    std::size_t pageSize{kDefaultTattooPageSize};
};

struct TattooPage {
    std::vector<TattooDefinition> entries;
    std::size_t totalEntries{};
    std::size_t matchedEntries{};
    std::size_t pageIndex{};
    std::size_t pageSize{kDefaultTattooPageSize};
    std::size_t pageCount{};
};

struct TattooSourceOption {
    std::string sourceId;
    std::string packName;

    bool operator==(const TattooSourceOption&) const = default;
};

struct TattooFacets {
    std::vector<std::string> domains;
    std::vector<TattooSourceOption> sources;
    std::vector<std::string> sections;
    std::vector<std::string> areas;
};

struct TattooMaterialTextureOptions {
    std::vector<TattooTextureOption> glow;
    std::vector<TattooTextureOption> bump;

    bool operator==(const TattooMaterialTextureOptions&) const = default;
};

class TattooRepository {
public:
    explicit TattooRepository(std::vector<TattooDefinition> definitions);

    [[nodiscard]] TattooPage query(const TattooFilter& filter = {}) const;
    [[nodiscard]] std::size_t size() const noexcept { return m_entries.size(); }
    [[nodiscard]] std::optional<TattooDefinition> findUniqueAppliedDefinition(
        std::string_view domain, std::string_view section, std::string_view name,
        std::string_view area, std::string_view texturePath) const;
    [[nodiscard]] const TattooFacets& facets() const noexcept;
    [[nodiscard]] TattooFacets contextualFacets(const TattooFilter& filter) const;
    [[nodiscard]] std::optional<TattooMaterialTextureOptions> materialTextureOptions(
        std::string_view domain,
        std::string_view section,
        std::string_view name,
        std::string_view area) const;

private:
    struct IndexedDefinition {
        TattooDefinition definition;
        std::string foldedSearch;
        std::string foldedDomain;
        std::string foldedSourceId;
        std::string foldedSection;
        std::string foldedArea;
        std::string foldedPackName;
        std::string foldedName;
        std::string foldedTexturePath;
    };

    std::vector<IndexedDefinition> m_entries;
    TattooFacets m_facets;
};

}  // namespace stui::repository
