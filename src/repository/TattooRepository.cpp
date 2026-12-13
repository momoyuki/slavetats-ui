#include "repository/TattooRepository.h"
#include "repository/TattooMaterialClassification.h"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace stui::repository {
namespace {

std::string buildFoldedSearch(const TattooDefinition& definition) {
    const std::size_t totalSize =
        definition.name.size() + definition.packName.size() +
        definition.sourceFile.size() + definition.section.size() +
        definition.area.size() + definition.texturePath.size() + 5;
    std::string search;
    search.reserve(totalSize);
    const std::string_view fields[] = {
        definition.name,
        definition.packName,
        definition.sourceFile,
        definition.section,
        definition.area,
        definition.texturePath,
    };
    for (std::size_t i = 0; i < 6; ++i) {
        if (i > 0) {
            search.push_back('\n');
        }
        for (const char ch : fields[i]) {
            search.push_back(detail::foldAsciiChar(ch));
        }
    }
    return search;
}

std::vector<std::string> buildFacetValues(
    std::vector<std::pair<std::string_view, std::string_view>> candidates,
    bool& hasMixedCasing) {
    std::ranges::sort(candidates);
    hasMixedCasing = false;

    std::vector<std::string> values;
    values.reserve(candidates.size());
    std::string_view previousFolded;
    std::string_view previousDisplay;
    bool hasPrevious = false;
    for (const auto& [folded, display] : candidates) {
        if (!hasPrevious || folded != previousFolded) {
            values.emplace_back(display);
            previousFolded = folded;
            previousDisplay = display;
            hasPrevious = true;
        } else if (display != previousDisplay) {
            hasMixedCasing = true;
        }
    }
    return values;
}

std::size_t nextPowerOfTwo(std::size_t minSize) noexcept {
    if (minSize <= 8) return 8;
    return std::bit_ceil(minSize);
}

std::size_t hashAppliedKey(std::string_view section, std::string_view name) noexcept {
    return detail::hashCombine(detail::hashStringView(section), detail::hashStringView(name));
}

std::size_t hashFavoriteKey(
    std::string_view domain,
    std::string_view sourceId,
    std::string_view section,
    std::string_view name) noexcept {
    std::size_t h = detail::hashStringView(domain);
    h = detail::hashCombine(h, detail::hashStringView(sourceId));
    h = detail::hashCombine(h, detail::hashStringView(section));
    h = detail::hashCombine(h, detail::hashStringView(name));
    return h;
}

std::size_t hashRecentKey(
    std::string_view domain,
    std::string_view sourceId,
    std::string_view section,
    std::string_view name,
    std::uint32_t areaId) noexcept {
    return detail::hashCombine(
        hashFavoriteKey(domain, sourceId, section, name),
        static_cast<std::size_t>(areaId) * 0x9e3779b97f4a7c15ULL);
}

std::size_t hashFoldedAppliedDefKey(
    std::string_view domain,
    std::string_view section,
    std::string_view name,
    std::string_view area,
    std::string_view texturePath) noexcept {
    std::size_t h = detail::hashFoldedAscii(domain);
    h = detail::hashCombine(h, detail::hashFoldedAscii(section));
    h = detail::hashCombine(h, detail::hashFoldedAscii(name));
    h = detail::hashCombine(h, detail::hashFoldedAscii(area));
    h = detail::hashCombine(h, detail::hashFoldedAscii(texturePath));
    return h;
}

std::size_t hashMaterialKey(
    std::string_view domain,
    std::string_view section,
    std::string_view name,
    std::string_view area) noexcept {
    std::size_t h = detail::hashStringView(domain);
    h = detail::hashCombine(h, detail::hashStringView(section));
    h = detail::hashCombine(h, detail::hashStringView(name));
    h = detail::hashCombine(h, detail::hashStringView(area));
    return h;
}

std::vector<TattooTextureOption> effectiveTextureOptions(
    const std::optional<std::string>& defaultPath,
    const std::vector<TattooTextureOption>& declaredOptions) {
    std::vector<TattooTextureOption> effective;
    effective.reserve(declaredOptions.size() + (defaultPath && !defaultPath->empty() ? 1 : 0));
    std::unordered_set<std::string, detail::TransparentFoldedHash, detail::TransparentFoldedEqual> seenPaths;
    seenPaths.reserve(declaredOptions.size() + 2);
    if (defaultPath && !defaultPath->empty()) {
        effective.push_back(TattooTextureOption{
            .label = "Pack default",
            .path = *defaultPath,
        });
        seenPaths.insert(*defaultPath);
    }
    for (const auto& option : declaredOptions) {
        if (!seenPaths.contains(option.path)) {
            seenPaths.insert(option.path);
            effective.push_back(option);
        }
    }
    return effective;
}

void sortAndDeduplicate(std::vector<std::uint32_t>& indices) {
    std::ranges::sort(indices);
    const auto erased = std::ranges::unique(indices);
    indices.erase(erased.begin(), erased.end());
}

void intersectSorted(
    std::vector<std::uint32_t>& target,
    const std::vector<std::uint32_t>& other) {
    std::vector<std::uint32_t> out;
    out.reserve(std::min(target.size(), other.size()));
    std::ranges::set_intersection(target, other, std::back_inserter(out));
    target = std::move(out);
}

bool containsSorted(
    const std::vector<std::uint32_t>& sorted,
    const std::uint32_t value) noexcept {
    return std::ranges::binary_search(sorted, value);
}

}  // namespace

