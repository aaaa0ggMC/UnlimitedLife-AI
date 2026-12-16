#pragma once

#include <alib0/io.h>
#include <alib0/storage/hash_map.h>
#include <ave0/text/text.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ave0 {

    /// 核心字形池：装配多字体 Font（stable_string_view 命名）、切换 4 种存储后端、构造 Text 对象
    class GlyphPool {
    public:
        GlyphPool() = default;
        ~GlyphPool() { shutdown(); }

        GlyphPool(const GlyphPool&) = delete;
        GlyphPool& operator=(const GlyphPool&) = delete;

        bool init(Device& device, UploadContext& upload_ctx, GlyphBackendKind kind = GlyphBackendKind::FastEdtSdf,
                  Reporter rep = Reporter::silent());
        inline bool init(RenderProfile& profile, GlyphBackendKind kind = GlyphBackendKind::FastEdtSdf,
                         Reporter rep = Reporter::silent()) {
            return init(profile.device(), profile.upload_context(), kind, rep);
        }
        void shutdown() noexcept;

        bool switch_backend(GlyphBackendKind kind, Reporter rep = Reporter::silent());

        /// 装配字体（经 alib0::IOContext / alib0::Entry 读取字节并用 FT_New_Memory_Face 加载；字体名要求 stable_string_view）
        bool add_font(alib0::stable_string_view name, alib0::IOContext& io,
                      Reporter rep = Reporter::silent());
        inline bool add_font(alib0::stable_string_view name, alib0::IOContext&& io,
                             Reporter rep = Reporter::silent()) {
            return add_font(name, io, rep);
        }
        inline bool add_font(alib0::stable_string_view name, const alib0::Entry& entry,
                             Reporter rep = Reporter::silent()) {
            auto io = entry.open();
            return add_font(name, io, rep);
        }

        [[nodiscard]] FontId find_font(std::string_view name) const noexcept;

        [[nodiscard]] Text load(std::string_view utf8, const TextStyle& style = {});

        void begin_frame() noexcept;
        void flush_uploads();
        void reset_cache();

        [[nodiscard]] ResolvedGlyph resolve(FontId font_id, char32_t codepoint, f32 font_size_px);

        [[nodiscard]] inline GlyphBackendKind backend_kind() const noexcept {
            return m_storage ? m_storage->kind() : GlyphBackendKind::FastEdtSdf;
        }
        [[nodiscard]] inline DefaultTextShaderPaths default_shaders() const noexcept {
            return default_text_shaders_for(backend_kind());
        }
        [[nodiscard]] inline VkDescriptorSetLayout descriptor_set_layout() const noexcept {
            return m_storage ? m_storage->descriptor_set_layout() : VK_NULL_HANDLE;
        }
        [[nodiscard]] inline VkDescriptorSet descriptor_set() const noexcept {
            return m_storage ? m_storage->descriptor_set() : VK_NULL_HANDLE;
        }
        [[nodiscard]] inline u64 generation() const noexcept {
            return m_pool_generation + (m_storage ? m_storage->generation() : 0);
        }
        [[nodiscard]] inline GlyphStorageMetrics metrics() const noexcept {
            return m_storage ? m_storage->metrics() : GlyphStorageMetrics {};
        }

        [[nodiscard]] static std::vector<char32_t> decode_utf8(std::string_view text);
        [[nodiscard]] static char32_t decode_utf8_first(std::string_view text) noexcept;

    private:
        struct RegisteredFont {
            FontId                    id { 0 };
            alib0::stable_string_view name {};
            std::vector<u8>           bytes {};
        };

        Device*                                  m_device { nullptr };
        UploadContext*                           m_upload_ctx { nullptr };
        std::unique_ptr<IGlyphStorage>           m_storage {};
        std::vector<RegisteredFont>              m_fonts {};
        alib0::HashMap<std::string_view, FontId> m_font_map {};
        u64                                      m_pool_generation { 1 };
    };

} // namespace ave0
