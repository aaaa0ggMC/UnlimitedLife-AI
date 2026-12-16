#pragma once

#include <age0/context.h>
#include <age0/error.h>

#include <memory>
#include <vector>

namespace age0 {

    namespace internal {
        struct RenderImageState;
    }

    /// 离屏渲染图像像素格式（不暴露 VkFormat）
    enum class ImageFormat : u8 {
        RGBA8Unorm = 0,
        RGBA8Srgb  = 1,
        BGRA8Unorm = 2,
        RGBA16F    = 3
    };

    /// 离屏渲染图像创建规格
    struct RenderImageCreateInfo {
        u32 width { 256 };
        u32 height { 256 };
        ImageFormat format { ImageFormat::RGBA8Unorm };
        bool enable_depth { false };
    };

    /// 可作为 RenderTarget 绑定目标的离屏 GPU 图像（类 SFML RenderTexture 底层存储）
    class RenderImage {
    public:
        RenderImage() noexcept = default;
        ~RenderImage();

        RenderImage(const RenderImage&) = delete;
        RenderImage& operator=(const RenderImage&) = delete;

        RenderImage(RenderImage&& other) noexcept;
        RenderImage& operator=(RenderImage&& other) noexcept;

        /// 依赖 Context 创建离屏渲染图像
        bool create(
            Context& ctx,
            const RenderImageCreateInfo& info = {},
            Reporter rep = Reporter::silent()
        );

        void destroy() noexcept;

        [[nodiscard]] bool valid() const noexcept;
        [[nodiscard]] explicit operator bool() const noexcept { return valid(); }

        [[nodiscard]] Extent2D size() const noexcept;
        [[nodiscard]] ImageFormat format() const noexcept;
        [[nodiscard]] bool has_depth() const noexcept;

        /// 同步将离屏图像像素读回为 RGBA8 字节数组（仅适用于 RGBA8/BGRA8 格式，常用于截图与测试校验）
        bool readback_rgba8(std::vector<u8>& out_rgba, Reporter rep = Reporter::silent()) const;

        /// 内部状态访问（仅供 RenderTarget 等 age0 内部组件使用）
        [[nodiscard]] const std::shared_ptr<internal::RenderImageState>& internal_state() const noexcept {
            return m_state;
        }

    private:
        std::shared_ptr<internal::RenderImageState> m_state {};
    };

} // namespace age0
