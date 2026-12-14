#pragma once

#include "textures/TextureCache.h"
#include "textures/TextureResolver.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace stui::textures {

enum class TextureManagerError {
    invalidPath,
    uploadFailed,
};

template <class Resource>
class TextureManager {
public:
    explicit TextureManager(
        std::size_t capacity,
        TextureCacheDuration idleTtl = TextureCacheDuration::max(),
        std::size_t maxBytes = SIZE_MAX,
        std::function<std::size_t(const Resource&)> resourceBytes = {})
        : m_cache(capacity, idleTtl, maxBytes, std::move(resourceBytes)) {}

    [[nodiscard]] std::shared_ptr<Resource> find(
        std::string_view texturePath,
        TextureCacheTimePoint now = TextureCacheClock::now()) {
        auto normalized = normalizePath(texturePath);
        if (!normalized) {
            return nullptr;
        }
        return m_cache.get(*normalized, now);
    }

    template <class Uploader>
    std::expected<std::shared_ptr<Resource>, TextureManagerError> getOrLoad(
        std::string_view texturePath,
        std::span<const std::uint8_t> ddsBytes,
        Uploader&& uploader,
        TextureCacheTimePoint now = TextureCacheClock::now()) {
        auto normalized = normalizePath(texturePath);
        if (!normalized) {
            return std::unexpected(TextureManagerError::invalidPath);
        }

        auto resource = m_cache.getOrLoad(
            *normalized,
            [&]() { return std::invoke(std::forward<Uploader>(uploader), ddsBytes); },
            now);
        if (!resource) {
            return std::unexpected(TextureManagerError::uploadFailed);
        }
        return resource;
    }

    [[nodiscard]] std::shared_ptr<Resource> find(
        const TextureResource& resource,
        std::uint64_t revision,
        TextureCacheTimePoint now = TextureCacheClock::now()) {
        return m_cache.get(resourceKey(resource, revision), now);
    }

    template <class Uploader>
    std::expected<std::shared_ptr<Resource>, TextureManagerError> getOrLoad(
        const TextureResource& resource,
        std::uint64_t revision,
        std::span<const std::uint8_t> bytes,
        Uploader&& uploader,
        TextureCacheTimePoint now = TextureCacheClock::now()) {
        auto loaded = m_cache.getOrLoad(
            resourceKey(resource, revision),
            [&]() { return std::invoke(std::forward<Uploader>(uploader), bytes); },
            now);
        if (!loaded) {
            return std::unexpected(TextureManagerError::uploadFailed);
        }
        return loaded;
    }

    void pruneExpired(TextureCacheTimePoint now = TextureCacheClock::now()) {
        m_cache.pruneExpired(now);
    }

    void clear() noexcept { m_cache.clear(); }

    [[nodiscard]] std::size_t size() const noexcept { return m_cache.size(); }
    [[nodiscard]] TextureCacheStats stats() const noexcept { return m_cache.stats(); }

private:
    [[nodiscard]] static std::string resourceKey(
        const TextureResource& resource,
        std::uint64_t revision) {
        char numBuf[32];
        std::string key;
        key.reserve(48 + resource.path().size());
        key.append(":resource:");
        auto [pKind, ec1] = std::to_chars(numBuf, numBuf + sizeof(numBuf), static_cast<int>(resource.kind()));
        key.append(numBuf, static_cast<std::size_t>(pKind - numBuf));
        key.push_back(':');
        auto [pLen, ec2] = std::to_chars(numBuf, numBuf + sizeof(numBuf), resource.path().size());
        key.append(numBuf, static_cast<std::size_t>(pLen - numBuf));
        key.push_back(':');
        key.append(resource.path());
        key.push_back(':');
        auto [pRev, ec3] = std::to_chars(numBuf, numBuf + sizeof(numBuf), revision);
        key.append(numBuf, static_cast<std::size_t>(pRev - numBuf));
        return key;
    }

    [[nodiscard]] static std::expected<std::string, TextureManagerError> normalizePath(
        std::string_view texturePath) {
        auto normalized = TextureResolver::normalize(texturePath);
        if (!normalized) {
            return std::unexpected(TextureManagerError::invalidPath);
        }
        for (char& character : *normalized) {
            if (character >= 'A' && character <= 'Z') {
                character = static_cast<char>(character + ('a' - 'A'));
            }
        }
        return std::move(*normalized);
    }

    TextureCache<Resource> m_cache;
};

}  // namespace stui::textures
