#pragma once

#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include <nlohmann/json_fwd.hpp>

namespace stui::runtime {

struct ConfigError {
    std::string message;
};

using ConfigUpdateResult = std::expected<void, ConfigError>;
using ConfigEdit = std::function<ConfigUpdateResult(nlohmann::json&)>;
using ConfigReader = std::function<void(const nlohmann::json&)>;

class PluginConfigFile {
public:
    explicit PluginConfigFile(std::filesystem::path path);
    ~PluginConfigFile();

    [[nodiscard]] std::expected<nlohmann::json, ConfigError> read() const;
    [[nodiscard]] ConfigUpdateResult inspect(const ConfigReader& reader) const;
    [[nodiscard]] ConfigUpdateResult update(const ConfigEdit& edit);

private:
    struct CachedState;

    [[nodiscard]] std::expected<const nlohmann::json*, ConfigError> loadCachedUnlocked() const;

    std::filesystem::path m_path;
    mutable std::mutex m_mutex;
    mutable std::unique_ptr<CachedState> m_cache;
};

}  // namespace stui::runtime
