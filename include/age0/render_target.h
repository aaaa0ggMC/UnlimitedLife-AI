#pragma once

#include <age0/components/light.h>
#include <age0/error.h>
#include <age0/render_image.h>
#include <age0/render_surface.h>
#include <alib0/ecs/entity.h>

#include <memory>
#include <utility>

namespace age0 {

    namespace internal {
        struct RenderTargetState;
    }

    class Camera;
    class RenderTarget;
    class Scene;

    /// 可绘制对象概念（支持 obj.draw(target) 零虚函数双分发；登记于 REGISTRY.md）
    template<class T, class TargetT = RenderTarget>
    concept Drawable = requires(T&& obj, TargetT& target) {
        std::forward<T>(obj).draw(target);
    };

    /// AGE0 统一渲染基座 PushConstant（128 bytes，精准打满 Vulkan 规范保底上限；CPU 每物体算一次 mvp 并配合 6 平面 AABB 视锥剔除）
    struct alignas(16) RenderConstants {
        mat4 model_matrix { 1.0f };
        mat4 mvp_matrix   { 1.0f };
    };
    static_assert(sizeof(RenderConstants) == 128, "age0::RenderConstants must be 128 bytes");

    /// RenderTarget 当前绑定的目标种类
    enum class RenderTargetKind : u8 {
        None    = 0,
        Surface = 1,
        Image   = 2
    };

    /// RenderTarget 渲染特性三态策略
    enum class FeaturePolicy : u8 {
        Optional    = 0, ///< 默认：自动切换到当前硬件与目标能力下的最佳着色器特化变体（不支持时安全降级）
        RequiredOn  = 1, ///< 强制开启：目标与硬件必须支持指定特性，否则通过 Reporter 报错
        RequiredOff = 2  ///< 强制关闭：锁定无该特性的最轻量特化变体，且完全跳过相关 GPU 资源分配
    };

    /// RenderTarget 级渲染特性与特化策略配置
    struct RenderTargetFeatures {
        FeaturePolicy lighting                { FeaturePolicy::Optional };
        LightingMode  preferred_light         { LightingMode::Pbr };
        FeaturePolicy depth_test              { FeaturePolicy::Optional };
        FeaturePolicy shadows                 { FeaturePolicy::Optional };
        u32           shadow_budget_per_frame { 4 }; ///< 分帧时间片预算：每帧最多重绘的脏/到期 Shadow Atlas Tile 数量
    };

    /// 类 SFML 统一渲染目标：可绑定至 RenderSurface（窗口交换链）或 RenderImage（离屏图像）
    class RenderTarget {
    public:
        RenderTarget() noexcept = default;
        explicit RenderTarget(RenderSurface& surface) noexcept;
        RenderTarget(RenderSurface& surface, const RenderTargetFeatures& features, Reporter rep = Reporter::silent()) noexcept;
        explicit RenderTarget(RenderImage& image) noexcept;
        RenderTarget(RenderImage& image, const RenderTargetFeatures& features, Reporter rep = Reporter::silent()) noexcept;
        ~RenderTarget();

        RenderTarget(const RenderTarget&) = delete;
        RenderTarget& operator=(const RenderTarget&) = delete;

        RenderTarget(RenderTarget&& other) noexcept;
        RenderTarget& operator=(RenderTarget&& other) noexcept;

        /// 绑定至窗口呈现表面（RenderSurface）
        bool bind(RenderSurface& surface, Reporter rep = Reporter::silent());

        /// 绑定至离屏渲染图像（RenderImage）
        bool bind(RenderImage& image, Reporter rep = Reporter::silent());

        /// 解除绑定（若存在正在录制的帧会自动安全中止）
        void unbind() noexcept;

        [[nodiscard]] bool is_bound() const noexcept;
        [[nodiscard]] RenderTargetKind kind() const noexcept;
        [[nodiscard]] Extent2D size() const noexcept;

        /// 设置当前目标使用的全局 View-Projection 矩阵（未显式设置时默认按视口尺寸生成屏幕空间正交 VP 矩阵）
        void set_view_projection(const mat4& vp) noexcept;
        void reset_view_projection() noexcept;
        [[nodiscard]] mat4 view_projection() const noexcept;

        /// 绑定 ECS 复合相机对象（每帧 begin_frame 与 view_projection() 自动同步视口并拉取 VP 矩阵）
        bool bind_camera(
            Camera& camera,
            bool auto_viewport = true,
            Reporter rep = Reporter::silent()
        );

