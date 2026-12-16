#pragma once

#include <age0/context.h>
#include <age0/error.h>
#include <age0/render_target.h>
#include <alib0/storage/stable_string_view.h>

#include <memory>
#include <string_view>

namespace age0 {

    namespace internal {
        struct TextState;
    }

    /// 无效字体句柄哨兵常量（登记于 REGISTRY.md）
    inline constexpr u16 kInvalidFontId = 0xFFFFu;
    /// AGE0 文字后端数量（登记于 REGISTRY.md）
    inline constexpr usize age0_text_backend_count = 4;

    /// 文字渲染后端类型（Context 自动探测并择优启用，支持运行期切换）
    enum class TextBackend : u8 {
        BitmapAtlas = 0, ///< 位图图集（小字最锐利）
        FreeTypeSdf = 1, ///< FreeType 原生 SDF
        FastSdf     = 2, ///< Felzenszwalb O(N) 精确 EDT SDF（缩放/旋转/描边通吃）
        GpuCurves   = 3  ///< GPU 解析二次贝塞尔曲线（无限放大无锯齿）
    };

    [[nodiscard]] inline constexpr std::string_view text_backend_name(TextBackend b) noexcept {
        switch (b) {
        case TextBackend::BitmapAtlas: return "Bitmap Atlas";
        case TextBackend::FreeTypeSdf: return "FreeType SDF";
        case TextBackend::FastSdf:     return "Fast EDT SDF";
        case TextBackend::GpuCurves:   return "GPU Vector Curves";
        }
        return "Unknown";
    }

    /// 文本默认样式（不暴露任何底层图形类型）
    struct TextStyle {
        f32                       font_size { 24.0f };
        alib0::stable_string_view font_name { "default" };
        Color                     color { Color::white() };
        f32                       italic { 0.0f };
        f32                       rotation { 0.0f };
        f32                       padding { 0.0f };
        f32                       bold { 0.0f };
        f32                       line_height_scale { 1.35f };
    };

    /// 类 SFML 富文本可绘制对象：支持逐字编辑（含 32B 对齐预留 user_data / user_flags 供霓虹等特效扩展）与 RenderTarget 自动合批绘制
    class Text {
    public:
        /// 逐字编辑代理（不暴露底层结构）
        class CharRef {
        public:
            CharRef(Text& owner, usize index) noexcept : m_owner(owner), m_index(index) {}

            CharRef& set_char(char32_t cp) noexcept;
            CharRef& set_char(char ascii) noexcept {
                return set_char(static_cast<char32_t>(static_cast<unsigned char>(ascii)));
            }
            CharRef& set_char(std::string_view utf8_char) noexcept;
            CharRef& set_color(Color c) noexcept;
            CharRef& set_italic(f32 shear) noexcept;
            CharRef& set_italic(bool enable) noexcept { return set_italic(enable ? 0.22f : 0.0f); }
            CharRef& set_size(f32 px) noexcept;
            CharRef& set_rotation(f32 deg) noexcept;
            CharRef& set_padding(f32 px) noexcept;
            CharRef& set_bold(f32 weight) noexcept;
            CharRef& set_font(std::string_view font_name) noexcept;
            CharRef& set_user_data(vec4 data) noexcept;
            CharRef& set_user_flags(u32 flags) noexcept;

        private:
            Text& m_owner;
            usize m_index { 0 };
        };

        Text() noexcept = default;
        ~Text();

        Text(const Text&) = delete;
        Text& operator=(const Text&) = delete;

        Text(Text&& other) noexcept;
        Text& operator=(Text&& other) noexcept;

        /// 依赖 Context 创建可编辑文本对象（自动触发 Context 内置文字着色器探测与字形池初始化）
        bool create(
            Context& ctx,
            std::string_view utf8 = {},
            const TextStyle& style = {},
            Reporter rep = Reporter::silent()
        );

        void destroy() noexcept;

        [[nodiscard]] bool valid() const noexcept;
        [[nodiscard]] explicit operator bool() const noexcept { return valid(); }

        void set_string(std::string_view utf8);
        void set_position(vec3 pos) noexcept;
        inline void set_position(vec2 pos, f32 z = 0.0f) noexcept { set_position(vec3(pos.x, pos.y, z)); }
        [[nodiscard]] vec3 position() const noexcept;
        void set_model_matrix(const mat4& model) noexcept;
        [[nodiscard]] mat4 model_matrix() const noexcept;
        void set_color(Color c) noexcept;
        void set_font_size(f32 px) noexcept;

        [[nodiscard]] usize char_count() const noexcept;
        [[nodiscard]] CharRef operator[](usize idx) noexcept { return CharRef(*this, idx); }

        /// 响应 `target.draw(text)` 双分发：由 RenderTarget 自动绑定内置着色器并合批绘制
        /// （最佳实践：手动绘制时将多个 Text 尽量连续提交，可自动合并为单次 Instanced DrawCall）
        void draw(RenderTarget& target);

        [[nodiscard]] const std::shared_ptr<internal::TextState>& internal_state() const noexcept {
            return m_state;
        }

    private:
        friend class CharRef;
        std::shared_ptr<internal::TextState> m_state {};
    };

    static_assert(Drawable<Text>, "age0::Text must satisfy age0::Drawable");

} // namespace age0
