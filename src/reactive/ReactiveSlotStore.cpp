#include "reactive/ReactiveSlotStore.h"

#include "reactive/ReactiveTattooEvaluator.h"

#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

namespace stui::reactive {
namespace {

constexpr bool isValidArea(int area) noexcept {
    return area >= static_cast<int>(core::TattooArea::body) &&
        area <= static_cast<int>(core::TattooArea::feet);
}

constexpr bool isValidKey(const ReactiveSlotKey& key) noexcept {
    return isValidArea(static_cast<int>(key.area)) && key.slot >= 0 && key.slot < 64;
}

constexpr std::size_t flatIndex(const ReactiveSlotKey& key) noexcept {
    return static_cast<std::size_t>(key.area) * ReactiveSlotStore::kSlotsPerArea +
        static_cast<std::size_t>(key.slot);
}

bool isValidBinding(const ReactiveTattooBinding& binding) noexcept {
    return !binding.name.empty() && !binding.texturePath.empty() &&
        binding.domain.size() <= 128 && binding.section.size() <= 256 &&
        binding.name.size() <= 256 && binding.texturePath.size() <= 512;
}

void appendJsonEscapedString(std::string& out, const std::string_view text) {
    out.push_back('"');
    static constexpr char kHex[] = "0123456789abcdef";
    for (const unsigned char ch : text) {
        switch (ch) {
        case '"': out.append("\\\""); break;
        case '\\': out.append("\\\\"); break;
        case '\b': out.append("\\b"); break;
        case '\f': out.append("\\f"); break;
        case '\n': out.append("\\n"); break;
        case '\r': out.append("\\r"); break;
        case '\t': out.append("\\t"); break;
        default:
            if (ch < 0x20) {
                char esc[6] = {'\\', 'u', '0', '0', kHex[(ch >> 4) & 0xF], kHex[ch & 0xF]};
                out.append(esc, 6);
            } else {
                out.push_back(static_cast<char>(ch));
            }
            break;
        }
    }
    out.push_back('"');
}

void appendInt(std::string& out, const std::int32_t value) {
    char buf[16];
    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), value);
    out.append(buf, static_cast<std::size_t>(ptr - buf));
}

void appendFloat(std::string& out, const float value) {
    const float safe = std::isfinite(value) ? value : 0.0F;
    char buf[32];
    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), safe);
    out.append(buf, static_cast<std::size_t>(ptr - buf));
}

void appendBool(std::string& out, const bool value) {
    out.append(value ? "true" : "false");
}

// Fast zero-DOM JSON parser tailored for ReactiveSlotStore co-save payloads.
// Zero key string allocations and uses std::from_chars for ints and floats.
class FastJsonReader {
public:
    explicit FastJsonReader(std::string_view input) noexcept
        : m_data(input.data()), m_end(input.data() + input.size()), m_cur(input.data()) {}

