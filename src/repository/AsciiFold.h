#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace stui::repository::detail {

[[nodiscard]] constexpr char foldAsciiChar(const char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
}

[[nodiscard]] inline std::string foldAscii(const std::string_view value) {
    std::string folded(value.size(), '\0');
    const char* src = value.data();
    char* dst = folded.data();
    for (std::size_t i = 0; i < value.size(); ++i) {
        dst[i] = foldAsciiChar(src[i]);
    }
    return folded;
}

inline void foldAsciiInPlace(std::string& value) noexcept {
    for (char& ch : value) {
        ch = foldAsciiChar(ch);
    }
}

[[nodiscard]] inline bool equalsFoldedAscii(
    const std::string_view left,
    const std::string_view right) noexcept {
    if (left.size() != right.size()) {
        return false;
    }
    const char* a = left.data();
    const char* b = right.data();
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (foldAsciiChar(a[i]) != foldAsciiChar(b[i])) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool lessFoldedAscii(
    const std::string_view left,
    const std::string_view right) noexcept {
    const std::size_t minLen = left.size() < right.size() ? left.size() : right.size();
    const char* a = left.data();
    const char* b = right.data();
    for (std::size_t i = 0; i < minLen; ++i) {
        const unsigned char ca = static_cast<unsigned char>(foldAsciiChar(a[i]));
        const unsigned char cb = static_cast<unsigned char>(foldAsciiChar(b[i]));
        if (ca != cb) {
            return ca < cb;
        }
    }
    return left.size() < right.size();
}

[[nodiscard]] constexpr std::size_t hashCombine(
    const std::size_t seed,
    const std::size_t value) noexcept {
    return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
}

[[nodiscard]] inline std::size_t hashStringView(const std::string_view value) noexcept {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const char ch : value) {
        hash ^= static_cast<std::uint8_t>(ch);
        hash *= 1099511628211ULL;
    }
    return static_cast<std::size_t>(hash);
}

[[nodiscard]] inline std::size_t hashFoldedAscii(const std::string_view value) noexcept {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const char ch : value) {
        hash ^= static_cast<std::uint8_t>(foldAsciiChar(ch));
        hash *= 1099511628211ULL;
    }
    return static_cast<std::size_t>(hash);
}

struct TransparentStringHash {
    using is_transparent = void;

    [[nodiscard]] std::size_t operator()(const std::string_view value) const noexcept {
        return hashStringView(value);
    }
    [[nodiscard]] std::size_t operator()(const std::string& value) const noexcept {
        return hashStringView(value);
    }
};

struct TransparentStringEqual {
    using is_transparent = void;

    [[nodiscard]] bool operator()(
        const std::string_view left,
        const std::string_view right) const noexcept {
        return left == right;
    }
};

struct TransparentFoldedHash {
    using is_transparent = void;

    [[nodiscard]] std::size_t operator()(const std::string_view value) const noexcept {
        return hashFoldedAscii(value);
    }
    [[nodiscard]] std::size_t operator()(const std::string& value) const noexcept {
        return hashFoldedAscii(value);
    }
};

struct TransparentFoldedEqual {
    using is_transparent = void;

    [[nodiscard]] bool operator()(
        const std::string_view left,
        const std::string_view right) const noexcept {
        return equalsFoldedAscii(left, right);
    }
};

}  // namespace stui::repository::detail