TattooRepository::TattooRepository(std::vector<TattooDefinition> definitions) {
    m_entries.reserve(definitions.size());
    for (auto& definition : definitions) {
        m_entries.push_back(IndexedDefinition{
            .definition = std::move(definition),
        });
        auto& entry = m_entries.back();
        entry.foldedSearch = buildFoldedSearch(entry.definition);
        entry.foldedDomain = detail::foldAscii(entry.definition.domain);
        entry.foldedSourceId = detail::foldAscii(entry.definition.sourceId);
        entry.foldedSection = detail::foldAscii(entry.definition.section);
        entry.foldedArea = detail::foldAscii(entry.definition.area);
        entry.foldedPackName = detail::foldAscii(entry.definition.packName);
        entry.foldedName = detail::foldAscii(entry.definition.name);
        entry.foldedTexturePath = detail::foldAscii(entry.definition.texturePath);
    }

    std::ranges::sort(m_entries, [](const IndexedDefinition& left, const IndexedDefinition& right) {
        return std::tie(
                   left.foldedPackName,
                   left.foldedDomain,
                   left.foldedSection,
                   left.foldedArea,
                   left.foldedName,
                   left.foldedTexturePath,
                   left.definition.sourceId,
                   left.definition.sourceIndex) <
               std::tie(
                   right.foldedPackName,
                   right.foldedDomain,
                   right.foldedSection,
                   right.foldedArea,
                   right.foldedName,
                   right.foldedTexturePath,
                   right.definition.sourceId,
                   right.definition.sourceIndex);
    });

    const std::size_t count = m_entries.size();
    std::unordered_set<std::string_view> seenSources;
    seenSources.reserve(64);
    std::vector<std::pair<std::string_view, std::string_view>> domains;
    std::vector<std::pair<std::string_view, std::string_view>> sections;
    std::vector<std::pair<std::string_view, std::string_view>> areas;
    domains.reserve(count);
    sections.reserve(count);
    areas.reserve(count);

    struct SourceSortItem {
        std::string_view foldedPackName;
        std::string_view foldedSourceId;
        std::string_view sourceId;
        std::string_view packName;
    };
    std::vector<SourceSortItem> sourceItems;
    sourceItems.reserve(64);

    for (const auto& entry : m_entries) {
        if (seenSources.insert(entry.foldedSourceId).second) {
            sourceItems.push_back(SourceSortItem{
                .foldedPackName = entry.foldedPackName,
                .foldedSourceId = entry.foldedSourceId,
                .sourceId = entry.definition.sourceId,
                .packName = entry.definition.packName,
            });
        }
        domains.emplace_back(entry.foldedDomain, entry.definition.domain);
        sections.emplace_back(entry.foldedSection, entry.definition.section);
        areas.emplace_back(entry.foldedArea, entry.definition.area);
    }

    std::ranges::sort(sourceItems, [](const SourceSortItem& left, const SourceSortItem& right) {
        return std::tie(left.foldedPackName, left.foldedSourceId, left.sourceId) <
               std::tie(right.foldedPackName, right.foldedSourceId, right.sourceId);
    });
    m_facets.sources.reserve(sourceItems.size());
    m_sourceIdxByFolded.reserve(sourceItems.size());
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(sourceItems.size()); ++i) {
        m_facets.sources.push_back(TattooSourceOption{
            .sourceId = std::string(sourceItems[i].sourceId),
            .packName = std::string(sourceItems[i].packName),
        });
        m_sourceIdxByFolded.emplace(std::string(sourceItems[i].foldedSourceId), i);
    }

    m_facets.domains = buildFacetValues(std::move(domains), m_hasMixedDomainCasing);
    m_facets.sections = buildFacetValues(std::move(sections), m_hasMixedSectionCasing);
    m_facets.areas = buildFacetValues(std::move(areas), m_hasMixedAreaCasing);

    m_domainIdByFolded.reserve(m_facets.domains.size());
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(m_facets.domains.size()); ++i) {
        m_domainIdByFolded.emplace(detail::foldAscii(m_facets.domains[i]), i);
    }
    m_sectionIdByFolded.reserve(m_facets.sections.size());
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(m_facets.sections.size()); ++i) {
        m_sectionIdByFolded.emplace(detail::foldAscii(m_facets.sections[i]), i);
    }
    m_areaIdByFolded.reserve(m_facets.areas.size());
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(m_facets.areas.size()); ++i) {
        m_areaIdByFolded.emplace(detail::foldAscii(m_facets.areas[i]), i);
    }

    m_standardAreaIds[static_cast<std::size_t>(core::TattooArea::body)] =
        lookupFacetId(m_areaIdByFolded, "body");
    m_standardAreaIds[static_cast<std::size_t>(core::TattooArea::face)] =
        lookupFacetId(m_areaIdByFolded, "face");
    m_standardAreaIds[static_cast<std::size_t>(core::TattooArea::hands)] =
        lookupFacetId(m_areaIdByFolded, "hands");
    m_standardAreaIds[static_cast<std::size_t>(core::TattooArea::feet)] =
        lookupFacetId(m_areaIdByFolded, "feet");

    m_meta.resize(count);
    m_entriesByDomain.resize(m_facets.domains.size());
    m_entriesBySource.resize(m_facets.sources.size());
    m_entriesBySection.resize(m_facets.sections.size());
    m_entriesByArea.resize(m_facets.areas.size());

    if (count == 0) {
        return;
    }

    const std::size_t uniqueTableSize = nextPowerOfTwo(count * 2);
    const std::size_t uniqueMask = uniqueTableSize - 1;
    m_uniqueAppliedBuckets.assign(uniqueTableSize, UniqueIndexSlot{});
    m_materialOptionsBuckets.assign(uniqueTableSize, UniqueIndexSlot{});

    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(count); ++i) {
        const auto& entry = m_entries[i];
        const auto& def = entry.definition;
        const std::uint32_t domainId = m_domainIdByFolded.find(entry.foldedDomain)->second;
        const std::uint32_t sourceIdx = m_sourceIdxByFolded.find(entry.foldedSourceId)->second;
        const std::uint32_t sectionId = m_sectionIdByFolded.find(entry.foldedSection)->second;
        const std::uint32_t areaId = m_areaIdByFolded.find(entry.foldedArea)->second;
        const auto mat = classifyTattooMaterial(def);
        const std::uint8_t matMask =
            (mat.glow ? kMaterialGlow : 0u) |
            (mat.bump ? kMaterialBump : 0u) |
            (mat.gloss ? kMaterialGloss : 0u);

        m_meta[i] = EntryMeta{
            .domainId = domainId,
            .sourceIdx = sourceIdx,
            .sectionId = sectionId,
            .areaId = areaId,
            .materialMask = matMask,
        };
        m_entriesByDomain[domainId].push_back(i);
        m_entriesBySource[sourceIdx].push_back(i);
        m_entriesBySection[sectionId].push_back(i);
        m_entriesByArea[areaId].push_back(i);

        // Insert into unique applied definition index (folded 5-tuple)
        {
            std::size_t slot = hashFoldedAppliedDefKey(
                entry.foldedDomain, entry.foldedSection, entry.foldedName,
                entry.foldedArea, entry.foldedTexturePath) & uniqueMask;
            while (true) {
                auto& bucket = m_uniqueAppliedBuckets[slot];
                if (bucket.entryIdx == kEmptySlot) {
                    bucket.entryIdx = i;
                    bucket.ambiguous = false;
                    break;
                }
                const auto& existing = m_entries[bucket.entryIdx];
                if (existing.foldedDomain == entry.foldedDomain &&
                    existing.foldedSection == entry.foldedSection &&
                    existing.foldedName == entry.foldedName &&
                    existing.foldedArea == entry.foldedArea &&
                    existing.foldedTexturePath == entry.foldedTexturePath) {
                    if (existing.definition.domain != def.domain ||
                        existing.definition.sourceId != def.sourceId ||
                        existing.definition.section != def.section ||
                        existing.definition.name != def.name) {
                        bucket.ambiguous = true;
                    } else {
                        bucket.entryIdx = i;
                    }
                    break;
                }
                slot = (slot + 1) & uniqueMask;
            }
        }

        // Insert into material options index (exact 4-tuple)
        {
            std::size_t slot = hashMaterialKey(
                def.domain, def.section, def.name, def.area) & uniqueMask;
            while (true) {
                auto& bucket = m_materialOptionsBuckets[slot];
                if (bucket.entryIdx == kEmptySlot) {
                    bucket.entryIdx = i;
                    bucket.ambiguous = false;
                    break;
                }
                const auto& existing = m_entries[bucket.entryIdx].definition;
                if (existing.domain == def.domain &&
                    existing.section == def.section &&
                    existing.name == def.name &&
                    existing.area == def.area) {
                    bucket.ambiguous = true;
                    break;
                }
                slot = (slot + 1) & uniqueMask;
            }
        }
    }

    // Build copy-safe CSR bucket chains in reverse order so walking yields ascending entry indices.
    const std::size_t chainBucketCount = nextPowerOfTwo(count);
    const std::size_t chainMask = chainBucketCount - 1;
    m_appliedHead.assign(chainBucketCount, kEmptySlot);
    m_appliedNext.assign(count, kEmptySlot);
    m_favoriteHead.assign(chainBucketCount, kEmptySlot);
    m_favoriteNext.assign(count, kEmptySlot);
    m_recentHead.assign(chainBucketCount, kEmptySlot);
    m_recentNext.assign(count, kEmptySlot);

    for (std::size_t rev = count; rev > 0; --rev) {
        const std::uint32_t i = static_cast<std::uint32_t>(rev - 1);
        const auto& def = m_entries[i].definition;

        const std::size_t ah = hashAppliedKey(def.section, def.name) & chainMask;
        m_appliedNext[i] = m_appliedHead[ah];
        m_appliedHead[ah] = i;

        const std::size_t fh = hashFavoriteKey(
            def.domain, def.sourceId, def.section, def.name) & chainMask;
        m_favoriteNext[i] = m_favoriteHead[fh];
        m_favoriteHead[fh] = i;

        const std::size_t rh = hashRecentKey(
            def.domain, def.sourceId, def.section, def.name, m_meta[i].areaId) & chainMask;
        m_recentNext[i] = m_recentHead[rh];
        m_recentHead[rh] = i;
    }
}

