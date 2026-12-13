#include "textures/TextureResolver.h"

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace stui::textures {
namespace {

inline constexpr std::string_view kTattooTextureResourceRoot =
    "textures\\actors\\character\\slavetats\\";
inline constexpr std::uint64_t kMaxLooseFileBytes = 128ULL * 1024 * 1024;

constexpr char foldAsciiLower(const char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
}

bool startsWithAsciiCaseInsensitive(
    const std::string_view value,
    const std::string_view prefix) noexcept {
    if (value.size() < prefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (foldAsciiLower(value[i]) != foldAsciiLower(prefix[i])) {
            return false;
        }
    }
    return true;
}

bool endsWithAsciiCaseInsensitive(
    const std::string_view value,
    const std::string_view suffix) noexcept {
    if (value.size() < suffix.size()) {
        return false;
    }
    const std::size_t offset = value.size() - suffix.size();
    for (std::size_t i = 0; i < suffix.size(); ++i) {
        if (foldAsciiLower(value[offset + i]) != foldAsciiLower(suffix[i])) {
            return false;
        }
    }
    return true;
}

std::wstring_view stripExtendedPrefix(std::wstring_view path) noexcept {
    if (path.starts_with(L"\\\\?\\UNC\\")) {
        return path.substr(8);
    }
    if (path.starts_with(L"\\\\?\\")) {
        return path.substr(4);
    }
    return path;
}

void ensureTrailingBackslash(std::wstring& path) {
    if (!path.empty() && path.back() != L'\\' && path.back() != L'/') {
        path.push_back(L'\\');
    }
}

std::wstring queryFinalPathByHandle(HANDLE handle) {
    wchar_t stackBuf[MAX_PATH * 2];
    DWORD len = GetFinalPathNameByHandleW(
        handle, stackBuf, static_cast<DWORD>(std::size(stackBuf)),
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (len == 0) {
        return {};
    }
    if (len < std::size(stackBuf)) {
        return std::wstring(stripExtendedPrefix(std::wstring_view(stackBuf, len)));
    }
    std::wstring heapBuf(len, L'\0');
    len = GetFinalPathNameByHandleW(
        handle, heapBuf.data(), len,
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (len == 0 || len > heapBuf.size()) {
        return {};
    }
    heapBuf.resize(len);
    return std::wstring(stripExtendedPrefix(heapBuf));
}

std::wstring resolveDirectoryFinalPath(const std::filesystem::path& directory) {
    if (directory.empty()) {
        return {};
    }
    HANDLE handle = CreateFileW(
        directory.c_str(),
        0,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return {};
    }
    std::wstring resolved = queryFinalPathByHandle(handle);
    CloseHandle(handle);
    ensureTrailingBackslash(resolved);
    return resolved;
}

bool isContainedInCanonicalRoot(
    const std::wstring_view finalPath,
    const std::wstring_view canonicalRootWithSlash) noexcept {
    if (canonicalRootWithSlash.empty() || finalPath.size() < canonicalRootWithSlash.size()) {
        return false;
    }
    // Check that finalPath starts with canonicalRootWithSlash (case-insensitive ordinal on Windows).
    return CompareStringOrdinal(
        finalPath.data(),
        static_cast<int>(canonicalRootWithSlash.size()),
        canonicalRootWithSlash.data(),
        static_cast<int>(canonicalRootWithSlash.size()),
        TRUE) == CSTR_EQUAL;
}

std::wstring buildCandidateWidePath(
    const std::wstring_view rootPrefixWithSlash,
    const std::string_view relativeUtf8) {
    std::wstring result;
    result.reserve(rootPrefixWithSlash.size() + relativeUtf8.size());
    result.append(rootPrefixWithSlash);

    bool asciiOnly = true;
    for (const char ch : relativeUtf8) {
        if (static_cast<unsigned char>(ch) >= 0x80) {
            asciiOnly = false;
            break;
        }
    }
    if (asciiOnly) {
        for (const char ch : relativeUtf8) {
            result.push_back(static_cast<wchar_t>(static_cast<unsigned char>(ch)));
        }
        return result;
    }

    const int needed = MultiByteToWideChar(
        CP_UTF8, 0,
        relativeUtf8.data(), static_cast<int>(relativeUtf8.size()),
        nullptr, 0);
    if (needed > 0) {
        const std::size_t baseLen = result.size();
        result.resize(baseLen + static_cast<std::size_t>(needed));
        MultiByteToWideChar(
            CP_UTF8, 0,
            relativeUtf8.data(), static_cast<int>(relativeUtf8.size()),
            result.data() + baseLen, needed);
    }
    return result;
}

TextureBytesResult readContainedLooseFile(
    const std::filesystem::path& rootPath,
    const std::wstring_view rootPrefixWithSlash,
    const std::wstring_view cachedCanonicalRoot,
    const std::string_view relativePath) {
    if (rootPrefixWithSlash.empty()) {
        return std::unexpected(TextureResolveError::notFound);
    }

    const std::wstring candidate = buildCandidateWidePath(rootPrefixWithSlash, relativePath);
    HANDLE handle = CreateFileW(
        candidate.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr);

    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND ||
            err == ERROR_INVALID_NAME) {
            return std::unexpected(TextureResolveError::notFound);
        }
        return std::unexpected(TextureResolveError::readFailed);
    }

    struct HandleCloser {
        HANDLE h;
        ~HandleCloser() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    } closer{handle};

    // Resolve canonical root lazily if the root directory was created after constructor.
    std::wstring lazyCanonicalRoot;
    std::wstring_view canonicalRoot = cachedCanonicalRoot;
    if (canonicalRoot.empty()) {
        lazyCanonicalRoot = resolveDirectoryFinalPath(rootPath);
        canonicalRoot = lazyCanonicalRoot;
    }

    const std::wstring finalPath = queryFinalPathByHandle(handle);
    if (finalPath.empty() || !isContainedInCanonicalRoot(finalPath, canonicalRoot)) {
        return std::unexpected(TextureResolveError::invalidPath);
    }

    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info)) {
        return std::unexpected(TextureResolveError::readFailed);
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return std::unexpected(TextureResolveError::notFound);
    }

    const std::uint64_t fileSize =
        (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    if (fileSize > kMaxLooseFileBytes) {
        return std::unexpected(TextureResolveError::readFailed);
    }

    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(fileSize));
    std::size_t totalRead = 0;
    while (totalRead < bytes.size()) {
        const DWORD chunk = static_cast<DWORD>(
            std::min<std::size_t>(bytes.size() - totalRead, 64U * 1024 * 1024));
        DWORD bytesRead = 0;
        if (!ReadFile(handle, bytes.data() + totalRead, chunk, &bytesRead, nullptr) ||
            bytesRead == 0) {
            return std::unexpected(TextureResolveError::readFailed);
        }
        totalRead += bytesRead;
    }
    return bytes;
}