        /// 绑定场景中具备 Transform + Viewer + Projector 组件的任意 ECS 实体
        bool bind_camera(
            Scene& scene,
            alib0::ecs::Entity camera_entity,
            bool auto_viewport = true,
            Reporter rep = Reporter::silent()
        );
        void unbind_camera() noexcept;
        [[nodiscard]] bool has_camera() const noexcept;
        [[nodiscard]] alib0::ecs::Entity camera_entity() const noexcept;
        /// 主动同步已绑定 Camera 的 VP 矩阵（适用于帧内移动相机后立即绘制）
        void sync_camera() noexcept;

        /// 配置/查询 RenderTarget 渲染特性三态策略（RequiredOn / RequiredOff / Optional）
        bool set_features(const RenderTargetFeatures& features, Reporter rep = Reporter::silent());
        [[nodiscard]] const RenderTargetFeatures& features() const noexcept;

        /// 设置/查询默认 3D 物体管线的光照模式（便捷入口：Unlit 等价于 lighting=RequiredOff）
        void set_lighting_mode(LightingMode mode) noexcept;
        [[nodiscard]] LightingMode lighting_mode() const noexcept;
        [[nodiscard]] LightingMode resolved_lighting_mode() const noexcept;

        /// 设置/查询该 RenderTarget 使用的 3D 物体着色器 ID（默认 kBuiltinObjectShaderId）
        void set_shader(ShaderId id) noexcept;
        [[nodiscard]] ShaderId shader() const noexcept;

        /// 查询该 RenderTarget 是否已为当前目标分配独立 Light UBO（RequiredOff 时保持 false 零分配）
        [[nodiscard]] bool has_light_ubo_allocated() const noexcept;

        /// 阴影系统状态查询（Cached + Time-Sliced Shadow Atlas）
        [[nodiscard]] bool shadows_enabled() const noexcept;
        [[nodiscard]] bool has_shadow_atlas_allocated() const noexcept;
        [[nodiscard]] u32  frame_shadow_tiles_rendered() const noexcept;
        [[nodiscard]] u32  frame_shadow_tiles_active() const noexcept;

        /// 开启/关闭 CPU 侧基于 Mesh AABB 的 6 平面齐次视锥剔除（默认开启）
        void set_frustum_culling(bool enabled) noexcept;
        [[nodiscard]] bool frustum_culling() const noexcept;
        /// 查询当前/上一帧 draw_mesh 被视锥剔除掉的物体数量与实际提交绘制数量
        [[nodiscard]] u32 frame_culled_count() const noexcept;
        [[nodiscard]] u32 frame_drawn_count() const noexcept;

        /// 开始新帧并清屏：窗口最小化/暂停时返回 false（静默跳过本帧），正常进入录制返回 true
        [[nodiscard]] bool begin_frame(
            Color clear_color = Color::cornflower(),
            Reporter rep = Reporter::silent()
        );

        /// 结束当前帧并提交呈现（Surface 执行 Present，Image 执行离屏提交）
        bool end_frame(Reporter rep = Reporter::silent());

        /// 类 SFML 统一绘制入口：`target.draw(scene)` 零虚函数转发至 `scene.draw(target)`
        template<class DrawableT, class... Args>
            requires requires(DrawableT&& d, RenderTarget& self, Args&&... args) {
                std::forward<DrawableT>(d).draw(self, std::forward<Args>(args)...);
            }
        inline void draw(DrawableT&& drawable, Args&&... args) {
            if (!is_recording()) return;
            std::forward<DrawableT>(drawable).draw(*this, std::forward<Args>(args)...);
        }

        /// 使用默认内置 3D 物体着色器（自动按目标格式缓存管线并推送 128B RenderConstants）绘制已注册网格
        void draw_mesh(MeshId mesh, const mat4& model_matrix, Reporter rep = Reporter::silent());
        /// 使用自定义每物体 MaterialParams 绘制已注册网格（经每帧 Material SSBO + firstInstance 零额外 PushConstant 传入）
        void draw_mesh(
            MeshId mesh,
            const mat4& model_matrix,
            const MaterialParams& material,
            bool receive_shadow = true,
            Reporter rep = Reporter::silent()
        );

        [[nodiscard]] bool is_recording() const noexcept;

        /// 内部状态访问（仅供后续 age0 绘制原语/批处理器使用）
        [[nodiscard]] const std::shared_ptr<internal::RenderTargetState>& internal_state() const noexcept {
            return m_state;
        }

    private:
        std::shared_ptr<internal::RenderTargetState> m_state {};
    };

} // namespace age0