std::uint32_t TattooRepository::lookupFacetId(
    const FoldedIdMap& map,
    const std::string_view raw) const noexcept {
    if (raw.empty()) {
        return kEmptySlot;
    }
    const auto it = map.find(raw);
    return it != map.end() ? it->second : kEmptySlot;
}

void TattooRepository::collectAppliedMatches(
    const std::vector<TattooIdentity>& identities,
    std::vector<std::uint32_t>& out) const {
    out.clear();
    if (m_appliedHead.empty() || identities.empty()) {
        return;
    }
    const std::size_t mask = m_appliedHead.size() - 1;
    out.reserve(identities.size());
    for (const auto& id : identities) {
        const std::size_t bucket = hashAppliedKey(id.section, id.name) & mask;
        for (std::uint32_t idx = m_appliedHead[bucket]; idx != kEmptySlot; idx = m_appliedNext[idx]) {
            const auto& def = m_entries[idx].definition;
            if (def.section == id.section && def.name == id.name) {
                out.push_back(idx);
            }
        }
    }
    sortAndDeduplicate(out);
}

void TattooRepository::collectFavoriteMatches(
    const std::vector<FavoriteIdentity>& identities,
    std::vector<std::uint32_t>& out) const {
    out.clear();
    if (m_favoriteHead.empty() || identities.empty()) {
        return;
    }
    const std::size_t mask = m_favoriteHead.size() - 1;
    out.reserve(identities.size());
    for (const auto& id : identities) {
        const std::size_t bucket = hashFavoriteKey(
            id.domain, id.sourceId, id.section, id.name) & mask;
        for (std::uint32_t idx = m_favoriteHead[bucket]; idx != kEmptySlot; idx = m_favoriteNext[idx]) {
            const auto& def = m_entries[idx].definition;
            if (def.domain == id.domain && def.sourceId == id.sourceId &&
                def.section == id.section && def.name == id.name) {
                out.push_back(idx);
            }
        }
    }
    sortAndDeduplicate(out);
}

