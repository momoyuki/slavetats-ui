#pragma once

#include "reactive/ReactiveTattooProfile.h"

#include <cstddef>
#include <map>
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

    [[nodiscard]] std::optional<ReactiveSlotRule> find(ReactiveSlotKey key) const;
    [[nodiscard]] std::vector<ReactiveSlotRule> enabledRules() const;
    [[nodiscard]] std::size_t enabledCount() const;
    [[nodiscard]] std::size_t size() const;

    bool upsert(ReactiveSlotRule rule);
    bool remove(ReactiveSlotKey key);
    void clear();

    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] bool deserialize(std::string_view payload);

private:
    mutable std::mutex m_mutex;
    std::map<ReactiveSlotKey, ReactiveSlotRule> m_rules;
};

}  // namespace stui::reactive
