#pragma once

#include <ave0/error.h>
#include <ave0/shape/shape.h>

#include <alib0/io.h>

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
        case ShapeFormat::Obj:  return "OBJ";
        case ShapeFormat::Stl:  return "STL";
        }
        return "Unknown";
    }

    struct ShapeLoadOptions {
        bool flip_v { true }; ///< Vulkan 纹理坐标默认翻转 V 轴 (1 - v)
    };

    /// 轻量迭代式网格加载器（支持 OBJ / ASCII STL / Binary STL，统一经 alib0::IOContext / Entry 读取，跨平台零递归）
    struct ShapeLoader {
        [[nodiscard]] static Shape parse(
            std::string_view data,
            ShapeFormat format = ShapeFormat::Auto,
            ShapeLoadOptions options = {}
        );

        [[nodiscard]] static std::optional<Shape> from_memory(
            std::string_view data,
            ShapeFormat format = ShapeFormat::Auto,
            ShapeLoadOptions options = {},
            Reporter rep = Reporter::silent()
        );

        [[nodiscard]] static std::optional<Shape> from_io(
            alib0::IOContext& io,
            ShapeFormat format = ShapeFormat::Auto,
            ShapeLoadOptions options = {},
            Reporter rep = Reporter::silent()
        );

        [[nodiscard]] static std::optional<Shape> from_entry(
            const alib0::Entry& entry,
            ShapeFormat format = ShapeFormat::Auto,
            ShapeLoadOptions options = {},
            Reporter rep = Reporter::silent()
        );

        [[nodiscard]] static inline std::optional<Shape> from_obj_str(
            std::string_view obj_text,
            Reporter rep = Reporter::silent()
        ) {
            return from_memory(obj_text, ShapeFormat::Obj, {}, rep);
        }
    };

} // namespace ave0