TextureResolveResult resolveArchiveBytes(
    std::string normalizedPath,
    const TextureArchiveReader& archiveReader) {
    if (!archiveReader) {
        return std::unexpected(TextureResolveError::readFailed);
    }
    std::string fullPath;
    fullPath.reserve(kTattooTextureResourceRoot.size() + normalizedPath.size());
    fullPath.append(kTattooTextureResourceRoot);
    fullPath.append(normalizedPath);
    auto bytes = archiveReader(fullPath);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    return ResolvedTexture{
        .normalizedPath = std::move(normalizedPath),
        .bytes = std::move(*bytes),
        .source = TextureSource::archive,
    };
}

}  // namespace

TextureResolver::TextureResolver(std::filesystem::path looseRoot)
    : m_looseRoot(std::move(looseRoot)),
      m_textureRoot(m_looseRoot.parent_path().parent_path().parent_path()),
      m_looseRootPrefix(m_looseRoot.wstring()),
      m_canonicalLooseRoot(resolveDirectoryFinalPath(m_looseRoot)),
      m_textureRootPrefix(m_textureRoot.wstring()),
      m_canonicalTextureRoot(resolveDirectoryFinalPath(m_textureRoot)) {
    ensureTrailingBackslash(m_looseRootPrefix);
    ensureTrailingBackslash(m_textureRootPrefix);
}