    void skipWs() noexcept {
        while (m_cur < m_end) {
            const char c = *m_cur;
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++m_cur;
            } else {
                break;
            }
        }
    }

    [[nodiscard]] bool eof() noexcept {
        skipWs();
        return m_cur >= m_end;
    }

    [[nodiscard]] char peek() noexcept {
        skipWs();
        return m_cur < m_end ? *m_cur : '\0';
    }

    [[nodiscard]] bool consume(const char expected) noexcept {
        skipWs();
        if (m_cur < m_end && *m_cur == expected) {
            ++m_cur;
            return true;
        }
        return false;
    }

    // Parses a JSON string key without allocation when unescaped; falls back to scratch buffer.
    [[nodiscard]] bool readKeyView(std::string_view& outView, std::string& scratch) {
        skipWs();
        if (m_cur >= m_end || *m_cur != '"') return false;
        ++m_cur;
        const char* start = m_cur;
        while (m_cur < m_end) {
            const unsigned char c = static_cast<unsigned char>(*m_cur);
            if (c == '"') {
                outView = std::string_view(start, static_cast<std::size_t>(m_cur - start));
                ++m_cur;
                return true;
            }
            if (c == '\\') {
                m_cur = start - 1;
                if (!readString(scratch)) return false;
                outView = scratch;
                return true;
            }
            if (c < 0x20) return false;
            ++m_cur;
        }
        return false;
    }

    [[nodiscard]] bool readString(std::string& out) {
        skipWs();
        if (m_cur >= m_end || *m_cur != '"') return false;
        ++m_cur;
        out.clear();
        const char* chunkStart = m_cur;
        while (m_cur < m_end) {
            const unsigned char c = static_cast<unsigned char>(*m_cur);
            if (c == '"') {
                out.append(chunkStart, static_cast<std::size_t>(m_cur - chunkStart));
                ++m_cur;
                return true;
            }
            if (c < 0x20) return false;
            if (c == '\\') {
                out.append(chunkStart, static_cast<std::size_t>(m_cur - chunkStart));
                ++m_cur;
                if (m_cur >= m_end) return false;
                switch (*m_cur++) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (m_end - m_cur < 4) return false;
                    std::uint32_t cp = 0;
                    for (int i = 0; i < 4; ++i) {
                        const char h = *m_cur++;
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= static_cast<std::uint32_t>(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= static_cast<std::uint32_t>(10 + h - 'a');
                        else if (h >= 'A' && h <= 'F') cp |= static_cast<std::uint32_t>(10 + h - 'A');
                        else return false;
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default: return false;
                }
                chunkStart = m_cur;
                continue;
            }
            ++m_cur;
        }
        return false;
    }

    [[nodiscard]] bool readBool(bool& out) noexcept {
        skipWs();
        if (m_end - m_cur >= 4 && m_cur[0] == 't' && m_cur[1] == 'r' &&
            m_cur[2] == 'u' && m_cur[3] == 'e') {
            m_cur += 4;
            out = true;
            return true;
        }
        if (m_end - m_cur >= 5 && m_cur[0] == 'f' && m_cur[1] == 'a' &&
            m_cur[2] == 'l' && m_cur[3] == 's' && m_cur[4] == 'e') {
            m_cur += 5;
            out = false;
            return true;
        }
        return false;
    }

    // Reads a JSON integer strictly (no fractional or exponent part).
    [[nodiscard]] bool readStrictInt(std::int32_t& out) noexcept {
        skipWs();
        const char* start = m_cur;
        std::int64_t val = 0;
        auto [ptr, ec] = std::from_chars(start, m_end, val);
        if (ec != std::errc{} || ptr == start) return false;
        if (ptr < m_end && (*ptr == '.' || *ptr == 'e' || *ptr == 'E')) return false;
        m_cur = ptr;
        out = static_cast<std::int32_t>(val);
        return true;
    }

    [[nodiscard]] bool readFloat(float& out) noexcept {
        skipWs();
        const char* start = m_cur;
        double val = 0.0;
        auto [ptr, ec] = std::from_chars(start, m_end, val);
        if (ec != std::errc{} || ptr == start) return false;
        m_cur = ptr;
        out = static_cast<float>(val);
        return true;
    }

    [[nodiscard]] bool skipValue(int depth = 0) {
        if (depth > 32) return false;
        skipWs();
        if (m_cur >= m_end) return false;
        const char c = *m_cur;
        if (c == '"') {
            std::string tmp;
            return readString(tmp);
        }
        if (c == '{') {
            ++m_cur;
            if (consume('}')) return true;
            std::string keyScratch;
            while (true) {
                std::string_view keyView;
                if (!readKeyView(keyView, keyScratch) || !consume(':') || !skipValue(depth + 1)) {
                    return false;
                }
                if (consume('}')) return true;
                if (!consume(',')) return false;
            }
        }
        if (c == '[') {
            ++m_cur;
            if (consume(']')) return true;
            while (true) {
                if (!skipValue(depth + 1)) return false;
                if (consume(']')) return true;
                if (!consume(',')) return false;
            }
        }
        if (c == 't' || c == 'f') {
            bool b{};
            return readBool(b);
        }
        if (c == 'n') {
            if (m_end - m_cur >= 4 && m_cur[0] == 'n' && m_cur[1] == 'u' &&
                m_cur[2] == 'l' && m_cur[3] == 'l') {
                m_cur += 4;
                return true;
            }
            return false;
        }
        float f{};
        return readFloat(f);
    }

private:
    static void appendUtf8(std::string& out, std::uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    const char* m_data;
    const char* m_end;
    const char* m_cur;
};

}  // namespace

