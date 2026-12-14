#include "native/NativeCatalogBrowserModel.h"
#include "repository/AsciiFold.h"

#include <algorithm>
#include <bit>
#include <limits>
#include <string_view>
#include <utility>

namespace stui::native {
namespace {

template <class Range, class Projection>
bool containsFolded(const Range& values, std::string_view value, Projection projection) {
    return std::ranges::any_of(values, [&](const auto& candidate) {
        return repository::detail::equalsFoldedAscii(std::invoke(projection, candidate), value);
    });
}

[[nodiscard]] std::size_t hashFavoriteIdentityParts(
    const std::string_view domain,
    const std::string_view sourceId,
    const std::string_view section,
    const std::string_view name) noexcept {
    namespace d = repository::detail;
    std::size_t h = d::hashStringView(domain);
    h = d::hashCombine(h, d::hashStringView(sourceId));
    h = d::hashCombine(h, d::hashStringView(section));
    h = d::hashCombine(h, d::hashStringView(name));
    return h;
}

}  // namespace

NativeCatalogBrowserModel::NativeCatalogBrowserModel(CatalogSnapshotProvider provider) :
    m_provider(std::move(provider)) {}

void NativeCatalogBrowserModel::refresh() {
    repository::TattooCatalogSnapshot next = m_provider ? m_provider() : nullptr;
    if (next == m_snapshot) {
        return;
    }

    m_snapshot = std::move(next);
    m_contextualFacetsDirty = true;
    resetFilter();
    query();
}

void NativeCatalogBrowserModel::setSearch(std::string value) {
    if (m_filter.search == value) {
        return;
    }
    m_filter.search = std::move(value);
    m_filter.pageIndex = 0;
    query();
}

void NativeCatalogBrowserModel::setDomain(std::string value) {
    if (m_filter.domain == value) {
        return;
    }
    m_filter.domain = std::move(value);
    m_filter.pageIndex = 0;
    m_contextualFacetsDirty = true;
    reconcileContextualFilters();
    query();
}

void NativeCatalogBrowserModel::setSourceId(std::string value) {
    if (m_filter.sourceId == value) {
        return;
    }
    m_filter.sourceId = std::move(value);
    m_filter.pageIndex = 0;
    m_contextualFacetsDirty = true;
    reconcileContextualFilters();
    query();
}

void NativeCatalogBrowserModel::setSection(std::string value) {
    if (m_filter.section == value) {
        return;
    }
    m_filter.section = std::move(value);
    m_filter.pageIndex = 0;
    reconcileContextualFilters();
    query();
}

void NativeCatalogBrowserModel::setArea(std::string value) {
    if (m_filter.area == value) {
        return;
    }
    m_filter.area = std::move(value);
    m_filter.pageIndex = 0;
    m_contextualFacetsDirty = true;
    reconcileContextualFilters();
    query();
}

void NativeCatalogBrowserModel::setAppliedOnly(bool value) {
    if (m_appliedOnly == value) {
        return;
    }
    m_appliedOnly = value;
    m_filter.appliedIdentities = value
        ? std::optional(m_appliedTattooIdentities)
        : std::nullopt;
    m_filter.pageIndex = 0;
    m_contextualFacetsDirty = true;
    reconcileContextualFilters();
    query();
}

void NativeCatalogBrowserModel::setAppliedTattooIdentities(
    std::vector<repository::TattooIdentity> identities) {
    if (m_appliedTattooIdentities == identities) {
        return;
    }
    m_appliedTattooIdentities = std::move(identities);
    if (!m_appliedOnly) {
        return;
    }
    m_filter.appliedIdentities = m_appliedTattooIdentities;
    m_filter.pageIndex = 0;
    m_contextualFacetsDirty = true;
    reconcileContextualFilters();
    query();
}

void NativeCatalogBrowserModel::setFavoritesOnly(const bool value) {
    if (m_favoritesOnly == value) {
        return;
    }
    m_favoritesOnly = value;
    m_filter.favoriteIdentities = value
        ? std::optional(m_favoriteIdentities)
        : std::nullopt;
    m_filter.pageIndex = 0;
    m_contextualFacetsDirty = true;
    reconcileContextualFilters();
    query();
}

void NativeCatalogBrowserModel::setFavoriteIdentities(
    std::vector<repository::FavoriteIdentity> identities) {
    if (m_favoriteIdentities == identities) {
        return;
    }
    m_favoriteIdentities = std::move(identities);
    rebuildFavoriteIndex();
    if (m_favoritesOnly) {
        m_filter.favoriteIdentities = m_favoriteIdentities;
        m_contextualFacetsDirty = true;
        reconcileContextualFilters();
        query();
    }
}

void NativeCatalogBrowserModel::setRecentlyUsedOnly(const bool value) {
    if (m_recentlyUsedOnly == value) {
        return;
    }
    m_recentlyUsedOnly = value;
    m_filter.recentIdentities = value
        ? std::optional(m_recentTattooIdentities)
        : std::nullopt;
    m_filter.pageIndex = 0;
    m_contextualFacetsDirty = true;
    reconcileContextualFilters();
    query();
}

void NativeCatalogBrowserModel::setRecentTattooIdentities(
    std::vector<repository::RecentTattooIdentity> identities) {
    if (m_recentTattooIdentities == identities) {
        return;
    }
    m_recentTattooIdentities = std::move(identities);
    if (m_recentlyUsedOnly) {
        m_filter.recentIdentities = m_recentTattooIdentities;
        m_contextualFacetsDirty = true;
        reconcileContextualFilters();
        query();
    }
}

void NativeCatalogBrowserModel::setGlowOnly(const bool value) {
    if (m_filter.glowOnly == value) {
        return;
    }
    m_filter.glowOnly = value;
    m_filter.pageIndex = 0;
    m_contextualFacetsDirty = true;
    reconcileContextualFilters();
    query();
}

void NativeCatalogBrowserModel::setBumpOnly(const bool value) {
    if (m_filter.bumpOnly == value) {
        return;
    }
    m_filter.bumpOnly = value;
    m_filter.pageIndex = 0;
    m_contextualFacetsDirty = true;
    reconcileContextualFilters();
    query();
}

void NativeCatalogBrowserModel::setGlossOnly(const bool value) {
    if (m_filter.glossOnly == value) {
        return;
    }
    m_filter.glossOnly = value;
    m_filter.pageIndex = 0;
    m_contextualFacetsDirty = true;
    reconcileContextualFilters();
    query();
}

void NativeCatalogBrowserModel::previousPage() {
    if (m_filter.pageIndex == 0) {
        return;
    }

    --m_filter.pageIndex;
    updatePage();
}

void NativeCatalogBrowserModel::nextPage() {
    if (m_page.pageCount == 0 || m_filter.pageIndex + 1 >= m_page.pageCount) {
        return;
    }

    ++m_filter.pageIndex;
    updatePage();
}

void NativeCatalogBrowserModel::setPageNumber(std::size_t oneBasedPage) {
    const auto requested = oneBasedPage == 0 ? 0 : oneBasedPage - 1;
    const auto clamped = m_page.pageCount == 0 ? 0
        : std::min(requested, m_page.pageCount - 1);
    if (m_filter.pageIndex == clamped) {
        return;
    }
    m_filter.pageIndex = clamped;
    updatePage();
}

const repository::TattooFilter& NativeCatalogBrowserModel::filter() const noexcept {
    return m_filter;
}

const repository::TattooPage& NativeCatalogBrowserModel::page() const noexcept {
    return m_page;
}

const repository::TattooPage& NativeCatalogBrowserModel::scrollPage() const {
    if (m_scrollPageDirty) {
        if (!m_snapshot) {
            m_scrollPage = repository::TattooPage{};
        } else {
            auto scrollFilter = m_filter;
            scrollFilter.pageIndex = 0;
            scrollFilter.pageSize = std::numeric_limits<std::size_t>::max();
            m_scrollPage = m_snapshot->repository.query(scrollFilter);
        }
        m_scrollPageDirty = false;
    }
    return m_scrollPage;
}

std::size_t NativeCatalogBrowserModel::scrollRevision() const noexcept {
    return m_scrollRevision;
}

const repository::TattooFacets& NativeCatalogBrowserModel::contextualFacets() const {
    if (m_contextualFacetsDirty) {
        m_contextualFacets = m_snapshot
            ? m_snapshot->repository.contextualFacets(m_filter)
            : repository::TattooFacets{};
        m_contextualFacetsDirty = false;
    }
    return m_contextualFacets;
}

repository::TattooCatalogSnapshot NativeCatalogBrowserModel::snapshot() const noexcept {
    return m_snapshot;
}

std::vector<std::string> NativeCatalogBrowserModel::diskCacheBuildPaths() {
    refresh();
    if (!m_snapshot) return {};
    const auto& repo = m_snapshot->repository;
    const std::size_t count = repo.size();
    std::vector<std::string> paths;
    paths.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        paths.push_back(repo.definitionAt(i).texturePath);
    }
    return paths;
}

