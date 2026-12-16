#pragma once

#include <alib0/storage/hive.h>
#include <alib0/storage/stable_string_view.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace alib0 {

    /// 字符串驻留池：Raw 哈希桶数组 + alib0::Hive<Node> 拉链法，Node 持有 std::pmr::string。
    /// 返回的 std::string_view 在 StringPool 存活期（及移动后）内指针永久稳定，rehash 零拷贝。
    class StringPool {
    public:
        static constexpr std::size_t kMinBucketCount = 16;

        explicit StringPool(
            std::pmr::memory_resource* mr = std::pmr::get_default_resource(),
            std::size_t initial_buckets = 0
        )
            : m_mr(mr ? mr : std::pmr::get_default_resource())
            , m_nodes(m_mr) {
            if (initial_buckets > 0) {
                rehash(std::bit_ceil(std::max(initial_buckets, kMinBucketCount)));
            }
        }

        ~StringPool() {
            release_buckets();
        }

        StringPool(const StringPool&) = delete;
        StringPool& operator=(const StringPool&) = delete;

        StringPool(StringPool&& other) noexcept
            : m_mr(other.m_mr)
            , m_nodes(std::move(other.m_nodes))
            , m_buckets(std::exchange(other.m_buckets, nullptr))
            , m_bucket_count(std::exchange(other.m_bucket_count, 0))
            , m_size(std::exchange(other.m_size, 0)) {}

        StringPool& operator=(StringPool&& other) noexcept {
            if (this != &other) {
                release_buckets();
                m_nodes.clear();
                m_mr = other.m_mr;
                m_nodes = std::move(other.m_nodes);
                m_buckets = std::exchange(other.m_buckets, nullptr);
                m_bucket_count = std::exchange(other.m_bucket_count, 0);
                m_size = std::exchange(other.m_size, 0);
            }
            return *this;
        }

        /// 驻留字符串并返回永久有效的 stable_string_view（相同内容返回同一指针地址）
        [[nodiscard]] inline stable_string_view intern(std::string_view sv) {
            if (sv.empty()) {
                return stable_string_view { "" };
            }
            const std::size_t h = hash_sv(sv);
            if (m_bucket_count > 0) {
                const std::size_t idx = h & (m_bucket_count - 1);
                for (Node* n = m_buckets[idx]; n != nullptr; n = n->next) {
                    if (n->hash == h && n->value == sv) {
                        return stable_string_view(stable_string_view::TrustedTag {}, std::string_view(n->value));
                    }
                }
            }

            if (m_bucket_count == 0 || (m_size + 1) > m_bucket_count) {
                const std::size_t next_cap = (m_bucket_count == 0)
                    ? kMinBucketCount
                    : (m_bucket_count * 2);
                rehash(next_cap);
            }

            const std::size_t idx = h & (m_bucket_count - 1);
            auto it = m_nodes.emplace(sv, h, m_buckets[idx], m_mr);
            Node* node = &(*it);
            m_buckets[idx] = node;
            ++m_size;
            return stable_string_view(stable_string_view::TrustedTag {}, std::string_view(node->value));
        }

        /// 仅查找已驻留字符串，不插入
        [[nodiscard]] inline std::optional<stable_string_view> find(std::string_view sv) const noexcept {
            if (sv.empty()) {
                return stable_string_view { "" };
            }
            if (m_bucket_count == 0) return std::nullopt;
            const std::size_t h = hash_sv(sv);
            const std::size_t idx = h & (m_bucket_count - 1);
            for (const Node* n = m_buckets[idx]; n != nullptr; n = n->next) {
                if (n->hash == h && n->value == sv) {
                    return stable_string_view(stable_string_view::TrustedTag {}, std::string_view(n->value));
                }
            }
            return std::nullopt;
        }

        [[nodiscard]] inline bool contains(std::string_view sv) const noexcept {
            return find(sv).has_value();
        }

        inline void reserve(std::size_t expected_count) {
            if (expected_count == 0) return;
            const std::size_t need = std::bit_ceil(std::max(expected_count, kMinBucketCount));
            if (need > m_bucket_count) {
                rehash(need);
            }
        }

        inline void clear() noexcept {
            if (m_buckets && m_bucket_count > 0) {
                std::memset(m_buckets, 0, m_bucket_count * sizeof(Node*));
            }
            m_nodes.clear();
            m_size = 0;
        }

        [[nodiscard]] inline std::size_t size() const noexcept { return m_size; }
        [[nodiscard]] inline bool empty() const noexcept { return m_size == 0; }
        [[nodiscard]] inline std::size_t bucket_count() const noexcept { return m_bucket_count; }
        [[nodiscard]] inline std::pmr::memory_resource* memory_resource() const noexcept { return m_mr; }

    private:
        struct Node {
            std::pmr::string value;
            std::size_t      hash { 0 };
            Node*            next { nullptr };

            Node(std::string_view sv, std::size_t h, Node* n, std::pmr::memory_resource* mr)
                : value(sv.data(), sv.size(), mr)
                , hash(h)
                , next(n) {}
        };

        static constexpr HiveOptions kHiveOpts {
            .min_block_words   = 1,
            .max_block_words   = 16,
            .trim_empty_blocks = true,
            .min_block_slots   = 16
        };

        [[nodiscard]] static inline std::size_t hash_sv(std::string_view sv) noexcept {
            return std::hash<std::string_view>{}(sv);
        }

        void release_buckets() noexcept {
            if (m_buckets && m_bucket_count > 0) {
                m_mr->deallocate(m_buckets, m_bucket_count * sizeof(Node*), alignof(Node*));
                m_buckets = nullptr;
                m_bucket_count = 0;
            }
        }

        void rehash(std::size_t new_bucket_count) {
            auto* new_buckets = static_cast<Node**>(
                m_mr->allocate(new_bucket_count * sizeof(Node*), alignof(Node*))
            );
            std::memset(new_buckets, 0, new_bucket_count * sizeof(Node*));

            const std::size_t mask = new_bucket_count - 1;
            if (m_buckets && m_bucket_count > 0) {
                for (std::size_t i = 0; i < m_bucket_count; ++i) {
                    Node* cur = m_buckets[i];
                    while (cur != nullptr) {
                        Node* next = cur->next;
                        const std::size_t dst = cur->hash & mask;
                        cur->next = new_buckets[dst];
                        new_buckets[dst] = cur;
                        cur = next;
                    }
                }
                m_mr->deallocate(m_buckets, m_bucket_count * sizeof(Node*), alignof(Node*));
            }
            m_buckets = new_buckets;
            m_bucket_count = new_bucket_count;
        }

        std::pmr::memory_resource* m_mr { std::pmr::get_default_resource() };
        Hive<Node, kHiveOpts>      m_nodes;
        Node**                     m_buckets { nullptr };
        std::size_t                m_bucket_count { 0 };
        std::size_t                m_size { 0 };
    };

} // namespace alib0
