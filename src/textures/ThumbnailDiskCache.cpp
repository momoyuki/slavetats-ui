#include "textures/ThumbnailDiskCache.h"

#include "textures/TextureResolver.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace stui::textures {
namespace {

constexpr std::uint64_t kHashBasis = 14695981039346656037ULL;
constexpr std::uint64_t kHashPrime = 1099511628211ULL;
constexpr std::uintmax_t kMaxEntryBytes = 2 * 1024 * 1024;
// Avoid NTFS metadata write amplification on rapid repeated thumbnail reads.
constexpr std::uint64_t kMtimeTouchThreshold100ns = 60ULL * 10000000ULL;

constexpr char foldAsciiLower(const char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
}

std::uint64_t appendHash(std::uint64_t hash, std::string_view text) noexcept {
    for (const unsigned char character : text) {
        hash = (hash ^ character) * kHashPrime;
    }
    return hash;
}

std::uint64_t appendHashLower(std::uint64_t hash, std::string_view text) noexcept {
    for (const char ch : text) {
        hash = (hash ^ static_cast<unsigned char>(foldAsciiLower(ch))) * kHashPrime;
    }
    return hash;
}

std::uint64_t appendHashUInt64(std::uint64_t hash, std::uint64_t value) noexcept {
    char buf[24];
    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), value);
    return appendHash(hash, std::string_view(buf, static_cast<std::size_t>(ptr - buf)));
}

