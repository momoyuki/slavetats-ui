#include "runtime/ThumbnailCacheSetting.h"
#include "runtime/PluginConfigFile.h"

#include <utility>
#include <nlohmann/json.hpp>

namespace stui::runtime {
namespace {
constexpr auto kKey = "thumbnailDiskCacheLimitMiB";
}

ThumbnailCacheSetting::ThumbnailCacheSetting(std::shared_ptr<PluginConfigFile> config)
    : m_config(std::move(config)) {}

bool ThumbnailCacheSetting::load() {
    m_limitMiB.store(automaticSentinel);
    if (!m_config) return false;
    const auto config = m_config->read();
    if (!config) return false;
    if (!config->contains(kKey)) return true;
    const auto& value = config->at(kKey);
    if (value.is_string() && value.get_ref<const std::string&>() == "automatic") {
        return true;
    }
    if (!value.is_number_integer()) return false;
    // Compare before conversion: large JSON integers must never wrap to a valid choice.
    for (const auto limit : limitsMiB) {
        if (value == limit) {
            m_limitMiB.store(limit);
            return true;
        }
    }
    for (std::uint32_t limit = 1024U + 128U; limit <= maximumManualLimitMiB; limit += 128U) {
        if (value == limit) {
            m_limitMiB.store(limit);
            return true;
        }
    }
    return false;
}

bool ThumbnailCacheSetting::selectAutomatic() {
    if (!m_config) return false;
    const auto saved = m_config->update([](nlohmann::json& config) -> ConfigUpdateResult {
        config[kKey] = "automatic";
        return {};
    });
    if (!saved) return false;
    m_limitMiB.store(automaticSentinel);
    return true;
}

bool ThumbnailCacheSetting::select(std::uint32_t limitMiB) {
    if (!m_config || !valid(limitMiB)) return false;
    const auto saved = m_config->update([limitMiB](nlohmann::json& config) -> ConfigUpdateResult {
        config[kKey] = limitMiB;
        return {};
    });
    if (!saved) return false;
    m_limitMiB.store(limitMiB);
    return true;
}

bool ThumbnailCacheSetting::automatic() const noexcept {
    return m_limitMiB.load() == automaticSentinel;
}

std::optional<std::uint32_t> ThumbnailCacheSetting::manualLimitMiB() const noexcept {
    const auto limit = m_limitMiB.load();
    if (limit == automaticSentinel) return std::nullopt;
    return limit;
}

std::uint32_t ThumbnailCacheSetting::limitMiB() const noexcept {
    const auto limit = m_limitMiB.load();
    return limit == automaticSentinel ? defaultLimitMiB : limit;
}

}  // namespace stui::runtime
