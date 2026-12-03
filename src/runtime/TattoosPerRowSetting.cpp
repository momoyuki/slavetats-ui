#include "runtime/TattoosPerRowSetting.h"
#include "runtime/PluginConfigFile.h"

#include <utility>
#include <nlohmann/json.hpp>

namespace stui::runtime {
namespace {
constexpr auto kKey = "tattoosPerRow";
}

TattoosPerRowSetting::TattoosPerRowSetting(std::shared_ptr<PluginConfigFile> config)
    : m_config(std::move(config)) {}

bool TattoosPerRowSetting::load() {
    m_count.store(defaultCount);
    if (!m_config) return false;
    const auto config = m_config->read();
    if (!config) return false;
    if (!config->contains(kKey)) return true;
    const auto& value = config->at(kKey);
    if (!value.is_number_integer()) return false;
    // Compare before conversion: large JSON integers must never wrap to a valid choice.
    for (std::uint32_t candidate = minimumCount; candidate <= maximumCount; ++candidate) {
        if (value == candidate) {
            m_count.store(candidate);
            return true;
        }
    }
    return false;
}

bool TattoosPerRowSetting::select(std::uint32_t count) {
    if (!m_config || !valid(count)) return false;
    const auto saved = m_config->update([count](nlohmann::json& config) -> ConfigUpdateResult {
        config[kKey] = count;
        return {};
    });
    if (!saved) return false;
    m_count.store(count);
    return true;
}

std::uint32_t TattoosPerRowSetting::count() const noexcept {
    return m_count.load();
}

}  // namespace stui::runtime
