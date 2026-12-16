#pragma once

#include <alib0/error.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>

namespace age0 {

    using i8    = std::int8_t;
    using i16   = std::int16_t;
    using i32   = std::int32_t;
    using i64   = std::int64_t;
    using u8    = std::uint8_t;
    using u16   = std::uint16_t;
    using u32   = std::uint32_t;
    using u64   = std::uint64_t;
    using usize = std::size_t;
    using f32   = float;
    using f64   = double;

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

    using alib0::Error;
    using alib0::Reporter;

    /// AGE0 游戏引擎专有错误码（码段 30xxx，统一接入 alib0::Error / Reporter）
    enum class ErrorAge : std::int64_t {
        Ok = 0,
        InvalidArgument     = 30001,
        NotInitialized      = 30002,
        AlreadyCreated      = 30003,
        BackendInitFailed   = 30004,
        WindowCreateFailed  = 30005,
        SurfaceCreateFailed = 30006,
        SwapchainFailed     = 30007,
        ImageCreateFailed   = 30008,
        RenderTargetFailed  = 30009,
        FrameFailed         = 30010,
        ReadbackFailed      = 30011,
        NotSupported        = 30012
    };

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

} // namespace age0
