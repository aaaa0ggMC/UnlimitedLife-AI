#pragma once

#include <age0/error.h>
#include <alib0/storage/stable_string_view.h>

#include <memory>
#include <string>
#include <string_view>

namespace age0 {

    namespace internal {
        struct ContextState;
    }

    /// AGE0 引擎总控上下文创建规格（完全屏蔽底层图形 API 细节）
    struct ContextCreateInfo {
        std::string app_name { "AGE0 Application" };
        u32 app_version_major { 0 };
        u32 app_version_minor { 1 };
        u32 app_version_patch { 0 };
        bool enable_validation { false };
        bool prefer_dynamic_rendering { true };
        bool headless { false }; ///< 无头模式（仅离屏/测试，不初始化桌面窗口扩展）
        void* native_window { nullptr }; ///< Android 平台默认 ANativeWindow*（桌面端忽略）
    };

    /// Android 平台约定：在 android_main / APP_CMD_INIT_WINDOW 中登记当前 ANativeWindow*（桌面端可忽略）
    void set_android_native_window(void* native_window) noexcept;

    /// 读取已登记的 Android ANativeWindow*（未设置时返回 nullptr）
    [[nodiscard]] void* android_native_window() noexcept;

    /// AGE0 引擎总控上下文：所有子对象（RenderSurface、RenderImage、纹理、字体等）均依赖其创建与共享生命周期
    class Context {
    public:
        Context() noexcept = default;
        ~Context();

        Context(const Context&) = delete;
        Context& operator=(const Context&) = delete;

        Context(Context&& other) noexcept;
        Context& operator=(Context&& other) noexcept;

        /// 初始化引擎总控上下文（仅创建逻辑上下文与字符串池；GPU 设备按需在首次创建 Surface/Image 时自动拉起）
        bool create(const ContextCreateInfo& info = {}, Reporter rep = Reporter::silent());

        /// 显式释放上下文引用（若仍有子对象存活，底层 GPU 状态将随最后一个子对象安全销毁）
        void destroy() noexcept;

        [[nodiscard]] bool valid() const noexcept;
        [[nodiscard]] explicit operator bool() const noexcept { return valid(); }

        /// 驻留字符串至上下文全局稳定字符串池（返回永久地址稳定的 stable_string_view）
        [[nodiscard]] alib0::stable_string_view intern(std::string_view text);

        /// 等待底层 GPU 队列空闲
        void wait_idle() const noexcept;

        /// 查询已激活的图形设备名称（尚未拉起 GPU 时返回空串）
        [[nodiscard]] std::string_view device_name() const noexcept;

        /// 查询底层是否启用了动态渲染路径
        [[nodiscard]] bool using_dynamic_rendering() const noexcept;

        /// 查询是否处于无头配置模式
        [[nodiscard]] bool is_headless() const noexcept;

        /// 内部状态访问（仅供 age0 子对象实现使用）
        [[nodiscard]] const std::shared_ptr<internal::ContextState>& internal_state() const noexcept {
            return m_state;
        }

    private:
        std::shared_ptr<internal::ContextState> m_state {};
    };

} // namespace age0
