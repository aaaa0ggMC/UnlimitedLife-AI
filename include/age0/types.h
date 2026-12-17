#pragma once

#include <alib0/types.h>

#include <algorithm>
#include <glm/glm.hpp>

namespace age0 {

    using alib0::i8;
    using alib0::i16;
    using alib0::i32;
    using alib0::i64;
    using alib0::u8;
    using alib0::u16;
    using alib0::u32;
    using alib0::u64;
    using alib0::usize;
    using alib0::f32;
    using alib0::f64;

    using glm::vec2;
    using glm::vec3;
    using glm::vec4;
    using glm::dvec2;
    using glm::dvec3;
    using glm::dvec4;
    using glm::ivec2;
    using glm::ivec3;
    using glm::ivec4;
    using glm::uvec2;
    using glm::uvec3;
    using glm::uvec4;
    using glm::mat2;
    using glm::mat3;
    using glm::mat4;

    /// 二维像素尺寸
    struct Extent2D {
        u32 width { 0 };
        u32 height { 0 };

        [[nodiscard]] constexpr bool empty() const noexcept { return width == 0 || height == 0; }
        [[nodiscard]] constexpr bool operator==(const Extent2D&) const noexcept = default;
    };

    /// 浮点矩形区域
    struct Rect {
        f32 x { 0.0f };
        f32 y { 0.0f };
        f32 width { 0.0f };
        f32 height { 0.0f };

        [[nodiscard]] constexpr bool contains(vec2 p) const noexcept {
            return p.x >= x && p.x <= (x + width) && p.y >= y && p.y <= (y + height);
        }
        [[nodiscard]] constexpr bool operator==(const Rect&) const noexcept = default;
    };

    /// 线性归一化 RGBA 颜色（支持浮点与 8-bit 构造）
    struct Color {
        f32 r { 0.0f };
        f32 g { 0.0f };
        f32 b { 0.0f };
        f32 a { 1.0f };

        [[nodiscard]] static constexpr Color from_rgba8(u8 r8, u8 g8, u8 b8, u8 a8 = 255) noexcept {
            return Color {
                static_cast<f32>(r8) / 255.0f,
                static_cast<f32>(g8) / 255.0f,
                static_cast<f32>(b8) / 255.0f,
                static_cast<f32>(a8) / 255.0f
            };
        }

        [[nodiscard]] static constexpr Color from_hex(u32 rgba_hex) noexcept {
            return from_rgba8(
                static_cast<u8>((rgba_hex >> 24) & 0xFFu),
                static_cast<u8>((rgba_hex >> 16) & 0xFFu),
                static_cast<u8>((rgba_hex >> 8) & 0xFFu),
                static_cast<u8>(rgba_hex & 0xFFu)
            );
        }

        [[nodiscard]] constexpr vec4 to_vec4() const noexcept { return { r, g, b, a }; }

        [[nodiscard]] constexpr Color with_alpha(f32 alpha) const noexcept {
            return Color { r, g, b, std::clamp(alpha, 0.0f, 1.0f) };
        }

        [[nodiscard]] constexpr bool operator==(const Color&) const noexcept = default;

        static constexpr Color transparent() noexcept { return { 0.0f, 0.0f, 0.0f, 0.0f }; }
        static constexpr Color black() noexcept       { return { 0.0f, 0.0f, 0.0f, 1.0f }; }
        static constexpr Color white() noexcept       { return { 1.0f, 1.0f, 1.0f, 1.0f }; }
        static constexpr Color red() noexcept         { return { 1.0f, 0.0f, 0.0f, 1.0f }; }
        static constexpr Color green() noexcept       { return { 0.0f, 1.0f, 0.0f, 1.0f }; }
        static constexpr Color blue() noexcept        { return { 0.0f, 0.0f, 1.0f, 1.0f }; }
        static constexpr Color yellow() noexcept      { return { 1.0f, 1.0f, 0.0f, 1.0f }; }
        static constexpr Color cyan() noexcept        { return { 0.0f, 1.0f, 1.0f, 1.0f }; }
        static constexpr Color magenta() noexcept     { return { 1.0f, 0.0f, 1.0f, 1.0f }; }
        static constexpr Color cornflower() noexcept  { return { 0.12f, 0.16f, 0.24f, 1.0f }; }
    };

    /// 资源注册重名冲突策略
    enum class NameConflictPolicy : u8 {
        Error         = 0, ///< 冲突时通过 Reporter 报错并返回无效 ID
        AutoRename    = 1, ///< 冲突时自动追加后缀（如 name#2）注册新资源并返回新 ID
        ReuseExisting = 2  ///< 冲突时直接复用已存在的资源 ID
    };

    /// 脏标记基类（含单调递增版本号，源自 AGE DirtyMarker，供下游组件按版本懒惰重算缓存）
    struct DirtyMarker {
        bool dirty { true };
        u64  version { 1 };

        inline void dm_mark() noexcept {
            ++version;
            dirty = true;
        }

        inline void dm_clear() noexcept {
            dirty = false;
        }

        [[nodiscard]] inline bool dm_check() const noexcept {
            return dirty;
        }

        /// 当 version 相对 cached 发生变化时更新 cached 并返回 true
        [[nodiscard]] inline bool dm_version(u64& cached) const noexcept {
            if (cached == version) return false;
            cached = version;
            return true;
        }
    };

} // namespace age0
