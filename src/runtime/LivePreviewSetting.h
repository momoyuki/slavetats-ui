#pragma once

#include <atomic>
#include <memory>
#include <mutex>

namespace stui::runtime {
class PluginConfigFile;

// Catalog live-on-actor preview while browsing. Default on; players can turn it off
// to browse without mutating temporary actor appearance.
class LivePreviewSetting {
public:
    explicit LivePreviewSetting(std::shared_ptr<PluginConfigFile> config);
    [[nodiscard]] bool load();
    [[nodiscard]] bool select(bool enabled);
    [[nodiscard]] bool enabled() const noexcept;

private:
    std::shared_ptr<PluginConfigFile> m_config;
    std::mutex m_mutex;
    std::atomic_bool m_enabled{true};
};
}  // namespace stui::runtime
