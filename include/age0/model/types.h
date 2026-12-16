#pragma once

#include <age0/components/renderable.h>
#include <age0/components/transform.h>
#include <age0/error.h>

#include <optional>
#include <string>
#include <vector>

namespace age0 {

    /// AGE0 标准 3D 网格顶点（48 字节，兼容 glTF 2.0 与 OBJ）
    struct MeshVertex {
        vec3 position { 0.0f, 0.0f, 0.0f };
        vec3 normal   { 0.0f, 1.0f, 0.0f };
        vec2 uv       { 0.0f, 0.0f };
        vec4 tangent  { 1.0f, 0.0f, 0.0f, 1.0f };
    };
    static_assert(sizeof(MeshVertex) == 48, "age0::MeshVertex must be 48 bytes");

    /// 网格子段（对应单个 glTF primitive 或材质分段）
    struct SubMesh {
        u32        index_offset { 0 };
        u32        index_count  { 0 };
        MaterialId material     { kInvalidMaterialId };
    };

    /// 透明混合模式（对齐 glTF 2.0 alphaMode）
    enum class AlphaMode : u8 {
        Opaque = 0,
        Mask   = 1,
        Blend  = 2
    };

    /// 引擎级 PBR 材质数据（零底层图形对象依赖）
    struct MaterialData {
        std::string name {};
        Color       base_color                 { Color::white() };
        f32         metallic                   { 0.0f };
        f32         roughness                  { 0.5f };
        Color       emissive                   { Color::transparent() };
        AlphaMode   alpha_mode                 { AlphaMode::Opaque };
        f32         alpha_cutoff               { 0.5f };
        bool        double_sided               { false };
        TextureId   albedo_texture             { kInvalidTextureId };
        TextureId   normal_texture             { kInvalidTextureId };
        TextureId   metallic_roughness_texture { kInvalidTextureId };
    };

    /// CPU 侧网格几何数据（支持过程式构建与上传至 Context GPU 缓冲）
    struct MeshData {
        std::string             name {};
        std::vector<MeshVertex> vertices {};
        std::vector<u32>        indices {};
        std::vector<SubMesh>    submeshes {};
        vec3                    aabb_min { 0.0f };
        vec3                    aabb_max { 0.0f };

        void recompute_bounds() noexcept;

        /// 过程式几何预设
        [[nodiscard]] static MeshData cube(f32 size = 1.0f, std::string_view mesh_name = "builtin:cube");
        [[nodiscard]] static MeshData plane(f32 width = 1.0f, f32 depth = 1.0f, std::string_view mesh_name = "builtin:plane");
        [[nodiscard]] static MeshData sphere(f32 radius = 0.5f, u32 rings = 16, u32 sectors = 24, std::string_view mesh_name = "builtin:sphere");
    };

    /// 模型层级节点模板（供 Model::instantiate 在任意 Scene 中展开为带 Parent 关系的 ECS 实体树）
    struct ModelNode {
        std::string        name {};
        i32                parent { -1 }; ///< -1 表示根节点
        vec3               translation { 0.0f, 0.0f, 0.0f };
        quat               rotation    { 1.0f, 0.0f, 0.0f, 0.0f };
        vec3               scale       { 1.0f, 1.0f, 1.0f };
        std::optional<u32> mesh_index  { std::nullopt }; ///< 指向 Model::meshes() 中的下标
        std::vector<u32>   children {};
    };

} // namespace age0
