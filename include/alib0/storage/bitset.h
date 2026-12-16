#pragma once

#include <alib0/storage/common.h>

#include <algorithm>
#include <bit>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory_resource>
#include <optional>
#include <utility>
#include <vector>

namespace alib0 {

    /// 单调增长位图（64-bit word，基于 std::pmr::vector，硬件 countr_zero / popcount 加速）
    struct BitSet {
        using word_t = std::uint64_t;
        using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

        static constexpr std::size_t bits_per_word = sizeof(word_t) * CHAR_BIT;
        static constexpr std::size_t word_shift = 6;
        static constexpr std::size_t bit_mask = bits_per_word - 1;

        std::pmr::vector<word_t> words;

        [[nodiscard]] static constexpr std::size_t word_count_for(std::size_t bit_count) noexcept {
            return (bit_count >> word_shift) + ((bit_count & bit_mask) != 0 ? 1u : 0u);
        }

        inline explicit BitSet(
            std::size_t initial_bits = 0,
            std::pmr::memory_resource* mr = std::pmr::get_default_resource()
        ) : words(mr) {
            if (initial_bits > 0) {
                ensure(initial_bits);
            }
        }

        inline BitSet(const BitSet& other, std::pmr::memory_resource* mr)
            : words(other.words, mr) {}
        inline BitSet(BitSet&& other, std::pmr::memory_resource* mr)
            : words(std::move(other.words), mr) {}

        BitSet(const BitSet&) = default;
        BitSet(BitSet&&) noexcept = default;
        BitSet& operator=(const BitSet&) = default;
        BitSet& operator=(BitSet&&) = default;

        [[nodiscard]] inline std::pmr::memory_resource* get_allocator() const noexcept {
            return words.get_allocator().resource();
        }

        [[nodiscard]] inline std::size_t word_size() const noexcept {
            return words.size();
        }

        inline void ensure(std::size_t bit_count) {
            const std::size_t need = word_count_for(bit_count);
            if (need > words.size()) {
                words.resize(need, 0);
            }
        }

        inline void set(std::size_t pos) {
            const std::size_t widx = pos >> word_shift;
            if (widx >= words.size()) [[unlikely]] {
                words.resize(widx + 1, 0);
            }
            words[widx] |= (word_t{1} << (pos & bit_mask));
        }

        inline bool reset(std::size_t pos, Reporter rep = Reporter()) {
            const std::size_t widx = pos >> word_shift;
            if (widx >= words.size()) [[unlikely]] {
                rep.report(ErrorStorage::OutOfBounds, "BitSet::reset out of bounds: pos={}", pos);
                return false;
            }
            words[widx] &= ~(word_t{1} << (pos & bit_mask));
            return true;
        }

        /// 无校验快速复位（调用方已保证 pos 在范围内）
        inline void reset_unchecked(std::size_t pos) noexcept {
            words[pos >> word_shift] &= ~(word_t{1} << (pos & bit_mask));
        }

        [[nodiscard]] inline bool test(std::size_t pos) const noexcept {
            const std::size_t widx = pos >> word_shift;
            if (widx >= words.size()) {
                return false;
            }
            return ((words[widx] >> (pos & bit_mask)) & word_t{1}) != 0;
        }

        [[nodiscard]] inline std::size_t count_1() const noexcept {
            std::size_t total = 0;
            for (word_t w : words) {
                total += static_cast<std::size_t>(std::popcount(w));
            }
            return total;
        }

        [[nodiscard]] inline std::size_t count_0(std::size_t total_bits) const noexcept {
            if (total_bits == 0) {
                return 0;
            }
            std::size_t ones = 0;
            const std::size_t full_words = total_bits >> word_shift;
            const std::size_t rem_bits = total_bits & bit_mask;
            const std::size_t limit = std::min(full_words, words.size());
            for (std::size_t i = 0; i < limit; ++i) {
                ones += static_cast<std::size_t>(std::popcount(words[i]));
            }
            if (rem_bits > 0 && full_words < words.size()) {
                const word_t tail_mask = (word_t{1} << rem_bits) - 1;
                ones += static_cast<std::size_t>(std::popcount(words[full_words] & tail_mask));
            }
            return total_bits - ones;
        }

