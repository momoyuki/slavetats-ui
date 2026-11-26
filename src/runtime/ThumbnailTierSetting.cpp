#include "runtime/ThumbnailTierSetting.h"
#include "runtime/PluginConfigFile.h"

#include <utility>
#include <nlohmann/json.hpp>

namespace stui::runtime {
namespace {
constexpr auto kKey = "thumbnailTier";
}

ThumbnailTierSetting::ThumbnailTierSetting(std::shared_ptr<PluginConfigFile> config)
    : m_config(std::move(config)) {}

bool ThumbnailTierSetting::load() {
    m_tier.store(automaticSentinel);
    if (!m_config) return false;
    const auto config = m_config->read();
    if (!config) return false;
    if (!config->contains(kKey)) return true;
    const auto& value = config->at(kKey);
    if (value.is_string() && value.get_ref<const std::string&>() == "automatic") {
        return true;
    }
    if (!value.is_number_integer()) return false;
    for (const auto tier : {192U, 256U, 384U, 512U}) {
        if (value == tier) {
            m_tier.store(tier);
            return true;
        }
    }
    return false;
}

bool ThumbnailTierSetting::selectAutomatic() {
    if (!m_config) return false;
    const auto saved = m_config->update([](nlohmann::json& config) -> ConfigUpdateResult {
        config[kKey] = "automatic";
        return {};
    });
    if (!saved) return false;
    m_tier.store(automaticSentinel);
    return true;
}

bool ThumbnailTierSetting::selectManual(std::uint32_t tier) {
    if (!m_config || !validManual(tier)) return false;
    const auto saved = m_config->update([tier](nlohmann::json& config) -> ConfigUpdateResult {
        config[kKey] = tier;
        return {};
    });
    if (!saved) return false;
    m_tier.store(tier);
    return true;
}

bool ThumbnailTierSetting::automatic() const noexcept {
    return m_tier.load() == automaticSentinel;
}

std::optional<std::uint32_t> ThumbnailTierSetting::manualTier() const noexcept {
    const auto tier = m_tier.load();
    if (tier == automaticSentinel) return std::nullopt;
    return tier;
}

}  // namespace stui::runtime
