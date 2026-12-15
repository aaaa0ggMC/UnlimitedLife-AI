#pragma once

#include <ave0/error.h>
#include <ave0/shape/shape.h>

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

    /// 轻量迭代式网格加载器（支持 OBJ / ASCII STL / Binary STL，零递归，顶点去重与边界保护）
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

        [[nodiscard]] static std::optional<Shape> from_file(
            std::string_view path,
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

        [[nodiscard]] static inline std::optional<Shape> from_obj_file(
            std::string_view path,
            Reporter rep = Reporter::silent()
        ) {
            return from_file(path, ShapeFormat::Obj, {}, rep);
        }
    };

} // namespace ave0
