#pragma once

#include "repository/AsciiFold.h"
#include "repository/TattooSourceParser.h"
#include "repository/FavoriteIdentity.h"
#include "repository/RecentTattooIdentity.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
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
    [[nodiscard]] const TattooDefinition& definitionAt(std::size_t index) const noexcept {
        return m_entries[index].definition;
    }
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
    static constexpr std::uint32_t kEmptySlot = std::numeric_limits<std::uint32_t>::max();
    static constexpr std::uint8_t kMaterialGlow = 1u << 0;
    static constexpr std::uint8_t kMaterialBump = 1u << 1;
    static constexpr std::uint8_t kMaterialGloss = 1u << 2;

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

    struct EntryMeta {
        std::uint32_t domainId{};
        std::uint32_t sourceIdx{};
        std::uint32_t sectionId{};
        std::uint32_t areaId{};
        std::uint8_t materialMask{};
    };

    struct UniqueIndexSlot {
        std::uint32_t entryIdx{kEmptySlot};
        bool ambiguous{};
    };

    using FoldedIdMap = std::unordered_map<
        std::string,
        std::uint32_t,
        detail::TransparentFoldedHash,
        detail::TransparentFoldedEqual>;

    [[nodiscard]] std::uint32_t lookupFacetId(
        const FoldedIdMap& map,
        std::string_view raw) const noexcept;
    void collectAppliedMatches(
        const std::vector<TattooIdentity>& identities,
        std::vector<std::uint32_t>& out) const;
    void collectFavoriteMatches(
        const std::vector<FavoriteIdentity>& identities,
        std::vector<std::uint32_t>& out) const;
    void collectRecentMatches(
        const std::vector<RecentTattooIdentity>& identities,
        std::vector<std::uint32_t>& out) const;

    std::vector<IndexedDefinition> m_entries;
    std::vector<EntryMeta> m_meta;
    TattooFacets m_facets;

    FoldedIdMap m_domainIdByFolded;
    FoldedIdMap m_sourceIdxByFolded;
    FoldedIdMap m_sectionIdByFolded;
    FoldedIdMap m_areaIdByFolded;
    std::array<std::uint32_t, 4> m_standardAreaIds{
        kEmptySlot, kEmptySlot, kEmptySlot, kEmptySlot};
    bool m_hasMixedDomainCasing{};
    bool m_hasMixedSectionCasing{};
    bool m_hasMixedAreaCasing{};

    std::vector<std::vector<std::uint32_t>> m_entriesByDomain;
    std::vector<std::vector<std::uint32_t>> m_entriesBySource;
    std::vector<std::vector<std::uint32_t>> m_entriesBySection;
    std::vector<std::vector<std::uint32_t>> m_entriesByArea;

    // Copy-safe flat open-addressed / CSR hash indices referencing m_entries by index.
    std::vector<UniqueIndexSlot> m_uniqueAppliedBuckets;
    std::vector<UniqueIndexSlot> m_materialOptionsBuckets;
    std::vector<std::uint32_t> m_appliedHead;
    std::vector<std::uint32_t> m_appliedNext;
    std::vector<std::uint32_t> m_favoriteHead;
    std::vector<std::uint32_t> m_favoriteNext;
    std::vector<std::uint32_t> m_recentHead;
    std::vector<std::uint32_t> m_recentNext;
};

}  // namespace stui::repository