std::optional<TextureResource> TextureResolver::matchingExternal(
    std::string_view property, std::string_view material) {
    const auto first = resource(TextureResourceKind::external, property);
    const auto second = resource(TextureResourceKind::external, material);
    if (!first || !second || *first != *second) return std::nullopt;
    return *first;
}

std::expected<TextureResource, TextureResolveError> TextureResolver::resource(
    TextureResourceKind kind, std::string_view path) {
    if (kind != TextureResourceKind::catalog && kind != TextureResourceKind::external) {
        return std::unexpected(TextureResolveError::invalidPath);
    }
    auto normalized = kind == TextureResourceKind::external
        ? normalizeExternal(path)
        : normalize(path);
    if (!normalized) {
        return std::unexpected(normalized.error());
    }
    if (kind == TextureResourceKind::catalog) {
        std::string full;
        full.reserve(kTattooTextureResourceRoot.size() + normalized->size());
        full.append(kTattooTextureResourceRoot);
        for (const char ch : *normalized) {
            full.push_back(foldAsciiLower(ch));
        }
        return TextureResource{kind, std::move(full)};
    }
    for (char& ch : *normalized) {
        ch = foldAsciiLower(ch);
    }
    return TextureResource{kind, std::move(*normalized)};
}

std::expected<std::string, TextureResolveError> TextureResolver::normalize(
    const std::string_view texturePath) {
    if (texturePath.empty()) {
        return std::unexpected(TextureResolveError::invalidPath);
    }
    const char firstChar = texturePath.front();
    if (firstChar == '/' || firstChar == '\\') {
        return std::unexpected(TextureResolveError::invalidPath);
    }

    std::string normalized;
    normalized.reserve(texturePath.size());

    const char* const data = texturePath.data();
    const std::size_t len = texturePath.size();
    std::size_t segStart = 0;

    for (std::size_t i = 0; i <= len; ++i) {
        const bool atEnd = (i == len);
        const char ch = atEnd ? '\\' : data[i];
        if (!atEnd) {
            const auto byte = static_cast<unsigned char>(ch);
            if (byte < 0x20 || byte == 0x7F || ch == ':') {
                return std::unexpected(TextureResolveError::invalidPath);
            }
        }
        if (atEnd || ch == '/' || ch == '\\') {
            const std::size_t segLen = i - segStart;
            if (segLen > 0) {
                if (segLen == 1 && data[segStart] == '.') {
                    // Skip current-dir segment.
                } else if (segLen == 2 && data[segStart] == '.' && data[segStart + 1] == '.') {
                    return std::unexpected(TextureResolveError::invalidPath);
                } else {
                    if (!normalized.empty()) {
                        normalized.push_back('\\');
                    }
                    normalized.append(data + segStart, segLen);
                }
            }
            segStart = i + 1;
        }
    }

    if (normalized.empty()) {
        return std::unexpected(TextureResolveError::invalidPath);
    }
    return normalized;
}

