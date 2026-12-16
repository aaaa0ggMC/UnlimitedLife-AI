#pragma once

#include <ave0/image/pixels.h>

#include <alib0/storage/sparse_grid.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace ave0 {

    /// Canvas 导出/估算模式（对齐 alib0::table::Table 的空白裁剪理念）
    enum class SaveOption : u8 {
        Full = 0, ///< 导出完整包围盒（或固定视口），中间未写入的空白行列与未分配 chunk 均按 fill_color 填充
        Clip = 1  ///< 仅保留有数据的有效行与有效列：横竖均无数据的空行/空列（含中间空白带）直接裁剪拼合
    };

    /// Canvas 导出尺寸估算结果
    struct CanvasExtent {
        u32 width { 0 };
        u32 height { 0 };

        [[nodiscard]] constexpr bool empty() const noexcept {
            return width == 0 || height == 0;
        }
    };

    /// Canvas 像素级包围盒（闭区间 [min_x, max_x] x [min_y, max_y]）
    struct CanvasBounds {
        i32 min_x { 0 };
        i32 max_x { 0 };
        i32 min_y { 0 };
        i32 max_y { 0 };
        bool valid { false };

        [[nodiscard]] constexpr u64 width() const noexcept {
            return valid ? static_cast<u64>(static_cast<i64>(max_x) - static_cast<i64>(min_x) + 1) : 0;
        }
        [[nodiscard]] constexpr u64 height() const noexcept {
            return valid ? static_cast<u64>(static_cast<i64>(max_y) - static_cast<i64>(min_y) + 1) : 0;
        }
    };

    /// Canvas 脏区域通知矩形（闭区间 [min_x, max_x] x [min_y, max_y]）
    struct CanvasDirtyRect {
        i32 min_x { 0 };
        i32 max_x { 0 };
        i32 min_y { 0 };
        i32 max_y { 0 };
    };

    /// Canvas 变更观察者接口（供 strokes::Painter 等外部工具维护闭包/区域缓存）
    struct CanvasObserver {
        virtual ~CanvasObserver() = default;
        virtual void on_canvas_dirty(const CanvasDirtyRect& rect, u64 generation) noexcept = 0;
        virtual void on_canvas_clear(u64 generation) noexcept = 0;
        virtual void on_canvas_destroyed() noexcept {}
    };

    /// Canvas 构造与安全上限配置
    struct CanvasConfig {
        u32 chunk_size { 256 };                           ///< 单个 chunk 边长（像素，默认 256x256）
        u32 channels { 4 };                               ///< 通道数（1..4，默认 RGBA）
        std::array<u8, 4> fill_color { 0, 0, 0, 0 };      ///< 空白区域默认填充色
        usize max_chunks { 4096 };                        ///< 允许分配的最大 chunk 数量上限（防无限绘制 OOM）
        u64 max_export_bytes { 512ULL * 1024ULL * 1024ULL }; ///< 导出为连续 Pixels 时的最大字节上限（默认 512 MiB）
    };

    /// 无限分块 CPU 2D 画布（零 Vulkan 依赖，底层基于 alib0::SparseGrid2D<Chunk, i32> + ave0::Pixels）
    /// - 支持任意有符号正负坐标 `canvas[x][y].r / .g / .b / .a` 与 `.set(r, g, b, a)`
    /// - 读未分配区域不分配内存（直接返回 fill_color）；写时按需分配 chunk（受 max_chunks 保护）
    /// - 支持 `blit(x, y, pixels)` 跨 chunk 贴图（可配合 `ave0::Image::to_pixels()` 将 GPU 渲染结果贴入画布）
    /// - 支持 `estimate_extent` / `estimate_size` / `to_pixels` / `save`（`SaveOption::Full` 与 `SaveOption::Clip`）
    class Canvas {
    public:
        struct Chunk {
            Pixels pixels;
            std::vector<u64> occupied; ///< 1-bit/像素写入标记位图（精确区分未写入与同色写入）
            u32 occupied_count { 0 };
            u64 version { 0 };

            Chunk(u32 chunk_size, u32 channels, std::array<u8, 4> fill_color);

            [[nodiscard]] inline bool is_occupied(u32 idx) const noexcept {
                return ((occupied[idx >> 6] >> (idx & 63u)) & 1ULL) != 0;
            }
            inline void mark_occupied(u32 idx) noexcept {
                const u64 mask = 1ULL << (idx & 63u);
                if ((occupied[idx >> 6] & mask) == 0) {
                    occupied[idx >> 6] |= mask;
                    ++occupied_count;
                }
            }
            inline void clear_occupied(u32 idx) noexcept {
                const u64 mask = 1ULL << (idx & 63u);
                if ((occupied[idx >> 6] & mask) != 0) {
                    occupied[idx >> 6] &= ~mask;
                    --occupied_count;
                }
            }
        };

        /// 惰性通道代理：读取不触发 chunk 分配，写入按需分配 chunk 并标记 occupied
        struct ChannelProxy {
            Canvas* owner { nullptr };
            i32 x { 0 };
            i32 y { 0 };
            u32 channel { 0 };

            ChannelProxy& operator=(u8 v);
            [[nodiscard]] operator u8() const noexcept;
        };

        struct ConstChannelProxy {
            const Canvas* owner { nullptr };
            i32 x { 0 };
            i32 y { 0 };
            u32 channel { 0 };

            [[nodiscard]] operator u8() const noexcept;
        };

        /// 可变像素代理（支持 `canvas[x][y].r = 255;`、`canvas[x][y].set(r, g, b, a)`）
        struct PixelProxy {
            ChannelProxy r;
            ChannelProxy g;
            ChannelProxy b;
            ChannelProxy a;

            void set(u8 rv, u8 gv = 0, u8 bv = 0, u8 av = 255);
            void erase() noexcept;
            [[nodiscard]] bool has_pixel() const noexcept;
        };

        /// 只读像素代理
        struct ConstPixelProxy {
            ConstChannelProxy r;
            ConstChannelProxy g;
            ConstChannelProxy b;
            ConstChannelProxy a;

            [[nodiscard]] bool has_pixel() const noexcept;
        };

        struct ColumnProxy {
            Canvas* owner { nullptr };
            i32 x { 0 };

            [[nodiscard]] inline PixelProxy operator[](i32 y) noexcept {
                return owner->pixel(x, y);
            }
        };

        struct ConstColumnProxy {
            const Canvas* owner { nullptr };
            i32 x { 0 };

            [[nodiscard]] inline ConstPixelProxy operator[](i32 y) const noexcept {
                return owner->pixel(x, y);
            }
        };

        explicit Canvas(CanvasConfig cfg = CanvasConfig{});
        ~Canvas() noexcept;

        Canvas(const Canvas&) = delete;
        Canvas& operator=(const Canvas&) = delete;
        Canvas(Canvas&&) noexcept = default;
        Canvas& operator=(Canvas&&) noexcept = default;

        /// 注册/注销变更观察者（Canvas 析构前会自动回调 on_canvas_destroyed 防止悬垂）
        void add_observer(CanvasObserver* observer);
        void remove_observer(CanvasObserver* observer) noexcept;
        [[nodiscard]] inline u64 generation() const noexcept { return m_generation; }

        [[nodiscard]] inline u32 chunk_size() const noexcept { return m_cfg.chunk_size; }
        [[nodiscard]] inline u32 channels() const noexcept { return m_cfg.channels; }
        [[nodiscard]] inline std::array<u8, 4> fill_color() const noexcept { return m_cfg.fill_color; }
        [[nodiscard]] inline usize max_chunks() const noexcept { return m_cfg.max_chunks; }
        [[nodiscard]] inline u64 max_export_bytes() const noexcept { return m_cfg.max_export_bytes; }
        [[nodiscard]] inline usize chunk_count() const noexcept { return m_chunks.size(); }
        [[nodiscard]] inline bool empty() const noexcept { return m_occupied_pixels == 0; }
        [[nodiscard]] inline u64 pixel_count() const noexcept { return m_occupied_pixels; }

        inline void set_fill_color(u8 r, u8 g, u8 b, u8 a = 255) noexcept {
            const std::array<u8, 4> next { r, g, b, a };
            if (next != m_cfg.fill_color) {
                m_cfg.fill_color = next;
                if (!m_chunks.empty()) m_fill_changed = true;
            }
        }
        inline void set_max_chunks(usize limit) noexcept { m_cfg.max_chunks = limit; }
        inline void set_max_export_bytes(u64 limit) noexcept { m_cfg.max_export_bytes = limit; }

        /// 固定导出视口（对齐 alib0::table::Table::set_view）
        inline void set_view(i32 x, i32 y, u32 width, u32 height) noexcept {
            m_view_fixed = true;
            m_view_x = x;
            m_view_y = y;
            m_view_w = width;
            m_view_h = height;
        }

        inline void reset_view() noexcept {
            m_view_fixed = false;
            m_view_x = 0;
            m_view_y = 0;
            m_view_w = 0;
            m_view_h = 0;
        }

        [[nodiscard]] inline bool has_view() const noexcept { return m_view_fixed; }

        [[nodiscard]] inline ColumnProxy operator[](i32 x) noexcept {
            return ColumnProxy { this, x };
        }
        [[nodiscard]] inline ConstColumnProxy operator[](i32 x) const noexcept {
            return ConstColumnProxy { this, x };
        }

        [[nodiscard]] inline PixelProxy pixel(i32 x, i32 y) noexcept {
            return PixelProxy {
                .r = ChannelProxy { this, x, y, 0 },
                .g = ChannelProxy { this, x, y, 1 },
                .b = ChannelProxy { this, x, y, 2 },
                .a = ChannelProxy { this, x, y, 3 }
            };
        }

        [[nodiscard]] inline ConstPixelProxy pixel(i32 x, i32 y) const noexcept {
            return ConstPixelProxy {
                .r = ConstChannelProxy { this, x, y, 0 },
                .g = ConstChannelProxy { this, x, y, 1 },
                .b = ConstChannelProxy { this, x, y, 2 },
                .a = ConstChannelProxy { this, x, y, 3 }
            };
        }

        /// 单像素直接读写与擦除
        [[nodiscard]] u8 get_channel(i32 x, i32 y, u32 ch) const noexcept;
        bool set_channel(i32 x, i32 y, u32 ch, u8 value);
        bool set_pixel(i32 x, i32 y, u8 r, u8 g = 0, u8 b = 0, u8 a = 255);
        void erase_pixel(i32 x, i32 y) noexcept;
        [[nodiscard]] bool has_pixel(i32 x, i32 y) const noexcept;

        /// 批量绘制：矩形填充 / 矩形擦除 / 跨 chunk 贴图（可将 GPU 回读的 Pixels 直接贴到任意正负坐标）
        bool fill_rect(i32 x, i32 y, u32 width, u32 height, u8 r, u8 g = 0, u8 b = 0, u8 a = 255);
        void clear_rect(i32 x, i32 y, u32 width, u32 height) noexcept;
        bool blit(i32 dst_x, i32 dst_y, const Pixels& src, bool skip_transparent = false);

        /// 清空画布（释放所有 chunk）
        void clear() noexcept;

        /// 查询已写入像素的精确包围盒（未设 view 时为全画布，设了 view 时仍返回真实绘制包围盒）
        [[nodiscard]] CanvasBounds bounds() const noexcept;

        /// 估算导出后的逻辑像素宽高（SaveOption::Full / SaveOption::Clip）
        [[nodiscard]] CanvasExtent estimate_extent(SaveOption opt = SaveOption::Full) const;

        /// 估算导出后的原始未压缩像素字节数（width * height * channels）
        [[nodiscard]] u64 estimate_size(SaveOption opt = SaveOption::Full) const;

        /// 栅格化为连续 CPU `ave0::Pixels`（超出 max_export_bytes 时通过 Reporter 报错并返回空 Pixels）
        [[nodiscard]] Pixels to_pixels(
            SaveOption opt = SaveOption::Full,
            alib0::Reporter rep = alib0::Reporter::silent()
        ) const;

        /// 直接编码导出为 PNG / TGA / JPG / BMP（通过 alib0::IOContext）
        [[nodiscard]] bool save(
            alib0::IOContext& out_io,
            ImageFileFormat format,
            SaveOption opt = SaveOption::Full,
            int jpg_quality = 90,
            alib0::Reporter rep = alib0::Reporter::silent()
        ) const;

        [[nodiscard]] bool save(
            alib0::IOContext&& out_io,
            ImageFileFormat format,
            SaveOption opt = SaveOption::Full,
            int jpg_quality = 90,
            alib0::Reporter rep = alib0::Reporter::silent()
        ) const {
            return save(out_io, format, opt, jpg_quality, rep);
        }

        [[nodiscard]] static inline constexpr i32 floor_div(i32 a, i32 b) noexcept {
            i32 q = a / b;
            i32 r = a % b;
            if (r != 0 && ((r < 0) != (b < 0))) --q;
            return q;
        }

        [[nodiscard]] static inline constexpr u32 floor_mod(i32 a, i32 b) noexcept {
            i32 r = a % b;
            if (r < 0) r += b;
            return static_cast<u32>(r);
        }

    private:
        Chunk* get_or_create_chunk(i32 cx, i32 cy);
        [[nodiscard]] const Chunk* find_chunk(i32 cx, i32 cy) const noexcept;
        void mark_pixel_bounds(i32 x, i32 y) noexcept;
        void recompute_bounds() const noexcept;
        void notify_dirty(i32 min_x, i32 max_x, i32 min_y, i32 max_y) noexcept;
        void notify_clear() noexcept;

        struct ClipPlan {
            std::vector<i32> active_xs;
            std::vector<i32> active_ys;
        };
        [[nodiscard]] ClipPlan compute_clip_plan() const;

        CanvasConfig m_cfg {};
        alib0::SparseGrid2D<Chunk, i32> m_chunks;
        u64 m_occupied_pixels { 0 };
        mutable CanvasBounds m_bounds {};
        mutable bool m_bounds_dirty { false };

        bool m_view_fixed { false };
        bool m_fill_changed { false };
        i32 m_view_x { 0 };
        i32 m_view_y { 0 };
        u32 m_view_w { 0 };
        u32 m_view_h { 0 };
        u64 m_generation { 0 };
        std::vector<CanvasObserver*> m_observers;
    };

} // namespace ave0