void TattooRepository::collectRecentMatches(
    const std::vector<RecentTattooIdentity>& identities,
    std::vector<std::uint32_t>& out) const {
    out.clear();
    if (m_recentHead.empty() || identities.empty()) {
        return;
    }
    const std::size_t mask = m_recentHead.size() - 1;
    out.reserve(identities.size());
    for (const auto& id : identities) {
        const auto areaEnum = static_cast<std::size_t>(id.area);
        if (areaEnum >= m_standardAreaIds.size()) {
            continue;
        }
        const std::uint32_t areaId = m_standardAreaIds[areaEnum];
        if (areaId == kEmptySlot) {
            continue;
        }
        const std::size_t bucket = hashRecentKey(
            id.domain, id.sourceId, id.section, id.name, areaId) & mask;
        for (std::uint32_t idx = m_recentHead[bucket]; idx != kEmptySlot; idx = m_recentNext[idx]) {
            if (m_meta[idx].areaId != areaId) {
                continue;
            }
            const auto& def = m_entries[idx].definition;
            if (def.domain == id.domain && def.sourceId == id.sourceId &&
                def.section == id.section && def.name == id.name) {
                if (std::ranges::find(out, idx) == out.end()) {
                    out.push_back(idx);
                }
            }
        }
    }
}