std::uint64_t fileTimeToU64(const FILETIME& ft) noexcept {
    return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

void ensureTrailingBackslash(std::wstring& path) {
    if (!path.empty() && path.back() != L'\\' && path.back() != L'/') {
        path.push_back(L'\\');
    }
}

std::wstring_view stripExtendedPrefix(std::wstring_view path) noexcept {
    if (path.starts_with(L"\\\\?\\UNC\\")) return path.substr(8);
    if (path.starts_with(L"\\\\?\\")) return path.substr(4);
    return path;
}

std::wstring queryFinalPathByHandle(HANDLE handle) {
    wchar_t stackBuf[MAX_PATH * 2];
    DWORD len = GetFinalPathNameByHandleW(
        handle, stackBuf, static_cast<DWORD>(std::size(stackBuf)),
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (len == 0) return {};
    if (len < std::size(stackBuf)) {
        return std::wstring(stripExtendedPrefix(std::wstring_view(stackBuf, len)));
    }
    std::wstring heapBuf(len, L'\0');
    len = GetFinalPathNameByHandleW(
        handle, heapBuf.data(), len,
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (len == 0 || len > heapBuf.size()) return {};
    heapBuf.resize(len);
    return std::wstring(stripExtendedPrefix(heapBuf));
}

std::wstring resolveDirectoryFinalPath(const std::filesystem::path& directory) {
    if (directory.empty()) return {};
    HANDLE handle = CreateFileW(
        directory.c_str(),
        0,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) return {};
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
    return CompareStringOrdinal(
        finalPath.data(),
        static_cast<int>(canonicalRootWithSlash.size()),
        canonicalRootWithSlash.data(),
        static_cast<int>(canonicalRootWithSlash.size()),
        TRUE) == CSTR_EQUAL;
}

std::wstring buildWideJoin(const std::wstring_view prefixWithSlash, const std::string_view relUtf8) {
    std::wstring result;
    result.reserve(prefixWithSlash.size() + relUtf8.size());
    result.append(prefixWithSlash);
    bool asciiOnly = true;
    for (const char ch : relUtf8) {
        if (static_cast<unsigned char>(ch) >= 0x80) {
            asciiOnly = false;
            break;
        }
    }
    if (asciiOnly) {
        for (const char ch : relUtf8) {
            result.push_back(static_cast<wchar_t>(static_cast<unsigned char>(ch)));
        }
        return result;
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, relUtf8.data(), static_cast<int>(relUtf8.size()), nullptr, 0);
    if (needed > 0) {
        const std::size_t baseLen = result.size();
        result.resize(baseLen + static_cast<std::size_t>(needed));
        MultiByteToWideChar(
            CP_UTF8, 0, relUtf8.data(), static_cast<int>(relUtf8.size()),
            result.data() + baseLen, needed);
    }
    return result;
}

std::optional<std::uint64_t> queryRegularFileStamp(const wchar_t* fullPath) noexcept {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(fullPath, GetFileExInfoStandard, &data)) {
        return std::nullopt;
    }
    if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return std::nullopt;
    }
    const std::uint64_t size =
        (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    return size ^ fileTimeToU64(data.ftLastWriteTime);
}

std::optional<std::uint64_t> queryContainedRegularFileStamp(
    const wchar_t* fullPath,
    const std::filesystem::path& rootPath,
    const std::wstring_view cachedCanonicalRoot) {
    HANDLE handle = CreateFileW(
        fullPath,
        0,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return std::nullopt;
    }
    struct Closer {
        HANDLE h;
        ~Closer() { CloseHandle(h); }
    } closer{handle};

    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return std::nullopt;
    }

    std::wstring lazyRoot;
    std::wstring_view canonicalRoot = cachedCanonicalRoot;
    if (canonicalRoot.empty()) {
        lazyRoot = resolveDirectoryFinalPath(rootPath);
        canonicalRoot = lazyRoot;
    }
    const std::wstring finalPath = queryFinalPathByHandle(handle);
    if (finalPath.empty() || !isContainedInCanonicalRoot(finalPath, canonicalRoot)) {
        return std::nullopt;
    }
    const std::uint64_t size =
        (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    return size ^ fileTimeToU64(info.ftLastWriteTime);
}

std::uint64_t archiveStamp(const std::filesystem::path& looseRoot) {
    const auto leaf = looseRoot.filename().string();
    if (leaf.size() != 9) return 0;
    constexpr std::string_view kExpected = "slavetats";
    for (std::size_t i = 0; i < 9; ++i) {
        if (foldAsciiLower(leaf[i]) != kExpected[i]) return 0;
    }
    const auto dataRoot = looseRoot.parent_path().parent_path().parent_path().parent_path();
    std::error_code error;
    std::uint64_t stamp = kHashBasis;
    for (std::filesystem::directory_iterator it(dataRoot, error), end;
         !error && it != end; it.increment(error)) {
        if (!it->is_regular_file(error) || error) continue;
        const auto ext = it->path().extension().string();
        if (ext.size() != 4 || ext[0] != '.' ||
            foldAsciiLower(ext[1]) != 'b' ||
            foldAsciiLower(ext[2]) != 's' ||
            foldAsciiLower(ext[3]) != 'a') {
            continue;
        }
        const auto fStamp = queryRegularFileStamp(it->path().c_str()).value_or(0);
        stamp ^= appendHash(kHashBasis, it->path().filename().string()) ^ fStamp;
    }
    return stamp;
}

std::uintmax_t cachedBytes(const std::filesystem::path& directory) {
    std::error_code error;
    std::uintmax_t total = 0;
    for (std::filesystem::directory_iterator it(directory, error), end;
         !error && it != end; it.increment(error)) {
        if (!it->is_regular_file(error) || error || it->path().extension() != ".dds") continue;
        total += it->file_size(error);
    }
    return error ? 0 : total;
}

}  // namespace

ThumbnailDiskCache::ThumbnailDiskCache(
    std::filesystem::path directory,
    std::filesystem::path looseRoot,
    std::uintmax_t maxBytes)
    : m_directory(std::move(directory)),
      m_directoryPrefix(m_directory.wstring()),
      m_looseRoot(std::move(looseRoot)),
      m_looseRootPrefix(m_looseRoot.wstring()),
      m_dataRoot(m_looseRoot.parent_path().parent_path().parent_path().parent_path()),
      m_dataRootPrefix(m_dataRoot.wstring()),
      m_texturesRoot(m_dataRoot / "textures"),
      m_canonicalTexturesRoot(resolveDirectoryFinalPath(m_texturesRoot)),
      m_archiveStamp(archiveStamp(m_looseRoot)),
      m_maxBytes(maxBytes),
      m_estimatedBytes(cachedBytes(m_directory)) {
    ensureTrailingBackslash(m_directoryPrefix);
    ensureTrailingBackslash(m_looseRootPrefix);
    ensureTrailingBackslash(m_dataRootPrefix);
}

std::filesystem::path ThumbnailDiskCache::entryPathForHash(const std::uint64_t hash) const {
    static constexpr wchar_t kHexDigits[] = L"0123456789abcdef";
    wchar_t filename[20];
    for (int shift = 60, i = 0; shift >= 0; shift -= 4, ++i) {
        filename[i] = kHexDigits[(hash >> shift) & 0xFULL];
    }
    filename[16] = L'.';
    filename[17] = L'd';
    filename[18] = L'd';
    filename[19] = L's';

    std::wstring full;
    full.reserve(m_directoryPrefix.size() + 20);
    full.append(m_directoryPrefix);
    full.append(filename, 20);
    return std::filesystem::path(std::move(full));
}

std::filesystem::path ThumbnailDiskCache::entryPath(std::string_view texturePath) const {
    if (m_directory.empty()) return {};
    const auto normalized = TextureResolver::normalize(texturePath);
    if (!normalized) return {};

    const std::wstring loosePath = buildWideJoin(m_looseRootPrefix, *normalized);
    const auto looseStamp = queryRegularFileStamp(loosePath.c_str());
    const bool loose = looseStamp.has_value();
    const std::uint64_t stamp = loose ? *looseStamp : m_archiveStamp;

    std::uint64_t hash = appendHash(kHashBasis, "thumbnail-v9:");
    hash = appendHashUInt64(hash, m_maxThumbnailSize);
    hash = appendHash(hash, ":");
    hash = appendHashLower(hash, *normalized);
    hash = appendHash(hash, loose ? ":loose:" : ":archive:");
    hash = appendHashUInt64(hash, stamp);
    return entryPathForHash(hash);
}

std::optional<std::vector<std::uint8_t>> ThumbnailDiskCache::load(
    std::string_view texturePath) const {
    return loadPath(entryPath(texturePath));
}

std::optional<std::vector<std::uint8_t>> ThumbnailDiskCache::loadPath(
    const std::filesystem::path& path) const {
    if (path.empty()) return std::nullopt;

    HANDLE handle = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return std::nullopt;
    }
    struct Closer {
        HANDLE h;
        ~Closer() { CloseHandle(h); }
    } closer{handle};

    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return std::nullopt;
    }
    const std::uint64_t size =
        (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    if (size == 0 || size > kMaxEntryBytes) {
        return std::nullopt;
    }

    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    DWORD bytesRead = 0;
    if (!ReadFile(handle, bytes.data(), static_cast<DWORD>(size), &bytesRead, nullptr) ||
        bytesRead != static_cast<DWORD>(size)) {
        return std::nullopt;
    }

    // Lazily refresh mtime for LRU pruning only when the entry is stale enough.
    FILETIME nowFt{};
    GetSystemTimeAsFileTime(&nowFt);
    const std::uint64_t nowTicks = fileTimeToU64(nowFt);
    const std::uint64_t mtimeTicks = fileTimeToU64(info.ftLastWriteTime);
    if (nowTicks > mtimeTicks && (nowTicks - mtimeTicks) >= kMtimeTouchThreshold100ns) {
        HANDLE touchHandle = CreateFileW(
            path.c_str(),
            FILE_WRITE_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (touchHandle != INVALID_HANDLE_VALUE) {
            SetFileTime(touchHandle, nullptr, nullptr, &nowFt);
            CloseHandle(touchHandle);
        }
    }

    return bytes;
}

void ThumbnailDiskCache::store(
    std::string_view texturePath,
    std::span<const std::uint8_t> ddsBytes) {
    storePath(entryPath(texturePath), ddsBytes);
}

void ThumbnailDiskCache::storePath(
    const std::filesystem::path& path,
    std::span<const std::uint8_t> ddsBytes) {
    if (ddsBytes.empty() || ddsBytes.size() > kMaxEntryBytes) return;
    if (path.empty()) return;
    std::error_code error;
    std::filesystem::create_directories(m_directory, error);
    if (error) return;
    auto previousBytes = std::filesystem::file_size(path, error);
    if (error) {
        previousBytes = 0;
        error.clear();
    }
    const auto temporary = path.string() + ".tmp";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) return;
        output.write(reinterpret_cast<const char*>(ddsBytes.data()),
            static_cast<std::streamsize>(ddsBytes.size()));
        output.flush();
        if (!output) {
            std::filesystem::remove(temporary, error);
            return;
        }
    }
    std::filesystem::rename(temporary, path, error);
    if (error) {
        error.clear();
        std::filesystem::remove(path, error);
        error.clear();
        std::filesystem::rename(temporary, path, error);
        if (error) std::filesystem::remove(temporary, error);
    }
    if (!error) {
        m_estimatedBytes -= std::min(m_estimatedBytes, previousBytes);
        m_estimatedBytes += ddsBytes.size();
        if (m_estimatedBytes > m_maxBytes) (void)prune(m_maxBytes);
    }
}

