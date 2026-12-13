#include "core/TattooLoadoutPlanner.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace stui::core {
namespace {

constexpr std::array<TattooArea, 4> kAreaOrder{
    TattooArea::body, TattooArea::face, TattooArea::hands, TattooArea::feet};
constexpr std::uint32_t kEmptySlot = std::numeric_limits<std::uint32_t>::max();

constexpr char foldAsciiLower(const char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
}

[[nodiscard]] constexpr int areaIndex(const TattooArea area) noexcept {
    switch (area) {
    case TattooArea::body: return 0;
    case TattooArea::face: return 1;
    case TattooArea::hands: return 2;
    case TattooArea::feet: return 3;
    }
    return 4;
}

[[nodiscard]] int parseAreaIndexFolded(const std::string_view area) noexcept {
    if (area.size() == 4) {
        const char c0 = foldAsciiLower(area[0]);
        const char c1 = foldAsciiLower(area[1]);
        const char c2 = foldAsciiLower(area[2]);
        const char c3 = foldAsciiLower(area[3]);
        if (c0 == 'b' && c1 == 'o' && c2 == 'd' && c3 == 'y') return 0;
        if (c0 == 'f' && c1 == 'a' && c2 == 'c' && c3 == 'e') return 1;
        if (c0 == 'f' && c1 == 'e' && c2 == 'e' && c3 == 't') return 3;
        return -1;
    }
    if (area.size() == 5) {
        if (foldAsciiLower(area[0]) == 'h' &&
            foldAsciiLower(area[1]) == 'a' &&
            foldAsciiLower(area[2]) == 'n' &&
            foldAsciiLower(area[3]) == 'd' &&
            foldAsciiLower(area[4]) == 's') {
            return 2;
        }
    }
    return -1;
}

[[nodiscard]] std::size_t hashStringView(const std::string_view value) noexcept {
    std::uint64_t h = 14695981039346656037ULL;
    for (const unsigned char ch : value) {
        h ^= ch;
        h *= 1099511628211ULL;
    }
    return static_cast<std::size_t>(h);
}

[[nodiscard]] std::size_t hashCombine(const std::size_t seed, const std::size_t val) noexcept {
    return seed ^ (val + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
}

[[nodiscard]] std::size_t hashAvailableKey(
    const std::string_view domain,
    const std::string_view section,
    const std::string_view name,
    const int areaIdx) noexcept {
    std::size_t h = hashStringView(domain);
    h = hashCombine(h, hashStringView(section));
    h = hashCombine(h, hashStringView(name));
    h = hashCombine(h, static_cast<std::size_t>(areaIdx) * 0x9e3779b97f4a7c15ULL);
    return h;
}

bool identityMatches(const TattooEntry& current, const TattooLoadoutEntry& desired) noexcept {
    return current.name == desired.name &&
        current.section == desired.section &&
        current.domain == desired.domain;
}

bool appearanceMatches(const TattooEntry& current, const TattooLoadoutEntry& desired) noexcept {
    return current.color == desired.color && current.alpha == desired.alpha &&
        current.glow == desired.glow && current.emissiveMult == desired.emissiveMult &&
        current.glossiness == desired.glossiness &&
        current.specularStrength == desired.specularStrength;
}

struct AvailableIndex {
    const std::vector<TattooEntry>& available;
    std::vector<int> parsedAreas;
    std::vector<std::uint32_t> buckets;

    explicit AvailableIndex(const std::vector<TattooEntry>& entries)
        : available(entries) {
        const std::size_t n = entries.size();
        if (n == 0) return;
        parsedAreas.resize(n);
        const std::size_t cap = std::bit_ceil(std::max<std::size_t>(n * 2, 16));
        const std::size_t mask = cap - 1;
        buckets.assign(cap, kEmptySlot);

        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(n); ++i) {
            const auto& e = entries[i];
            const int aIdx = parseAreaIndexFolded(e.area);
            parsedAreas[i] = aIdx;
            if (aIdx < 0) continue;
            std::size_t slot = hashAvailableKey(e.domain, e.section, e.name, aIdx) & mask;
            while (buckets[slot] != kEmptySlot) {
                const std::uint32_t existingIdx = buckets[slot];
                const auto& ex = entries[existingIdx];
                if (parsedAreas[existingIdx] == aIdx &&
                    ex.name == e.name && ex.section == e.section && ex.domain == e.domain) {
                    // Keep first occurrence to match std::ranges::find_if semantics.
                    goto next_entry;
                }
                slot = (slot + 1) & mask;
            }
            buckets[slot] = i;
        next_entry:;
        }
    }

    [[nodiscard]] const TattooEntry* find(
        const TattooLoadoutEntry& desired,
        const int desiredAreaIdx) const noexcept {
        if (buckets.empty() || desiredAreaIdx < 0 || desiredAreaIdx >= 4) {
            return nullptr;
        }
        const std::size_t mask = buckets.size() - 1;
        std::size_t slot = hashAvailableKey(
            desired.domain, desired.section, desired.name, desiredAreaIdx) & mask;
        while (true) {
            const std::uint32_t idx = buckets[slot];
            if (idx == kEmptySlot) return nullptr;
            if (parsedAreas[idx] == desiredAreaIdx && identityMatches(available[idx], desired)) {
                return &available[idx];
            }
            slot = (slot + 1) & mask;
        }
    }
};

struct DesiredSlotBinding {
    std::int32_t slot{-1};
    const TattooLoadoutEntry* desired{};
    const TattooEntry* resolvedDefinition{};
};

TattooLoadoutBlocker blocker(
    const TattooLoadoutBlockerCode code,
    const TattooArea area,
    const std::int32_t slot,
    std::string message) {
    return {.code = code, .area = area, .slot = slot, .message = std::move(message)};
}

}  // namespace