std::optional<TattooDefinition> TattooRepository::findUniqueAppliedDefinition(
    const std::string_view domain, const std::string_view section,
    const std::string_view name, const std::string_view area,
    const std::string_view texturePath) const {
    if (m_uniqueAppliedBuckets.empty()) {
        return std::nullopt;
    }
    const std::size_t mask = m_uniqueAppliedBuckets.size() - 1;
    std::size_t slot = hashFoldedAppliedDefKey(domain, section, name, area, texturePath) & mask;
    while (true) {
        const auto& bucket = m_uniqueAppliedBuckets[slot];
        if (bucket.entryIdx == kEmptySlot) {
            return std::nullopt;
        }
        const auto& entry = m_entries[bucket.entryIdx];
        if (detail::equalsFoldedAscii(entry.foldedDomain, domain) &&
            detail::equalsFoldedAscii(entry.foldedSection, section) &&
            detail::equalsFoldedAscii(entry.foldedName, name) &&
            detail::equalsFoldedAscii(entry.foldedArea, area) &&
            detail::equalsFoldedAscii(entry.foldedTexturePath, texturePath)) {
            if (bucket.ambiguous) {
                return std::nullopt;
            }
            return entry.definition;
        }
        slot = (slot + 1) & mask;
    }
}

TattooPage TattooRepository::query(const TattooFilter& filter) const {
    const std::size_t pageSize =
        filter.pageSize == 0 ? kDefaultTattooPageSize : filter.pageSize;
    auto emptyPage = [&]() {
        return TattooPage{
            .totalEntries = m_entries.size(),
            .matchedEntries = 0,
            .pageIndex = 0,
            .pageSize = pageSize,
            .pageCount = 0,
        };
    };

    if (m_entries.empty()) {
        return emptyPage();
    }

    const bool hasDomain = !filter.domain.empty();
    const bool hasSource = !filter.sourceId.empty();
    const bool hasSection = !filter.section.empty();
    const bool hasArea = !filter.area.empty();

    const std::uint32_t targetDomainId = hasDomain ? lookupFacetId(m_domainIdByFolded, filter.domain) : kEmptySlot;
    const std::uint32_t targetSourceIdx = hasSource ? lookupFacetId(m_sourceIdxByFolded, filter.sourceId) : kEmptySlot;
    const std::uint32_t targetSectionId = hasSection ? lookupFacetId(m_sectionIdByFolded, filter.section) : kEmptySlot;
    const std::uint32_t targetAreaId = hasArea ? lookupFacetId(m_areaIdByFolded, filter.area) : kEmptySlot;

    if ((hasDomain && targetDomainId == kEmptySlot) ||
        (hasSource && targetSourceIdx == kEmptySlot) ||
        (hasSection && targetSectionId == kEmptySlot) ||
        (hasArea && targetAreaId == kEmptySlot)) {
        return emptyPage();
    }

    if ((filter.appliedIdentities && filter.appliedIdentities->empty()) ||
        (filter.favoriteIdentities && filter.favoriteIdentities->empty()) ||
        (filter.recentIdentities && filter.recentIdentities->empty())) {
        return emptyPage();
    }

    const std::uint8_t requiredMatMask =
        (filter.glowOnly ? kMaterialGlow : 0u) |
        (filter.bumpOnly ? kMaterialBump : 0u) |
        (filter.glossOnly ? kMaterialGloss : 0u);
    const std::string foldedSearch = filter.search.empty() ? std::string{} : detail::foldAscii(filter.search);

    const auto matchesScalarPredicates = [&](const std::uint32_t idx) noexcept -> bool {
        const auto& meta = m_meta[idx];
        if ((meta.materialMask & requiredMatMask) != requiredMatMask) return false;
        if (hasDomain && meta.domainId != targetDomainId) return false;
        if (hasSource && meta.sourceIdx != targetSourceIdx) return false;
        if (hasSection && meta.sectionId != targetSectionId) return false;
        if (hasArea && meta.areaId != targetAreaId) return false;
        if (!foldedSearch.empty() &&
            m_entries[idx].foldedSearch.find(foldedSearch) == std::string::npos) {
            return false;
        }
        return true;
    };

    std::vector<std::uint32_t> matches;

    if (filter.recentIdentities) {
        // Order-preserving path: collectRecentMatches already preserves earliest recentPosition,
        // with ties broken by ascending m_entries index.
        std::vector<std::uint32_t> recentCandidates;
        collectRecentMatches(*filter.recentIdentities, recentCandidates);
        if (recentCandidates.empty()) {
            return emptyPage();
        }
        // Apply cheap scalar predicates first so we avoid building large applied/favorite
        // match sets when few or zero recent candidates survive.
        std::vector<std::uint32_t> surviving;
        surviving.reserve(recentCandidates.size());
        for (const std::uint32_t idx : recentCandidates) {
            if (matchesScalarPredicates(idx)) {
                surviving.push_back(idx);
            }
        }
        if (surviving.empty()) {
            return emptyPage();
        }
        if (!filter.appliedIdentities && !filter.favoriteIdentities) {
            matches = std::move(surviving);
        } else {
            const bool useAppliedIndex = filter.appliedIdentities &&
                surviving.size() * filter.appliedIdentities->size() > filter.appliedIdentities->size() * 4;
            const bool useFavoriteIndex = filter.favoriteIdentities &&
                surviving.size() * filter.favoriteIdentities->size() > filter.favoriteIdentities->size() * 4;

            std::vector<std::uint32_t> appliedSet;
            std::vector<std::uint32_t> favoriteSet;
            if (useAppliedIndex) {
                collectAppliedMatches(*filter.appliedIdentities, appliedSet);
                if (appliedSet.empty()) return emptyPage();
            }
            if (useFavoriteIndex) {
                collectFavoriteMatches(*filter.favoriteIdentities, favoriteSet);
                if (favoriteSet.empty()) return emptyPage();
            }
            matches.reserve(surviving.size());
            for (const std::uint32_t idx : surviving) {
                const auto& def = m_entries[idx].definition;
                if (filter.appliedIdentities) {
                    if (useAppliedIndex) {
                        if (!containsSorted(appliedSet, idx)) continue;
                    } else {
                        const bool hit = std::ranges::any_of(*filter.appliedIdentities,
                            [&def](const TattooIdentity& id) {
                                return id.name == def.name && id.section == def.section;
                            });
                        if (!hit) continue;
                    }
                }
                if (filter.favoriteIdentities) {
                    if (useFavoriteIndex) {
                        if (!containsSorted(favoriteSet, idx)) continue;
                    } else {
                        const bool hit = std::ranges::any_of(*filter.favoriteIdentities,
                            [&def](const FavoriteIdentity& id) {
                                return id.name == def.name && id.section == def.section &&
                                    id.sourceId == def.sourceId && id.domain == def.domain;
                            });
                        if (!hit) continue;
                    }
                }
                matches.push_back(idx);
            }
        }
    } else if (filter.appliedIdentities || filter.favoriteIdentities) {
        std::vector<std::uint32_t> candidates;
        if (filter.appliedIdentities) {
            collectAppliedMatches(*filter.appliedIdentities, candidates);
            if (candidates.empty()) return emptyPage();
        }
        if (filter.favoriteIdentities) {
            std::vector<std::uint32_t> favCandidates;
            collectFavoriteMatches(*filter.favoriteIdentities, favCandidates);
            if (favCandidates.empty()) return emptyPage();
            if (filter.appliedIdentities) {
                intersectSorted(candidates, favCandidates);
                if (candidates.empty()) return emptyPage();
            } else {
                candidates = std::move(favCandidates);
            }
        }
        matches.reserve(candidates.size());
        for (const std::uint32_t idx : candidates) {
            if (matchesScalarPredicates(idx)) {
                matches.push_back(idx);
            }
        }
    } else {
        // Pick the smallest active inverted list, if any.
        const std::vector<std::uint32_t>* driver = nullptr;
        auto considerDriver = [&](const std::vector<std::uint32_t>& list) {
            if (!driver || list.size() < driver->size()) {
                driver = &list;
            }
        };
        if (hasSection) considerDriver(m_entriesBySection[targetSectionId]);
        if (hasSource) considerDriver(m_entriesBySource[targetSourceIdx]);
        if (hasArea) considerDriver(m_entriesByArea[targetAreaId]);
        if (hasDomain) considerDriver(m_entriesByDomain[targetDomainId]);

        if (driver) {
            matches.reserve(driver->size());
            for (const std::uint32_t idx : *driver) {
                if (matchesScalarPredicates(idx)) {
                    matches.push_back(idx);
                }
            }
        } else {
            const std::uint32_t total = static_cast<std::uint32_t>(m_entries.size());
            matches.reserve(total);
            for (std::uint32_t idx = 0; idx < total; ++idx) {
                if (matchesScalarPredicates(idx)) {
                    matches.push_back(idx);
                }
            }
        }
    }

    const std::size_t matchedEntries = matches.size();
    const std::size_t pageCount =
        matchedEntries / pageSize + (matchedEntries % pageSize != 0 ? 1 : 0);
    const std::size_t pageIndex =
        pageCount == 0 ? 0 : std::min(filter.pageIndex, pageCount - 1);
    const std::size_t begin = pageIndex * pageSize;
    const std::size_t end = begin + std::min(pageSize, matchedEntries - begin);

    TattooPage page{
        .totalEntries = m_entries.size(),
        .matchedEntries = matchedEntries,
        .pageIndex = pageIndex,
        .pageSize = pageSize,
        .pageCount = pageCount,
    };
    page.entries.reserve(end - begin);
    for (std::size_t index = begin; index < end; ++index) {
        page.entries.push_back(m_entries[matches[index]].definition);
    }
    return page;
}