std::optional<ReactiveSlotRule> ReactiveSlotStore::find(ReactiveSlotKey key) const {
    if (!isValidKey(key)) {
        return std::nullopt;
    }
    const std::size_t aIdx = static_cast<std::size_t>(key.area);
    const std::uint64_t bit = 1ULL << static_cast<unsigned>(key.slot);
    std::scoped_lock lock(m_mutex);
    if ((m_occupiedMask[aIdx] & bit) == 0) {
        return std::nullopt;
    }
    return m_slots[flatIndex(key)];
}

std::vector<ReactiveSlotRule> ReactiveSlotStore::enabledRules() const {
    if (m_enabledCount.load(std::memory_order_acquire) == 0) {
        return {};
    }
    std::scoped_lock lock(m_mutex);
    std::vector<ReactiveSlotRule> result;
    result.reserve(m_enabledCount.load(std::memory_order_relaxed));
    for (std::size_t area = 0; area < kAreaCount; ++area) {
        std::uint64_t mask = m_occupiedMask[area];
        while (mask != 0) {
            const unsigned bit = static_cast<unsigned>(std::countr_zero(mask));
            mask &= (mask - 1);
            const auto& slot = m_slots[area * kSlotsPerArea + bit];
            if (slot && slot->profile.enabled) {
                result.push_back(*slot);
            }
        }
    }
    return result;
}

std::size_t ReactiveSlotStore::enabledCount() const noexcept {
    return m_enabledCount.load(std::memory_order_acquire);
}

std::size_t ReactiveSlotStore::size() const noexcept {
    return m_size.load(std::memory_order_acquire);
}

bool ReactiveSlotStore::upsert(ReactiveSlotRule rule) {
    if (!isValidKey(rule.key) || !isValidBinding(rule.binding)) {
        return false;
    }
    if (rule.binding.domain.empty()) {
        rule.binding.domain = "default";
    }
    rule.profile = sanitizeReactiveProfile(rule.profile);

    const std::size_t idx = flatIndex(rule.key);
    const std::size_t aIdx = static_cast<std::size_t>(rule.key.area);
    const std::uint64_t bit = 1ULL << static_cast<unsigned>(rule.key.slot);

    std::scoped_lock lock(m_mutex);
    const bool alreadyExists = (m_occupiedMask[aIdx] & bit) != 0;
    const std::size_t currentSize = m_size.load(std::memory_order_relaxed);
    if (!alreadyExists && currentSize >= kMaxReactiveSlotRules) {
        return false;
    }

    std::size_t nextEnabled = m_enabledCount.load(std::memory_order_relaxed);
    if (alreadyExists) {
        if (m_slots[idx] && m_slots[idx]->profile.enabled) {
            --nextEnabled;
        }
    } else {
        m_occupiedMask[aIdx] |= bit;
        m_size.store(currentSize + 1, std::memory_order_release);
    }
    if (rule.profile.enabled) {
        ++nextEnabled;
    }
    m_slots[idx] = std::move(rule);
    m_enabledCount.store(nextEnabled, std::memory_order_release);
    return true;
}

