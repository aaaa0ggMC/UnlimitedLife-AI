#include <ave0/shape/prefab.h>

#include <array>
#include <cmath>
#include <numbers>

namespace ave0 {

namespace internal {

    struct BoxFace {
        vec3 normal;
        std::array<vec3, 4> corners;
    };

} // namespace internal

Shape Prefab::box(f32 width, f32 height, f32 depth, f32 uv_scale) {
    if (width == 0.0f && height == 0.0f && depth == 0.0f) {
        return {};
    }

    Shape shape;
    constexpr usize box_vertex_count = 24;
    constexpr usize box_index_count  = 36;
    shape.vertices.reserve(box_vertex_count);
    shape.indices.reserve(box_index_count);

    const f32 x = width * 0.5f;
    const f32 y = height * 0.5f;
    const f32 z = depth * 0.5f;

    const std::array<internal::BoxFace, 6> faces {{
        { {  0.0f,  0.0f,  1.0f }, {{ { -x, -y,  z }, {  x, -y,  z }, {  x,  y,  z }, { -x,  y,  z } }} },
        { {  0.0f,  0.0f, -1.0f }, {{ {  x, -y, -z }, { -x, -y, -z }, { -x,  y, -z }, {  x,  y, -z } }} },
        { { -1.0f,  0.0f,  0.0f }, {{ { -x, -y, -z }, { -x, -y,  z }, { -x,  y,  z }, { -x,  y, -z } }} },
        { {  1.0f,  0.0f,  0.0f }, {{ {  x, -y,  z }, {  x, -y, -z }, {  x,  y, -z }, {  x,  y,  z } }} },
        { {  0.0f, -1.0f,  0.0f }, {{ { -x, -y, -z }, {  x, -y, -z }, {  x, -y,  z }, { -x, -y,  z } }} },
        { {  0.0f,  1.0f,  0.0f }, {{ { -x,  y,  z }, {  x,  y,  z }, {  x,  y, -z }, { -x,  y, -z } }} },
    }};

    const std::array<vec2, 4> face_uv {{
        { 0.0f,     0.0f     },
        { uv_scale, 0.0f     },
        { uv_scale, uv_scale },
        { 0.0f,     uv_scale },
    }};

    for (usize f = 0; f < faces.size(); ++f) {
        const auto base = static_cast<u32>(f * 4);
        for (usize v = 0; v < 4; ++v) {
            shape.vertices.push_back(Shape::Vertex {
                .position = faces[f].corners[v],
                .normal   = faces[f].normal,
                .uv       = face_uv[v]
            });
        }
        shape.indices.push_back(base + 0);
        shape.indices.push_back(base + 1);
        shape.indices.push_back(base + 2);
        shape.indices.push_back(base + 0);
        shape.indices.push_back(base + 2);
        shape.indices.push_back(base + 3);
    }

    return shape;
}

Shape Prefab::cube(f32 length, f32 uv_scale) {
    return box(length, length, length, uv_scale);
}

Shape Prefab::plane(f32 width, f32 depth, f32 uv_scale) {
    if (width == 0.0f && depth == 0.0f) {
        return {};
    }

    Shape shape;
    shape.vertices.reserve(4);
    shape.indices.reserve(6);

    const f32 x = width * 0.5f;
    const f32 z = depth * 0.5f;
    constexpr vec3 up(0.0f, 1.0f, 0.0f);

    shape.vertices.push_back(Shape::Vertex { .position = { -x, 0.0f, -z }, .normal = up, .uv = { 0.0f,     0.0f     } });
    shape.vertices.push_back(Shape::Vertex { .position = {  x, 0.0f, -z }, .normal = up, .uv = { uv_scale, 0.0f     } });
    shape.vertices.push_back(Shape::Vertex { .position = {  x, 0.0f,  z }, .normal = up, .uv = { uv_scale, uv_scale } });
    shape.vertices.push_back(Shape::Vertex { .position = { -x, 0.0f,  z }, .normal = up, .uv = { 0.0f,     uv_scale } });

    shape.indices = { 0, 1, 2, 0, 2, 3 };
    return shape;
}

Shape Prefab::sphere(u32 precision, f32 radius, f32 uv_scale) {
    if (precision < 1) {
        return {};
    }

    Shape shape;
    const auto rings    = static_cast<usize>(precision) + 1;
    const auto segments = static_cast<usize>(precision) + 1;
    shape.vertices.reserve(rings * segments);
    shape.indices.reserve(static_cast<usize>(precision) * precision * 6);

    const f32 pi = std::numbers::pi_v<f32>;

    for (u32 i = 0; i <= precision; ++i) {
        const f32 theta      = static_cast<f32>(i) / static_cast<f32>(precision) * pi;
        const f32 y          = -std::cos(theta);
        const f32 top_radius = std::sin(theta);

        for (u32 j = 0; j <= precision; ++j) {
            const f32 omega = static_cast<f32>(j) / static_cast<f32>(precision) * 2.0f * pi;
            const vec3 unit_pos(
                -top_radius * std::cos(omega),
                y,
                 top_radius * std::sin(omega)
            );

            shape.vertices.push_back(Shape::Vertex {
                .position = unit_pos * radius,
                .normal   = unit_pos,
                .uv       = vec2(
                    static_cast<f32>(j) / static_cast<f32>(precision),
                    static_cast<f32>(i) / static_cast<f32>(precision)
                ) * uv_scale
            });

            if (i != precision && j != precision) {
                const auto row      = static_cast<u32>(i * segments + j);
                const auto next_row = row + static_cast<u32>(segments);
                shape.indices.push_back(row);
                shape.indices.push_back(row + 1);
                shape.indices.push_back(next_row);
                shape.indices.push_back(row + 1);
                shape.indices.push_back(next_row + 1);
                shape.indices.push_back(next_row);
            }
        }
    }

    return shape;
}

Shape Prefab::torus(u32 precision, f32 inner_radius, f32 ring_radius, f32 uv_scale) {
    if (precision < 1) {
        return {};
    }

    Shape shape;
    const auto rings    = static_cast<usize>(precision) + 1;
    const auto segments = static_cast<usize>(precision) + 1;
    shape.vertices.reserve(rings * segments);
    shape.indices.reserve(static_cast<usize>(precision) * precision * 6);

    const f32 two_pi = 2.0f * std::numbers::pi_v<f32>;

    for (u32 i = 0; i <= precision; ++i) {
        const f32 theta     = static_cast<f32>(i) / static_cast<f32>(precision) * two_pi;
        const f32 cos_theta = std::cos(theta);
        const f32 sin_theta = std::sin(theta);

        for (u32 j = 0; j <= precision; ++j) {
            const f32 phi     = static_cast<f32>(j) / static_cast<f32>(precision) * two_pi;
            const f32 cos_phi = std::cos(phi);
            const f32 sin_phi = std::sin(phi);

            const f32 major = inner_radius + ring_radius * cos_phi;

            shape.vertices.push_back(Shape::Vertex {
                .position = vec3(
                    major * cos_theta,
                    ring_radius * sin_phi,
                    major * sin_theta
                ),
                .normal = glm::normalize(vec3(
                    cos_phi * cos_theta,
                    sin_phi,
                    cos_phi * sin_theta
                )),
                .uv = vec2(
                    static_cast<f32>(j) / static_cast<f32>(precision),
                    static_cast<f32>(i) / static_cast<f32>(precision)
                ) * uv_scale
            });

            if (i < precision && j < precision) {
                const auto base   = static_cast<u32>(i * segments + j);
                const auto stride = static_cast<u32>(segments);
                shape.indices.push_back(base);
                shape.indices.push_back(base + 1);
                shape.indices.push_back(base + stride);
                shape.indices.push_back(base + 1);
                shape.indices.push_back(base + stride + 1);
                shape.indices.push_back(base + stride);
            }
        }
    }

    return shape;
}

} // namespace ave0
