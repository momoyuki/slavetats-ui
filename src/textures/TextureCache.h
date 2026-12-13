#pragma once

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace stui::textures {

using TextureCacheClock = std::chrono::steady_clock;
using TextureCacheTimePoint = TextureCacheClock::time_point;
using TextureCacheDuration = TextureCacheClock::duration;

struct TextureCacheStats {
    std::size_t entries{};
    std::size_t capacity{};
    std::size_t bytes{};
    std::size_t maxBytes{};
    std::size_t peakBytes{};
    std::uint64_t hits{};
    std::uint64_t misses{};
    std::uint64_t evictions{};
    std::uint64_t expiredPrunes{};
    std::uint64_t clears{};
};

template <class Resource>
class TextureCache {
public:
    explicit TextureCache(
        std::size_t capacity,
        TextureCacheDuration idleTtl = TextureCacheDuration::max(),
        std::size_t maxBytes = SIZE_MAX,
        std::function<std::size_t(const Resource&)> resourceBytes = {})
        : m_capacity(capacity),
          m_idleTtl(idleTtl),
          m_maxBytes(maxBytes),
          m_resourceBytes(std::move(resourceBytes)) {
        const std::size_t initialBuckets = capacity > 0
            ? std::bit_ceil(std::min<std::size_t>(std::max<std::size_t>(capacity * 2, 16), 65536))
            : 16;
        m_table.assign(initialBuckets, Slot{});
    }

    ~TextureCache() {
        destroyAllNodes();
    }

    TextureCache(const TextureCache&) = delete;
    TextureCache& operator=(const TextureCache&) = delete;

    TextureCache(TextureCache&& other) noexcept
        : m_capacity(other.m_capacity),
          m_idleTtl(other.m_idleTtl),
          m_maxBytes(other.m_maxBytes),
          m_resourceBytes(std::move(other.m_resourceBytes)),
          m_bytes(other.m_bytes),
          m_peakBytes(other.m_peakBytes),
          m_hits(other.m_hits),
          m_misses(other.m_misses),
          m_evictions(other.m_evictions),
          m_expiredPrunes(other.m_expiredPrunes),
          m_clears(other.m_clears),
          m_size(other.m_size),
          m_tombstones(other.m_tombstones),
          m_head(other.m_head),
          m_tail(other.m_tail),
          m_lastTimestamp(other.m_lastTimestamp),
          m_hasTimestamp(other.m_hasTimestamp),
          m_monotonicOrder(other.m_monotonicOrder),
          m_table(std::move(other.m_table)) {
        other.m_head = nullptr;
        other.m_tail = nullptr;
        other.m_size = 0;
        other.m_bytes = 0;
        other.m_tombstones = 0;
    }

    TextureCache& operator=(TextureCache&& other) noexcept {
        if (this != &other) {
            destroyAllNodes();
            m_capacity = other.m_capacity;
            m_idleTtl = other.m_idleTtl;
            m_maxBytes = other.m_maxBytes;
            m_resourceBytes = std::move(other.m_resourceBytes);
            m_bytes = other.m_bytes;
            m_peakBytes = other.m_peakBytes;
            m_hits = other.m_hits;
            m_misses = other.m_misses;
            m_evictions = other.m_evictions;
            m_expiredPrunes = other.m_expiredPrunes;
            m_clears = other.m_clears;
            m_size = other.m_size;
            m_tombstones = other.m_tombstones;
            m_head = other.m_head;
            m_tail = other.m_tail;
            m_lastTimestamp = other.m_lastTimestamp;
            m_hasTimestamp = other.m_hasTimestamp;
            m_monotonicOrder = other.m_monotonicOrder;
            m_table = std::move(other.m_table);
            other.m_head = nullptr;
            other.m_tail = nullptr;
            other.m_size = 0;
            other.m_bytes = 0;
            other.m_tombstones = 0;
        }
        return *this;
    }

    [[nodiscard]] std::shared_ptr<Resource> get(
        std::string_view path,
        TextureCacheTimePoint now = TextureCacheClock::now()) {
        if (m_size == 0) {
            ++m_misses;
            return nullptr;
        }
        const std::uint64_t hash = hashKey(path);
        const std::size_t slotIdx = findSlot(path, hash);
        if (slotIdx == kNotFound) {
            ++m_misses;
            return nullptr;
        }

        Node* node = m_table[slotIdx].node;
        ++m_hits;
        recordTimestamp(now);
        node->lastAccess = now;
        moveToFront(node);
        return node->resource;
    }

    template <class Loader>
    std::shared_ptr<Resource> getOrLoad(
        std::string_view path,
        Loader&& loader,
        TextureCacheTimePoint now = TextureCacheClock::now()) {
        if (auto cached = get(path, now)) {
            return cached;
        }

        auto resource = std::invoke(std::forward<Loader>(loader));
        if (!resource) {
            return nullptr;
        }
        const auto bytes = m_resourceBytes ? m_resourceBytes(*resource) : 0;
        if (m_capacity == 0 || bytes > m_maxBytes) {
            return resource;
        }

        recordTimestamp(now);
        const std::uint64_t hash = hashKey(path);

        // Guard against re-entrant insertion by loader() so byte accounting and LRU stay exact.
        if (const std::size_t existingIdx = findSlot(path, hash); existingIdx != kNotFound) {
            Node* node = m_table[existingIdx].node;
            m_bytes -= std::min(m_bytes, node->bytes);
            node->resource = resource;
            node->bytes = bytes;
            node->lastAccess = now;
            m_bytes += bytes;
            moveToFront(node);
        } else {
            maybeGrowTable();
            Node* node = new Node{
                .key = std::string(path),
                .hash = hash,
                .resource = resource,
                .lastAccess = now,
                .bytes = bytes,
            };
            insertTableNode(node);
            pushFront(node);
            ++m_size;
            m_bytes += bytes;
        }

        while (m_size > m_capacity || m_bytes > m_maxBytes) {
            Node* victim = m_tail;
            if (!victim) {
                break;
            }
            evictNode(victim);
            ++m_evictions;
        }
        m_peakBytes = std::max(m_peakBytes, m_bytes);
        return resource;
    }

    void pruneExpired(TextureCacheTimePoint now = TextureCacheClock::now()) {
        if (m_idleTtl == TextureCacheDuration::max() || m_size == 0) {
            return;
        }

        if (m_monotonicOrder) {
            // Tail holds the oldest accessed nodes; stop immediately on first non-expired node.
            while (m_tail && (now - m_tail->lastAccess >= m_idleTtl)) {
                evictNode(m_tail);
                ++m_expiredPrunes;
            }
            return;
        }

        for (Node* cursor = m_tail; cursor != nullptr;) {
            Node* prev = cursor->prev;
            if (now - cursor->lastAccess >= m_idleTtl) {
                evictNode(cursor);
                ++m_expiredPrunes;
            }
            cursor = prev;
        }
    }

    void clear() noexcept {
        destroyAllNodes();
        std::fill(m_table.begin(), m_table.end(), Slot{});
        m_size = 0;
        m_tombstones = 0;
        m_bytes = 0;
        m_hasTimestamp = false;
        m_monotonicOrder = true;
        ++m_clears;
    }

    [[nodiscard]] std::size_t size() const noexcept { return m_size; }
    [[nodiscard]] std::size_t bytes() const noexcept { return m_bytes; }
    [[nodiscard]] TextureCacheStats stats() const noexcept {
        return TextureCacheStats{
            .entries = m_size,
            .capacity = m_capacity,
            .bytes = m_bytes,
            .maxBytes = m_maxBytes,
            .peakBytes = m_peakBytes,
            .hits = m_hits,
            .misses = m_misses,
            .evictions = m_evictions,
            .expiredPrunes = m_expiredPrunes,
            .clears = m_clears,
        };
    }

private:
    static constexpr std::size_t kNotFound = SIZE_MAX;

    struct Node {
        std::string key;
        std::uint64_t hash{};
        std::shared_ptr<Resource> resource;
        TextureCacheTimePoint lastAccess{};
        std::size_t bytes{};
        Node* prev{};
        Node* next{};
    };

    struct Slot {
        std::uint64_t hash{};
        Node* node{};
        bool tombstone{};
    };

    [[nodiscard]] static std::uint64_t hashKey(std::string_view key) noexcept {
        std::uint64_t h = 14695981039346656037ULL;
        for (const unsigned char ch : key) {
            h ^= ch;
            h *= 1099511628211ULL;
        }
        return h == 0 ? 1ULL : h;
    }

    void recordTimestamp(TextureCacheTimePoint now) noexcept {
        if (m_hasTimestamp && now < m_lastTimestamp) {
            m_monotonicOrder = false;
        }
        m_lastTimestamp = now;
        m_hasTimestamp = true;
    }

    [[nodiscard]] std::size_t findSlot(std::string_view key, std::uint64_t hash) const noexcept {
        if (m_table.empty()) {
            return kNotFound;
        }
        const std::size_t mask = m_table.size() - 1;
        std::size_t idx = static_cast<std::size_t>(hash) & mask;
        while (true) {
            const auto& slot = m_table[idx];
            if (slot.node == nullptr && !slot.tombstone) {
                return kNotFound;
            }
            if (slot.node != nullptr && slot.hash == hash && slot.node->key == key) {
                return idx;
            }
            idx = (idx + 1) & mask;
        }
    }

    void rehash(std::size_t newBucketCount) {
        std::vector<Slot> next(newBucketCount, Slot{});
        const std::size_t mask = newBucketCount - 1;
        for (const auto& slot : m_table) {
            if (!slot.node) {
                continue;
            }
            std::size_t idx = static_cast<std::size_t>(slot.hash) & mask;
            while (next[idx].node != nullptr) {
                idx = (idx + 1) & mask;
            }
            next[idx] = Slot{.hash = slot.hash, .node = slot.node, .tombstone = false};
        }
        m_table = std::move(next);
        m_tombstones = 0;
    }

    void maybeGrowTable() {
        const std::size_t cap = m_table.size();
        if (cap == 0) {
            rehash(16);
            return;
        }
        if ((m_size + m_tombstones + 1) * 10 >= cap * 7) {
            const std::size_t target = (m_size + 1) * 10 >= cap * 5 ? cap * 2 : cap;
            rehash(target);
        }
    }

    void insertTableNode(Node* node) noexcept {
        const std::size_t mask = m_table.size() - 1;
        std::size_t idx = static_cast<std::size_t>(node->hash) & mask;
        while (m_table[idx].node != nullptr) {
            idx = (idx + 1) & mask;
        }
        if (m_table[idx].tombstone) {
            --m_tombstones;
        }
        m_table[idx] = Slot{.hash = node->hash, .node = node, .tombstone = false};
    }

    void eraseTableNode(Node* node) noexcept {
        const std::size_t mask = m_table.size() - 1;
        std::size_t idx = static_cast<std::size_t>(node->hash) & mask;
        while (true) {
            auto& slot = m_table[idx];
            if (slot.node == node) {
                slot.node = nullptr;
                slot.hash = 0;
                slot.tombstone = true;
                ++m_tombstones;
                return;
            }
            if (slot.node == nullptr && !slot.tombstone) {
                return;
            }
            idx = (idx + 1) & mask;
        }
    }

    void pushFront(Node* node) noexcept {
        node->prev = nullptr;
        node->next = m_head;
        if (m_head) {
            m_head->prev = node;
        } else {
            m_tail = node;
        }
        m_head = node;
    }

    void unlink(Node* node) noexcept {
        if (node->prev) {
            node->prev->next = node->next;
        } else {
            m_head = node->next;
        }
        if (node->next) {
            node->next->prev = node->prev;
        } else {
            m_tail = node->prev;
        }
        node->prev = nullptr;
        node->next = nullptr;
    }

    void moveToFront(Node* node) noexcept {
        if (node == m_head) {
            return;
        }
        unlink(node);
        pushFront(node);
    }

    void evictNode(Node* node) noexcept {
        m_bytes -= std::min(m_bytes, node->bytes);
        eraseTableNode(node);
        unlink(node);
        --m_size;
        delete node;
    }

    void destroyAllNodes() noexcept {
        Node* cursor = m_head;
        while (cursor) {
            Node* next = cursor->next;
            delete cursor;
            cursor = next;
        }
        m_head = nullptr;
        m_tail = nullptr;
    }

    std::size_t m_capacity;
    TextureCacheDuration m_idleTtl;
    std::size_t m_maxBytes;
    std::function<std::size_t(const Resource&)> m_resourceBytes;
    std::size_t m_bytes{};
    std::size_t m_peakBytes{};
    std::uint64_t m_hits{};
    std::uint64_t m_misses{};
    std::uint64_t m_evictions{};
    std::uint64_t m_expiredPrunes{};
    std::uint64_t m_clears{};
    std::size_t m_size{};
    std::size_t m_tombstones{};
    Node* m_head{};
    Node* m_tail{};
    TextureCacheTimePoint m_lastTimestamp{};
    bool m_hasTimestamp{};
    bool m_monotonicOrder{true};
    std::vector<Slot> m_table;
};

}  // namespace stui::textures
