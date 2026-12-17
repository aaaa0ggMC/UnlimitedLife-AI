#include <age0/model/types.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace age0 {

// ==================== MeshData 过程式几何 ====================

void MeshData::recompute_bounds() noexcept {
    if (vertices.empty()) {
        aabb_min = vec3(0.0f);
        aabb_max = vec3(0.0f);
        return;
    }
    vec3 mn(std::numeric_limits<f32>::max());
    vec3 mx(std::numeric_limits<f32>::lowest());
    for (const auto& v : vertices) {
        mn = glm::min(mn, v.position);
        mx = glm::max(mx, v.position);
    }
    aabb_min = mn;
    aabb_max = mx;
}

MeshData MeshData::cube(f32 size, std::string_view mesh_name) {
    const f32 h = size * 0.5f;
    MeshData m {};
    m.name.assign(mesh_name.data(), mesh_name.size());

    struct Face { vec3 n; vec3 u; vec3 v; };
    constexpr Face kFaces[6] = {
        { {  0,  0,  1 }, {  1,  0,  0 }, { 0,  1,  0 } }, // +Z
        { {  0,  0, -1 }, { -1,  0,  0 }, { 0,  1,  0 } }, // -Z
        { {  1,  0,  0 }, {  0,  0, -1 }, { 0,  1,  0 } }, // +X
        { { -1,  0,  0 }, {  0,  0,  1 }, { 0,  1,  0 } }, // -X
        { {  0,  1,  0 }, {  1,  0,  0 }, { 0,  0, -1 } }, // +Y
        { {  0, -1,  0 }, {  1,  0,  0 }, { 0,  0,  1 } }  // -Y
    };

    m.vertices.reserve(24);
    m.indices.reserve(36);
    for (u32 f = 0; f < 6; ++f) {
        const auto& fc = kFaces[f];
        const u32 base = f * 4;
        const vec3 c = fc.n * h;
        const vec4 tan(fc.u.x, fc.u.y, fc.u.z, 1.0f);
        m.vertices.push_back({ c - fc.u * h - fc.v * h, fc.n, { 0.0f, 1.0f }, tan });
        m.vertices.push_back({ c + fc.u * h - fc.v * h, fc.n, { 1.0f, 1.0f }, tan });
        m.vertices.push_back({ c + fc.u * h + fc.v * h, fc.n, { 1.0f, 0.0f }, tan });
        m.vertices.push_back({ c - fc.u * h + fc.v * h, fc.n, { 0.0f, 0.0f }, tan });
        m.indices.insert(m.indices.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
    }
    m.submeshes.push_back(SubMesh { 0, 36, kInvalidMaterialId });
    m.recompute_bounds();
    return m;
}

MeshData MeshData::plane(f32 width, f32 depth, std::string_view mesh_name) {
    const f32 hw = width * 0.5f;
    const f32 hd = depth * 0.5f;
    MeshData m {};
    m.name.assign(mesh_name.data(), mesh_name.size());
    m.vertices = {
        { { -hw, 0.0f,  hd }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f }, { 1.0f, 0.0f, 0.0f, 1.0f } },
        { {  hw, 0.0f,  hd }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 1.0f }, { 1.0f, 0.0f, 0.0f, 1.0f } },
        { {  hw, 0.0f, -hd }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f } },
        { { -hw, 0.0f, -hd }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f } }
    };
    m.indices = { 0, 1, 2, 0, 2, 3 };
    m.submeshes.push_back(SubMesh { 0, 6, kInvalidMaterialId });
    m.recompute_bounds();
    return m;
}

MeshData MeshData::sphere(f32 radius, u32 rings, u32 sectors, std::string_view mesh_name) {
    rings   = std::max(rings, 4u);
    sectors = std::max(sectors, 6u);
    MeshData m {};
    m.name.assign(mesh_name.data(), mesh_name.size());

    constexpr f32 kPi = std::numbers::pi_v<f32>;
    for (u32 r = 0; r <= rings; ++r) {
        const f32 v = static_cast<f32>(r) / static_cast<f32>(rings);
        const f32 phi = v * kPi;
        for (u32 s = 0; s <= sectors; ++s) {
            const f32 u = static_cast<f32>(s) / static_cast<f32>(sectors);
            const f32 theta = u * 2.0f * kPi;
            const vec3 n {
                std::sin(phi) * std::cos(theta),
                std::cos(phi),
                std::sin(phi) * std::sin(theta)
            };
            const vec3 t { -std::sin(theta), 0.0f, std::cos(theta) };
            m.vertices.push_back(MeshVertex {
                .position = n * radius,
                .normal   = n,
                .uv       = { u, v },
                .tangent  = { t.x, t.y, t.z, 1.0f }
            });
        }
    }
    const u32 stride = sectors + 1;
    for (u32 r = 0; r < rings; ++r) {
        for (u32 s = 0; s < sectors; ++s) {
            const u32 a = r * stride + s;
            const u32 b = a + stride;
            // 右手系 CCW 绕序，使 cross(e1, e2) 与外向法线 n 同向（与 cube / plane 约定一致）
            m.indices.insert(m.indices.end(), { a, a + 1, b, a + 1, b + 1, b });
        }
    }
    m.submeshes.push_back(SubMesh { 0, static_cast<u32>(m.indices.size()), kInvalidMaterialId });
    m.recompute_bounds();
    return m;
}


} // namespace age0
