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

    /// AGE0 统一渲染基座 PushConstant（128 bytes，精准打满 Vulkan 规范保底上限；VS 内计算 vp_matrix * model_matrix）
    struct alignas(16) RenderConstants {
        mat4 model_matrix { 1.0f };
        mat4 vp_matrix    { 1.0f };
    };
    static_assert(sizeof(RenderConstants) == 128, "age0::RenderConstants must be 128 bytes");

    /// RenderTarget 当前绑定的目标种类
    enum class RenderTargetKind : u8 {
        None    = 0,
        Surface = 1,
        Image   = 2
    };

    /// 类 SFML 统一渲染目标：可绑定至 RenderSurface（窗口交换链）或 RenderImage（离屏图像）
    class RenderTarget {
    public:
        RenderTarget() noexcept = default;
        explicit RenderTarget(RenderSurface& surface) noexcept;
        explicit RenderTarget(RenderImage& image) noexcept;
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

        /// 设置/查询默认 3D 物体管线的光照模式（通过 Vulkan Specialization Constants 编译期特化自动切换）
        void set_lighting_mode(LightingMode mode) noexcept;
        [[nodiscard]] LightingMode lighting_mode() const noexcept;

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

        [[nodiscard]] bool is_recording() const noexcept;

        /// 内部状态访问（仅供后续 age0 绘制原语/批处理器使用）
        [[nodiscard]] const std::shared_ptr<internal::RenderTargetState>& internal_state() const noexcept {
            return m_state;
        }

    private:
        std::shared_ptr<internal::RenderTargetState> m_state {};
    };

} // namespace age0