        [[nodiscard]] inline std::optional<std::size_t> find_next_1(std::size_t start_pos = 0) const noexcept {
            std::size_t widx = start_pos >> word_shift;
            if (widx >= words.size()) {
                return std::nullopt;
            }
            const std::size_t offset = start_pos & bit_mask;
            word_t cur = words[widx] & (~word_t{0} << offset);
            while (true) {
                if (cur != 0) {
                    return (widx << word_shift) + static_cast<std::size_t>(std::countr_zero(cur));
                }
                if (++widx >= words.size()) {
                    return std::nullopt;
                }
                cur = words[widx];
            }
        }

        [[nodiscard]] inline std::optional<std::size_t> find_next_0(
            std::size_t start_pos,
            std::size_t max_bits
        ) const noexcept {
            if (start_pos >= max_bits) {
                return std::nullopt;
            }
            std::size_t widx = start_pos >> word_shift;
            if (widx >= words.size()) {
                return start_pos;
            }
            const std::size_t offset = start_pos & bit_mask;
            word_t cur = (~words[widx]) & (~word_t{0} << offset);
            while (true) {
                if (cur != 0) {
                    const std::size_t pos = (widx << word_shift) + static_cast<std::size_t>(std::countr_zero(cur));
                    return pos < max_bits ? std::optional<std::size_t>(pos) : std::nullopt;
                }
                ++widx;
                const std::size_t base = widx << word_shift;
                if (base >= max_bits) {
                    return std::nullopt;
                }
                if (widx >= words.size()) {
                    return base;
                }
                cur = ~words[widx];
            }
        }

        template<class Fn>
        inline void for_each_1(Fn&& fn, std::size_t max_bits = std::numeric_limits<std::size_t>::max()) const {
            std::size_t base = 0;
            for (word_t w : words) {
                while (w != 0) {
                    const std::size_t pos = base + static_cast<std::size_t>(std::countr_zero(w));
                    if (pos >= max_bits) {
                        return;
                    }
                    fn(pos);
                    w &= (w - 1);
                }
                base += bits_per_word;
                if (base >= max_bits) {
                    return;
                }
            }
        }

        template<class Fn>
        inline void for_each_0(Fn&& fn, std::size_t max_bits = std::numeric_limits<std::size_t>::max()) const {
            std::size_t base = 0;
            for (word_t w : words) {
                word_t inv = ~w;
                while (inv != 0) {
                    const std::size_t pos = base + static_cast<std::size_t>(std::countr_zero(inv));
                    if (pos >= max_bits) {
                        return;
                    }
                    fn(pos);
                    inv &= (inv - 1);
                }
                base += bits_per_word;
                if (base >= max_bits) {
                    return;
                }
            }
        }

        inline void fill(bool val = false) noexcept {
            const word_t fill_val = val ? ~word_t{0} : word_t{0};
            std::fill(words.begin(), words.end(), fill_val);
        }

        inline void clear() noexcept {
            words.clear();
        }

        [[nodiscard]] inline bool none() const noexcept {
            for (word_t w : words) {
                if (w != 0) {
                    return false;
                }
            }
            return true;
        }

        inline BitSet& bitwise_and(const BitSet& other) noexcept {
            const std::size_t min_sz = std::min(words.size(), other.words.size());
            for (std::size_t i = 0; i < min_sz; ++i) {
                words[i] &= other.words[i];
            }
            if (words.size() > min_sz) {
                std::fill(words.begin() + static_cast<std::ptrdiff_t>(min_sz), words.end(), 0);
            }
            return *this;
        }

        inline BitSet& bitwise_or(const BitSet& other) {
            if (other.words.size() > words.size()) {
                words.resize(other.words.size(), 0);
            }
            for (std::size_t i = 0; i < other.words.size(); ++i) {
                words[i] |= other.words[i];
            }
            return *this;
        }
    };

}
