#pragma once

#include "runtime/ThumbnailTierPolicy.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>

namespace stui::runtime {

class PluginConfigFile;

// Player override for thumbnail pixel tier. Missing/automatic keeps resolve() in charge.
class ThumbnailTierSetting {
public:
    static constexpr std::uint32_t automaticSentinel = 0;

    [[nodiscard]] static constexpr bool validManual(std::uint32_t value) noexcept {
        return ThumbnailTierPolicy::validTier(value);
    }

    explicit ThumbnailTierSetting(std::shared_ptr<PluginConfigFile> config);

    [[nodiscard]] bool load();
    [[nodiscard]] bool selectAutomatic();
    [[nodiscard]] bool selectManual(std::uint32_t tier);
    [[nodiscard]] bool automatic() const noexcept;
    [[nodiscard]] std::optional<std::uint32_t> manualTier() const noexcept;

private:
    std::shared_ptr<PluginConfigFile> m_config;
    std::atomic_uint32_t m_tier{automaticSentinel};
};

}  // namespace stui::runtime
