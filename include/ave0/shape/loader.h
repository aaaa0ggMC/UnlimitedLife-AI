#pragma once

#include <ave0/error.h>
#include <ave0/shape/shape.h>

#include <alib0/io/context.h>

#include <format>
#include <optional>
#include <string_view>

namespace ave0 {

    enum class ShapeFormat : u8 {
        Auto = 0,
        Obj  = 1,
        Stl  = 2
    };

    [[nodiscard]] inline constexpr std::string_view to_string(ShapeFormat fmt) noexcept {
        switch (fmt) {
        case ShapeFormat::Auto: return "Auto";
        case ShapeFormat::Obj:  return "Obj";
        case ShapeFormat::Stl:  return "Stl";
        }
        return "Unknown";
    }

    struct ShapeLoadOptions {
        bool flip_v { false }; ///< 默认不翻转 V 轴（与 AVE 一致；如需翻转显式置 true）
    };

    /// 轻量迭代式网格加载器（支持 OBJ / ASCII STL / Binary STL；统一仅经 alib0::IOContext 读取，零递归）
    struct ShapeLoader {
        [[nodiscard]] static std::optional<Shape> from_io(
            alib0::IOContext& io,
            ShapeFormat format = ShapeFormat::Auto,
            ShapeLoadOptions options = {},
            Reporter rep = Reporter::silent()
        );

        [[nodiscard]] static inline std::optional<Shape> from_io(
            alib0::IOContext&& io,
            ShapeFormat format = ShapeFormat::Auto,
            ShapeLoadOptions options = {},
            Reporter rep = Reporter::silent()
        ) {
            return from_io(io, format, options, rep);
        }

    private:
        [[nodiscard]] static Shape parse(
            std::string_view data,
            ShapeFormat format,
            ShapeLoadOptions options
        );
    };

} // namespace ave0

template<>
struct std::formatter<ave0::ShapeFormat> : std::formatter<std::string_view> {
    auto format(ave0::ShapeFormat fmt, auto& ctx) const {
        return std::formatter<std::string_view>::format(ave0::to_string(fmt), ctx);
    }
};