bool ReactiveSlotStore::remove(ReactiveSlotKey key) {
    if (!isValidKey(key)) {
        return false;
    }
    const std::size_t aIdx = static_cast<std::size_t>(key.area);
    const std::uint64_t bit = 1ULL << static_cast<unsigned>(key.slot);
    std::scoped_lock lock(m_mutex);
    if ((m_occupiedMask[aIdx] & bit) == 0) {
        return false;
    }
    const std::size_t idx = flatIndex(key);
    if (m_slots[idx] && m_slots[idx]->profile.enabled) {
        m_enabledCount.store(
            m_enabledCount.load(std::memory_order_relaxed) - 1,
            std::memory_order_release);
    }
    m_slots[idx].reset();
    m_occupiedMask[aIdx] &= ~bit;
    m_size.store(
        m_size.load(std::memory_order_relaxed) - 1,
        std::memory_order_release);
    return true;
}

void ReactiveSlotStore::clear() {
    std::scoped_lock lock(m_mutex);
    for (std::size_t area = 0; area < kAreaCount; ++area) {
        std::uint64_t mask = m_occupiedMask[area];
        while (mask != 0) {
            const unsigned bit = static_cast<unsigned>(std::countr_zero(mask));
            mask &= (mask - 1);
            m_slots[area * kSlotsPerArea + bit].reset();
        }
        m_occupiedMask[area] = 0;
    }
    m_size.store(0, std::memory_order_release);
    m_enabledCount.store(0, std::memory_order_release);
}

std::string ReactiveSlotStore::serialize() const {
    std::scoped_lock lock(m_mutex);
    const std::size_t count = m_size.load(std::memory_order_relaxed);
    std::string out;
    out.reserve(32 + count * 384);
    out.append("{\"version\":1,\"rules\":[");

    bool first = true;
    for (std::size_t area = 0; area < kAreaCount; ++area) {
        std::uint64_t mask = m_occupiedMask[area];
        while (mask != 0) {
            const unsigned bit = static_cast<unsigned>(std::countr_zero(mask));
            mask &= (mask - 1);
            const auto& rule = *m_slots[area * kSlotsPerArea + bit];
            if (!first) {
                out.push_back(',');
            }
            first = false;
            out.append("{\"area\":");
            appendInt(out, static_cast<std::int32_t>(rule.key.area));
            out.append(",\"slot\":");
            appendInt(out, rule.key.slot);
            out.append(",\"domain\":");
            appendJsonEscapedString(out, rule.binding.domain);
            out.append(",\"section\":");
            appendJsonEscapedString(out, rule.binding.section);
            out.append(",\"name\":");
            appendJsonEscapedString(out, rule.binding.name);
            out.append(",\"texture\":");
            appendJsonEscapedString(out, rule.binding.texturePath);
            out.append(",\"enabled\":");
            appendBool(out, rule.profile.enabled);
            out.append(",\"minArousal\":");
            appendFloat(out, rule.profile.minArousal);
            out.append(",\"maxArousal\":");
            appendFloat(out, rule.profile.maxArousal);
            out.append(",\"arousalPerHour\":");
            appendFloat(out, rule.profile.arousalPerHour);
            out.append(",\"affectGlow\":");
            appendBool(out, rule.profile.affectGlow);
            out.append(",\"lowGlowColor\":");
            appendInt(out, rule.profile.lowGlowColor);
            out.append(",\"highGlowColor\":");
            appendInt(out, rule.profile.highGlowColor);
            out.append(",\"lowEmissiveMult\":");
            appendFloat(out, rule.profile.lowEmissiveMult);
            out.append(",\"highEmissiveMult\":");
            appendFloat(out, rule.profile.highEmissiveMult);
            out.append(",\"affectAlpha\":");
            appendBool(out, rule.profile.affectAlpha);
            out.append(",\"lowAlpha\":");
            appendFloat(out, rule.profile.lowAlpha);
            out.append(",\"highAlpha\":");
            appendFloat(out, rule.profile.highAlpha);
            out.append(",\"affectColor\":");
            appendBool(out, rule.profile.affectColor);
            out.append(",\"lowColor\":");
            appendInt(out, rule.profile.lowColor);
            out.append(",\"highColor\":");
            appendInt(out, rule.profile.highColor);
            out.push_back('}');
        }
    }
    out.append("]}");
    return out;
}

