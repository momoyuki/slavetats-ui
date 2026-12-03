#pragma once

#include <atomic>
#include <cstdint>
#include <memory>

namespace stui::runtime {

class PluginConfigFile;

class TattoosPerRowSetting {
public:
    static constexpr std::uint32_t defaultCount = 4;
    static constexpr std::uint32_t minimumCount = 3;
    static constexpr std::uint32_t maximumCount = 8;

    [[nodiscard]] static constexpr bool valid(std::uint32_t value) noexcept {
        return value >= minimumCount && value <= maximumCount;
    }

    explicit TattoosPerRowSetting(std::shared_ptr<PluginConfigFile> config);

    [[nodiscard]] bool load();
    [[nodiscard]] bool select(std::uint32_t count);
    [[nodiscard]] std::uint32_t count() const noexcept;

private:
    std::shared_ptr<PluginConfigFile> m_config;
    std::atomic_uint32_t m_count{defaultCount};
};

}  // namespace stui::runtime
