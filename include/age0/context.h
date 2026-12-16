#pragma once

#include <age0/error.h>
#include <alib0/io.h>
#include <alib0/storage/stable_string_view.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace age0 {

    enum class TextBackend : u8;
    struct MeshData;
    struct MaterialData;
    using MeshId     = u64;
    using MaterialId = u64;

    /// 资源注册重名冲突策略
    enum class NameConflictPolicy : u8 {
        Error         = 0, ///< 冲突时通过 Reporter 上报 ErrorAge::AlreadyCreated 并返回无效 ID
        AutoRename    = 1, ///< 冲突时自动追加后缀（如 name#2）注册新资源并返回新 ID
        ReuseExisting = 2  ///< 冲突时直接复用已存在的资源 ID
    };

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
        usize staging_chunk_bytes { 4u * 1024u * 1024u };      ///< 每线程初始常驻 Staging 缓冲大小（默认 4 MiB）
        usize staging_max_chunk_bytes { 64u * 1024u * 1024u }; ///< 每线程 Staging 自动扩容上限（默认 64 MiB）
        u32   staging_grow_chunk_threshold { 2 };              ///< 单次上传分片数 >= 该阈值时触发自动扩容（0 表示禁用扩容）
    };

    /// Context Per-TID Staging 池运行时监测统计
    struct StagingStats {
        usize active_thread_slots { 0 };
        usize total_staging_bytes { 0 };
        u64   total_uploads       { 0 };
        u64   total_chunks        { 0 };
        u64   auto_grows          { 0 };
    };

    /// 已注册 Mesh 的只读元信息（包围盒与顶点数/索引数）
    struct MeshInfo {
        vec3 aabb_min     { 0.0f };
        vec3 aabb_max     { 0.0f };
        u32  vertex_count { 0 };
        u32  index_count  { 0 };
        bool valid        { false };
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

        /// 查询已激活的图形设备名称（尚未拉起 GPU 时返回空串）
        [[nodiscard]] std::string_view device_name() const noexcept;

        /// 查询底层是否启用了动态渲染路径
        [[nodiscard]] bool using_dynamic_rendering() const noexcept;

        /// 查询是否处于无头配置模式
        [[nodiscard]] bool is_headless() const noexcept;

        // ==================== 内置字体与文字后端管理 ====================

        /// 向引擎全局字形池装配字体（经 alib0::Entry / IOContext 读取，跨平台兼容桌面/Android/内存）
        bool add_font(
            alib0::stable_string_view name,
            const alib0::Entry& entry,
            Reporter rep = Reporter::silent()
        );
        bool add_font(
            alib0::stable_string_view name,
            alib0::IOContext& io,
            Reporter rep = Reporter::silent()
        );
        inline bool add_font(
            alib0::stable_string_view name,
            alib0::IOContext&& io,
            Reporter rep = Reporter::silent()
        ) {
            return add_font(name, io, rep);
        }

        /// 查询当前激活的文字渲染后端
        [[nodiscard]] TextBackend text_backend() const noexcept;

        /// 查询当前设备支持的所有文字渲染后端（内置 #embed 着色器编译探测通过的集合）
        [[nodiscard]] std::vector<TextBackend> available_text_backends() const;

        /// 切换文字渲染后端（自动保留已加载字体与已有 Text 实例）
        bool set_text_backend(TextBackend backend, Reporter rep = Reporter::silent());

        // ==================== Mesh / Material 资源注册表 ====================

        /// 上传并注册网格（默认 Error：非空名称冲突时通过 rep 上报 ErrorAge::AlreadyCreated）
        [[nodiscard]] MeshId register_mesh(
            const MeshData& mesh,
            Reporter rep = Reporter::silent(),
            NameConflictPolicy conflict = NameConflictPolicy::Error
        );

        /// 注册材质（默认 Error：非空名称冲突时通过 rep 上报 ErrorAge::AlreadyCreated）
        [[nodiscard]] MaterialId register_material(
            const MaterialData& material,
            Reporter rep = Reporter::silent(),
            NameConflictPolicy conflict = NameConflictPolicy::Error
        );

        [[nodiscard]] MeshId find_mesh(std::string_view name) const noexcept;
        [[nodiscard]] MaterialId find_material(std::string_view name) const noexcept;
        [[nodiscard]] const MaterialData* get_material(MaterialId id) const noexcept;
        [[nodiscard]] MeshInfo mesh_info(MeshId id) const noexcept;

        /// 查询 Context 内所有线程 Staging 池的当前容量、分片与自动扩容统计
        [[nodiscard]] StagingStats staging_stats() const noexcept;

        /// 内部状态访问（仅供 age0 子对象实现使用）
        [[nodiscard]] const std::shared_ptr<internal::ContextState>& internal_state() const noexcept {
            return m_state;
        }

    private:
        std::shared_ptr<internal::ContextState> m_state {};
    };

} // namespace age0