std::optional<std::uint64_t> ThumbnailDiskCache::revision(const TextureResource& resource) const {
    const std::wstring candidate = buildWideJoin(m_dataRootPrefix, resource.path());
    const auto looseStamp = queryContainedRegularFileStamp(
        candidate.c_str(), m_texturesRoot, m_canonicalTexturesRoot);
    const bool loose = looseStamp.has_value();
    const std::uint64_t stamp = loose ? *looseStamp : m_archiveStamp;

    std::uint64_t hash = appendHash(kHashBasis, "thumbnail-v9:");
    hash = appendHashUInt64(hash, m_maxThumbnailSize);
    hash = appendHash(hash, ":");
    hash = appendHash(hash, resource.kind() == TextureResourceKind::external ? "external:" : "catalog:");
    hash = appendHash(hash, resource.path());
    hash = appendHash(hash, loose ? ":loose:" : ":archive:");
    hash = appendHashUInt64(hash, stamp);
    return hash;
}

std::filesystem::path ThumbnailDiskCache::entryPath(const TextureResource& resource) const {
    if (m_directory.empty()) return {};
    const auto stamp = revision(resource);
    if (!stamp) return {};
    return entryPathForHash(*stamp);
}

std::optional<std::vector<std::uint8_t>> ThumbnailDiskCache::load(
    const TextureResource& resource) const {
    return loadPath(entryPath(resource));
}

