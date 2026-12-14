#pragma once

#include "reactive/ReactiveTattooProfile.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace stui::reactive {

// Thread-safe per-slot store for the Player's reactive tattoo rules.
// Persisted per savegame via SKSE co-save serialization (never writes tattoo packs or JContainers).
class ReactiveSlotStore {
public:
    static constexpr std::size_t kMaxSerializedBytes = 64 * 1024;
    static constexpr std::size_t kAreaCount = 4;
    static constexpr std::size_t kSlotsPerArea = 64;
    static constexpr std::size_t kTotalSlots = kAreaCount * kSlotsPerArea;

    [[nodiscard]] std::optional<ReactiveSlotRule> find(ReactiveSlotKey key) const;
    [[nodiscard]] std::vector<ReactiveSlotRule> enabledRules() const;
    [[nodiscard]] std::size_t enabledCount() const noexcept;
    [[nodiscard]] std::size_t size() const noexcept;

    bool upsert(ReactiveSlotRule rule);
    bool remove(ReactiveSlotKey key);
    void clear();

    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] bool deserialize(std::string_view payload);

private:
    mutable std::mutex m_mutex;
    std::array<std::optional<ReactiveSlotRule>, kTotalSlots> m_slots;
    std::array<std::uint64_t, kAreaCount> m_occupiedMask{};
    std::atomic<std::size_t> m_size{0};
    std::atomic<std::size_t> m_enabledCount{0};
};

}  // namespace stui::reactive
