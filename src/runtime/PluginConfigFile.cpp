#include "runtime/PluginConfigFile.h"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <utility>

#include <Windows.h>
#include <nlohmann/json.hpp>

namespace stui::runtime {
namespace {

std::atomic_uint64_t g_temporaryFileSequence{};
constexpr std::uint64_t kMaxConfigBytes = 16ULL * 1024 * 1024;

ConfigError error(std::string message) {
    return ConfigError{.message = std::move(message)};
}

std::filesystem::path temporaryPathFor(const std::filesystem::path& path) {
    const auto sequence = g_temporaryFileSequence.fetch_add(1, std::memory_order_relaxed);
    return path.parent_path() /
        (path.filename().wstring() + L".tmp-" + std::to_wstring(sequence));
}

enum class RawReadStatus {
    ok,
    missing,
    ioError,
};

RawReadStatus readFileBytes(const std::filesystem::path& path, std::string& out) {
    out.clear();
    HANDLE handle = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return RawReadStatus::missing;
        }
        return RawReadStatus::ioError;
    }

    struct Closer {
        HANDLE h;
        ~Closer() { CloseHandle(h); }
    } closer{handle};

    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return RawReadStatus::ioError;
    }

    const std::uint64_t size =
        (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    if (size > kMaxConfigBytes) {
        return RawReadStatus::ioError;
    }

    out.resize(static_cast<std::size_t>(size));
    std::size_t totalRead = 0;
    while (totalRead < out.size()) {
        const DWORD chunk = static_cast<DWORD>(
            std::min<std::size_t>(out.size() - totalRead, 4U * 1024 * 1024));
        DWORD bytesRead = 0;
        if (!ReadFile(handle, out.data() + totalRead, chunk, &bytesRead, nullptr) ||
            bytesRead == 0) {
            return RawReadStatus::ioError;
        }
        totalRead += bytesRead;
    }
    return RawReadStatus::ok;
}

}  // namespace

struct PluginConfigFile::CachedState {
    bool valid{};
    bool fileExisted{};
    std::string rawBytes;
    nlohmann::json parsed;
};

PluginConfigFile::PluginConfigFile(std::filesystem::path path)
    : m_path(std::move(path)), m_cache(std::make_unique<CachedState>()) {}

PluginConfigFile::~PluginConfigFile() = default;

std::expected<nlohmann::json, ConfigError> PluginConfigFile::read() const {
    const std::scoped_lock lock(m_mutex);
    const auto loaded = loadCachedUnlocked();
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    return **loaded;
}

ConfigUpdateResult PluginConfigFile::inspect(const ConfigReader& reader) const {
    if (!reader) {
        return std::unexpected(error("Configuration reader callback is missing."));
    }
    const std::scoped_lock lock(m_mutex);
    const auto loaded = loadCachedUnlocked();
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    reader(**loaded);
    return {};
}

ConfigUpdateResult PluginConfigFile::update(const ConfigEdit& edit) {
    if (!edit) {
        return std::unexpected(error("Configuration update callback is missing."));
    }

    const std::scoped_lock lock(m_mutex);
    const auto loaded = loadCachedUnlocked();
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    const nlohmann::json& original = **loaded;
    nlohmann::json working = original;
    if (auto edited = edit(working); !edited) {
        return std::unexpected(std::move(edited.error()));
    }
    if (m_path.empty() || !m_path.is_absolute()) {
        return std::unexpected(error("Configuration path must be absolute."));
    }

    // Compare persisted data after reading and validating the edit so a repeated
    // preference selection cannot conceal a malformed or unavailable config.
    if (working == original) {
        return {};
    }

    const std::string serialized = working.dump(2);
    const auto temporaryPath = temporaryPathFor(m_path);
    {
        std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
        if (!output) {
            return std::unexpected(error("Unable to create temporary configuration file."));
        }
        output.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
        output.flush();
        if (!output) {
            output.close();
            std::error_code cleanupError;
            std::filesystem::remove(temporaryPath, cleanupError);
            return std::unexpected(error("Unable to write temporary configuration file."));
        }
    }

    if (!MoveFileExW(
            temporaryPath.c_str(),
            m_path.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::error_code cleanupError;
        std::filesystem::remove(temporaryPath, cleanupError);
        return std::unexpected(error("Unable to replace configuration file."));
    }

    m_cache->valid = true;
    m_cache->fileExisted = true;
    m_cache->rawBytes = serialized;
    m_cache->parsed = std::move(working);
    return {};
}

std::expected<const nlohmann::json*, ConfigError> PluginConfigFile::loadCachedUnlocked() const {
    if (m_path.empty() || !m_path.is_absolute()) {
        return std::unexpected(error("Configuration path must be absolute."));
    }

    std::string rawBytes;
    const RawReadStatus status = readFileBytes(m_path, rawBytes);
    if (status == RawReadStatus::missing) {
        if (!m_cache->valid || m_cache->fileExisted) {
            m_cache->valid = true;
            m_cache->fileExisted = false;
            m_cache->rawBytes.clear();
            m_cache->parsed = nlohmann::json::object();
        }
        return &m_cache->parsed;
    }
    if (status == RawReadStatus::ioError) {
        m_cache->valid = false;
        return std::unexpected(error("Unable to read configuration file."));
    }

    if (m_cache->valid && m_cache->fileExisted && rawBytes == m_cache->rawBytes) {
        return &m_cache->parsed;
    }

    auto config = nlohmann::json::parse(rawBytes.begin(), rawBytes.end(), nullptr, false);
    if (config.is_discarded() || !config.is_object()) {
        m_cache->valid = false;
        return std::unexpected(error("Configuration file must contain a JSON object."));
    }

    m_cache->valid = true;
    m_cache->fileExisted = true;
    m_cache->rawBytes = std::move(rawBytes);
    m_cache->parsed = std::move(config);
    return &m_cache->parsed;
}

}  // namespace stui::runtime
