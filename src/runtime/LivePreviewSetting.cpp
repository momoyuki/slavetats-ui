#include "runtime/LivePreviewSetting.h"
#include "runtime/PluginConfigFile.h"

#include <utility>
#include <nlohmann/json.hpp>

namespace stui::runtime {
namespace {
constexpr auto kKey = "livePreviewEnabled";
}

LivePreviewSetting::LivePreviewSetting(std::shared_ptr<PluginConfigFile> config)
    : m_config(std::move(config)) {}

bool LivePreviewSetting::load() {
    const std::scoped_lock lock(m_mutex);
    m_enabled.store(true);
    if (!m_config) return false;
    const auto config = m_config->read();
    if (!config) return false;
    if (!config->contains(kKey)) return true;
    const auto& value = config->at(kKey);
    if (!value.is_boolean()) return false;
    m_enabled.store(value.get<bool>());
    return true;
}

bool LivePreviewSetting::select(bool enabled) {
    const std::scoped_lock lock(m_mutex);
    if (!m_config) return false;
    const auto saved = m_config->update([enabled](nlohmann::json& config) -> ConfigUpdateResult {
        config[kKey] = enabled;
        return {};
    });
    if (!saved) return false;
    m_enabled.store(enabled);
    return true;
}

bool LivePreviewSetting::enabled() const noexcept {
    return m_enabled.load();
}
}  // namespace stui::runtime
