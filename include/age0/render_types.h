#pragma once

#include <age0/types.h>
#include <alib0/ecs/entity.h>

#include <string_view>
#include <utility>

namespace age0 {

    class RenderTarget;

    /// 可绘制对象概念（支持 obj.draw(target) 零虚函数双分发；登记于 REGISTRY.md）
    template<class T, class TargetT = RenderTarget>
    concept Drawable = requires(T&& obj, TargetT& target) {
        std::forward<T>(obj).draw(target);
    };

    /// 引擎级轻量资源句柄类型（不暴露任何 ave0 / Vulkan 资源对象）
    enum class MeshId : u64 {};
    enum class MaterialId : u64 {};
    enum class TextureId : u64 {};
    using ShaderId   = u64;

    /// 无效资源句柄哨兵常量（登记于 REGISTRY.md）
    inline constexpr MeshId     kInvalidMeshId {};
    inline constexpr MaterialId kInvalidMaterialId {};
    inline constexpr TextureId  kInvalidTextureId {};
    inline constexpr ShaderId   kInvalidShaderId   = 0;

    /// 渲染队列分类（决定排序与混合阶段）
    enum class RenderQueue : u8 {
        Opaque      = 0, ///< 不透明几何体（优先从近到远绘制）
        AlphaTest   = 1, ///< Alpha 裁剪几何体（植被/镂空）
        Transparent = 2, ///< 半透明物体（从远到近排序混合）
        Overlay     = 3  ///< 顶层叠加（UI / HUD / 调试线框）
    };

    /// Clustered Forward+ 光照管线常量（登记于 REGISTRY.md；与 Froxel 体积雾共享视锥 3D 划分约定）
    inline constexpr usize age0_max_local_lights               = 1024;
    inline constexpr u32   age0_cluster_dim_x                  = 16;
    inline constexpr u32   age0_cluster_dim_y                  = 9;
    inline constexpr u32   age0_cluster_dim_z                  = 24;
    inline constexpr u32   age0_cluster_total_count            = age0_cluster_dim_x * age0_cluster_dim_y * age0_cluster_dim_z;
    inline constexpr u32   age0_cluster_max_lights_per_cluster = 64;

    /// Cached Time-Sliced Shadow Atlas 与每帧材质 SSBO 常量（登记于 REGISTRY.md）
    inline constexpr u32   age0_shadow_atlas_size              = 2048;
    inline constexpr u32   age0_shadow_atlas_grid              = 4;
    inline constexpr u32   age0_shadow_atlas_max_tiles         = age0_shadow_atlas_grid * age0_shadow_atlas_grid;
    inline constexpr u32   age0_max_materials_per_frame        = 2048;

    /// RenderTarget 默认 3D 物体着色器的光照模式（通过 Vulkan Specialization Constants 编译期特化）
    enum class LightingMode : u8 {
        Unlit      = 0, ///< 无光照法线/半球着色（驱动编译期 DCE 裁除所有光照循环）
        BlinnPhong = 1, ///< 经典 Blinn-Phong 光照（方向光 + 局部点/聚光灯 + 镜面高光）
        Pbr        = 2  ///< Cook-Torrance GGX PBR（方向光 + 局部点/聚光灯 + ACES 色调映射）
    };

    [[nodiscard]] inline constexpr std::string_view lighting_mode_name(LightingMode m) noexcept {
        switch (m) {
        case LightingMode::Unlit:      return "Unlit";
        case LightingMode::BlinnPhong: return "Blinn-Phong";
        case LightingMode::Pbr:        return "PBR (GGX)";
        }
        return "Unknown";
    }

    /// 表面材质参数（纯数据，既可作为 ECS 组件也可直接传入 RenderTarget::draw_mesh）
    struct MaterialParams : DirtyMarker {
        Color     base_color        { Color::white() };
        Color     emissive          { Color::transparent() };
        f32       emissive_strength { 1.0f };
        f32       metallic          { 0.0f };
        f32       roughness         { 0.5f };
        f32       specular          { 0.08f };
        f32       shininess         { 24.0f };
        f32       checker_scale     { 0.0f }; ///< >0 时启用世界空间棋盘/石砖程序化纹理（建筑地板/基座演示用）
        TextureId albedo_map        { kInvalidTextureId };
        TextureId normal_map        { kInvalidTextureId };

        inline void reset() noexcept {
            base_color        = Color::white();
            emissive          = Color::transparent();
            emissive_strength = 1.0f;
            metallic          = 0.0f;
            roughness         = 0.5f;
            specular          = 0.08f;
            shininess         = 24.0f;
            checker_scale     = 0.0f;
            albedo_map        = kInvalidTextureId;
            normal_map        = kInvalidTextureId;
            dm_mark();
        }
    };

    namespace internal {
        /// 生成包含 scene_id、entity.id、entity.version 与 light_type 的非零 Shadow Atlas 缓存键
        [[nodiscard]] inline u64 compute_shadow_owner_key(
            u64 scene_id,
            alib0::ecs::Entity e,
            u8 light_type
        ) noexcept {
            const u64 entity_bits =
                (static_cast<u64>(e.version) << 32) | static_cast<u64>(e.id);
            u64 h = scene_id * 0x9E3779B97F4A7C15ULL;
            h ^= entity_bits + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
            h ^= (static_cast<u64>(light_type) + 1ULL) * 0xBF58476D1CE4E5B9ULL;
            h ^= (h >> 30);
            h *= 0xBF58476D1CE4E5B9ULL;
            h ^= (h >> 27);
            h *= 0x94D049BB133111EBULL;
            h ^= (h >> 31);
            return h == 0 ? 1ULL : h;
        }
    } // namespace internal

} // namespace age0
