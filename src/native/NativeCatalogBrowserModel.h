#pragma once

#include "repository/TattooCatalogStore.h"
#include "repository/TattooRepository.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <vector>

namespace stui::native {

using CatalogSnapshotProvider = std::function<repository::TattooCatalogSnapshot()>;

class NativeCatalogBrowserModel {
public:
    static constexpr std::size_t kPageSize = 6;

    explicit NativeCatalogBrowserModel(CatalogSnapshotProvider provider);

    void refresh();
    void setSearch(std::string value);
    void setDomain(std::string value);
    void setSourceId(std::string value);
    void setSection(std::string value);
    void setArea(std::string value);
    void setAppliedOnly(bool value);
    void setAppliedTattooIdentities(std::vector<repository::TattooIdentity> identities);
    void setFavoritesOnly(bool value);
    void setFavoriteIdentities(std::vector<repository::FavoriteIdentity> identities);
    void setRecentlyUsedOnly(bool value);
    void setRecentTattooIdentities(
        std::vector<repository::RecentTattooIdentity> identities);
    void setGlowOnly(bool value);
    void setBumpOnly(bool value);
    void setGlossOnly(bool value);
    void previousPage();
    void nextPage();
    void setPageNumber(std::size_t oneBasedPage);

    [[nodiscard]] const repository::TattooFilter& filter() const noexcept;
    [[nodiscard]] const repository::TattooPage& page() const noexcept;
    [[nodiscard]] const repository::TattooPage& scrollPage() const;
    [[nodiscard]] std::size_t scrollRevision() const noexcept;
    [[nodiscard]] const repository::TattooFacets& contextualFacets() const;
    [[nodiscard]] repository::TattooCatalogSnapshot snapshot() const noexcept;
    [[nodiscard]] std::vector<std::string> diskCacheBuildPaths();
    [[nodiscard]] std::size_t totalTextureCount();
    [[nodiscard]] bool appliedOnly() const noexcept;
    [[nodiscard]] bool favoritesOnly() const noexcept;
    [[nodiscard]] bool recentlyUsedOnly() const noexcept;
    [[nodiscard]] bool glowOnly() const noexcept;
    [[nodiscard]] bool bumpOnly() const noexcept;
    [[nodiscard]] bool glossOnly() const noexcept;
    [[nodiscard]] bool isFavorite(const repository::TattooDefinition& tattoo) const noexcept;

private:
    static constexpr std::uint32_t kEmptyFavoriteSlot =
        std::numeric_limits<std::uint32_t>::max();

    void resetFilter();
    void reconcileContextualFilters();
    void query();
    void updatePage();
    void rebuildFavoriteIndex();

    CatalogSnapshotProvider m_provider;
    repository::TattooCatalogSnapshot m_snapshot;
    repository::TattooFilter m_filter{.pageSize = kPageSize};
    repository::TattooPage m_page{.pageSize = kPageSize};
    mutable repository::TattooPage m_scrollPage;
    mutable bool m_scrollPageDirty{false};
    std::size_t m_scrollRevision{};
    mutable repository::TattooFacets m_contextualFacets;
    mutable bool m_contextualFacetsDirty{true};
    std::vector<repository::TattooIdentity> m_appliedTattooIdentities;
    std::vector<repository::FavoriteIdentity> m_favoriteIdentities;
    std::vector<std::uint32_t> m_favoriteHashBuckets;
    std::vector<repository::RecentTattooIdentity> m_recentTattooIdentities;
    bool m_appliedOnly{};
    bool m_favoritesOnly{};
    bool m_recentlyUsedOnly{};
};

}  // namespace stui::native