bool ReactiveSlotStore::deserialize(std::string_view payload) {
    if (payload.empty() || payload.size() > kMaxSerializedBytes) {
        return false;
    }

    FastJsonReader reader(payload);
    if (!reader.consume('{')) {
        return false;
    }

    std::array<std::optional<ReactiveSlotRule>, kTotalSlots> parsedSlots;
    std::array<std::uint64_t, kAreaCount> parsedMask{};
    std::size_t parsedCount = 0;
    std::size_t parsedEnabled = 0;
    bool hasVersion = false;
    bool versionValid = false;
    bool hasRules = false;
    std::string keyScratch;

    if (!reader.consume('}')) {
        while (true) {
            std::string_view rootKey;
            if (!reader.readKeyView(rootKey, keyScratch) || !reader.consume(':')) {
                return false;
            }
            if (rootKey == "version") {
                std::int32_t ver = 0;
                if (reader.readStrictInt(ver)) {
                    hasVersion = true;
                    versionValid = (ver == 1);
                } else if (!reader.skipValue()) {
                    return false;
                }
            } else if (rootKey == "rules") {
                if (reader.peek() != '[') {
                    if (!reader.skipValue()) return false;
                } else {
                    (void)reader.consume('[');
                    hasRules = true;
                    if (!reader.consume(']')) {
                        while (true) {
                            if (reader.peek() != '{') {
                                if (!reader.skipValue()) return false;
                            } else {
                                (void)reader.consume('{');
                                bool hasArea = false;
                                bool hasSlot = false;
                                bool hasName = false;
                                bool hasTexture = false;
                                std::int32_t areaInt = -1;
                                std::int32_t slotInt = -1;
                                ReactiveTattooBinding binding{};
                                ReactiveTattooProfile profile{};

                                if (!reader.consume('}')) {
                                    while (true) {
                                        std::string_view k;
                                        if (!reader.readKeyView(k, keyScratch) || !reader.consume(':')) {
                                            return false;
                                        }
                                        const char ch = reader.peek();
                                        bool handled = false;
                                        switch (k.size()) {
                                        case 4:
                                            if (k == "area" && (ch == '-' || (ch >= '0' && ch <= '9'))) {
                                                hasArea = reader.readStrictInt(areaInt);
                                                handled = hasArea;
                                            } else if (k == "slot" && (ch == '-' || (ch >= '0' && ch <= '9'))) {
                                                hasSlot = reader.readStrictInt(slotInt);
                                                handled = hasSlot;
                                            } else if (k == "name" && ch == '"') {
                                                hasName = reader.readString(binding.name);
                                                handled = hasName;
                                            }
                                            break;
                                        case 6:
                                            if (k == "domain" && ch == '"') {
                                                handled = reader.readString(binding.domain);
                                            }
                                            break;
                                        case 7:
                                            if (k == "section" && ch == '"') {
                                                handled = reader.readString(binding.section);
                                            } else if (k == "texture" && ch == '"') {
                                                hasTexture = reader.readString(binding.texturePath);
                                                handled = hasTexture;
                                            } else if (k == "enabled" && (ch == 't' || ch == 'f')) {
                                                handled = reader.readBool(profile.enabled);
                                            }
                                            break;
                                        case 8:
                                            if (k == "lowAlpha") {
                                                handled = reader.readFloat(profile.lowAlpha);
                                            } else if (k == "lowColor") {
                                                handled = reader.readStrictInt(profile.lowColor);
                                            }
                                            break;
                                        case 9:
                                            if (k == "highAlpha") {
                                                handled = reader.readFloat(profile.highAlpha);
                                            } else if (k == "highColor") {
                                                handled = reader.readStrictInt(profile.highColor);
                                            }
                                            break;
                                        case 10:
                                            if (k == "minArousal") {
                                                handled = reader.readFloat(profile.minArousal);
                                            } else if (k == "maxArousal") {
                                                handled = reader.readFloat(profile.maxArousal);
                                            } else if (k == "affectGlow" && (ch == 't' || ch == 'f')) {
                                                handled = reader.readBool(profile.affectGlow);
                                            }
                                            break;
                                        case 11:
                                            if (k == "affectAlpha" && (ch == 't' || ch == 'f')) {
                                                handled = reader.readBool(profile.affectAlpha);
                                            } else if (k == "affectColor" && (ch == 't' || ch == 'f')) {
                                                handled = reader.readBool(profile.affectColor);
                                            }
                                            break;
                                        case 12:
                                            if (k == "lowGlowColor") {
                                                handled = reader.readStrictInt(profile.lowGlowColor);
                                            }
                                            break;
                                        case 13:
                                            if (k == "highGlowColor") {
                                                handled = reader.readStrictInt(profile.highGlowColor);
                                            }
                                            break;
                                        case 14:
                                            if (k == "arousalPerHour") {
                                                handled = reader.readFloat(profile.arousalPerHour);
                                            }
                                            break;
                                        case 15:
                                            if (k == "lowEmissiveMult") {
                                                handled = reader.readFloat(profile.lowEmissiveMult);
                                            }
                                            break;
                                        case 16:
                                            if (k == "highEmissiveMult") {
                                                handled = reader.readFloat(profile.highEmissiveMult);
                                            }
                                            break;
                                        default:
                                            break;
                                        }
                                        if (!handled && !reader.skipValue()) {
                                            return false;
                                        }
                                        if (reader.consume('}')) break;
                                        if (!reader.consume(',')) return false;
                                    }
                                }

                                if (parsedCount < kMaxReactiveSlotRules &&
                                    hasArea && hasSlot && hasName && hasTexture &&
                                    isValidArea(areaInt)) {
                                    ReactiveSlotKey key{
                                        .area = static_cast<core::TattooArea>(areaInt),
                                        .slot = slotInt,
                                    };
                                    if (binding.domain.empty()) binding.domain = "default";
                                    if (isValidKey(key) && isValidBinding(binding)) {
                                        ReactiveSlotRule rule{
                                            .key = key,
                                            .binding = std::move(binding),
                                            .profile = sanitizeReactiveProfile(profile),
                                        };
                                        const std::size_t idx = flatIndex(key);
                                        const std::size_t aIdx = static_cast<std::size_t>(key.area);
                                        const std::uint64_t bit = 1ULL << static_cast<unsigned>(key.slot);
                                        if ((parsedMask[aIdx] & bit) != 0) {
                                            if (parsedSlots[idx]->profile.enabled) --parsedEnabled;
                                        } else {
                                            parsedMask[aIdx] |= bit;
                                            ++parsedCount;
                                        }
                                        if (rule.profile.enabled) ++parsedEnabled;
                                        parsedSlots[idx] = std::move(rule);
                                    }
                                }
                            }
                            if (reader.consume(']')) break;
                            if (!reader.consume(',')) return false;
                        }
                    }
                }
            } else {
                if (!reader.skipValue()) return false;
            }
            if (reader.consume('}')) break;
            if (!reader.consume(',')) return false;
        }
    }

    if (!reader.eof() || !hasVersion || !versionValid || !hasRules) {
        return false;
    }

    std::scoped_lock lock(m_mutex);
    m_slots = std::move(parsedSlots);
    m_occupiedMask = parsedMask;
    m_size.store(parsedCount, std::memory_order_release);
    m_enabledCount.store(parsedEnabled, std::memory_order_release);
    return true;
}

}  // namespace stui::reactive
