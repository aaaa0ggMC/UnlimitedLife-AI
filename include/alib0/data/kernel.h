#pragma once

#include <alib0/data/value.h>
#include <alib0/internal/string_hash.h>
#include <alib0/io.h>
#include <alib0/reflect.h>
#include <alib0/storage/hash_map.h>
#include <alib0/storage/hive.h>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <format>
#include <initializer_list>
#include <iterator>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace alib0 {

    /// 数组通过下标访问时默认允许的自动扩展步长
    constexpr std::size_t data_array_auto_expand = 4;

    /// 节点类别枚举
    enum class DataKind : std::uint8_t {
        Null = 0,
        Value = 1,
        Object = 2,
        Array = 3
    };

    [[nodiscard]] inline constexpr std::string_view data_kind_name(DataKind k) noexcept {
        return enum_name(k);
    }

    /// 合并 / 差异对比策略动作
    enum class MergeOperation : std::uint8_t {
        Override = 0,
        Skip = 1
    };

    /// 数据解析策略概念（支持内存 string_view 或流式 IOContext）
    template<class T, class DataT>
    concept IsDataParser =
        requires(T& t, std::string_view text, DataT& d, Reporter rep) { t.parse(text, d, rep); } ||
        requires(T& t, std::string_view text, DataT& d) { t.parse(text, d); } ||
        requires(T& t, IOContext& ctx, DataT& d, Reporter rep) { t.parse(ctx, d, rep); } ||
        requires(T& t, IOContext& ctx, DataT& d) { t.parse(ctx, d); };

    /// 数据序列化策略概念（支持输出至 pmr::string 或流式 IOContext）
    template<class T, class DataT>
    concept IsDataDumper =
        requires(const T& t, std::pmr::string& out, const DataT& d, Reporter rep) { t.dump(out, d, rep); } ||
        requires(const T& t, std::pmr::string& out, const DataT& d) { t.dump(out, d); } ||
        requires(const T& t, IOContext& ctx, const DataT& d, Reporter rep) { t.dump(ctx, d, rep); } ||
        requires(const T& t, IOContext& ctx, const DataT& d) { t.dump(ctx, d); };

    /// 完整读写策略概念
    template<class T, class DataT>
    concept IsDataPolicy = IsDataParser<T, DataT> && IsDataDumper<T, DataT>;

    /// 合并冲突回调概念
    template<class T, class DataT>
    concept IsMergeFn = requires(T& t, DataT& dest, const DataT& src) {
        { t(dest, src) } -> std::convertible_to<MergeOperation>;
    };

    /// 差异过滤回调概念
    template<class T, class DataT>
    concept IsDiffFn = requires(T& t, const DataT& dest, const DataT& src) {
        { t(dest, src) } -> std::convertible_to<MergeOperation>;
    };

    /// 节点裁剪谓词概念
    template<class T, class DataT>
    concept IsPruneFn = requires(T& t, const DataT& node) {
        { t(node) } -> std::convertible_to<bool>;
    };

    namespace internal {

        inline void append_escaped_json_str(std::pmr::string& out, std::string_view sv) {
            out.push_back('"');
            for (char c : sv) {
                switch (c) {
                case '"':  out.append("\\\""); break;
                case '\\': out.append("\\\\"); break;
                case '\n': out.append("\\n");  break;
                case '\r': out.append("\\r");  break;
                case '\t': out.append("\\t");  break;
                default:   out.push_back(c);   break;
                }
            }
            out.push_back('"');
        }

        /// RFC 6901 JSON Pointer 单段转义还原（~1 -> /，~0 -> ~）
        inline std::string unescape_json_pointer_token(std::string_view tok) {
            std::string out;
            out.reserve(tok.size());
            for (std::size_t i = 0; i < tok.size(); ++i) {
                if (tok[i] == '~' && i + 1 < tok.size()) {
                    if (tok[i + 1] == '1') {
                        out.push_back('/');
                        ++i;
                        continue;
                    }
                    if (tok[i + 1] == '0') {
                        out.push_back('~');
                        ++i;
                        continue;
                    }
                }
                out.push_back(tok[i]);
            }
            return out;
        }

    } // namespace internal

    /// 通用动态数据树节点（支持 Null / Value / Object / Array，PMR 全程隔离，零 RTTI）
    template<class ValueT = CacheValue>
    class BasicData {
    public:
        using value_type = ValueT;
        using data_type = BasicData<ValueT>;
        using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

        /// Object 底层使用紧凑 Hive（首块 8 槽，几何增长）：
        /// - 插入/删除永不失效子节点引用/指针，无需 RefWrapper
        /// - 索引表直接存 BasicData*，遍历时 0 额外下标换算，且 O(1) rename 保持地址不变
        static constexpr HiveOptions object_hive_options {
            .min_block_words = 1,
            .max_block_words = 16,
            .trim_empty_blocks = true,
            .min_block_slots = 8
        };

        /// 键值映射对象节点
        struct Object {
            using NodePool = Hive<data_type, object_hive_options>;
            using IndexMap = HashMap<
                std::pmr::string,
                data_type*,
                internal::TransparentStringHash,
                internal::TransparentStringEqual,
                std::pmr::vector
            >;
            using allocator_type = std::pmr::polymorphic_allocator<std::byte>;

            template<bool IsConst>
            struct IteratorImpl {
                using MapIter = std::conditional_t<
                    IsConst,
                    typename IndexMap::const_iterator,
                    typename IndexMap::iterator
                >;
                using ValRef = std::conditional_t<IsConst, const data_type&, data_type&>;
                using iterator_category = std::forward_iterator_tag;
                using iterator_concept = std::forward_iterator_tag;
                using difference_type = std::ptrdiff_t;
                using value_type = std::pair<const std::pmr::string&, ValRef>;

                struct ArrowProxy {
                    value_type pair;
                    const value_type* operator->() const noexcept { return &pair; }
                };

                MapIter it {};

                IteratorImpl() noexcept = default;
                explicit IteratorImpl(MapIter i) noexcept : it(i) {}

                template<bool OtherConst>
                    requires (IsConst && !OtherConst)
                IteratorImpl(const IteratorImpl<OtherConst>& other) noexcept : it(other.it) {}

                [[nodiscard]] inline const std::pmr::string& key() const noexcept { return it->first; }
                [[nodiscard]] inline ValRef value() const noexcept { return *it->second; }

                [[nodiscard]] inline value_type operator*() const noexcept {
                    return {it->first, *it->second};
                }
                [[nodiscard]] inline ArrowProxy operator->() const noexcept {
                    return ArrowProxy{value_type{it->first, *it->second}};
                }

                inline IteratorImpl& operator++() noexcept { ++it; return *this; }
                inline IteratorImpl operator++(int) noexcept { auto old = *this; ++it; return old; }

                template<bool OtherConst>
                [[nodiscard]] inline bool operator==(const IteratorImpl<OtherConst>& other) const noexcept {
                    return it == other.it;
                }
            };

            using iterator = IteratorImpl<false>;
            using const_iterator = IteratorImpl<true>;

            inline explicit Object(std::pmr::memory_resource* mr = std::pmr::get_default_resource()) noexcept
                : m_mr(mr), m_nodes(mr), m_index(mr) {}

            inline Object(const allocator_type& alloc) noexcept
                : Object(alloc.resource()) {}

            inline Object(const Object& other)
                : Object(other, other.m_mr) {}

            inline Object(const Object& other, std::pmr::memory_resource* mr)
                : m_mr(mr), m_nodes(mr), m_index(mr) {
                copy_from(other);
            }

            inline Object(const Object& other, const allocator_type& alloc)
                : Object(other, alloc.resource()) {}

            inline Object(Object&& other) noexcept
                : m_mr(other.m_mr)
                , m_nodes(std::move(other.m_nodes))
                , m_index(std::move(other.m_index)) {}

            inline Object(Object&& other, std::pmr::memory_resource* mr)
                : m_mr(mr), m_nodes(mr), m_index(mr) {
                if (other.m_mr == mr) {
                    m_nodes = std::move(other.m_nodes);
                    m_index = std::move(other.m_index);
                } else {
                    copy_from(other);
                }
            }

            inline Object(Object&& other, const allocator_type& alloc)
                : Object(std::move(other), alloc.resource()) {}

            inline Object& operator=(const Object& other) {
                if (this == &other) {
                    return *this;
                }
                clear();
                copy_from(other);
                return *this;
            }

            inline Object& operator=(Object&& other) noexcept {
                if (this == &other) {
                    return *this;
                }
                clear();
                if (m_mr == other.m_mr) {
                    m_nodes = std::move(other.m_nodes);
                    m_index = std::move(other.m_index);
                } else {
                    copy_from(other);
                }
                return *this;
            }

            [[nodiscard]] inline std::pmr::memory_resource* get_allocator() const noexcept { return m_mr; }

            inline void reserve(std::size_t n) {
                m_index.reserve(n);
            }

            /// 查找或创建子节点（返回稳定指针，后续增删其他键不会使其失效）
            [[nodiscard]] inline data_type* ensure_node(std::string_view key) {
                if (auto it = m_index.find(key); it != m_index.end()) {
                    return it->second;
                }
                auto hit = m_nodes.emplace(m_mr);
                data_type* ptr = &(*hit);
                std::pmr::string owned_key(key, m_mr);
                m_index.emplace(std::move(owned_key), ptr);
                return ptr;
            }

            [[nodiscard]] inline data_type* at_ptr(std::string_view key) noexcept {
                auto it = m_index.find(key);
                return (it == m_index.end()) ? nullptr : it->second;
            }

            [[nodiscard]] inline const data_type* at_ptr(std::string_view key) const noexcept {
                auto it = m_index.find(key);
                return (it == m_index.end()) ? nullptr : it->second;
            }

            [[nodiscard]] inline data_type* try_at(std::string_view key) noexcept { return at_ptr(key); }
            [[nodiscard]] inline const data_type* try_at(std::string_view key) const noexcept { return at_ptr(key); }

            [[nodiscard]] inline data_type& operator[](std::string_view key) {
                return *ensure_node(key);
            }

            [[nodiscard]] inline const data_type& at(std::string_view key, Reporter rep = Reporter()) const {
                if (const data_type* p = at_ptr(key)) {
                    return *p;
                }
                rep.report(ErrorData::KeyNotFound, "Object key '{}' not found", key);
                return BasicData::null_sentinel();
            }

            [[nodiscard]] inline const data_type& operator[](std::string_view key) const {
                return at(key);
            }

            inline bool remove(std::string_view key) {
                auto* ptr_slot = m_index.find_ptr(key);
                if (!ptr_slot) {
                    return false;
                }
                data_type* ptr = *ptr_slot;
                m_index.erase(key);
                (void)m_nodes.erase_ptr(ptr);
                return true;
            }

            /// O(1) 键重命名（零 Data 节点拷贝/移动且保持 Data* 地址不变）
            inline bool rename(std::string_view old_key, std::string_view new_key) {
                if (old_key == new_key) {
                    return contains(old_key);
                }
                auto* ptr_slot = m_index.find_ptr(old_key);
                if (!ptr_slot || m_index.contains(new_key)) {
                    return false;
                }
                data_type* ptr = *ptr_slot;
                m_index.erase(old_key);
                m_index.try_emplace(std::pmr::string(new_key, m_mr), ptr);
                return true;
            }

            inline void clear() noexcept {
                m_index.clear();
                m_nodes.clear();
            }

            [[nodiscard]] inline std::size_t size() const noexcept { return m_index.size(); }
            [[nodiscard]] inline bool empty() const noexcept { return m_index.empty(); }
            [[nodiscard]] inline bool contains(std::string_view key) const noexcept {
                return m_index.find(key) != m_index.end();
            }

            [[nodiscard]] inline iterator find(std::string_view key) { return iterator(m_index.find(key)); }
            [[nodiscard]] inline const_iterator find(std::string_view key) const { return const_iterator(m_index.find(key)); }

            [[nodiscard]] inline iterator begin() noexcept { return iterator(m_index.begin()); }
            [[nodiscard]] inline iterator end() noexcept { return iterator(m_index.end()); }
            [[nodiscard]] inline const_iterator begin() const noexcept { return const_iterator(m_index.cbegin()); }
            [[nodiscard]] inline const_iterator end() const noexcept { return const_iterator(m_index.cend()); }
            [[nodiscard]] inline const_iterator cbegin() const noexcept { return begin(); }
            [[nodiscard]] inline const_iterator cend() const noexcept { return end(); }

        private:
            inline void copy_from(const Object& other) {
                m_index.reserve(other.m_index.size());
                for (const auto& [k, ptr] : other.m_index) {
                    auto hit = m_nodes.emplace(*ptr, m_mr);
                    m_index.emplace(std::pmr::string(k, m_mr), &(*hit));
                }
            }

            std::pmr::memory_resource* m_mr;
            NodePool m_nodes;
            IndexMap m_index;
        };

        /// 有序数组节点（连续内存，完整随机访问迭代器，支持负索引与自动扩展）
        struct Array {
            using Container = std::pmr::vector<data_type>;
            using allocator_type = std::pmr::polymorphic_allocator<std::byte>;
            using iterator = typename Container::iterator;
            using const_iterator = typename Container::const_iterator;

            Container values;

            inline explicit Array(std::pmr::memory_resource* mr = std::pmr::get_default_resource()) noexcept
                : values(mr) {}

            inline Array(const allocator_type& alloc) noexcept
                : Array(alloc.resource()) {}

            inline Array(const Array& other)
                : values(other.values) {}

            inline Array(const Array& other, std::pmr::memory_resource* mr)
                : values(other.values, mr) {}

            inline Array(const Array& other, const allocator_type& alloc)
                : Array(other, alloc.resource()) {}

            inline Array(Array&& other) noexcept
                : values(std::move(other.values)) {}

            inline Array(Array&& other, std::pmr::memory_resource* mr)
                : values(std::move(other.values), mr) {}

            inline Array(Array&& other, const allocator_type& alloc)
                : Array(std::move(other), alloc.resource()) {}

            inline Array& operator=(const Array& other) {
                if (this != &other) {
                    values = other.values;
                }
                return *this;
            }

            inline Array& operator=(Array&& other) noexcept {
                if (this != &other) {
                    values = std::move(other.values);
                }
                return *this;
            }

            [[nodiscard]] inline std::pmr::memory_resource* get_allocator() const noexcept {
                return values.get_allocator().resource();
            }

            inline void reserve(std::size_t n) { values.reserve(n); }
            inline void clear() noexcept { values.clear(); }
            [[nodiscard]] inline std::size_t size() const noexcept { return values.size(); }
            [[nodiscard]] inline bool empty() const noexcept { return values.empty(); }

            inline std::span<data_type> ensure(std::size_t new_size) {
                const std::size_t old_size = values.size();
                if (new_size > old_size) {
                    values.reserve(new_size);
                    for (std::size_t i = old_size; i < new_size; ++i) {
                        values.emplace_back();
                    }
                    return std::span<data_type>(values.data() + old_size, new_size - old_size);
                }
                return {};
            }

            inline void resize(std::size_t new_size) {
                if (new_size > values.size()) {
                    (void)ensure(new_size);
                } else {
                    values.resize(new_size);
                }
            }

            template<class... Args>
            inline data_type& emplace_back(Args&&... args) {
                return values.emplace_back(std::forward<Args>(args)...);
            }

            inline void push_back(const data_type& v) { values.emplace_back(v); }
            inline void push_back(data_type&& v) { values.emplace_back(std::move(v)); }

            template<IsDataValue T>
                requires (!std::same_as<std::remove_cvref_t<T>, data_type>)
            inline void push_back(T&& v) {
                values.emplace_back(std::forward<T>(v));
            }

            inline void pop_back() {
                if (!values.empty()) {
                    values.pop_back();
                }
            }

            inline bool erase(std::ptrdiff_t index) {
                const auto resolved = resolve_index(index);
                if (!resolved.has_value()) {
                    return false;
                }
                values.erase(values.begin() + static_cast<std::ptrdiff_t>(*resolved));
                return true;
            }

            [[nodiscard]] inline data_type* at_ptr(std::ptrdiff_t index) noexcept {
                const auto resolved = resolve_index(index);
                return resolved.has_value() ? &values[*resolved] : nullptr;
            }

            [[nodiscard]] inline const data_type* at_ptr(std::ptrdiff_t index) const noexcept {
                const auto resolved = resolve_index(index);
                return resolved.has_value() ? &values[*resolved] : nullptr;
            }

            [[nodiscard]] inline data_type* try_at(std::ptrdiff_t index) noexcept { return at_ptr(index); }
            [[nodiscard]] inline const data_type* try_at(std::ptrdiff_t index) const noexcept { return at_ptr(index); }

            [[nodiscard]] inline data_type& at(std::ptrdiff_t index, Reporter rep = Reporter()) {
                if (auto* p = at_ptr(index)) {
                    return *p;
                }
                if (index >= 0 && static_cast<std::size_t>(index) < values.size() + data_array_auto_expand) {
                    (void)ensure(static_cast<std::size_t>(index) + 1);
                    return values[static_cast<std::size_t>(index)];
                }
                rep.report(ErrorData::IndexOutOfRange, "Array index {} out of range (size={})", index, values.size());
                return BasicData::mutable_error_sentinel();
            }

            [[nodiscard]] inline const data_type& at(std::ptrdiff_t index, Reporter rep = Reporter()) const {
                if (const auto* p = at_ptr(index)) {
                    return *p;
                }
                rep.report(ErrorData::IndexOutOfRange, "Array index {} out of range (size={})", index, values.size());
                return BasicData::null_sentinel();
            }

            [[nodiscard]] inline data_type& operator[](std::ptrdiff_t index) { return at(index); }
            [[nodiscard]] inline const data_type& operator[](std::ptrdiff_t index) const { return at(index); }

            [[nodiscard]] inline data_type& front() { return values.front(); }
            [[nodiscard]] inline const data_type& front() const { return values.front(); }
            [[nodiscard]] inline data_type& back() { return values.back(); }
            [[nodiscard]] inline const data_type& back() const { return values.back(); }

            [[nodiscard]] inline iterator begin() noexcept { return values.begin(); }
            [[nodiscard]] inline iterator end() noexcept { return values.end(); }
            [[nodiscard]] inline const_iterator begin() const noexcept { return values.cbegin(); }
            [[nodiscard]] inline const_iterator end() const noexcept { return values.cend(); }
            [[nodiscard]] inline const_iterator cbegin() const noexcept { return values.cbegin(); }
            [[nodiscard]] inline const_iterator cend() const noexcept { return values.cend(); }

        private:
            [[nodiscard]] inline std::optional<std::size_t> resolve_index(std::ptrdiff_t index) const noexcept {
                if (index < 0) {
                    const std::ptrdiff_t pos = static_cast<std::ptrdiff_t>(values.size()) + index;
                    if (pos < 0 || static_cast<std::size_t>(pos) >= values.size()) {
                        return std::nullopt;
                    }
                    return static_cast<std::size_t>(pos);
                }
                if (static_cast<std::size_t>(index) >= values.size()) {
                    return std::nullopt;
                }
                return static_cast<std::size_t>(index);
            }
        };

        // ==================== Constructors & Assignment ====================

        inline explicit BasicData(std::pmr::memory_resource* mr = std::pmr::get_default_resource()) noexcept
            : m_mr(mr), m_data(std::monostate{}) {}

        inline BasicData(const allocator_type& alloc) noexcept
            : BasicData(alloc.resource()) {}

        template<IsDataValue T>
            requires (!std::same_as<std::remove_cvref_t<T>, BasicData>)
        inline BasicData(T&& val, std::pmr::memory_resource* mr = std::pmr::get_default_resource())
            : m_mr(mr)
            , m_data(std::in_place_type<value_type>, std::forward<T>(val), mr) {}

        template<IsDataValue T>
            requires (!std::same_as<std::remove_cvref_t<T>, BasicData>)
        inline BasicData(T&& val, const allocator_type& alloc)
            : BasicData(std::forward<T>(val), alloc.resource()) {}

        inline BasicData(std::initializer_list<BasicData> list, std::pmr::memory_resource* mr = std::pmr::get_default_resource())
            : m_mr(mr), m_data(std::in_place_type<Array>, mr) {
            auto& arr = std::get<Array>(m_data);
            arr.reserve(list.size());
            for (const auto& item : list) {
                arr.values.emplace_back(item);
            }
        }

        inline BasicData(const BasicData& other)
            : m_mr(other.m_mr), m_data(clone_variant(other.m_data, other.m_mr)) {}

        inline BasicData(const BasicData& other, std::pmr::memory_resource* mr)
            : m_mr(mr), m_data(clone_variant(other.m_data, mr)) {}

        inline BasicData(const BasicData& other, const allocator_type& alloc)
            : BasicData(other, alloc.resource()) {}

        inline BasicData(BasicData&& other) noexcept
            : m_mr(other.m_mr), m_data(std::move(other.m_data)) {
            other.m_data.template emplace<std::monostate>();
        }

        inline BasicData(BasicData&& other, std::pmr::memory_resource* mr)
            : m_mr(mr)
            , m_data(
                (other.m_mr == mr)
                    ? std::move(other.m_data)
                    : clone_variant(other.m_data, mr)
            ) {
            other.m_data.template emplace<std::monostate>();
        }

        inline BasicData(BasicData&& other, const allocator_type& alloc)
            : BasicData(std::move(other), alloc.resource()) {}

        inline BasicData(const Object& obj, std::pmr::memory_resource* mr = std::pmr::get_default_resource())
            : m_mr(mr), m_data(std::in_place_type<Object>, obj, mr) {}

        inline BasicData(const Array& arr, std::pmr::memory_resource* mr = std::pmr::get_default_resource())
            : m_mr(mr), m_data(std::in_place_type<Array>, arr, mr) {}

        inline BasicData(const value_type& val, std::pmr::memory_resource* mr = std::pmr::get_default_resource())
            : m_mr(mr), m_data(std::in_place_type<value_type>, val, mr) {}

        inline BasicData& operator=(const BasicData& other) {
            if (this == &other) {
                return *this;
            }
            m_data = clone_variant(other.m_data, m_mr);
            return *this;
        }

        inline BasicData& operator=(BasicData&& other) noexcept {
            return rewrite(std::move(other));
        }

        template<IsDataValue T>
            requires (!std::same_as<std::remove_cvref_t<T>, BasicData>)
        inline BasicData& operator=(T&& val) {
            if (is_null()) {
                m_data.template emplace<value_type>(std::forward<T>(val), m_mr);
            } else if (auto* v = std::get_if<value_type>(&m_data)) {
                *v = std::forward<T>(val);
            } else {
                // 允许显式覆盖或通过 rewrite 跨类型；此处直接按新值覆盖并保持一致体验
                m_data.template emplace<value_type>(std::forward<T>(val), m_mr);
            }
            return *this;
        }

        inline BasicData& operator=(std::initializer_list<BasicData> list) {
            auto& arr = set_array();
            arr.reserve(list.size());
            for (const auto& item : list) {
                arr.values.emplace_back(item);
            }
            return *this;
        }

        inline BasicData& rewrite(BasicData&& other) noexcept {
            if (this == &other) {
                return *this;
            }
            auto tmp = std::move(other.m_data);
            other.m_data.template emplace<std::monostate>();
            if (m_mr == other.m_mr) {
                m_data = std::move(tmp);
            } else {
                m_data = clone_variant(tmp, m_mr);
            }
            return *this;
        }

        template<class T>
        inline BasicData& rewrite(T&& val) {
            set_null();
            *this = std::forward<T>(val);
            return *this;
        }

        [[nodiscard]] inline BasicData detach() const { return BasicData(*this, m_mr); }

        // ==================== Type Inspection & Setters ====================

        [[nodiscard]] inline std::pmr::memory_resource* get_allocator() const noexcept { return m_mr; }
        [[nodiscard]] inline DataKind kind() const noexcept { return static_cast<DataKind>(m_data.index()); }
        [[nodiscard]] inline bool is_null() const noexcept { return kind() == DataKind::Null; }
        [[nodiscard]] inline bool is_value() const noexcept { return kind() == DataKind::Value; }
        [[nodiscard]] inline bool is_object() const noexcept { return kind() == DataKind::Object; }
        [[nodiscard]] inline bool is_array() const noexcept { return kind() == DataKind::Array; }

        template<class T>
        inline T& set() {
            using U = std::remove_cvref_t<T>;
            if constexpr (std::same_as<U, std::monostate>) {
                return m_data.template emplace<std::monostate>();
            } else if constexpr (std::same_as<U, value_type> || std::same_as<U, Object> || std::same_as<U, Array>) {
                return m_data.template emplace<U>(m_mr);
            } else {
                static_assert(!sizeof(U), "BasicData::set<T> only accepts monostate / ValueT / Object / Array");
            }
        }

        inline std::monostate& set_null() { return set<std::monostate>(); }
        inline value_type& set_value() { return set<value_type>(); }
        inline Object& set_object() { return set<Object>(); }
        inline Array& set_array() { return set<Array>(); }

        [[nodiscard]] inline value_type* try_value() noexcept { return std::get_if<value_type>(&m_data); }
        [[nodiscard]] inline const value_type* try_value() const noexcept { return std::get_if<value_type>(&m_data); }
        [[nodiscard]] inline Object* try_object() noexcept { return std::get_if<Object>(&m_data); }
        [[nodiscard]] inline const Object* try_object() const noexcept { return std::get_if<Object>(&m_data); }
        [[nodiscard]] inline Array* try_array() noexcept { return std::get_if<Array>(&m_data); }
        [[nodiscard]] inline const Array* try_array() const noexcept { return std::get_if<Array>(&m_data); }

        [[nodiscard]] inline value_type& value(Reporter rep = Reporter()) {
            if (auto* p = try_value()) {
                return *p;
            }
            rep.report(ErrorData::TypeMismatch, "Expected DataKind::Value, got {}", data_kind_name(kind()));
            static value_type s_err_val;
            return s_err_val;
        }
        [[nodiscard]] inline const value_type& value(Reporter rep = Reporter()) const {
            if (const auto* p = try_value()) {
                return *p;
            }
            rep.report(ErrorData::TypeMismatch, "Expected DataKind::Value, got {}", data_kind_name(kind()));
            static const value_type s_err_val;
            return s_err_val;
        }

        [[nodiscard]] inline Object& object(Reporter rep = Reporter()) {
            if (auto* p = try_object()) {
                return *p;
            }
            rep.report(ErrorData::TypeMismatch, "Expected DataKind::Object, got {}", data_kind_name(kind()));
            static Object s_err_obj;
            return s_err_obj;
        }
        [[nodiscard]] inline const Object& object(Reporter rep = Reporter()) const {
            if (const auto* p = try_object()) {
                return *p;
            }
            rep.report(ErrorData::TypeMismatch, "Expected DataKind::Object, got {}", data_kind_name(kind()));
            static const Object s_err_obj;
            return s_err_obj;
        }

        [[nodiscard]] inline Array& array(Reporter rep = Reporter()) {
            if (auto* p = try_array()) {
                return *p;
            }
            rep.report(ErrorData::TypeMismatch, "Expected DataKind::Array, got {}", data_kind_name(kind()));
            static Array s_err_arr;
            return s_err_arr;
        }
        [[nodiscard]] inline const Array& array(Reporter rep = Reporter()) const {
            if (const auto* p = try_array()) {
                return *p;
            }
            rep.report(ErrorData::TypeMismatch, "Expected DataKind::Array, got {}", data_kind_name(kind()));
            static const Array s_err_arr;
            return s_err_arr;
        }

        // ==================== Accessors & Conversion ====================

        [[nodiscard]] inline std::size_t size() const noexcept {
            switch (kind()) {
            case DataKind::Null:   return 0;
            case DataKind::Value:  return 1;
            case DataKind::Object: return std::get<Object>(m_data).size();
            case DataKind::Array:  return std::get<Array>(m_data).size();
            }
            return 0;
        }

        [[nodiscard]] inline bool empty() const noexcept { return size() == 0; }

        [[nodiscard]] inline bool contains(std::string_view key) const noexcept {
            const auto* obj = try_object();
            return obj != nullptr && obj->contains(key);
        }

        [[nodiscard]] inline BasicData& operator[](std::string_view key) {
            if (is_null()) {
                return set_object()[key];
            }
            return object()[key];
        }

        [[nodiscard]] inline const BasicData& operator[](std::string_view key) const {
            return object()[key];
        }

        [[nodiscard]] inline BasicData& operator[](std::ptrdiff_t idx) {
            if (is_null()) {
                return set_array()[idx];
            }
            return array()[idx];
        }

        [[nodiscard]] inline const BasicData& operator[](std::ptrdiff_t idx) const {
            return array()[idx];
        }

        template<class T>
        [[nodiscard]] inline std::optional<T> try_to() const {
            const auto* v = try_value();
            if (v == nullptr) {
                return std::nullopt;
            }
            return v->template try_to<T>();
        }

        template<class T>
        [[nodiscard]] inline T to(Reporter rep = Reporter()) const {
            const auto* v = try_value();
            if (v == nullptr) {
                rep.report(ErrorData::TypeMismatch, "BasicData::to<{}> called on {}", reflect_type_name<T>(), data_kind_name(kind()));
                return T{};
            }
            return v->template to<T>(rep);
        }

        // ==================== JSON Pointer Navigation ====================

        [[nodiscard]] inline const BasicData* jump_ptr(std::string_view path, Reporter rep = Reporter::silent()) const {
            if (path.empty() || path == "/") {
                return this;
            }
            if (path.front() != '/') {
                rep.report(ErrorData::InvalidPath, "JSON Pointer '{}' must start with '/'", path);
                return nullptr;
            }
            const BasicData* cur = this;
            std::size_t pos = 1;
            while (pos <= path.size()) {
                const std::size_t slash = path.find('/', pos);
                const std::string_view raw_tok = (slash == std::string_view::npos)
                    ? path.substr(pos)
                    : path.substr(pos, slash - pos);
                const std::string tok = internal::unescape_json_pointer_token(raw_tok);

                if (cur->is_object()) {
                    cur = cur->try_object()->at_ptr(tok);
                    if (cur == nullptr) {
                        return nullptr;
                    }
                } else if (cur->is_array()) {
                    const auto idx = internal::parse_i64_exact(tok);
                    if (!idx.has_value()) {
                        rep.report(ErrorData::InvalidPath, "Invalid array index '{}' in path '{}'", tok, path);
                        return nullptr;
                    }
                    cur = cur->try_array()->at_ptr(static_cast<std::ptrdiff_t>(*idx));
                    if (cur == nullptr) {
                        return nullptr;
                    }
                } else {
                    return nullptr;
                }

                if (slash == std::string_view::npos) {
                    break;
                }
                pos = slash + 1;
            }
            return cur;
        }

        [[nodiscard]] inline BasicData* jump_ptr(std::string_view path, Reporter rep = Reporter::silent()) {
            return const_cast<BasicData*>(static_cast<const BasicData*>(this)->jump_ptr(path, rep));
        }

        [[nodiscard]] inline const BasicData& jump(std::string_view path, Reporter rep = Reporter()) const {
            if (const auto* p = jump_ptr(path, rep)) {
                return *p;
            }
            rep.report(ErrorData::KeyNotFound, "Path '{}' not found", path);
            return null_sentinel();
        }

        [[nodiscard]] inline BasicData& jump(std::string_view path, Reporter rep = Reporter()) {
            if (auto* p = jump_ptr(path, rep)) {
                return *p;
            }
            rep.report(ErrorData::KeyNotFound, "Path '{}' not found", path);
            return mutable_error_sentinel();
        }

        // ==================== Iterative Tree Operations (Equals / Merge / Diff / Prune) ====================

        [[nodiscard]] static bool equals(
            const BasicData& left,
            const BasicData& right,
            CompareStrategy strategy = CompareStrategy::Strict
        ) {
            std::vector<std::pair<const BasicData*, const BasicData*>> stack;
            stack.emplace_back(&left, &right);

            while (!stack.empty()) {
                const auto [l, r] = stack.back();
                stack.pop_back();

                if (l->kind() != r->kind()) {
                    return false;
                }
                switch (l->kind()) {
                case DataKind::Null:
                    break;
                case DataKind::Value:
                    if (!l->try_value()->equals(*r->try_value(), strategy)) {
                        return false;
                    }
                    break;
                case DataKind::Array: {
                    const auto& la = *l->try_array();
                    const auto& ra = *r->try_array();
                    if (la.size() != ra.size()) {
                        return false;
                    }
                    for (std::size_t i = 0; i < la.size(); ++i) {
                        stack.emplace_back(&la.values[i], &ra.values[i]);
                    }
                    break;
                }
                case DataKind::Object: {
                    const auto& lo = *l->try_object();
                    const auto& ro = *r->try_object();
                    if (lo.size() != ro.size()) {
                        return false;
                    }
                    for (auto [k, lv] : lo) {
                        const auto* rv = ro.at_ptr(k);
                        if (rv == nullptr) {
                            return false;
                        }
                        stack.emplace_back(&lv, rv);
                    }
                    break;
                }
                }
            }
            return true;
        }

        [[nodiscard]] inline bool equals(
            const BasicData& other,
            CompareStrategy strategy = CompareStrategy::Strict
        ) const {
            return equals(*this, other, strategy);
        }

        [[nodiscard]] inline bool operator==(const BasicData& other) const {
            return equals(other, CompareStrategy::Strict);
        }

        static inline MergeOperation default_merge_fn(BasicData&, const BasicData&) noexcept {
            return MergeOperation::Override;
        }
        static inline MergeOperation default_diff_fn(const BasicData&, const BasicData&) noexcept {
            return MergeOperation::Override;
        }
        static inline bool default_prune_fn(const BasicData& d) noexcept {
            if (d.is_null()) {
                return true;
            }
            if (d.is_array() && d.try_array()->empty()) {
                return true;
            }
            if (d.is_object() && d.try_object()->empty()) {
                return true;
            }
            return false;
        }

        template<IsMergeFn<BasicData> MergeFn = decltype(default_merge_fn)>
        inline BasicData& merge(const BasicData& src, MergeFn&& fn = default_merge_fn) {
            return merge_impl<false>(&src, std::forward<MergeFn>(fn));
        }

        template<IsMergeFn<BasicData> MergeFn = decltype(default_merge_fn)>
        inline BasicData& merge(BasicData&& src, MergeFn&& fn = default_merge_fn) {
            return merge_impl<true>(&src, std::forward<MergeFn>(fn));
        }

        template<IsDiffFn<BasicData> DiffFn = decltype(default_diff_fn)>
        inline bool diff(
            const BasicData& other,
            BasicData* added_or_modified = nullptr,
            BasicData* src_lack_of = nullptr,
            DiffFn&& fn = default_diff_fn
        ) const {
            struct Frame {
                const BasicData* left;
                const BasicData* right;
                BasicData* out_mod;
                BasicData* out_lack;
            };
            bool changed = false;
            std::vector<Frame> stack;
            stack.push_back(Frame{this, &other, added_or_modified, src_lack_of});

            while (!stack.empty()) {
                Frame f = stack.back();
                stack.pop_back();

                if (f.left->is_object() && f.right->is_object()) {
                    const auto& lo = *f.left->try_object();
                    const auto& ro = *f.right->try_object();

                    for (auto [k, rv] : ro) {
                        const auto* lv = lo.at_ptr(k);
                        if (lv == nullptr) {
                            changed = true;
                            if (f.out_mod != nullptr) {
                                (*f.out_mod)[k] = rv;
                            }
                        } else if (fn(*lv, rv) == MergeOperation::Override) {
                            if (lv->is_object() && rv.is_object()) {
                                BasicData* child_mod = f.out_mod ? &((*f.out_mod)[k]) : nullptr;
                                BasicData* child_lack = f.out_lack ? &((*f.out_lack)[k]) : nullptr;
                                stack.push_back(Frame{lv, &rv, child_mod, child_lack});
                            } else if (!equals(*lv, rv, CompareStrategy::Strict)) {
                                changed = true;
                                if (f.out_mod != nullptr) {
                                    (*f.out_mod)[k] = rv;
                                }
                            }
                        }
                    }

                    for (auto [k, lv] : lo) {
                        if (!ro.contains(k)) {
                            changed = true;
                            if (f.out_lack != nullptr) {
                                (*f.out_lack)[k] = lv;
                            }
                        }
                    }
                } else {
                    if (!equals(*f.left, *f.right, CompareStrategy::Strict) &&
                        fn(*f.left, *f.right) == MergeOperation::Override) {
                        changed = true;
                        if (f.out_mod != nullptr) {
                            *f.out_mod = *f.right;
                        }
                    }
                }
            }

            if (added_or_modified != nullptr) {
                added_or_modified->prune();
            }
            if (src_lack_of != nullptr) {
                src_lack_of->prune();
            }
            return changed;
        }

        template<bool PruneArray = false, IsPruneFn<BasicData> PruneFn = decltype(default_prune_fn)>
        inline BasicData& prune(PruneFn&& fn = default_prune_fn) {
            struct Frame {
                BasicData* node;
                bool visited;
            };
            std::vector<Frame> stack;
            stack.push_back(Frame{this, false});

            while (!stack.empty()) {
                Frame f = stack.back();
                stack.pop_back();

                if (!f.visited) {
                    stack.push_back(Frame{f.node, true});
                    if (f.node->is_object()) {
                        for (auto [k, child] : *f.node->try_object()) {
                            (void)k;
                            stack.push_back(Frame{&child, false});
                        }
                    } else if (f.node->is_array()) {
                        for (auto& elem : *f.node->try_array()) {
                            stack.push_back(Frame{&elem, false});
                        }
                    }
                } else {
                    if (f.node->is_object()) {
                        auto& obj = *f.node->try_object();
                        std::vector<std::pmr::string> to_remove;
                        for (auto [k, child] : obj) {
                            if (fn(child)) {
                                to_remove.push_back(k);
                            }
                        }
                        for (const auto& k : to_remove) {
                            obj.remove(k);
                        }
                    } else if constexpr (PruneArray) {
                        if (f.node->is_array()) {
                            auto& vec = f.node->try_array()->values;
                            std::erase_if(vec, [&](const BasicData& elem) { return fn(elem); });
                        }
                    }
                }
            }
            return *this;
        }

        // ==================== Policy Parse / Dump Hooks（仅接受内存或 IOContext） ====================

        template<IsDataParser<BasicData> Parser>
        inline auto load_from_memory(std::string_view text, Parser&& parser = Parser(), Reporter rep = Reporter()) {
            if constexpr (requires { std::forward<Parser>(parser).parse(text, *this, rep); }) {
                return std::forward<Parser>(parser).parse(text, *this, rep);
            } else {
                return std::forward<Parser>(parser).parse(text, *this);
            }
        }

        /// 从 IOContext 加载：策略支持流式 IOContext 则直接走分页迭代器，否则退化为 get_text
        template<IsDataParser<BasicData> Parser>
        inline bool load(IOContext& ctx, Parser&& parser = Parser(), Reporter rep = Reporter()) {
            if (!ctx.is_open()) {
                rep.report(ErrorIO::NotOpen, "BasicData::load called with closed IOContext");
                return false;
            }
            if constexpr (requires { std::forward<Parser>(parser).parse(ctx, *this, rep); }) {
                return std::forward<Parser>(parser).parse(ctx, *this, rep);
            } else if constexpr (requires { std::forward<Parser>(parser).parse(ctx, *this); }) {
                return std::forward<Parser>(parser).parse(ctx, *this);
            } else {
                auto text = ctx.get_text(rep, m_mr);
                if (!text.has_value()) {
                    return false;
                }
                return static_cast<bool>(load_from_memory(std::string_view(*text), std::forward<Parser>(parser), rep));
            }
        }

        template<IsDataParser<BasicData> Parser>
        inline bool load(IOContext&& ctx, Parser&& parser = Parser(), Reporter rep = Reporter()) {
            return load(ctx, std::forward<Parser>(parser), rep);
        }

        template<IsDataDumper<BasicData> Dumper>
        inline auto dump(std::pmr::string& out, Dumper&& dumper = Dumper(), Reporter rep = Reporter()) const {
            if constexpr (requires { std::forward<Dumper>(dumper).dump(out, *this, rep); }) {
                return std::forward<Dumper>(dumper).dump(out, *this, rep);
            } else {
                return std::forward<Dumper>(dumper).dump(out, *this);
            }
        }

        /// 流式转储至 IOContext：策略原生支持 IOContext 则直接分块写盘，否则先转储字符串再 write_all
        template<IsDataDumper<BasicData> Dumper>
        inline bool dump(IOContext& ctx, Dumper&& dumper = Dumper(), Reporter rep = Reporter()) const {
            if (!ctx.is_open()) {
                rep.report(ErrorIO::NotOpen, "BasicData::dump called with closed IOContext");
                return false;
            }
            if constexpr (requires { std::forward<Dumper>(dumper).dump(ctx, *this, rep); }) {
                return static_cast<bool>(std::forward<Dumper>(dumper).dump(ctx, *this, rep));
            } else if constexpr (requires { std::forward<Dumper>(dumper).dump(ctx, *this); }) {
                return static_cast<bool>(std::forward<Dumper>(dumper).dump(ctx, *this));
            } else {
                auto text = dump_to_string(std::forward<Dumper>(dumper), m_mr, rep);
                return ctx.write_all(std::string_view(text), rep);
            }
        }

        template<IsDataDumper<BasicData> Dumper>
        inline bool dump(IOContext&& ctx, Dumper&& dumper = Dumper(), Reporter rep = Reporter()) const {
            return dump(ctx, std::forward<Dumper>(dumper), rep);
        }

        template<IsDataDumper<BasicData> Dumper>
        [[nodiscard]] inline std::pmr::string dump_to_string(
            Dumper&& dumper = Dumper(),
            std::pmr::memory_resource* mr = nullptr,
            Reporter rep = Reporter()
        ) const {
            std::pmr::string out(mr ? mr : m_mr);
            dump(out, std::forward<Dumper>(dumper), rep);
            return out;
        }

        // ==================== Built-in Compact Serialization & Formatting（100% 迭代） ====================

        inline void append_compact(std::pmr::string& out) const {
            enum class Action : std::uint8_t {
                VisitNode,
                Literal,
                QuotedKey
            };
            struct Frame {
                Action action;
                const BasicData* node = nullptr;
                std::string_view text {};
            };

            std::vector<Frame> stack;
            stack.reserve(32);
            stack.push_back(Frame{Action::VisitNode, this, {}});

            while (!stack.empty()) {
                const Frame f = stack.back();
                stack.pop_back();

                if (f.action == Action::Literal) {
                    out.append(f.text);
                    continue;
                }
                if (f.action == Action::QuotedKey) {
                    internal::append_escaped_json_str(out, f.text);
                    out.append(": ");
                    continue;
                }

                const BasicData& cur = *f.node;
                switch (cur.kind()) {
                case DataKind::Null:
                    out.append("null");
                    break;
                case DataKind::Value: {
                    const auto& v = *cur.try_value();
                    if (v.is_string()) {
                        internal::append_escaped_json_str(out, v.template try_to<std::string_view>().value_or(""));
                    } else if constexpr (std::same_as<value_type, CacheValue>) {
                        out.append(v.as_string_view());
                    } else {
                        out.append(v.to_pmr_string(out.get_allocator().resource()));
                    }
                    break;
                }
                case DataKind::Array: {
                    out.push_back('[');
                    stack.push_back(Frame{Action::Literal, nullptr, "]"});
                    const auto& arr = *cur.try_array();
                    for (std::size_t i = arr.size(); i-- > 0;) {
                        stack.push_back(Frame{Action::VisitNode, &arr.values[i], {}});
                        if (i > 0) {
                            stack.push_back(Frame{Action::Literal, nullptr, ", "});
                        }
                    }
                    break;
                }
                case DataKind::Object: {
                    out.push_back('{');
                    stack.push_back(Frame{Action::Literal, nullptr, "}"});
                    const auto& obj = *cur.try_object();
                    std::vector<std::pair<std::string_view, const BasicData*>> entries;
                    entries.reserve(obj.size());
                    for (auto [k, v] : obj) {
                        entries.emplace_back(std::string_view(k), &v);
                    }
                    for (std::size_t i = entries.size(); i-- > 0;) {
                        stack.push_back(Frame{Action::VisitNode, entries[i].second, {}});
                        stack.push_back(Frame{Action::QuotedKey, nullptr, entries[i].first});
                        if (i > 0) {
                            stack.push_back(Frame{Action::Literal, nullptr, ", "});
                        }
                    }
                    break;
                }
                }
            }
        }

        [[nodiscard]] inline std::pmr::string to_compact_string(std::pmr::memory_resource* mr = nullptr) const {
            std::pmr::string out(mr ? mr : m_mr);
            append_compact(out);
            return out;
        }

        /// Duck-typed SelfForward：不依赖任何 log 头文件
        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            append_compact(ctx.cache_str);
            return std::move(ctx);
        }

        static inline const BasicData& null_sentinel() noexcept {
            static const BasicData s_null;
            return s_null;
        }

    private:
        using Variant = std::variant<std::monostate, value_type, Object, Array>;

        static inline BasicData& mutable_error_sentinel() noexcept {
            static BasicData s_err;
            return s_err;
        }

        static inline Variant clone_variant(const Variant& src, std::pmr::memory_resource* mr) {
            return std::visit([mr](const auto& v) -> Variant {
                using U = std::remove_cvref_t<decltype(v)>;
                if constexpr (std::same_as<U, std::monostate>) {
                    return Variant(std::monostate{});
                } else {
                    return Variant(std::in_place_type<U>, v, mr);
                }
            }, src);
        }

        template<bool IsRvalue, class MergeFn>
        inline BasicData& merge_impl(
            std::conditional_t<IsRvalue, BasicData*, const BasicData*> src_root,
            MergeFn&& fn
        ) {
            using SrcPtr = std::conditional_t<IsRvalue, BasicData*, const BasicData*>;
            std::vector<std::pair<BasicData*, SrcPtr>> stack;
            stack.emplace_back(this, src_root);

            while (!stack.empty()) {
                auto [dst, src] = stack.back();
                stack.pop_back();

                if (dst->is_object() && src->is_object()) {
                    auto& dst_obj = *dst->try_object();
                    auto& src_obj = *src->try_object();
                    for (auto [k, sv] : src_obj) {
                        if (auto* dv = dst_obj.at_ptr(k)) {
                            if (dv->is_object() && sv.is_object()) {
                                stack.emplace_back(dv, &sv);
                            } else if (fn(*dv, sv) == MergeOperation::Override) {
                                if constexpr (IsRvalue) {
                                    dv->rewrite(std::move(sv));
                                } else {
                                    *dv = sv;
                                }
                            }
                        } else {
                            if constexpr (IsRvalue) {
                                dst_obj[k].rewrite(std::move(sv));
                            } else {
                                dst_obj[k] = sv;
                            }
                        }
                    }
                } else {
                    if (fn(*dst, *src) == MergeOperation::Override) {
                        if constexpr (IsRvalue) {
                            dst->rewrite(std::move(*src));
                        } else {
                            *dst = *src;
                        }
                    }
                }
            }
            return *this;
        }

        std::pmr::memory_resource* m_mr;
        Variant m_data;
    };

    // ==================== Cross-Policy Migration ====================

    template<class V2, class V1>
    [[nodiscard]] inline V2 convert_data_value(
        const V1& src,
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    ) {
        switch (src.kind()) {
        case ValueKind::String:
            return V2(src.template try_to<std::string_view>().value_or(""), mr);
        case ValueKind::Int:
            return V2(src.template try_to<std::int64_t>().value_or(0), mr);
        case ValueKind::Float:
            return V2(src.template try_to<double>().value_or(0.0), mr);
        case ValueKind::Bool:
            return V2(src.template try_to<bool>().value_or(false), mr);
        }
        return V2(mr);
    }

    /// 迭代 BFS 跨值策略迁移（如 CacheValue <-> ConstableValue）
    template<class V1, class V2>
    inline void migrate_data(BasicData<V2>& dest, const BasicData<V1>& src) {
        std::deque<std::pair<BasicData<V2>*, const BasicData<V1>*>> q;
        q.emplace_back(&dest, &src);

        while (!q.empty()) {
            auto [d, s] = q.front();
            q.pop_front();

            switch (s->kind()) {
            case DataKind::Null:
                d->set_null();
                break;
            case DataKind::Value:
                d->set_value() = convert_data_value<V2>(*s->try_value(), d->get_allocator());
                break;
            case DataKind::Object: {
                auto& dobj = d->set_object();
                const auto& sobj = *s->try_object();
                dobj.reserve(sobj.size());
                for (auto [k, sv] : sobj) {
                    auto* child = dobj.ensure_node(k);
                    q.emplace_back(child, &sv);
                }
                break;
            }
            case DataKind::Array: {
                auto& darr = d->set_array();
                const auto& sarr = *s->try_array();
                (void)darr.ensure(sarr.size());
                for (std::size_t i = 0; i < sarr.size(); ++i) {
                    q.emplace_back(&darr.values[i], &sarr.values[i]);
                }
                break;
            }
            }
        }
    }

    template<class V2, class V1>
    [[nodiscard]] inline BasicData<V2> migrate_data(
        const BasicData<V1>& src,
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    ) {
        BasicData<V2> out(mr);
        migrate_data(out, src);
        return out;
    }

    // ==================== Clean Unified Type Aliases ====================

    using Data = BasicData<CacheValue>;
    using ConstableData = BasicData<ConstableValue>;
    using DataObject = Data::Object;
    using DataArray = Data::Array;

}

template<class ValueT>
struct std::formatter<alib0::BasicData<ValueT>, char> {
    template<class ParseContext>
    constexpr auto parse(ParseContext& ctx) { return ctx.begin(); }

    template<class FmtContext>
    typename FmtContext::iterator format(const alib0::BasicData<ValueT>& d, FmtContext& ctx) const {
        return std::format_to(ctx.out(), "{}", d.to_compact_string());
    }
};
