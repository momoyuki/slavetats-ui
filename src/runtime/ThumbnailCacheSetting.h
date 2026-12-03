#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>

namespace stui::runtime {

class PluginConfigFile;

class ThumbnailCacheSetting {
public:
    static constexpr std::uint32_t automaticSentinel = 0;
    static constexpr std::uint32_t defaultLimitMiB = 256;
    static constexpr std::uint32_t maximumManualLimitMiB = 4096;
    static constexpr std::array<std::uint32_t, 4> limitsMiB{128, 256, 512, 1024};
    // Standard choices, plus 128 MiB steps from 1152 through 4096 for manual override.
    [[nodiscard]] static constexpr bool valid(std::uint32_t value) noexcept {
        if (value == 128 || value == 256 || value == 512 || value == 1024) return true;
        return value > 1024 && value <= maximumManualLimitMiB && (value % 128U) == 0U;
    }
    explicit ThumbnailCacheSetting(std::shared_ptr<PluginConfigFile> config);
    [[nodiscard]] bool load();
    [[nodiscard]] bool selectAutomatic();
    [[nodiscard]] bool select(std::uint32_t limitMiB);
    [[nodiscard]] bool automatic() const noexcept;
    // Manual value when set; nullopt while Automatic is selected.
    [[nodiscard]] std::optional<std::uint32_t> manualLimitMiB() const noexcept;
    // Convenience for callers that need a concrete MiB: manual value or default.
    [[nodiscard]] std::uint32_t limitMiB() const noexcept;

private:
    std::shared_ptr<PluginConfigFile> m_config;
    std::atomic_uint32_t m_limitMiB{automaticSentinel};
};

}  // namespace stui::runtime
