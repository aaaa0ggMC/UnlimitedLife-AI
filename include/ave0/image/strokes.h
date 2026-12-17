#pragma once

#include <ave0/image/canvas.h>
#include <ave0/types.h>

#include <alib0/storage/hash_map.h>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ave0::strokes {

    /// RGBA8 颜色值（附常用预设常量）
    struct Color {
        u8 r { 255 };
        u8 g { 255 };
        u8 b { 255 };
        u8 a { 255 };

        [[nodiscard]] constexpr bool operator==(const Color&) const noexcept = default;

        static constexpr Color White()       noexcept { return { 255, 255, 255, 255 }; }
        static constexpr Color Black()       noexcept { return { 0, 0, 0, 255 }; }
        static constexpr Color Red()         noexcept { return { 255, 0, 0, 255 }; }
        static constexpr Color Green()       noexcept { return { 0, 255, 0, 255 }; }
        static constexpr Color Blue()        noexcept { return { 0, 0, 255, 255 }; }
        static constexpr Color Yellow()      noexcept { return { 255, 255, 0, 255 }; }
        static constexpr Color Cyan()        noexcept { return { 0, 255, 255, 255 }; }
        static constexpr Color Magenta()     noexcept { return { 255, 0, 255, 255 }; }
        static constexpr Color Transparent() noexcept { return { 0, 0, 0, 0 }; }
    };

    /// 笔刷/填充混合模式
    enum class BlendMode : u8 {
        Replace = 0,   ///< 直接覆盖目标像素
        AlphaOver = 1, ///< Porter-Duff Source-Over（按源 alpha 混合）
        Additive = 2,  ///< 饱和加法混合（适合发光笔刷）
        Multiply = 3   ///< 正片叠底
    };

    /// 笔刷形状
    enum class BrushShape : u8 {
        Circle = 0,     ///< 实心圆（radius=0 为单像素）
        Square = 1,     ///< 实心方形
        Diamond = 2,    ///< 曼哈顿菱形
        SoftCircle = 3  ///< 径向羽化软圆（受 hardness 控制衰减）
    };

    /// 笔刷配置
    struct Brush {
        Color color { Color::White() };
        u32 radius { 0 };                        ///< 0 表示 1x1 单像素笔尖；>0 表示半径
        BrushShape shape { BrushShape::Circle };
        BlendMode blend { BlendMode::Replace };
        f32 hardness { 0.5f };                   ///< SoftCircle 硬度 [0.0, 1.0]
        f32 spacing { 1.0f };                    ///< 连续描边步进间距（像素，<=1 逐像素）
    };

    /// 纹理采样过滤模式
    enum class FilterMode : u8 {
        Nearest = 0,  ///< 最近邻采样（像素画/硬边）
        Bilinear = 1  ///< 双线性插值采样（平滑缩放/旋转）
    };

    /// 纹理 UV 寻址模式
    enum class WrapMode : u8 {
        Clamp = 0,    ///< 边缘钳制 [0, 1]
        Repeat = 1,   ///< 平铺重复
        Mirror = 2    ///< 镜像重复
    };

    /// 图像/UV 映射绘制选项
    struct SampleOptions {
        FilterMode filter { FilterMode::Bilinear };
        WrapMode wrap_u { WrapMode::Clamp };
        WrapMode wrap_v { WrapMode::Clamp };
        BlendMode blend { BlendMode::AlphaOver };
        Color tint { Color::White() }; ///< 颜色调制（默认纯白不变色）
    };

    /// UV 映射顶点（屏幕/画布坐标 + 归一化纹理坐标）
    struct UvVertex {
        vec2 pos { 0.0f, 0.0f };
        vec2 uv  { 0.0f, 0.0f };
    };

    /// 闭区域填充（油漆桶）配置
    struct FillOptions {
        bool require_closed { true };             ///< true: 检测到逃逸出封闭区域时立即中止且不污染画布
        u8 tolerance { 0 };                       ///< 各通道颜色容差（普通模式：相对起点色；边界模式：相对 boundary_color）
        u64 max_pixels { 4ULL * 1024ULL * 1024ULL }; ///< 最大允许填充像素数上限（防超大区域 OOM）
        std::optional<CanvasBounds> clip_bounds;  ///< 可选裁剪边界；设置后视为硬围栏（不触发无限逃逸）
        BlendMode blend { BlendMode::Replace };
        std::optional<Color> boundary_color {};   ///< 边界填充模式：设置后遇该颜色停止，忽略内部渐变/光晕/纹理差异
    };

    /// 填充结果状态
    enum class FillStatus : u8 {
        Filled = 0,        ///< 成功填充封闭区域
        Unclosed = 1,      ///< 未封闭（逃逸出画布包围盒），未修改任何像素
        SameColor = 2,     ///< 起点颜色与目标色完全一致（无需填充）
        LimitExceeded = 3, ///< 超过 FillOptions::max_pixels 上限，未修改任何像素
        Detached = 4       ///< 绑定的 Canvas 已销毁或无效
    };

    /// 填充执行结果
    struct FillResult {
        FillStatus status { FillStatus::Detached };
        u64 pixels_filled { 0 };
        CanvasBounds filled_bounds {};
        bool cache_hit { false }; ///< 是否直接命中 Observer 闭包缓存快速返回

        [[nodiscard]] constexpr bool ok() const noexcept {
            return status == FillStatus::Filled || status == FillStatus::SameColor;
        }
    };

    /// 绑定到 `ave0::Canvas` 的 2D CPU 绘图器（支持笔刷、混合模式、几何图元、贝塞尔曲线与基于 Observer 缓存的闭包检测填充）
    /// - 构造时自动向 Canvas 注册 CanvasObserver；析构或 Canvas 先行销毁时自动安全解绑
    /// - 所有遍历与填充均采用非递归显式迭代栈
    class Painter final : private CanvasObserver {
    public:
        explicit Painter(Canvas& canvas, Brush brush = Brush{});
        ~Painter() noexcept override;

        Painter(const Painter&) = delete;
        Painter& operator=(const Painter&) = delete;
        Painter(Painter&&) = delete;
        Painter& operator=(Painter&&) = delete;

        [[nodiscard]] inline bool valid() const noexcept { return m_canvas != nullptr; }
        [[nodiscard]] inline Brush& brush() noexcept { return m_brush; }
        [[nodiscard]] inline const Brush& brush() const noexcept { return m_brush; }
        inline void set_brush(Brush b) noexcept { m_brush = b; }
        inline void set_color(Color c) noexcept { m_brush.color = c; }
        inline void set_radius(u32 r) noexcept { m_brush.radius = r; }
        inline void set_blend(BlendMode m) noexcept { m_brush.blend = m; }

        /// 观察者统计（便于测试/诊断缓存失效行为）
        [[nodiscard]] inline u64 observed_dirty_events() const noexcept { return m_dirty_events; }
        [[nodiscard]] inline usize cached_unclosed_entries() const noexcept { return m_unclosed_cache.size(); }

        /// 笔刷落点（支持 Circle / Square / Diamond / SoftCircle 与 4 种混合模式）
        void stamp(i32 cx, i32 cy);
        inline void dot(i32 x, i32 y) { stamp(x, y); }

        /// 线段（Bresenham + 笔刷步进）
        void line(i32 x0, i32 y0, i32 x1, i32 y1);

        /// 折线 / 闭合折线
        void polyline(std::span<const ivec2> points, bool closed = false);

        /// 矩形（空心描边 / 实心填充）
        void rect(i32 x, i32 y, u32 width, u32 height, bool filled = false);

        /// 圆（中点画圆描边 / 扫描线实心填充）
        void circle(i32 cx, i32 cy, u32 radius, bool filled = false);

        /// 椭圆（描边 / 扫描线实心填充）
        void ellipse(i32 cx, i32 cy, u32 rx, u32 ry, bool filled = false);

        /// 二次 / 三次贝塞尔曲线（自适应分段，0 表示按控制点跨度自动估算）
        void quadratic_bezier(ivec2 p0, ivec2 p1, ivec2 p2, u32 segments = 0);
        void cubic_bezier(ivec2 p0, ivec2 p1, ivec2 p2, ivec2 p3, u32 segments = 0);

        /// 任意多边形（描边 / 非递归扫描线实心填充）
        void polygon(std::span<const ivec2> vertices, bool filled = false);

        /// 采样辅助：按 SampleOptions 从 Pixels 读取指定 UV 颜色（含 tint 调制）
        [[nodiscard]] static Color sample_pixels(
            const Pixels& tex,
            f32 u,
            f32 v,
            const SampleOptions& opts = SampleOptions{}
        ) noexcept;

        /// 图像直接贴图（支持混合模式与颜色调制）
        void blit(
            i32 dst_x,
            i32 dst_y,
            const Pixels& src,
            BlendMode blend = BlendMode::AlphaOver,
            Color tint = Color::White()
        );

        /// UV 映射矩形绘制（支持缩放、裁剪子图、平铺重复、镜像翻转、双线性过滤与混合）
        void blit_rect(
            i32 dst_x,
            i32 dst_y,
            u32 dst_w,
            u32 dst_h,
            const Pixels& tex,
            vec2 uv_min = { 0.0f, 0.0f },
            vec2 uv_max = { 1.0f, 1.0f },
            const SampleOptions& opts = SampleOptions{}
        );

        /// 重心坐标 UV 映射三角形光栅化
        void textured_triangle(
            UvVertex v0,
            UvVertex v1,
            UvVertex v2,
            const Pixels& tex,
            const SampleOptions& opts = SampleOptions{}
        );

        /// 任意四边形 UV 映射光栅化（支持旋转、错切、梯形变形；顶点按顺/逆时针顺序 v0-v1-v2-v3）
        void textured_quad(
            UvVertex v0,
            UvVertex v1,
            UvVertex v2,
            UvVertex v3,
            const Pixels& tex,
            const SampleOptions& opts = SampleOptions{}
        );

        /// 高效闭区域扫描线填充（非递归显式栈 + Observer 闭包缓存：未封闭时零污染直接返回 FillStatus::Unclosed）
        [[nodiscard]] FillResult flood_fill(
            i32 seed_x,
            i32 seed_y,
            Color fill_color,
            const FillOptions& opts = FillOptions{}
        );

        /// 手动清空闭包缓存（正常情况下由 CanvasObserver 自动维护，无需手动调用）
        void invalidate_cache() noexcept;

    private:
        void on_canvas_dirty(const CanvasDirtyRect& rect, u64 generation) noexcept override;
        void on_canvas_clear(u64 generation) noexcept override;
        void on_canvas_destroyed() noexcept override;

        void blend_pixel(i32 x, i32 y, Color src, BlendMode mode);
        [[nodiscard]] Color read_pixel(i32 x, i32 y) const noexcept;

        Canvas* m_canvas { nullptr };
        Brush m_brush {};

        // Observer 驱动的未封闭区域缓存（Canvas 发生任何脏变更时自动失效）
        u64 m_cache_gen { 0 };
        u64 m_dirty_events { 0 };
        alib0::HashMap<u64, u8, alib0::FlatHash<u64>, std::equal_to<u64>, std::pmr::vector> m_unclosed_cache;
    };

} // namespace ave0::strokes