const TattooFacets& TattooRepository::facets() const noexcept {
    return m_facets;
}

TattooFacets TattooRepository::contextualFacets(const TattooFilter& filter) const {
    TattooFacets result;
    if (m_entries.empty()) {
        return result;
    }

    if ((filter.appliedIdentities && filter.appliedIdentities->empty()) ||
        (filter.favoriteIdentities && filter.favoriteIdentities->empty()) ||
        (filter.recentIdentities && filter.recentIdentities->empty())) {
        return result;
    }

    const bool hasArea = !filter.area.empty();
    const bool hasDomain = !filter.domain.empty();
    const bool hasSource = !filter.sourceId.empty();

    const std::uint32_t targetAreaId = hasArea ? lookupFacetId(m_areaIdByFolded, filter.area) : kEmptySlot;
    const std::uint32_t targetDomainId = hasDomain ? lookupFacetId(m_domainIdByFolded, filter.domain) : kEmptySlot;
    const std::uint32_t targetSourceIdx = hasSource ? lookupFacetId(m_sourceIdxByFolded, filter.sourceId) : kEmptySlot;

    const std::uint8_t requiredMatMask =
        (filter.glowOnly ? kMaterialGlow : 0u) |
        (filter.bumpOnly ? kMaterialBump : 0u) |
        (filter.glossOnly ? kMaterialGloss : 0u);

    std::vector<std::uint8_t> seenAreas(m_facets.areas.size(), 0);
    std::vector<std::uint8_t> seenDomains(m_facets.domains.size(), 0);
    std::vector<std::uint8_t> seenSources(m_facets.sources.size(), 0);
    std::vector<std::uint8_t> seenSections(m_facets.sections.size(), 0);

    std::vector<const std::string*> minAreaDisplay;
    std::vector<const std::string*> minDomainDisplay;
    std::vector<const std::string*> minSectionDisplay;
    if (m_hasMixedAreaCasing) minAreaDisplay.assign(m_facets.areas.size(), nullptr);
    if (m_hasMixedDomainCasing) minDomainDisplay.assign(m_facets.domains.size(), nullptr);
    if (m_hasMixedSectionCasing) minSectionDisplay.assign(m_facets.sections.size(), nullptr);

    const auto visitEntry = [&](const std::uint32_t idx) noexcept {
        const auto& meta = m_meta[idx];
        if ((meta.materialMask & requiredMatMask) != requiredMatMask) {
            return;
        }
        seenAreas[meta.areaId] = 1;
        if (m_hasMixedAreaCasing) {
            const auto& display = m_entries[idx].definition.area;
            auto*& slot = minAreaDisplay[meta.areaId];
            if (!slot || display < *slot) slot = &display;
        }
        if (hasArea && meta.areaId != targetAreaId) {
            return;
        }
        seenDomains[meta.domainId] = 1;
        if (m_hasMixedDomainCasing) {
            const auto& display = m_entries[idx].definition.domain;
            auto*& slot = minDomainDisplay[meta.domainId];
            if (!slot || display < *slot) slot = &display;
        }
        if (hasDomain && meta.domainId != targetDomainId) {
            return;
        }
        seenSources[meta.sourceIdx] = 1;
        if (!hasSource || meta.sourceIdx == targetSourceIdx) {
            seenSections[meta.sectionId] = 1;
            if (m_hasMixedSectionCasing) {
                const auto& display = m_entries[idx].definition.section;
                auto*& slot = minSectionDisplay[meta.sectionId];
                if (!slot || display < *slot) slot = &display;
            }
        }
    };

    if (filter.appliedIdentities || filter.favoriteIdentities || filter.recentIdentities) {
        std::vector<std::uint32_t> candidates;
        bool initialized = false;
        auto intersectWith = [&](std::vector<std::uint32_t>& next) {
            if (!initialized) {
                candidates = std::move(next);
                initialized = true;
            } else {
                intersectSorted(candidates, next);
            }
        };

        if (filter.recentIdentities) {
            std::vector<std::uint32_t> recentCandidates;
            collectRecentMatches(*filter.recentIdentities, recentCandidates);
            sortAndDeduplicate(recentCandidates);
            if (recentCandidates.empty()) return result;
            intersectWith(recentCandidates);
        }
        if (filter.appliedIdentities) {
            std::vector<std::uint32_t> appliedCandidates;
            collectAppliedMatches(*filter.appliedIdentities, appliedCandidates);
            if (appliedCandidates.empty()) return result;
            intersectWith(appliedCandidates);
            if (candidates.empty()) return result;
        }
        if (filter.favoriteIdentities) {
            std::vector<std::uint32_t> favCandidates;
            collectFavoriteMatches(*filter.favoriteIdentities, favCandidates);
            if (favCandidates.empty()) return result;
            intersectWith(favCandidates);
            if (candidates.empty()) return result;
        }

        for (const std::uint32_t idx : candidates) {
            visitEntry(idx);
        }
    } else {
        const std::uint32_t total = static_cast<std::uint32_t>(m_meta.size());
        for (std::uint32_t idx = 0; idx < total; ++idx) {
            visitEntry(idx);
        }
    }

    result.areas.reserve(m_facets.areas.size());
    for (std::size_t i = 0; i < seenAreas.size(); ++i) {
        if (seenAreas[i]) {
            result.areas.push_back(
                m_hasMixedAreaCasing ? *minAreaDisplay[i] : m_facets.areas[i]);
        }
    }
    result.domains.reserve(m_facets.domains.size());
    for (std::size_t i = 0; i < seenDomains.size(); ++i) {
        if (seenDomains[i]) {
            result.domains.push_back(
                m_hasMixedDomainCasing ? *minDomainDisplay[i] : m_facets.domains[i]);
        }
    }
    result.sources.reserve(m_facets.sources.size());
    for (std::size_t i = 0; i < seenSources.size(); ++i) {
        if (seenSources[i]) {
            result.sources.push_back(m_facets.sources[i]);
        }
    }
    result.sections.reserve(m_facets.sections.size());
    for (std::size_t i = 0; i < seenSections.size(); ++i) {
        if (seenSections[i]) {
            result.sections.push_back(
                m_hasMixedSectionCasing ? *minSectionDisplay[i] : m_facets.sections[i]);
        }
    }
    return result;
}

std::optional<TattooMaterialTextureOptions> TattooRepository::materialTextureOptions(
    const std::string_view domain,
    const std::string_view section,
    const std::string_view name,
    const std::string_view area) const {
    if (m_materialOptionsBuckets.empty()) {
        return std::nullopt;
    }
    const std::size_t mask = m_materialOptionsBuckets.size() - 1;
    std::size_t slot = hashMaterialKey(domain, section, name, area) & mask;
    while (true) {
        const auto& bucket = m_materialOptionsBuckets[slot];
        if (bucket.entryIdx == kEmptySlot) {
            return std::nullopt;
        }
        const auto& def = m_entries[bucket.entryIdx].definition;
        if (def.domain == domain && def.section == section &&
            def.name == name && def.area == area) {
            if (bucket.ambiguous) {
                return std::nullopt;
            }
            return TattooMaterialTextureOptions{
                .glow = effectiveTextureOptions(def.glowTexture, def.glowTextureOptions),
                .bump = effectiveTextureOptions(def.bump, def.bumpOptions),
            };
        }
        slot = (slot + 1) & mask;
    }
}

}  // namespace stui::repository
