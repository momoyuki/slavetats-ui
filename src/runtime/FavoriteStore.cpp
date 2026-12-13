#include "runtime/FavoriteStore.h"

#include <algorithm>
#include <string_view>
#include <tuple>
#include <utility>

#include <nlohmann/json.hpp>

namespace stui::runtime {
namespace {

constexpr int kFavoritesVersion = 1;

ConfigError error(std::string message) {
    return ConfigError{.message = std::move(message)};
}

bool hasCompleteIdentity(const repository::FavoriteIdentity& identity) noexcept {
    return !identity.domain.empty() && !identity.sourceId.empty() &&
        !identity.section.empty() && !identity.name.empty();
}

bool identityLess(
    const repository::FavoriteIdentity& left,
    const repository::FavoriteIdentity& right) noexcept {
    return std::tie(left.domain, left.sourceId, left.section, left.name) <
        std::tie(right.domain, right.sourceId, right.section, right.name);
}

bool readNonEmptyString(
    const nlohmann::json& obj,
    const char* key,
    std::string& out) {
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) {
        return false;
    }
    const auto& value = it->get_ref<const std::string&>();
    if (value.empty()) {
        return false;
    }
    out = value;
    return true;
}

void normalize(FavoriteList& favorites) {
    std::sort(favorites.begin(), favorites.end(), identityLess);
    favorites.erase(std::unique(favorites.begin(), favorites.end()), favorites.end());
}

struct ParsedFavorites {
    FavoriteList list;
    bool alreadyCanonical{true};
};

std::expected<ParsedFavorites, ConfigError> parseEntries(const nlohmann::json& entries) {
    if (!entries.is_array()) {
        return std::unexpected(error("Favorites entries must be an array."));
    }

    ParsedFavorites parsed;
    parsed.list.reserve(entries.size());
    for (const auto& entry : entries) {
        if (!entry.is_object()) {
            return std::unexpected(error("Each favorite entry must be an object."));
        }
        repository::FavoriteIdentity id;
        if (!readNonEmptyString(entry, "domain", id.domain) ||
            !readNonEmptyString(entry, "sourceId", id.sourceId) ||
            !readNonEmptyString(entry, "section", id.section) ||
            !readNonEmptyString(entry, "name", id.name)) {
            return std::unexpected(error("Favorite entries require non-empty string identity fields."));
        }
        if (parsed.alreadyCanonical && !parsed.list.empty() &&
            !identityLess(parsed.list.back(), id)) {
            parsed.alreadyCanonical = false;
        }
        parsed.list.push_back(std::move(id));
    }
    if (!parsed.alreadyCanonical) {
        normalize(parsed.list);
    }
    return parsed;
}

std::expected<ParsedFavorites, ConfigError> readFavorites(const nlohmann::json& config) {
    const auto iterator = config.find("favorites");
    if (iterator == config.end()) {
        return ParsedFavorites{.list = {}, .alreadyCanonical = false};
    }
    if (!iterator->is_object()) {
        return std::unexpected(error("Favorites configuration must be an object."));
    }
    const auto version = iterator->find("version");
    if (version == iterator->end() || !version->is_number_integer() ||
        version->get<int>() != kFavoritesVersion) {
        return std::unexpected(error("Favorites configuration version is unsupported."));
    }
    const auto entries = iterator->find("entries");
    if (entries == iterator->end()) {
        return std::unexpected(error("Favorites configuration entries are missing."));
    }
    return parseEntries(*entries);
}

nlohmann::json serializeEntries(const FavoriteList& favorites) {
    auto entries = nlohmann::json::array();
    for (const auto& favorite : favorites) {
        entries.push_back({
            {"domain", favorite.domain},
            {"sourceId", favorite.sourceId},
            {"section", favorite.section},
            {"name", favorite.name},
        });
    }
    return entries;
}

}  // namespace

FavoriteStore::FavoriteStore(std::shared_ptr<PluginConfigFile> file) : m_file(std::move(file)) {}

FavoriteResult FavoriteStore::load() {
    if (!m_file) {
        return std::unexpected(error("Favorites configuration is unavailable."));
    }
    FavoriteResult result;
    const auto status = m_file->inspect([&](const nlohmann::json& config) {
        auto parsed = readFavorites(config);
        if (!parsed) {
            result = std::unexpected(std::move(parsed.error()));
        } else {
            result = std::move(parsed->list);
        }
    });
    if (!status) {
        return std::unexpected(status.error());
    }
    return result;
}

FavoriteResult FavoriteStore::setFavorite(
    const repository::FavoriteIdentity& identity,
    const bool enabled) {
    if (!m_file) {
        return std::unexpected(error("Favorites configuration is unavailable."));
    }
    if (!hasCompleteIdentity(identity)) {
        return std::unexpected(error("Favorite identity fields must be non-empty."));
    }

    // Fast path: verify on-disk config under lock without deep-copying JSON when already canonical and unchanged.
    {
        std::optional<FavoriteResult> fastResult;
        const auto inspectStatus = m_file->inspect([&](const nlohmann::json& config) {
            auto parsed = readFavorites(config);
            if (!parsed) {
                fastResult = std::unexpected(std::move(parsed.error()));
                return;
            }
            if (!parsed->alreadyCanonical) {
                return;
            }
            const auto& favorites = parsed->list;
            const auto pos = std::lower_bound(
                favorites.begin(), favorites.end(), identity, identityLess);
            const bool exists = (pos != favorites.end() && *pos == identity);
            if ((enabled && exists) || (!enabled && !exists)) {
                fastResult = std::move(parsed->list);
            }
        });
        if (!inspectStatus) {
            return std::unexpected(inspectStatus.error());
        }
        if (fastResult) {
            return std::move(*fastResult);
        }
    }

    FavoriteList committed;
    const auto updated = m_file->update([&](nlohmann::json& config) -> ConfigUpdateResult {
        auto parsed = readFavorites(config);
        if (!parsed) {
            return std::unexpected(std::move(parsed.error()));
        }

        auto& favorites = parsed->list;
        const auto pos = std::lower_bound(
            favorites.begin(), favorites.end(), identity, identityLess);
        const bool exists = (pos != favorites.end() && *pos == identity);

        bool mutated = false;
        if (enabled && !exists) {
            favorites.insert(pos, identity);
            mutated = true;
        } else if (!enabled && exists) {
            favorites.erase(pos);
            mutated = true;
        }

        // Skip rebuilding the JSON array when persisted state is already canonical and unchanged.
        if (!mutated && parsed->alreadyCanonical) {
            committed = std::move(favorites);
            return {};
        }

        auto& storedFavorites = config["favorites"];
        if (!storedFavorites.is_object()) {
            storedFavorites = nlohmann::json::object();
        }
        storedFavorites["version"] = kFavoritesVersion;
        storedFavorites["entries"] = serializeEntries(favorites);
        committed = std::move(favorites);
        return {};
    });
    if (!updated) {
        return std::unexpected(updated.error());
    }
    return committed;
}

}  // namespace stui::runtime