void ThumbnailDiskCache::store(
    const TextureResource& resource,
    std::span<const std::uint8_t> bytes) {
    storePath(entryPath(resource), bytes);
}

void ThumbnailDiskCache::store(
    const TextureResource&,
    std::span<const std::uint8_t> bytes,
    std::uint64_t revisionValue) {
    if (m_directory.empty()) return;
    storePath(entryPathForHash(revisionValue), bytes);
}

bool ThumbnailDiskCache::setMaxBytes(std::uintmax_t maxBytes) {
    if (maxBytes == 0 || m_directory.empty()) return false;
    if (!prune(maxBytes)) return false;
    m_maxBytes = maxBytes;
    return true;
}

void ThumbnailDiskCache::setMaxThumbnailSize(std::size_t maxThumbnailSize) noexcept {
    if (maxThumbnailSize == 0) return;
    m_maxThumbnailSize = maxThumbnailSize;
}

bool ThumbnailDiskCache::prune(std::uintmax_t maxBytes) {
    std::error_code error;
    if (!std::filesystem::exists(m_directory, error)) {
        if (!error) m_estimatedBytes = 0;
        return !error;
    }
    struct PruneEntry {
        std::filesystem::path path;
        std::filesystem::file_time_type writeTime;
        std::uintmax_t size{};
    };
    std::vector<PruneEntry> files;
    std::uintmax_t total = 0;
    for (std::filesystem::directory_iterator it(m_directory, error), end;
         !error && it != end; it.increment(error)) {
        if (!it->is_regular_file(error) || error || it->path().extension() != ".dds") continue;
        const auto size = it->file_size(error);
        if (error) break;
        const auto writeTime = it->last_write_time(error);
        if (error) break;
        total += size;
        files.push_back(PruneEntry{.path = it->path(), .writeTime = writeTime, .size = size});
    }
    if (error) return false;
    m_estimatedBytes = total;
    if (total <= maxBytes) return true;
    std::ranges::sort(files, {}, &PruneEntry::writeTime);
    const auto target = maxBytes >= 1024 * 1024 ? maxBytes * 3 / 4 : maxBytes;
    for (const auto& entry : files) {
        if (total <= target) break;
        if (std::filesystem::remove(entry.path, error) && !error) {
            total -= std::min(total, entry.size);
        }
        if (error) break;
    }
    m_estimatedBytes = total;
    return !error && total <= maxBytes;
}

bool ThumbnailDiskCache::clear() {
    if (m_directory.empty()) return false;
    std::error_code error;
    if (!std::filesystem::exists(m_directory, error)) {
        if (!error) m_estimatedBytes = 0;
        return !error;
    }
    for (std::filesystem::directory_iterator it(m_directory, error), end;
         !error && it != end; it.increment(error)) {
        if (!it->is_regular_file(error) || error) continue;
        const auto extension = it->path().extension();
        if (extension == ".dds" || extension == ".tmp") {
            std::filesystem::remove(it->path(), error);
        }
    }
    if (!error) m_estimatedBytes = 0;
    return !error;
}

}  // namespace stui::textures