std::size_t NativeCatalogBrowserModel::totalTextureCount() {
    refresh();
    return m_snapshot ? m_snapshot->repository.size() : 0;
}

bool NativeCatalogBrowserModel::appliedOnly() const noexcept {
    return m_appliedOnly;
}

bool NativeCatalogBrowserModel::favoritesOnly() const noexcept {
    return m_favoritesOnly;
}

bool NativeCatalogBrowserModel::recentlyUsedOnly() const noexcept {
    return m_recentlyUsedOnly;
}

bool NativeCatalogBrowserModel::glowOnly() const noexcept {
    return m_filter.glowOnly;
}

bool NativeCatalogBrowserModel::bumpOnly() const noexcept {
    return m_filter.bumpOnly;
}

bool NativeCatalogBrowserModel::glossOnly() const noexcept {
    return m_filter.glossOnly;
}

bool NativeCatalogBrowserModel::isFavorite(
    const repository::TattooDefinition& tattoo) const noexcept {
    if (m_favoriteHashBuckets.empty()) {
        return false;
    }
    const std::size_t mask = m_favoriteHashBuckets.size() - 1;
    std::size_t slot = hashFavoriteIdentityParts(
        tattoo.domain, tattoo.sourceId, tattoo.section, tattoo.name) & mask;
    while (true) {
        const std::uint32_t idx = m_favoriteHashBuckets[slot];
        if (idx == kEmptyFavoriteSlot) {
            return false;
        }
        const auto& fav = m_favoriteIdentities[idx];
        if (fav.name == tattoo.name && fav.section == tattoo.section &&
            fav.sourceId == tattoo.sourceId && fav.domain == tattoo.domain) {
            return true;
        }
        slot = (slot + 1) & mask;
    }
}

