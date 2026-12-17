#pragma once

#include <alib0/log/config.h>
#include <alib0/log/targets.h>
#include <alib0/perf.h>
#include <alib0/storage/sparse_grid.h>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <limits>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace alib0::table {

    /// 列水平对齐模式
    enum class ColAlign : std::uint8_t {
        Left,
        Center,
        Right
    };

    /// 行垂直对齐模式
    enum class RowAlign : std::uint8_t {
        Top,
        Center,
        Bottom
    };

    /// 通用标签合并回调函数指针（Table 不感知具体 Tag 语义，仅按 category 委托给外部注册的合并策略；未注册时默认后者覆盖前者）
    using TagMergeFn = std::uint64_t(*)(std::uint64_t prev_payload, std::uint64_t next_payload) noexcept;

    /// UTF-8 字符串视觉行切片与终端列宽计算信息
    struct StringCalcInfo {
        std::pmr::vector<std::string_view> lines;
        std::pmr::vector<std::size_t> cols;
        std::size_t max_cols { 0 };

        explicit StringCalcInfo(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
            : lines(mem)
            , cols(mem) {}
    };

    /// 计算单行 UTF-8 文本在终端中的视觉列宽（支持 CJK、全角、Emoji、组合音标、ZWJ）
    [[nodiscard]] std::size_t calc_display_width(std::string_view sv) noexcept;

    /// 计算 UTF-8 字符串的逐行切片与视觉宽度
    [[nodiscard]] StringCalcInfo calc_string_dimensions(
        std::string_view sv,
        std::pmr::memory_resource* mem = std::pmr::get_default_resource()
    );

    /// 将任意宽度的边框模式串按视觉宽度重复并安全切片（Repeat + UTF-8 Slice + 尾差空格补齐），保证输出精确等于 target_width
    void fill_border_to_width(
        std::string_view pattern,
        std::size_t target_width,
        std::pmr::string& out
    );

    /// 表格边框字符、分隔符、内边距与默认对齐配置（完整支持不等宽边框）
    struct TableConfig {
        bool enable_lborder { true };
        bool enable_rborder { true };
        bool enable_top_border { true };
        bool enable_bottom_border { true };
        bool enable_mid_sep { true };
        bool enable_line_sep { true };

        std::string mid_column_sep { "│" };
        std::string line_sep { "─" };
        std::string mid_line_joint { "┼" };

        std::string lborder { "│" };
        std::string rborder { "│" };
        std::string lline_joint { "├" };
        std::string rline_joint { "┤" };

        std::string top_border { "─" };
        std::string top_joint { "┬" };
        std::string top_left { "╭" };
        std::string top_right { "╮" };

        std::string bottom_border { "─" };
        std::string bottom_joint { "┴" };
        std::string bottom_left { "╰" };
        std::string bottom_right { "╯" };

        std::size_t base_padding { 1 };
        bool wrap_new_line { false };
        ColAlign col_align { ColAlign::Left };
        RowAlign row_align { RowAlign::Top };

        static TableConfig unicode_rounded();
        static TableConfig unicode_box();
        static TableConfig double_line();
        static TableConfig modern_dot();
        static TableConfig markdown();
        static TableConfig minimal();
        static TableConfig ascii_classic();
    };

    /// 单元格 0-based 行列坐标
    struct Pos {
        std::uint32_t row { 0 };
        std::uint32_t col { 0 };

        constexpr auto operator<=>(const Pos& other) const noexcept {
            return std::tie(row, col) <=> std::tie(other.row, other.col);
        }

        constexpr bool operator==(const Pos& other) const noexcept {
            return row == other.row && col == other.col;
        }
    };

    struct PosCompare {
        constexpr bool operator()(const Pos& a, const Pos& b) const noexcept {
            return std::tie(a.row, a.col) < std::tie(b.row, b.col);
        }
    };

    namespace internal {

        /// 渲染期通用不透明标签合并器：完全不感知 Tag 语义，仅按 category 执行同位置合并、冗余状态消除与非默认态延续/恢复
        struct TagStreamMerger {
            static constexpr std::uint64_t kPayloadMask = (1ULL << 48) - 1ULL;

            struct CategoryState {
                std::uint16_t category { 0 };
                std::uint64_t default_payload { 0 };
                std::uint64_t active_payload { 0 };
                std::uint64_t pre_pos_payload { 0 };
                std::uint64_t last_emit_pos { std::numeric_limits<std::uint64_t>::max() };
                std::size_t last_emit_idx { std::numeric_limits<std::size_t>::max() };
                TagMergeFn merge_fn { nullptr };
                bool has_restore { false };
                bool has_active { false };
            };

            std::pmr::vector<CategoryState> states;

            explicit TagStreamMerger(std::pmr::memory_resource* mem)
                : states(mem) {}

            void register_merger(std::uint16_t category, TagMergeFn fn) {
                auto& st = get_or_add(category);
                st.merge_fn = fn;
            }

            void register_restore(const log_tag& tag) {
                auto& st = get_or_add(tag.category);
                st.default_payload = tag.payload & kPayloadMask;
                st.active_payload = st.default_payload;
                st.pre_pos_payload = st.default_payload;
                st.has_restore = true;
                st.has_active = true;
            }

            [[nodiscard]] static std::uint64_t apply_merge(
                TagMergeFn fn,
                std::uint64_t prev,
                std::uint64_t next
            ) noexcept {
                const std::uint64_t res = (fn != nullptr) ? fn(prev, next) : next;
                return res & kPayloadMask;
            }

            void emit(const LogCustomTag& incoming, std::pmr::vector<LogCustomTag>& out_tags) {
                if (!incoming.valid()) {
                    return;
                }
                const std::uint16_t cat = static_cast<std::uint16_t>(incoming.category);
                const std::uint64_t in_pos = incoming.get_pos();
                const std::uint64_t in_payload = static_cast<std::uint64_t>(incoming.payload);
                auto& st = get_or_add(cat);

                // 同偏移合并：与同位置刚发出的同分类标签合并，杜绝同偏移标签堆积
                if (st.last_emit_idx < out_tags.size() &&
                    st.last_emit_pos == in_pos &&
                    out_tags[st.last_emit_idx].category == cat &&
                    out_tags[st.last_emit_idx].get_pos() == in_pos) {
                    const std::uint64_t merged = apply_merge(st.merge_fn, st.active_payload, in_payload);
                    st.active_payload = merged;
                    if (st.has_active && merged == st.pre_pos_payload) {
                        // 合并后恰好抵消回本偏移前的激活态，直接消除
                        if (st.last_emit_idx + 1 == out_tags.size()) {
                            out_tags.pop_back();
                        } else {
                            out_tags.erase(out_tags.begin() + static_cast<std::ptrdiff_t>(st.last_emit_idx));
                            for (auto& other : states) {
                                if (other.last_emit_idx != std::numeric_limits<std::size_t>::max() &&
                                    other.last_emit_idx > st.last_emit_idx) {
                                    --other.last_emit_idx;
                                }
                            }
                        }
                        st.last_emit_idx = std::numeric_limits<std::size_t>::max();
                        st.last_emit_pos = std::numeric_limits<std::uint64_t>::max();
                    } else {
                        out_tags[st.last_emit_idx].payload = merged;
                    }
                    return;
                }

                // 不同偏移：增量合并；若合并后与当前激活态完全一致则丢弃
                const std::uint64_t next_state = st.has_active
                    ? apply_merge(st.merge_fn, st.active_payload, in_payload)
                    : (in_payload & kPayloadMask);
                if (st.has_active && next_state == st.active_payload) {
                    return;
                }

                st.pre_pos_payload = st.active_payload;
                st.active_payload = next_state;
                st.has_active = true;
                st.last_emit_pos = in_pos;
                st.last_emit_idx = out_tags.size();

                LogCustomTag out {};
                out.category = cat;
                out.payload = next_state;
                out.set_pos(in_pos);
                out_tags.push_back(out);
            }

            void emit_restore(std::uint64_t pos, std::pmr::vector<LogCustomTag>& out_tags) {
                for (const auto& st : states) {
                    if (!st.has_restore) {
                        continue;
                    }
                    if (st.has_active && st.active_payload != st.default_payload) {
                        LogCustomTag r {};
                        r.category = st.category;
                        r.payload = st.default_payload;
                        r.set_pos(pos);
                        emit(r, out_tags);
                    }
                }
            }

            /// 计算多行单元格在第 line_idx 行起始偏移前各分类的累计合并态，仅延续非默认态
            void emit_line_carry_over(
                const std::pmr::vector<LogCustomTag>& cell_tags,
                std::size_t line_start_pos,
                std::uint64_t base_offset,
                std::pmr::vector<LogCustomTag>& out_tags
            ) {
                if (line_start_pos == 0 || cell_tags.empty()) {
                    return;
                }

                struct CarryItem {
                    std::uint16_t category;
                    std::uint64_t payload;
                };
                std::pmr::vector<CarryItem> carried(states.get_allocator());

                for (const auto& tag : cell_tags) {
                    if (!tag.valid() || tag.get_pos() >= line_start_pos) {
                        continue;
                    }
                    const std::uint16_t cat = static_cast<std::uint16_t>(tag.category);
                    const auto& st = get_or_add(cat);
                    auto it = std::find_if(carried.begin(), carried.end(), [&](const CarryItem& item) {
                        return item.category == cat;
                    });
                    if (it == carried.end()) {
                        const std::uint64_t init = st.has_restore ? st.default_payload : 0ULL;
                        carried.push_back(CarryItem {
                            cat,
                            apply_merge(st.merge_fn, init, static_cast<std::uint64_t>(tag.payload))
                        });
                    } else {
                        it->payload = apply_merge(st.merge_fn, it->payload, static_cast<std::uint64_t>(tag.payload));
                    }
                }

                for (const auto& item : carried) {
                    const auto& st = get_or_add(item.category);
                    if (st.has_restore && item.payload == st.default_payload) {
                        continue;
                    }
                    LogCustomTag carry {};
                    carry.category = item.category;
                    carry.payload = item.payload;
                    carry.set_pos(base_offset);
                    emit(carry, out_tags);
                }
            }

        private:
            CategoryState& get_or_add(std::uint16_t category) {
                for (auto& st : states) {
                    if (st.category == category) {
                        return st;
                    }
                }
                auto& created = states.emplace_back();
                created.category = category;
                return created;
            }
        };

    } // namespace internal

    class Table;

    /// 表格单元格（纯文本缓冲 + 不透明 LogCustomTag 列表；不感知任何具体 Tag 语义）
    struct Cell {
        std::pmr::string cache_str;
        std::pmr::vector<LogCustomTag> tags;
        StringCalcInfo info;
        bool calced { false };
        std::optional<ColAlign> col_alignment;
        std::optional<RowAlign> row_alignment;

        explicit Cell(std::pmr::memory_resource* mem = std::pmr::get_default_resource())
            : cache_str(mem)
            , tags(mem)
            , info(mem) {}

        void clear() {
            cache_str.clear();
            tags.clear();
            calced = false;
        }

        Cell& align(ColAlign ca) noexcept {
            col_alignment = ca;
            return *this;
        }

        Cell& align(RowAlign ra) noexcept {
            row_alignment = ra;
            return *this;
        }

        Cell& align(ColAlign ca, RowAlign ra) noexcept {
            col_alignment = ca;
            row_alignment = ra;
            return *this;
        }

        [[nodiscard]] std::string_view view() const noexcept {
            return cache_str;
        }

        /// 注入不透明 log_tag（记录当前文本字节偏移）
        Cell& operator<<(log_tag tag) {
            LogCustomTag t {};
            t.category = tag.category;
            t.payload = tag.payload;
            t.set_pos(cache_str.size());
            tags.push_back(t);
            return *this;
        }

        /// 嵌套可变 Table
        Cell& operator<<(Table& inner_tbl);
        /// 嵌套只读 Table
        Cell& operator<<(const Table& inner_tbl);

        Cell& operator=(Table& inner_tbl) {
            clear();
            return (*this << inner_tbl);
        }

        Cell& operator=(const Table& inner_tbl) {
            clear();
            return (*this << inner_tbl);
        }

        template<class T>
            requires (
                !std::same_as<std::remove_cvref_t<T>, log_tag> &&
                !std::same_as<std::remove_cvref_t<T>, Table>
            )
        Cell& operator<<(T&& val) {
            if constexpr (std::convertible_to<T, std::string_view> && !std::same_as<std::remove_cvref_t<T>, std::nullptr_t>) {
                cache_str.append(std::string_view(val));
            } else if constexpr (requires(T&& v, std::pmr::string& s) { v.write_to_log(s); }) {
                val.write_to_log(cache_str);
            } else {
                std::format_to(std::back_inserter(cache_str), "{}", std::forward<T>(val));
            }
            calced = false;
            return *this;
        }
    };

    /// PMR 表格构建与排版渲染引擎（纯排版引擎：支持不等宽边框与不透明 LogCustomTag 透传/合并，不感知任何具体 Tag 语义）
    class Table {
    public:
        using data_t = alib0::SparseGrid2D<Cell, std::uint32_t>;

        struct TagMergerEntry {
            std::uint16_t category { 0 };
            TagMergeFn fn { nullptr };
        };

        TableConfig config;
        data_t cells;
        std::pmr::memory_resource* resource;
        std::optional<Cell> default_cell;

        std::size_t top_row { std::numeric_limits<std::size_t>::max() };
        std::size_t left_col { std::numeric_limits<std::size_t>::max() };
        std::size_t bottom_row { 0 };
        std::size_t right_col { 0 };
        bool view_fixed { false };

        std::pmr::vector<log_tag> restore_tags;
        std::pmr::vector<TagMergerEntry> tag_mergers;

        struct RowProxy {
            Table& tbl;
            std::uint32_t row;

            struct ColProxy {
                Table& tbl;
                std::uint32_t row;
                std::uint32_t col;

                [[nodiscard]] Cell& get() {
                    auto [ptr, _] = tbl.cells.try_emplace(row, col, tbl.resource);
                    return *ptr;
                }

                ColProxy& align(ColAlign ca) {
                    get().align(ca);
                    return *this;
                }

                ColProxy& align(RowAlign ra) {
                    get().align(ra);
                    return *this;
                }

                ColProxy& align(ColAlign ca, RowAlign ra) {
                    get().align(ca, ra);
                    return *this;
                }

                void clear() {
                    get().clear();
                }

                template<class T>
                ColProxy& operator<<(T&& val) {
                    get() << std::forward<T>(val);
                    return *this;
                }

                template<class T>
                ColProxy& operator=(T&& val) {
                    clear();
                    get() << std::forward<T>(val);
                    return *this;
                }
            };

            ColProxy operator[](std::uint32_t col) {
                if (!tbl.view_fixed) {
                    if (col < tbl.left_col) tbl.left_col = col;
                    if (col > tbl.right_col) tbl.right_col = col;
                }
                return ColProxy { tbl, row, col };
            }
        };

        explicit Table(
            TableConfig cfg = TableConfig::unicode_rounded(),
            std::pmr::memory_resource* mem = std::pmr::get_default_resource()
        )
            : config(std::move(cfg))
            , cells(mem)
            , resource(mem)
            , restore_tags(mem)
            , tag_mergers(mem) {
            // 默认注册 category=0 的复位哨兵 (0, 0)，对齐 alib5 约定；Table 本身不解释其语义
            add_restore_tag(log_tag(0, 0));
        }

        template<class Fn>
            requires std::invocable<Fn, Table&>
        explicit Table(
            Fn&& fn,
            TableConfig cfg = TableConfig::unicode_rounded(),
            std::pmr::memory_resource* mem = std::pmr::get_default_resource()
        )
            : Table(std::move(cfg), mem) {
            fn(*this);
        }

        RowProxy operator[](std::uint32_t row) {
            if (!view_fixed) {
                if (row < top_row) top_row = row;
                if (row > bottom_row) bottom_row = row;
            }
            return RowProxy { *this, row };
        }

        void set_view(
            std::uint32_t row,
            std::uint32_t col,
            std::uint32_t row_count,
            std::uint32_t col_count
        ) noexcept {
            if (row_count == 0 || col_count == 0) {
                top_row = std::numeric_limits<std::size_t>::max();
                left_col = std::numeric_limits<std::size_t>::max();
                bottom_row = 0;
                right_col = 0;
                view_fixed = true;
                return;
            }
            top_row = row;
            left_col = col;
            bottom_row = static_cast<std::size_t>(row) + row_count - 1;
            right_col = static_cast<std::size_t>(col) + col_count - 1;
            view_fixed = true;
        }

        void swap_rows(std::uint32_t r1, std::uint32_t r2);
        void swap_cols(std::uint32_t c1, std::uint32_t c2);

        /// 注册某分类的标签合并规则（例如 Console 场景可按需注册 &alib0::lot::merge_color_payload）
        void register_tag_merger(std::uint16_t category, TagMergeFn fn) {
            for (auto& entry : tag_mergers) {
                if (entry.category == category) {
                    entry.fn = fn;
                    return;
                }
            }
            tag_mergers.push_back(TagMergerEntry { category, fn });
        }

        /// 注册单元格末尾的恢复标签（同分类会覆盖旧值）
        void add_restore_tag(log_tag tag) {
            for (auto& existing : restore_tags) {
                if (existing.category == tag.category) {
                    existing.payload = tag.payload;
                    return;
                }
            }
            restore_tags.push_back(tag);
        }

        /// 渲染为纯文本字符串
        [[nodiscard]] std::pmr::string str(std::pmr::memory_resource* mem = nullptr) const {
            if (!mem) mem = resource;
            std::pmr::string buf(mem);
            struct StringContext {
                std::pmr::string& s;
                void append(std::string_view sv) { s.append(sv); }
            } ctx { buf };
            const_cast<Table*>(this)->render_into_context(ctx);
            return buf;
        }

        /// 追加纯文本渲染结果到支持 append() 的目标
        template<class Target>
        void write_to_log(Target& tg) const {
            tg.append(str());
        }

        /// StreamedContext 适配器（同步透传文本与合并后的 LogCustomTag）
        template<class CTX>
        CTX&& self_forward(CTX&& ctx) const {
            const_cast<Table*>(this)->render_into_context(ctx);
            return std::move(ctx);
        }

        /// 核心渲染引擎：支持不等宽边框自动对齐（Repeat + Slice + Pad）与不透明 LogCustomTag 合并透传
        template<class CTX>
        void render_into_context(CTX& ctx) {
            if (cells.empty()) return;
            if (right_col < left_col || bottom_row < top_row) return;

            const auto access_row = [this](std::size_t r) noexcept -> std::size_t { return r - top_row; };
            const auto access_col = [this](std::size_t c) noexcept -> std::size_t { return c - left_col; };

            const std::size_t total_rows = access_row(bottom_row) + 1;
            const std::size_t total_cols = access_col(right_col) + 1;

            std::pmr::vector<std::size_t> col_widths(total_cols, 0, resource);
            std::pmr::vector<std::size_t> row_heights(total_rows, 0, resource);

            // 1. 预处理所有视口内单元格的视觉尺寸（Hive 位图线性扫描，缓存友好）
            cells.for_each([&](data_t::Entry& entry) {
                const std::uint32_t row = entry.x();
                const std::uint32_t col = entry.y();
                if (row < top_row || row > bottom_row) return;
                if (col < left_col || col > right_col) return;

                Cell& cell = entry.value;
                if (!cell.calced) {
                    cell.info = calc_string_dimensions(cell.view(), resource);
                    cell.calced = true;
                }

                const std::size_t c_idx = access_col(col);
                const std::size_t r_idx = access_row(row);
                col_widths[c_idx] = std::max(col_widths[c_idx], cell.info.max_cols);
                row_heights[r_idx] = std::max(row_heights[r_idx], cell.info.lines.size());
            });

            std::pmr::vector<std::size_t> active_cols(resource);
            active_cols.reserve(total_cols);
            for (std::size_t c = 0; c < total_cols; ++c) {
                if (col_widths[c] > 0) {
                    active_cols.push_back(c);
                }
            }
            if (active_cols.empty()) {
                return;
            }

            for (auto& h : row_heights) {
                if (h == 0) h = 1;
            }

            // 2. 计算不等宽边框与连接符的对齐槽宽
            const std::size_t w_lborder      = config.enable_lborder ? calc_display_width(config.lborder) : 0;
            const std::size_t w_top_left     = (config.enable_lborder && config.enable_top_border) ? calc_display_width(config.top_left) : 0;
            const std::size_t w_lline_joint  = (config.enable_lborder && config.enable_line_sep && total_rows > 1) ? calc_display_width(config.lline_joint) : 0;
            const std::size_t w_bottom_left  = (config.enable_lborder && config.enable_bottom_border) ? calc_display_width(config.bottom_left) : 0;
            const std::size_t left_slot_w    = std::max({ w_lborder, w_top_left, w_lline_joint, w_bottom_left });

            const std::size_t w_rborder      = config.enable_rborder ? calc_display_width(config.rborder) : 0;
            const std::size_t w_top_right    = (config.enable_rborder && config.enable_top_border) ? calc_display_width(config.top_right) : 0;
            const std::size_t w_rline_joint  = (config.enable_rborder && config.enable_line_sep && total_rows > 1) ? calc_display_width(config.rline_joint) : 0;
            const std::size_t w_bottom_right = (config.enable_rborder && config.enable_bottom_border) ? calc_display_width(config.bottom_right) : 0;
            const std::size_t right_slot_w   = std::max({ w_rborder, w_top_right, w_rline_joint, w_bottom_right });

            const bool has_mid = config.enable_mid_sep && active_cols.size() > 1;
            const std::size_t w_mid_sep      = has_mid ? calc_display_width(config.mid_column_sep) : 0;
            const std::size_t w_top_joint    = (has_mid && config.enable_top_border) ? calc_display_width(config.top_joint) : 0;
            const std::size_t w_mid_joint    = (has_mid && config.enable_line_sep && total_rows > 1) ? calc_display_width(config.mid_line_joint) : 0;
            const std::size_t w_bottom_joint = (has_mid && config.enable_bottom_border) ? calc_display_width(config.bottom_joint) : 0;
            const std::size_t mid_slot_w     = std::max({ w_mid_sep, w_top_joint, w_mid_joint, w_bottom_joint });

            std::pmr::string space_scratch(64, ' ', resource);
            std::pmr::string border_scratch(resource);

            const auto make_spaces = [&](std::size_t count) -> std::string_view {
                if (count == 0) return {};
                if (count > space_scratch.size()) {
                    space_scratch.resize(count, ' ');
                }
                return std::string_view(space_scratch.data(), count);
            };

            const auto append_chunk = [&](std::string_view s) {
                if (s.empty()) return;
                if constexpr (requires { ctx.cache_str.append(s); }) {
                    ctx.cache_str.append(s);
                } else if constexpr (requires { ctx.append(s); }) {
                    ctx.append(s);
                } else {
                    std::move(ctx) << s;
                }
            };

            const auto emit_hborder = [&](std::string_view pattern, std::size_t width) {
                if (width == 0) return;
                fill_border_to_width(pattern, width, border_scratch);
                append_chunk(border_scratch);
            };

            const auto emit_aligned_glyph = [&](
                std::string_view glyph,
                std::size_t glyph_w,
                std::size_t slot_w,
                std::string_view fill_pat,
                int align_mode
            ) {
                if (slot_w == 0) return;
                if (glyph_w >= slot_w) {
                    append_chunk(glyph);
                    return;
                }
                const std::size_t deficit = slot_w - glyph_w;
                if (align_mode == 0) {
                    append_chunk(glyph);
                    emit_hborder(fill_pat, deficit);
                } else if (align_mode == 2) {
                    emit_hborder(fill_pat, deficit);
                    append_chunk(glyph);
                } else {
                    const std::size_t left_pad = deficit / 2;
                    const std::size_t right_pad = deficit - left_pad;
                    emit_hborder(fill_pat, left_pad);
                    append_chunk(glyph);
                    emit_hborder(fill_pat, right_pad);
                }
            };

            // 预构造通用标签合并器（仅当 ctx 支持 tags 向量时启用）
            internal::TagStreamMerger tag_merger(resource);
            if constexpr (requires { ctx.tags; ctx.cache_str; }) {
                for (const auto& entry : tag_mergers) {
                    tag_merger.register_merger(entry.category, entry.fn);
                }
                for (const auto& rtag : restore_tags) {
                    tag_merger.register_restore(rtag);
                }
            }

            // 3. 顶部边框
            if (config.enable_top_border) {
                if (config.enable_lborder) {
                    emit_aligned_glyph(config.top_left, w_top_left, left_slot_w, config.top_border, 0);
                }
                for (std::size_t ai = 0; ai < active_cols.size(); ++ai) {
                    const std::size_t c = active_cols[ai];
                    const std::size_t seg_w = col_widths[c] + 2 * config.base_padding;
                    emit_hborder(config.top_border, seg_w);
                    if (config.enable_mid_sep && ai + 1 != active_cols.size()) {
                        emit_aligned_glyph(config.top_joint, w_top_joint, mid_slot_w, config.top_border, 1);
                    }
                }
                if (config.enable_rborder) {
                    emit_aligned_glyph(config.top_right, w_top_right, right_slot_w, config.top_border, 2);
                }
                append_chunk("\n");
            }

            // 4. 预构建复用的边框与行间分隔线字符串（避免每行每列重复解码 UTF-8 与拼接）
            auto build_aligned_str = [&](
                std::string_view glyph,
                std::size_t glyph_w,
                std::size_t slot_w,
                std::string_view fill_pat,
                int align_mode
            ) -> std::pmr::string {
                std::pmr::string out(resource);
                if (slot_w == 0) return out;
                if (glyph_w >= slot_w) {
                    out.append(glyph);
                    return out;
                }
                const std::size_t deficit = slot_w - glyph_w;
                if (align_mode == 0) {
                    out.append(glyph);
                    fill_border_to_width(fill_pat, deficit, border_scratch);
                    out.append(border_scratch);
                } else if (align_mode == 2) {
                    fill_border_to_width(fill_pat, deficit, border_scratch);
                    out.append(border_scratch);
                    out.append(glyph);
                } else {
                    const std::size_t left_pad = deficit / 2;
                    const std::size_t right_pad = deficit - left_pad;
                    fill_border_to_width(fill_pat, left_pad, border_scratch);
                    out.append(border_scratch);
                    out.append(glyph);
                    fill_border_to_width(fill_pat, right_pad, border_scratch);
                    out.append(border_scratch);
                }
                return out;
            };

            const std::pmr::string cached_lborder = config.enable_lborder
                ? build_aligned_str(config.lborder, w_lborder, left_slot_w, " ", 0)
                : std::pmr::string(resource);
            const std::pmr::string cached_rborder = config.enable_rborder
                ? build_aligned_str(config.rborder, w_rborder, right_slot_w, " ", 2)
                : std::pmr::string(resource);
            const std::pmr::string cached_mid_sep = (config.enable_mid_sep && active_cols.size() > 1)
                ? build_aligned_str(config.mid_column_sep, w_mid_sep, mid_slot_w, " ", 1)
                : std::pmr::string(resource);
            const std::pmr::string cached_pad(config.base_padding, ' ', resource);

            std::pmr::string cached_line_sep(resource);
            if (config.enable_line_sep && total_rows > 1) {
                if (config.enable_lborder) {
                    cached_line_sep.append(build_aligned_str(config.lline_joint, w_lline_joint, left_slot_w, config.line_sep, 0));
                }
                const std::pmr::string cached_mid_joint = (config.enable_mid_sep && active_cols.size() > 1)
                    ? build_aligned_str(config.mid_line_joint, w_mid_joint, mid_slot_w, config.line_sep, 1)
                    : std::pmr::string(resource);
                for (std::size_t ai = 0; ai < active_cols.size(); ++ai) {
                    const std::size_t c = active_cols[ai];
                    const std::size_t seg_w = col_widths[c] + 2 * config.base_padding;
                    fill_border_to_width(config.line_sep, seg_w, border_scratch);
                    cached_line_sep.append(border_scratch);
                    if (config.enable_mid_sep && ai + 1 != active_cols.size()) {
                        cached_line_sep.append(cached_mid_joint);
                    }
                }
                if (config.enable_rborder) {
                    cached_line_sep.append(build_aligned_str(config.rline_joint, w_rline_joint, right_slot_w, config.line_sep, 2));
                }
                cached_line_sep.push_back('\n');
            }

            // 数据行与行间分隔线（每行一次性缓存 Cell* 指针，多行折行零查表）
            std::pmr::vector<Cell*> row_cells(active_cols.size(), nullptr, resource);
            for (std::size_t r = 0; r < total_rows; ++r) {
                const std::uint32_t actual_row = static_cast<std::uint32_t>(top_row + r);
                const std::size_t line_count = row_heights[r];

                for (std::size_t ai = 0; ai < active_cols.size(); ++ai) {
                    const std::uint32_t actual_col = static_cast<std::uint32_t>(left_col + active_cols[ai]);
                    row_cells[ai] = cells.find(actual_row, actual_col);
                }

                for (std::size_t l = 0; l < line_count; ++l) {
                    if (!cached_lborder.empty()) {
                        append_chunk(cached_lborder);
                    }

                    for (std::size_t ai = 0; ai < active_cols.size(); ++ai) {
                        const std::size_t c = active_cols[ai];
                        const std::size_t col_w = col_widths[c];

                        append_chunk(cached_pad);

                        if (Cell* cell_ptr = row_cells[ai]) {
                            auto& cell = *cell_ptr;
                            const RowAlign r_align = cell.row_alignment.value_or(config.row_align);
                            const ColAlign c_align = cell.col_alignment.value_or(config.col_align);

                            std::size_t start_l = 0;
                            std::size_t end_l = cell.info.lines.size();
                            if (r_align == RowAlign::Bottom) {
                                start_l = line_count - cell.info.lines.size();
                                end_l = line_count;
                            } else if (r_align == RowAlign::Center) {
                                start_l = (line_count - cell.info.lines.size()) / 2;
                                end_l = start_l + cell.info.lines.size();
                            }

                            if (l >= start_l && l < end_l) {
                                const std::size_t line_idx = l - start_l;
                                const std::string_view text_line = cell.info.lines[line_idx];
                                const std::size_t text_w = cell.info.cols[line_idx];

                                std::size_t space_left = 0;
                                std::size_t space_right = (col_w >= text_w) ? (col_w - text_w) : 0;

                                if (c_align == ColAlign::Center) {
                                    space_left = space_right / 2;
                                    space_right -= space_left;
                                } else if (c_align == ColAlign::Right) {
                                    space_left = space_right;
                                    space_right = 0;
                                }

                                if (space_left > 0) append_chunk(make_spaces(space_left));

                                // 映射并合并不透明 LogCustomTag（避免嵌套表格标签指数爆炸）
                                if constexpr (requires { ctx.tags; ctx.cache_str; }) {
                                    if (!cell.tags.empty()) {
                                        std::size_t line_start_pos = 0;
                                        for (std::size_t li = 0; li < line_idx; ++li) {
                                            line_start_pos += cell.info.lines[li].size() + 1;
                                        }
                                        const std::size_t line_end_pos = line_start_pos + text_line.size();
                                        const std::uint64_t base_offset = static_cast<std::uint64_t>(ctx.cache_str.size());

                                        tag_merger.emit_line_carry_over(cell.tags, line_start_pos, base_offset, ctx.tags);

                                        for (const auto& tag : cell.tags) {
                                            if (!tag.valid()) continue;
                                            const std::size_t tpos = static_cast<std::size_t>(tag.get_pos());
                                            if (tpos >= line_start_pos && tpos <= line_end_pos) {
                                                LogCustomTag mapped = tag;
                                                mapped.set_pos(base_offset + (tpos - line_start_pos));
                                                tag_merger.emit(mapped, ctx.tags);
                                            }
                                        }
                                    }
                                }

                                append_chunk(text_line);

                                if constexpr (requires { ctx.tags; ctx.cache_str; }) {
                                    if (!cell.tags.empty()) {
                                        tag_merger.emit_restore(static_cast<std::uint64_t>(ctx.cache_str.size()), ctx.tags);
                                    }
                                }

                                if (space_right > 0) append_chunk(make_spaces(space_right));
                            } else {
                                append_chunk(make_spaces(col_w));
                            }
                        } else {
                            append_chunk(make_spaces(col_w));
                        }

                        append_chunk(cached_pad);

                        if (ai + 1 < active_cols.size()) {
                            if (!cached_mid_sep.empty()) {
                                append_chunk(cached_mid_sep);
                            }
                        } else {
                            if (!cached_rborder.empty()) {
                                append_chunk(cached_rborder);
                            }
                        }
                    }
                    append_chunk("\n");
                }

                // 行间分隔线（直接复用预构建整行字符串）
                if (!cached_line_sep.empty() && r + 1 < total_rows) {
                    append_chunk(cached_line_sep);
                }
            }

            // 5. 底部边框
            if (config.enable_bottom_border) {
                if (config.enable_lborder) {
                    emit_aligned_glyph(config.bottom_left, w_bottom_left, left_slot_w, config.bottom_border, 0);
                }
                for (std::size_t ai = 0; ai < active_cols.size(); ++ai) {
                    const std::size_t c = active_cols[ai];
                    const std::size_t seg_w = col_widths[c] + 2 * config.base_padding;
                    emit_hborder(config.bottom_border, seg_w);
                    if (config.enable_mid_sep && ai + 1 != active_cols.size()) {
                        emit_aligned_glyph(config.bottom_joint, w_bottom_joint, mid_slot_w, config.bottom_border, 1);
                    }
                }
                if (config.enable_rborder) {
                    emit_aligned_glyph(config.bottom_right, w_bottom_right, right_slot_w, config.bottom_border, 2);
                }
                if (config.wrap_new_line) {
                    append_chunk("\n");
                }
            }
        }
    };

    inline Cell& Cell::operator<<(Table& inner_tbl) {
        struct CellContext {
            Cell& cell;
            std::pmr::string& cache_str;
            std::pmr::vector<LogCustomTag>& tags;

            void append(std::string_view sv) { cell.cache_str.append(sv); }
        } ctx { *this, cache_str, tags };
        inner_tbl.render_into_context(ctx);
        calced = false;
        return *this;
    }

    inline Cell& Cell::operator<<(const Table& inner_tbl) {
        return (*this << const_cast<Table&>(inner_tbl));
    }

    // ==================== 基准测试结果表格生成助手 ====================

    namespace internal {

        [[nodiscard]] inline std::string format_elapse(double ms, std::size_t precision = 3) {
            const auto [val, unit] = alib0::normalize_elapse(ms);
            return std::format("{:.{}f} {}", val, precision, unit);
        }

    } // namespace internal

    template<class Fn = std::nullptr_t, class ForwardFn = std::nullptr_t>
    [[nodiscard]] inline Table make_table(
        const std::vector<alib0::BenchmarkResults>& results,
        Fn&& fn = nullptr,
        ForwardFn&& ifwd = nullptr,
        TableConfig cfg = TableConfig::unicode_rounded(),
        std::pmr::memory_resource* mem = std::pmr::get_default_resource()
    ) {
        Table table(std::move(cfg), mem);
        table.config.col_align = ColAlign::Center;
        table.config.row_align = RowAlign::Center;
        table.register_tag_merger(0, &alib0::lot::merge_color_payload);

        if (results.empty()) return table;

        table[0][0] << alib0::lot::color(alib0::lot::Color::Blue, alib0::lot::Color::None, alib0::lot::Style::Bold) << "Test";
        table[0][1] << "TimeCost";
        table[0][2] << "RunTimes";
        table[0][3] << "Average";
        table[0][4] << "ShortestAvg";
        table[0][5] << "LongestAvg";
        table[0][6] << "Stddev";
        table[0][7] << "CV";

        std::uint32_t current_row = 1;
        for (const auto& r : results) {
            if (r.results.empty()) continue;
            const auto info = r.calculate();

            table[current_row][0] << alib0::lot::color(alib0::lot::Color::Blue) << r.m_name;
            table[current_row][1] << internal::format_elapse(info.sum, r.m_precision);
            table[current_row][2] << info.times;
            table[current_row][3] << internal::format_elapse(info.global_aver, r.m_precision);
            table[current_row][4] << internal::format_elapse(info.shortest_avg, r.m_precision);
            table[current_row][5] << internal::format_elapse(info.longest_avg, r.m_precision);
            table[current_row][6] << std::format("{:.{}f}", info.stddev, r.m_precision);
            table[current_row][7] << std::format("{:.2f}%", info.cv);
            ++current_row;
        }

        if constexpr (std::invocable<ForwardFn, Table&>) {
            ifwd(table);
        }
        if constexpr (std::invocable<Fn, Table&>) {
            fn(table);
        }
        return table;
    }

    template<class Fn = std::nullptr_t>
    [[nodiscard]] inline Table make_table(
        const alib0::BenchmarkResults& result,
        Fn&& fn = nullptr,
        TableConfig cfg = TableConfig::unicode_rounded(),
        std::pmr::memory_resource* mem = std::pmr::get_default_resource()
    ) {
        std::vector<alib0::BenchmarkResults> vec { result };
        return make_table(vec, std::forward<Fn>(fn), nullptr, std::move(cfg), mem);
    }

    template<class Fn = std::nullptr_t>
    [[nodiscard]] inline Table make_table_compare(
        const alib0::BenchmarkResults& a,
        const alib0::BenchmarkResults& b,
        Fn&& fn = nullptr,
        TableConfig cfg = TableConfig::unicode_rounded(),
        std::pmr::memory_resource* mem = std::pmr::get_default_resource()
    ) {
        std::vector<alib0::BenchmarkResults> results { a, b };
        return make_table(
            results,
            std::forward<Fn>(fn),
            [&](Table& tbl) {
                const auto calc_a = a.calculate();
                const auto calc_b = b.calculate();

                constexpr std::uint32_t diff_row = 3;
                tbl[diff_row][0] << alib0::lot::color(alib0::lot::Color::Cyan, alib0::lot::Color::None, alib0::lot::Style::Bold)
                                 << "Relative Diff (A vs B)";
                tbl[diff_row][1] << "-";
                tbl[diff_row][2] << "-";

                const auto format_diff = [](double val_a, double val_b) -> std::string {
                    if (val_b == 0.0) return "-";
                    const double rel = (1.0 - (val_a / val_b)) * 100.0;
                    return std::format("{:+.2f}%", rel);
                };

                tbl[diff_row][3] << format_diff(calc_a.global_aver, calc_b.global_aver);
                tbl[diff_row][4] << format_diff(calc_a.shortest_avg, calc_b.shortest_avg);
                tbl[diff_row][5] << format_diff(calc_a.longest_avg, calc_b.longest_avg);
                tbl[diff_row][6] << "-";
                tbl[diff_row][7] << format_diff(calc_a.cv, calc_b.cv);
            },
            std::move(cfg),
            mem
        );
    }

    template<std::uint32_t Times = 1000, std::uint32_t Turns = 10, class Fn1, class Fn2, class Fn = std::nullptr_t>
    [[nodiscard]] inline Table make_table_compare_bench(
        std::string_view name1,
        Fn1&& fn1,
        std::string_view name2,
        Fn2&& fn2,
        Fn&& fn = nullptr,
        TableConfig cfg = TableConfig::unicode_rounded(),
        std::pmr::memory_resource* mem = std::pmr::get_default_resource()
    ) {
        const auto res1 = alib0::bench(name1, Times, Turns, std::forward<Fn1>(fn1));
        const auto res2 = alib0::bench(name2, Times, Turns, std::forward<Fn2>(fn2));
        return make_table_compare(res1, res2, std::forward<Fn>(fn), std::move(cfg), mem);
    }

} // namespace alib0::table

namespace alib0 {
    using Table = alib0::table::Table;
    using TableConfig = alib0::table::TableConfig;
}

template<>
struct std::formatter<alib0::table::Table, char> : std::formatter<std::string_view, char> {
    auto format(const alib0::table::Table& tbl, std::format_context& ctx) const {
        const auto s = tbl.str();
        return std::formatter<std::string_view, char>::format(s, ctx);
    }
};