std::expected<std::string, TextureResolveError> TextureResolver::normalizeExternal(
    const std::string_view texturePath) {
    auto normalized = normalize(texturePath);
    if (!normalized) {
        return std::unexpected(normalized.error());
    }

    constexpr std::string_view kTexturesPrefix = "textures\\";
    constexpr std::string_view kActorsPrefix = "actors\\";
    constexpr std::string_view kDdsSuffix = ".dds";

    // SKEE may return Actor overlay paths relative to Data/Textures.
    if (startsWithAsciiCaseInsensitive(*normalized, kActorsPrefix)) {
        if (normalized->size() <= 4 || !endsWithAsciiCaseInsensitive(*normalized, kDdsSuffix)) {
            return std::unexpected(TextureResolveError::invalidPath);
        }
        std::string withPrefix;
        withPrefix.reserve(kTexturesPrefix.size() + normalized->size());
        withPrefix.append(kTexturesPrefix);
        withPrefix.append(*normalized);
        return withPrefix;
    }

    if (!startsWithAsciiCaseInsensitive(*normalized, kTexturesPrefix) ||
        normalized->size() <= kTexturesPrefix.size() + kDdsSuffix.size() ||
        !endsWithAsciiCaseInsensitive(*normalized, kDdsSuffix)) {
        return std::unexpected(TextureResolveError::invalidPath);
    }

    std::memcpy(normalized->data(), kTexturesPrefix.data(), kTexturesPrefix.size());
    return normalized;
}

TextureResolveResult TextureResolver::resolveLooseNormalized(std::string normalized) const {
    auto bytes = readContainedLooseFile(
        m_looseRoot, m_looseRootPrefix, m_canonicalLooseRoot, normalized);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    return ResolvedTexture{
        .normalizedPath = std::move(normalized),
        .bytes = std::move(*bytes),
        .source = TextureSource::loose,
    };
}

TextureResolveResult TextureResolver::resolve(
    std::string_view texturePath,
    const TextureArchiveReader& archiveReader) const {
    auto normalized = normalize(texturePath);
    if (!normalized) {
        return std::unexpected(normalized.error());
    }

    auto bytes = readContainedLooseFile(
        m_looseRoot, m_looseRootPrefix, m_canonicalLooseRoot, *normalized);
    if (bytes) {
        return ResolvedTexture{
            .normalizedPath = std::move(*normalized),
            .bytes = std::move(*bytes),
            .source = TextureSource::loose,
        };
    }

    return resolveArchiveBytes(std::move(*normalized), archiveReader);
}

TextureResolveResult TextureResolver::resolve(
    const TextureResource& resource,
    const TextureArchiveReader& reader) const {
    if (resource.kind() == TextureResourceKind::external) {
        return resolveExternal(resource.path(), reader);
    }
    return resolve(
        std::string_view(resource.path()).substr(kTattooTextureResourceRoot.size()),
        reader);
}

TextureResolveResult TextureResolver::resolveExternal(
    std::string_view texturePath,
    const TextureArchiveReader& archiveReader) const {
    auto normalized = normalizeExternal(texturePath);
    if (!normalized) {
        return std::unexpected(normalized.error());
    }
    constexpr std::size_t kTexturesPrefixLen = 9;  // "textures\\"
    const std::string_view relative = std::string_view(*normalized).substr(kTexturesPrefixLen);
    auto bytes = readContainedLooseFile(
        m_textureRoot, m_textureRootPrefix, m_canonicalTextureRoot, relative);
    if (bytes) {
        return ResolvedTexture{
            .normalizedPath = std::move(*normalized),
            .bytes = std::move(*bytes),
            .source = TextureSource::loose,
        };
    }
    if (!archiveReader) {
        return std::unexpected(TextureResolveError::readFailed);
    }
    auto archiveBytes = archiveReader(*normalized);
    if (!archiveBytes) {
        return std::unexpected(archiveBytes.error());
    }
    return ResolvedTexture{
        .normalizedPath = std::move(*normalized),
        .bytes = std::move(*archiveBytes),
        .source = TextureSource::archive,
    };
}

TextureResolveResult TextureResolver::resolveLoose(std::string_view texturePath) const {
    auto normalized = normalize(texturePath);
    if (!normalized) {
        return std::unexpected(normalized.error());
    }
    return resolveLooseNormalized(std::move(*normalized));
}

TextureResolveResult TextureResolver::resolveArchive(
    std::string_view texturePath,
    const TextureArchiveReader& archiveReader) const {
    auto normalized = normalize(texturePath);
    if (!normalized) {
        return std::unexpected(normalized.error());
    }
    return resolveArchiveBytes(std::move(*normalized), archiveReader);
}

}  // namespace stui::textures