TattooLoadoutPlanResult planTattooLoadout(const TattooLoadoutPlanningInput& input) {
    TattooLoadoutPlan plan{.actorFormId = input.actorFormId};
    std::vector<TattooLoadoutBlocker> blockers;

    // Track per-area desired entries in flat arrays (eliminating std::map allocations)
    // and guard against invalid out-of-range TattooArea enum values.
    std::array<std::vector<DesiredSlotBinding>, 4> desiredByArea;
    std::vector<std::pair<int, std::int32_t>> invalidAreaPositions;

    for (const auto& desired : input.loadout.entries) {
        const int aIdx = areaIndex(desired.area);
        if (aIdx < 0 || aIdx >= 4) {
            bool duplicate = false;
            for (const auto& pos : invalidAreaPositions) {
                if (pos.first == static_cast<int>(desired.area) && pos.second == desired.slot) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) {
                blockers.push_back(blocker(TattooLoadoutBlockerCode::duplicatePosition,
                    desired.area, desired.slot, "Loadout contains duplicate area and slot entries."));
            } else {
                invalidAreaPositions.emplace_back(static_cast<int>(desired.area), desired.slot);
            }
            blockers.push_back(blocker(TattooLoadoutBlockerCode::areaMismatch,
                desired.area, desired.slot, "Loadout target area is invalid."));
            continue;
        }

        auto& areaBindings = desiredByArea[static_cast<std::size_t>(aIdx)];
        bool duplicate = false;
        for (const auto& existing : areaBindings) {
            if (existing.slot == desired.slot) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            blockers.push_back(blocker(TattooLoadoutBlockerCode::duplicatePosition,
                desired.area, desired.slot, "Loadout contains duplicate area and slot entries."));
        } else {
            areaBindings.push_back(DesiredSlotBinding{
                .slot = desired.slot,
                .desired = &desired,
                .resolvedDefinition = nullptr,
            });
        }
    }

    for (std::size_t index = 0; index < input.slots.size(); ++index) {
        const auto expectedArea = kAreaOrder[index];
        const auto& snapshot = input.slots[index];
        if (snapshot.actorFormId != input.actorFormId) {
            blockers.push_back(blocker(TattooLoadoutBlockerCode::actorMismatch,
                expectedArea, -1, "Slot snapshot belongs to a different Actor."));
        }
        if (snapshot.area != expectedArea) {
            blockers.push_back(blocker(TattooLoadoutBlockerCode::areaMismatch,
                expectedArea, -1, "Slot snapshot belongs to a different area."));
        }
    }

    // Build O(1) available catalog lookup only if there are desired loadout entries.
    const bool hasDesired = !input.loadout.entries.empty();
    std::optional<AvailableIndex> availableIndex;
    if (hasDesired) {
        availableIndex.emplace(input.available);
    }

    // Build sorted per-area slot index views once (avoids deep-copying TattooSlots).
    std::array<std::vector<const TattooSlot*>, 4> sortedSlotsByArea;
    for (std::size_t area = 0; area < input.slots.size(); ++area) {
        const auto& slots = input.slots[area].slots;
        auto& ordered = sortedSlotsByArea[area];
        ordered.reserve(slots.size());
        for (const auto& slot : slots) {
            ordered.push_back(&slot);
        }
        std::ranges::sort(ordered, {}, [](const TattooSlot* s) { return s->index; });
    }

    const auto hasSlotInArea = [&](const std::size_t area, const std::int32_t slotIndex) noexcept -> bool {
        const auto& ordered = sortedSlotsByArea[area];
        const auto it = std::ranges::lower_bound(
            ordered, slotIndex, {}, [](const TattooSlot* s) { return s->index; });
        return it != ordered.end() && (*it)->index == slotIndex;
    };

    for (const auto& desired : input.loadout.entries) {
        const int aIdx = areaIndex(desired.area);
        if (aIdx < 0 || aIdx >= 4) {
            continue;
        }
        const auto areaU = static_cast<std::size_t>(aIdx);
        const auto& snapshot = input.slots[areaU];
        if (desired.slot < 0 || desired.slot >= snapshot.configuredCount ||
            !hasSlotInArea(areaU, desired.slot)) {
            blockers.push_back(blocker(TattooLoadoutBlockerCode::invalidSlot,
                desired.area, desired.slot, "Loadout target slot is not configured."));
            continue;
        }
        const TattooEntry* resolved = availableIndex ? availableIndex->find(desired, aIdx) : nullptr;
        if (!resolved) {
            blockers.push_back(blocker(TattooLoadoutBlockerCode::missingTattoo,
                desired.area, desired.slot, "Loadout tattoo is not installed."));
        } else {
            for (auto& binding : desiredByArea[areaU]) {
                if (binding.desired == &desired) {
                    binding.resolvedDefinition = resolved;
                    break;
                }
            }
        }
    }

    for (std::size_t area = 0; area < input.slots.size(); ++area) {
        const auto expectedArea = kAreaOrder[area];
        auto& areaBindings = desiredByArea[area];
        std::ranges::sort(areaBindings, {}, &DesiredSlotBinding::slot);

        std::size_t bindCursor = 0;
        for (const TattooSlot* slotPtr : sortedSlotsByArea[area]) {
            const auto& slot = *slotPtr;
            while (bindCursor < areaBindings.size() && areaBindings[bindCursor].slot < slot.index) {
                ++bindCursor;
            }
            const DesiredSlotBinding* binding =
                (bindCursor < areaBindings.size() && areaBindings[bindCursor].slot == slot.index)
                ? &areaBindings[bindCursor]
                : nullptr;
            const TattooLoadoutEntry* after = binding ? binding->desired : nullptr;

            if (slot.occupancy == SlotOccupancy::external) {
                if (after) {
                    blockers.push_back(blocker(TattooLoadoutBlockerCode::externalConflict,
                        expectedArea, slot.index, "Loadout target slot is externally managed."));
                } else {
                    plan.preservedExternal.push_back({.area = expectedArea, .slot = slot.index});
                }
                continue;
            }

            const TattooEntry* before = slot.occupancy == SlotOccupancy::slaveTats && slot.tattoo
                ? &*slot.tattoo
                : nullptr;
            std::optional<TattooLoadoutActionKind> kind;
            if (!before && after) {
                kind = TattooLoadoutActionKind::add;
            } else if (before && !after) {
                kind = TattooLoadoutActionKind::remove;
            } else if (before && after && !identityMatches(*before, *after)) {
                kind = TattooLoadoutActionKind::replace;
            } else if (before && after && !appearanceMatches(*before, *after)) {
                kind = TattooLoadoutActionKind::appearance;
            } else if (before && after) {
                kind = TattooLoadoutActionKind::unchanged;
            }
            if (!kind) continue;
            if (before && before->locked && *kind != TattooLoadoutActionKind::unchanged) {
                blockers.push_back(blocker(TattooLoadoutBlockerCode::lockedConflict,
                    expectedArea, slot.index, "Locked tattoo would require mutation."));
                continue;
            }
            plan.actions.push_back({
                .kind = *kind,
                .area = expectedArea,
                .slot = slot.index,
                .before = before ? std::optional<TattooEntry>(*before) : std::nullopt,
                .after = after ? std::optional<TattooLoadoutEntry>(*after) : std::nullopt,
            });
            if (binding && binding->resolvedDefinition) {
                auto resolved = *binding->resolvedDefinition;
                resolved.runtimeHandle = 0;
                resolved.slot = -1;
                plan.actions.back().resolvedDefinition = std::move(resolved);
            }
        }
    }

    if (!blockers.empty()) {
        std::ranges::sort(blockers, [](const auto& left, const auto& right) {
            return std::tuple{areaIndex(left.area), left.slot, left.code} <
                std::tuple{areaIndex(right.area), right.slot, right.code};
        });
        return std::unexpected(std::move(blockers));
    }
    return plan;
}

}  // namespace stui::core
