#pragma once

#include <ave0/error.h>
#include <ave0/types.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ave0 {

    /// 纯 CPU 侧几何数据（interleaved 顶点 + u32 索引；字段顺序直接匹配 ave0::vertex_layout<Shape::Vertex>()）
    struct Shape {
        struct Vertex {
            vec3 position { 0.0f };
            vec3 normal   { 0.0f };
            vec2 uv       { 0.0f };
        };

        std::vector<Vertex> vertices {};
        std::vector<u32> indices {};

        [[nodiscard]] inline std::size_t vertex_count() const noexcept { return vertices.size(); }
        [[nodiscard]] inline std::size_t index_count() const noexcept { return indices.size(); }
        [[nodiscard]] inline bool empty() const noexcept { return vertices.empty() || indices.empty(); }

        inline void clear() noexcept {
            vertices.clear();
            indices.clear();
        }
    };

} // namespace ave0