void NativeCatalogBrowserModel::rebuildFavoriteIndex() {
    if (m_favoriteIdentities.empty()) {
        m_favoriteHashBuckets.clear();
        return;
    }
    const std::size_t cap = std::bit_ceil(std::max<std::size_t>(m_favoriteIdentities.size() * 2, 8));
    const std::size_t mask = cap - 1;
    m_favoriteHashBuckets.assign(cap, kEmptyFavoriteSlot);
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(m_favoriteIdentities.size()); ++i) {
        const auto& fav = m_favoriteIdentities[i];
        std::size_t slot = hashFavoriteIdentityParts(
            fav.domain, fav.sourceId, fav.section, fav.name) & mask;
        while (m_favoriteHashBuckets[slot] != kEmptyFavoriteSlot) {
            const auto& existing = m_favoriteIdentities[m_favoriteHashBuckets[slot]];
            if (existing == fav) {
                break;
            }
            slot = (slot + 1) & mask;
        }
        m_favoriteHashBuckets[slot] = i;
    }
}

void NativeCatalogBrowserModel::resetFilter() {
    const bool glowOnly = m_filter.glowOnly;
    const bool bumpOnly = m_filter.bumpOnly;
    const bool glossOnly = m_filter.glossOnly;
    m_filter = repository::TattooFilter{
        .glowOnly = glowOnly,
        .bumpOnly = bumpOnly,
        .glossOnly = glossOnly,
        .pageSize = kPageSize,
    };
    if (m_appliedOnly) {
        m_filter.appliedIdentities = m_appliedTattooIdentities;
    }
    if (m_favoritesOnly) {
        m_filter.favoriteIdentities = m_favoriteIdentities;
    }
    if (m_recentlyUsedOnly) {
        m_filter.recentIdentities = m_recentTattooIdentities;
    }
}

void NativeCatalogBrowserModel::reconcileContextualFilters() {
    if (!m_snapshot) {
        m_filter.domain.clear();
        m_filter.sourceId.clear();
        m_filter.section.clear();
        return;
    }
    if (m_filter.domain.empty() && m_filter.sourceId.empty() && m_filter.section.empty()) {
        return;
    }

    const auto& facets = contextualFacets();
    if (!m_filter.domain.empty() &&
        !containsFolded(facets.domains, m_filter.domain,
            [](const std::string& domain) -> std::string_view { return domain; })) {
        m_filter.domain.clear();
        m_contextualFacetsDirty = true;
        if (!m_filter.sourceId.empty() || !m_filter.section.empty()) {
            (void)contextualFacets();
        }
    }
    if (!m_filter.sourceId.empty() &&
        !containsFolded(contextualFacets().sources, m_filter.sourceId,
            [](const repository::TattooSourceOption& source) -> std::string_view {
                return source.sourceId;
            })) {
        m_filter.sourceId.clear();
        m_contextualFacetsDirty = true;
        if (!m_filter.section.empty()) {
            (void)contextualFacets();
        }
    }
    if (!m_filter.section.empty() &&
        !containsFolded(contextualFacets().sections, m_filter.section,
            [](const std::string& section) -> std::string_view { return section; })) {
        m_filter.section.clear();
    }
}

void NativeCatalogBrowserModel::query() {
    ++m_scrollRevision;
    if (!m_snapshot) {
        m_page = repository::TattooPage{.pageSize = kPageSize};
        m_scrollPage = repository::TattooPage{};
        m_scrollPageDirty = false;
        return;
    }

    // Fetch only the 6-entry paged view eagerly; materialize the full scrollPage lazily on demand.
    m_scrollPageDirty = true;
    m_filter.pageSize = kPageSize;
    m_page = m_snapshot->repository.query(m_filter);
    m_filter.pageIndex = m_page.pageIndex;
    m_filter.pageSize = kPageSize;
}

void NativeCatalogBrowserModel::updatePage() {
    if (!m_snapshot) {
        m_page = repository::TattooPage{.pageSize = kPageSize};
        m_filter.pageIndex = 0;
        m_filter.pageSize = kPageSize;
        return;
    }
    if (!m_scrollPageDirty) {
        const auto matched = m_scrollPage.matchedEntries;
        const auto count = matched / kPageSize + (matched % kPageSize != 0 ? 1 : 0);
        const auto index = count == 0 ? 0 : std::min(m_filter.pageIndex, count - 1);
        const auto begin = index * kPageSize;
        const auto end = begin + std::min(kPageSize, matched - begin);
        m_page = repository::TattooPage{
            .entries = {m_scrollPage.entries.begin() + begin, m_scrollPage.entries.begin() + end},
            .totalEntries = m_scrollPage.totalEntries,
            .matchedEntries = matched,
            .pageIndex = index,
            .pageSize = kPageSize,
            .pageCount = count,
        };
        m_filter.pageIndex = index;
        m_filter.pageSize = kPageSize;
        return;
    }

    m_filter.pageSize = kPageSize;
    m_page = m_snapshot->repository.query(m_filter);
    m_filter.pageIndex = m_page.pageIndex;
    m_filter.pageSize = kPageSize;
}

}  // namespace stui::native
