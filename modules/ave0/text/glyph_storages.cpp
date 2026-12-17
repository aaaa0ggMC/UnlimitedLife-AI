#include <ave0/render.h>
#include <ave0/text.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H

#define STBRP_STATIC
#define STB_RECT_PACK_IMPLEMENTATION
#include <stb/stb_rect_pack.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace ave0 {

    namespace {

        // =====================================================================
        // Felzenszwalb & Huttenlocher O(N) 精确 1D/2D 欧氏距离变换（纯迭代）
        // =====================================================================
        void edt_1d(const f32* f, f32* d, int n,
                    std::vector<int>& v, std::vector<f32>& z) {
            constexpr f32 kInf = 1e20f;
            int k = 0;
            v[0] = 0;
            z[0] = -kInf;
            z[1] = +kInf;
            for (int q = 1; q < n; ++q) {
                f32 s = 0.0f;
                while (true) {
                    const int vk = v[k];
                    s = ((f[q] + static_cast<f32>(q * q))
                        - (f[vk] + static_cast<f32>(vk * vk)))
                        / static_cast<f32>(2 * (q - vk));
                    if (s > z[k]) break;
                    --k;
                    if (k < 0) {
                        k = 0;
                        break;
                    }
                }
                ++k;
                v[k] = q;
                z[k] = s;
                z[k + 1] = +kInf;
            }
            k = 0;
            for (int q = 0; q < n; ++q) {
                while (z[k + 1] < static_cast<f32>(q)) {
                    ++k;
                }
                const int diff = q - v[k];
                d[q] = static_cast<f32>(diff * diff) + f[v[k]];
            }
        }

        void compute_2d_edt(std::vector<f32>& grid, int w, int h,
                            std::vector<f32>& tmp_f,
                            std::vector<f32>& tmp_d,
                            std::vector<int>& v,
                            std::vector<f32>& z) {
            for (int x = 0; x < w; ++x) {
                for (int y = 0; y < h; ++y) tmp_f[y] = grid[y * w + x];
                edt_1d(tmp_f.data(), tmp_d.data(), h, v, z);
                for (int y = 0; y < h; ++y) grid[y * w + x] = tmp_d[y];
            }
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) tmp_f[x] = grid[y * w + x];
                edt_1d(tmp_f.data(), tmp_d.data(), w, v, z);
                for (int x = 0; x < w; ++x) grid[y * w + x] = tmp_d[x];
            }
        }

        // =====================================================================
        // 通用多层 Texture2DArray 图集存储（BitmapAtlas / FreeTypeSdf / FastEdtSdf）
        // =====================================================================
        class AtlasGlyphStorage final : public IGlyphStorage {
        public:
            explicit AtlasGlyphStorage(GlyphBackendKind kind) noexcept
                : m_kind(kind)
                , m_page_size(kind == GlyphBackendKind::BitmapAtlas ? 512u : 1024u)
                , m_max_pages(4u)
                , m_sdf_base_px(48u)
                , m_sdf_spread(6u) {}

            ~AtlasGlyphStorage() override { shutdown(); }

            [[nodiscard]] GlyphBackendKind kind() const noexcept override { return m_kind; }

            bool init(Device& dev, UploadContext& upload_ctx, Reporter rep) override {
                shutdown();
                m_device = &dev;
                m_upload_ctx = &upload_ctx;
                m_device_state = dev.shared_state();
                if (!m_device_state || m_device_state->handle == VK_NULL_HANDLE) return false;

                if (FT_Init_FreeType(&m_ft_lib) != 0) {
                    rep.report(ErrorAve::InvalidArgument, "AtlasGlyphStorage: FT_Init_FreeType failed");
                    return false;
                }

                VkDescriptorSetLayoutBinding b {};
                b.binding = 0;
                b.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                b.descriptorCount = 1;
                b.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

                VkDescriptorSetLayoutCreateInfo dlci {};
                dlci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
                dlci.bindingCount = 1;
                dlci.pBindings = &b;
                if (vkCreateDescriptorSetLayout(m_device_state->handle, &dlci, m_device_state->allocator, &m_ds_layout) != VK_SUCCESS) {
                    return false;
                }

                VkDescriptorPoolSize ps { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 };
                VkDescriptorPoolCreateInfo dpci {};
                dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
                dpci.maxSets = 1;
                dpci.poolSizeCount = 1;
                dpci.pPoolSizes = &ps;
                if (vkCreateDescriptorPool(m_device_state->handle, &dpci, m_device_state->allocator, &m_ds_pool) != VK_SUCCESS) {
                    return false;
                }

                VkDescriptorSetAllocateInfo dsai {};
                dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
                dsai.descriptorPool = m_ds_pool;
                dsai.descriptorSetCount = 1;
                dsai.pSetLayouts = &m_ds_layout;
                if (vkAllocateDescriptorSets(m_device_state->handle, &dsai, &m_ds) != VK_SUCCESS) {
                    return false;
                }

                SamplerCreateInfo sci {};
                sci.mag_filter = VK_FILTER_LINEAR;
                sci.min_filter = VK_FILTER_LINEAR;
                sci.address_u = AddressMode::ClampToEdge;
                sci.address_v = AddressMode::ClampToEdge;
                sci.address_w = AddressMode::ClampToEdge;
                if (!m_sampler.create(dev, sci, rep)) return false;

                ImageCreateInfo ici {};
                ici.width = m_page_size;
                ici.height = m_page_size;
                ici.array_layers = m_max_pages;
                ici.format = Format::R8Unorm;
                ici.usage = ImageUsage::Sampled | ImageUsage::TransferDst;
                ici.create_view = false;
                if (!m_image.create(dev, ici, rep)) return false;

                ImageViewCreateInfo ivci {};
                ivci.image = m_image.handle();
                ivci.format = Format::R8Unorm;
                ivci.aspect = ImageAspect::Color;
                ivci.view_type = ImageViewType::D2Array;
                ivci.base_array_layer = 0;
                ivci.layer_count = m_max_pages;
                if (!m_view.create(dev, ivci, rep)) return false;

                VkDescriptorImageInfo dii {
                    .sampler = m_sampler.handle(),
                    .imageView = m_view.handle(),
                    .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                };
                VkWriteDescriptorSet w {};
                w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                w.dstSet = m_ds;
                w.dstBinding = 0;
                w.descriptorCount = 1;
                w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                w.pImageInfo = &dii;
                vkUpdateDescriptorSets(m_device_state->handle, 1, &w, 0, nullptr);

                init_pages();
                upload_all_pages();
                return true;
            }

            void shutdown() noexcept override {
                if (m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
                    vkDeviceWaitIdle(m_device_state->handle);
                    if (m_ds_pool != VK_NULL_HANDLE) {
                        vkDestroyDescriptorPool(m_device_state->handle, m_ds_pool, m_device_state->allocator);
                        m_ds_pool = VK_NULL_HANDLE;
                        m_ds = VK_NULL_HANDLE;
                    }
                    if (m_ds_layout != VK_NULL_HANDLE) {
                        vkDestroyDescriptorSetLayout(m_device_state->handle, m_ds_layout, m_device_state->allocator);
                        m_ds_layout = VK_NULL_HANDLE;
                    }
                }
                m_view.destroy();
                m_image.destroy();
                m_sampler.destroy();
                m_device_state.reset();

                for (auto& face : m_faces) {
                    if (face) FT_Done_Face(face);
                }
                m_faces.clear();
                if (m_ft_lib) {
                    FT_Done_FreeType(m_ft_lib);
                    m_ft_lib = nullptr;
                }
                m_pages.clear();
                m_cache.clear();
                m_dirty_rects.clear();
                m_device = nullptr;
                m_upload_ctx = nullptr;
            }

            bool register_font(FontId id, std::span<const u8> font_bytes, Reporter rep) override {
                if (!m_ft_lib || font_bytes.empty()) return false;
                if (id >= m_faces.size()) m_faces.resize(static_cast<std::size_t>(id) + 1, nullptr);
                if (m_faces[id]) {
                    FT_Done_Face(m_faces[id]);
                    m_faces[id] = nullptr;
                }
                if (FT_New_Memory_Face(m_ft_lib, font_bytes.data(), static_cast<FT_Long>(font_bytes.size()), 0, &m_faces[id]) != 0) {
                    rep.report(ErrorAve::InvalidArgument, "AtlasGlyphStorage: FT_New_Memory_Face failed ({} bytes)", font_bytes.size());
                    return false;
                }
                FT_Select_Charmap(m_faces[id], FT_ENCODING_UNICODE);
                return true;
            }

            void begin_frame() noexcept override {
                ++m_frame_counter;
            }

            [[nodiscard]] ResolvedGlyph resolve(FontId font_id, char32_t codepoint, f32 font_size_px) override {
                if (font_id >= m_faces.size() || !m_faces[font_id]) return {};

                const bool is_bitmap = (m_kind == GlyphBackendKind::BitmapAtlas);
                const u16 key_px = is_bitmap
                    ? static_cast<u16>(std::clamp(std::lround(font_size_px), 8L, 192L))
                    : static_cast<u16>(m_sdf_base_px);

                const GlyphKey key { font_id, codepoint, key_px };
                auto it = m_cache.find(key);
                if (it != m_cache.end()) {
                    ++m_stat_hits;
                    it->second.last_used_frame = m_frame_counter;
                    it->second.heat = it->second.heat * 0.96f + 1.0f;
                    return make_resolved(it->second, font_size_px);
                }

                ++m_stat_misses;
                const CachedGlyph* cg = rasterize_and_insert(key);
                if (!cg) return {};
                return make_resolved(*cg, font_size_px);
            }

            void flush_uploads() override {
                if (!m_device || !m_upload_ctx || !m_image.valid() || m_dirty_rects.empty()) return;

                std::vector<bool> full_layer(m_max_pages, false);
                for (const auto& dr : m_dirty_rects) {
                    if (dr.full_page && dr.layer < m_max_pages) full_layer[dr.layer] = true;
                }

                std::size_t total_bytes = 0;
                for (u32 l = 0; l < m_max_pages; ++l) {
                    if (full_layer[l]) total_bytes += static_cast<std::size_t>(m_page_size) * m_page_size;
                }
                for (const auto& dr : m_dirty_rects) {
                    if (dr.layer < m_max_pages && !full_layer[dr.layer]) {
                        total_bytes += static_cast<std::size_t>(dr.w) * dr.h;
                    }
                }
                if (total_bytes == 0) {
                    m_dirty_rects.clear();
                    return;
                }

                Buffer staging;
                if (!staging.create(*m_device, BufferCreateInfo {
                        .size = total_bytes,
                        .usage = BufferUsage::TransferSrc,
                        .memory_usage = MemoryUsage::CpuToGpu,
                        .persistent_map = true
                    })) {
                    return;
                }
                auto* dst = static_cast<u8*>(staging.map());
                if (!dst) return;

                std::vector<VkBufferImageCopy> copies;
                copies.reserve(m_dirty_rects.size() + m_max_pages);
                std::size_t offset = 0;

                for (u32 l = 0; l < m_max_pages; ++l) {
                    if (!full_layer[l]) continue;
                    const auto& px = m_pages[l].cpu_pixels;
                    std::memcpy(dst + offset, px.data(), px.size());
                    VkBufferImageCopy c {};
                    c.bufferOffset = offset;
                    c.bufferRowLength = m_page_size;
                    c.bufferImageHeight = m_page_size;
                    c.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, l, 1 };
                    c.imageExtent = { m_page_size, m_page_size, 1 };
                    copies.push_back(c);
                    offset += px.size();
                }

                for (const auto& dr : m_dirty_rects) {
                    if (dr.layer >= m_max_pages || full_layer[dr.layer] || dr.w == 0 || dr.h == 0) continue;
                    const auto& src = m_pages[dr.layer].cpu_pixels;
                    for (u32 row = 0; row < dr.h; ++row) {
                        std::memcpy(dst + offset + static_cast<std::size_t>(row) * dr.w,
                                    src.data() + static_cast<std::size_t>(dr.y + row) * m_page_size + dr.x,
                                    dr.w);
                    }
                    VkBufferImageCopy c {};
                    c.bufferOffset = offset;
                    c.bufferRowLength = dr.w;
                    c.bufferImageHeight = dr.h;
                    c.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, dr.layer, 1 };
                    c.imageOffset = { static_cast<i32>(dr.x), static_cast<i32>(dr.y), 0 };
                    c.imageExtent = { dr.w, dr.h, 1 };
                    copies.push_back(c);
                    offset += static_cast<std::size_t>(dr.w) * dr.h;
                }

                (void)m_upload_ctx->submit_immediate([&](VkCommandBuffer cmd) {
                    UploadContext::cmd_image_barrier(
                        cmd,
                        m_image.handle(),
                        m_image_initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        m_image_initialized ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                        m_image_initialized ? static_cast<VkAccessFlags>(VK_ACCESS_SHADER_READ_BIT) : VkAccessFlags { 0 },
                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_ACCESS_TRANSFER_WRITE_BIT,
                        { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, m_max_pages }
                    );
                    vkCmdCopyBufferToImage(cmd, staging.handle(), m_image.handle(),
                                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                           static_cast<u32>(copies.size()), copies.data());
                    UploadContext::cmd_image_barrier(
                        cmd,
                        m_image.handle(),
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_ACCESS_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                        VK_ACCESS_SHADER_READ_BIT,
                        { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, m_max_pages }
                    );
                });

                m_image_initialized = true;
                m_dirty_rects.clear();
            }

            void reset_cache() override {
                m_cache.clear();
                m_dirty_rects.clear();
                m_stat_hits = 0;
                m_stat_misses = 0;
                m_stat_repacks = 0;
                m_stat_evicted = 0;
                m_stat_total_repack_ms = 0.0;
                init_pages();
                upload_all_pages();
                ++m_generation;
            }

            [[nodiscard]] VkDescriptorSetLayout descriptor_set_layout() const noexcept override { return m_ds_layout; }
            [[nodiscard]] VkDescriptorSet descriptor_set() const noexcept override { return m_ds; }
            [[nodiscard]] u64 generation() const noexcept override { return m_generation; }

            [[nodiscard]] GlyphStorageMetrics metrics() const noexcept override {
                return GlyphStorageMetrics {
                    .cached_glyphs   = m_cache.size(),
                    .cache_hits      = m_stat_hits,
                    .cache_misses    = m_stat_misses,
                    .repacks         = m_stat_repacks,
                    .evicted_glyphs  = m_stat_evicted,
                    .vram_bytes      = static_cast<u64>(m_page_size) * m_page_size * m_max_pages,
                    .total_repack_ms = m_stat_total_repack_ms
                };
            }

        private:
            struct GlyphKey {
                FontId   font_id { 0 };
                char32_t codepoint { 0 };
                u16      px_size { 0 };
                bool operator==(const GlyphKey&) const noexcept = default;
            };
            struct GlyphKeyHash {
                std::size_t operator()(const GlyphKey& k) const noexcept {
                    return (static_cast<std::size_t>(k.font_id) << 48)
                         ^ (static_cast<std::size_t>(k.px_size) << 32)
                         ^ static_cast<std::size_t>(k.codepoint);
                }
            };

            struct CachedGlyph {
                u32 page_layer { 0 };
                u16 x { 0 };
                u16 y { 0 };
                u16 w { 0 };
                u16 h { 0 };
                f32 bearing_x { 0.0f };
                f32 bearing_y { 0.0f };
                f32 advance { 0.0f };
                u16 base_px { 0 };
                u64 last_used_frame { 0 };
                f32 heat { 1.0f };
            };

            struct AtlasPage {
                stbrp_context           packer {};
                std::vector<stbrp_node> nodes {};
                std::vector<u8>         cpu_pixels {};
            };

            struct DirtyRect {
                u32  layer { 0 };
                u32  x { 0 };
                u32  y { 0 };
                u32  w { 0 };
                u32  h { 0 };
                bool full_page { false };
            };

            void init_pages() {
                m_pages.resize(m_max_pages);
                for (auto& p : m_pages) {
                    p.nodes.resize(m_page_size);
                    stbrp_init_target(&p.packer, static_cast<int>(m_page_size), static_cast<int>(m_page_size),
                                      p.nodes.data(), static_cast<int>(p.nodes.size()));
                    p.cpu_pixels.assign(static_cast<std::size_t>(m_page_size) * m_page_size, 0u);
                }
            }

            void upload_all_pages() {
                m_dirty_rects.clear();
                for (u32 l = 0; l < m_max_pages; ++l) {
                    m_dirty_rects.push_back(DirtyRect { l, 0, 0, m_page_size, m_page_size, true });
                }
                flush_uploads();
            }

            [[nodiscard]] ResolvedGlyph make_resolved(const CachedGlyph& cg, f32 req_size_px) const noexcept {
                const f32 scale = (m_kind == GlyphBackendKind::BitmapAtlas || cg.base_px == 0)
                    ? 1.0f
                    : (req_size_px / static_cast<f32>(cg.base_px));
                const f32 inv_p = 1.0f / static_cast<f32>(m_page_size);

                ResolvedGlyph r {};
                r.valid = true;
                r.drawable = (cg.w > 0 && cg.h > 0);
                r.bearing_x = cg.bearing_x * scale;
                r.bearing_y = cg.bearing_y * scale;
                r.width = static_cast<f32>(cg.w) * scale;
                r.height = static_cast<f32>(cg.h) * scale;
                r.advance = cg.advance * scale;
                r.uv_or_em = {
                    static_cast<f32>(cg.x) * inv_p,
                    static_cast<f32>(cg.y) * inv_p,
                    static_cast<f32>(cg.x + cg.w) * inv_p,
                    static_cast<f32>(cg.y + cg.h) * inv_p
                };
                r.resource_id = cg.page_layer;
                return r;
            }

            bool try_pack_rect(u16 w, u16 h, u32& out_layer, u16& out_x, u16& out_y) {
                const int pw = static_cast<int>(w) + 2;
                const int ph = static_cast<int>(h) + 2;
                for (u32 layer = 0; layer < m_max_pages; ++layer) {
                    stbrp_rect r { 0, pw, ph, 0, 0, 0 };
                    stbrp_pack_rects(&m_pages[layer].packer, &r, 1);
                    if (r.was_packed) {
                        out_layer = layer;
                        out_x = static_cast<u16>(r.x + 1);
                        out_y = static_cast<u16>(r.y + 1);
                        return true;
                    }
                }
                return false;
            }

            void repack_by_heat() {
                const auto t0 = std::chrono::steady_clock::now();
                struct Candidate {
                    GlyphKey    key;
                    CachedGlyph glyph;
                    f32         score;
                };
                std::vector<Candidate> cands;
                cands.reserve(m_cache.size());
                for (const auto& [k, g] : m_cache) {
                    const u64 age = (m_frame_counter >= g.last_used_frame) ? (m_frame_counter - g.last_used_frame) : 0;
                    const f32 recency = 1.0f / (1.0f + 0.08f * static_cast<f32>(age));
                    cands.push_back(Candidate { k, g, g.heat * recency });
                }
                std::sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) {
                    return a.score > b.score;
                });

                const std::size_t max_keep = std::min(
                    static_cast<std::size_t>(std::ceil(static_cast<f64>(cands.size()) * 0.70)),
                    static_cast<std::size_t>(std::floor(static_cast<f64>(cands.size()) * 0.85))
                );

                std::vector<std::vector<u8>> old_pixels(m_max_pages);
                for (u32 l = 0; l < m_max_pages; ++l) {
                    old_pixels[l] = std::move(m_pages[l].cpu_pixels);
                }
                init_pages();

                alib0::HashMap<GlyphKey, CachedGlyph, GlyphKeyHash> next_cache;
                next_cache.reserve(max_keep + 16);
                u64 evicted = 0;

                for (std::size_t i = 0; i < cands.size(); ++i) {
                    if (i >= max_keep) {
                        ++evicted;
                        continue;
                    }
                    auto g = cands[i].glyph;
                    if (g.w == 0 || g.h == 0) {
                        next_cache.emplace(cands[i].key, g);
                        continue;
                    }
                    u32 nl = 0;
                    u16 nx = 0, ny = 0;
                    if (!try_pack_rect(g.w, g.h, nl, nx, ny)) {
                        ++evicted;
                        continue;
                    }
                    const auto& src = old_pixels[g.page_layer];
                    auto& dst = m_pages[nl].cpu_pixels;
                    for (u16 row = 0; row < g.h; ++row) {
                        std::memcpy(dst.data() + static_cast<std::size_t>(ny + row) * m_page_size + nx,
                                    src.data() + static_cast<std::size_t>(g.y + row) * m_page_size + g.x,
                                    g.w);
                    }
                    g.page_layer = nl;
                    g.x = nx;
                    g.y = ny;
                    g.heat *= 0.85f;
                    next_cache.emplace(cands[i].key, g);
                }

                m_cache = std::move(next_cache);
                m_dirty_rects.clear();
                for (u32 l = 0; l < m_max_pages; ++l) {
                    m_dirty_rects.push_back(DirtyRect { l, 0, 0, m_page_size, m_page_size, true });
                }

                const auto t1 = std::chrono::steady_clock::now();
                m_stat_total_repack_ms += std::chrono::duration<f64, std::milli>(t1 - t0).count();
                ++m_stat_repacks;
                m_stat_evicted += evicted;
                ++m_generation;
            }

            const CachedGlyph* rasterize_and_insert(const GlyphKey& key) {
                FT_Face face = m_faces[key.font_id];
                FT_Set_Pixel_Sizes(face, 0, key.px_size);

                const FT_UInt glyph_index = FT_Get_Char_Index(face, static_cast<FT_ULong>(key.codepoint));
                if (FT_Load_Glyph(face, glyph_index, FT_LOAD_DEFAULT) != 0) return nullptr;

                std::vector<u8> pixels;
                u16 gw = 0, gh = 0;
                f32 bx = 0.0f, by = 0.0f;

                if (m_kind == GlyphBackendKind::BitmapAtlas) {
                    if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) != 0) return nullptr;
                    const FT_Bitmap& bm = face->glyph->bitmap;
                    gw = static_cast<u16>(bm.width);
                    gh = static_cast<u16>(bm.rows);
                    bx = static_cast<f32>(face->glyph->bitmap_left);
                    by = static_cast<f32>(face->glyph->bitmap_top);
                    pixels.resize(static_cast<std::size_t>(gw) * gh);
                    for (u16 r = 0; r < gh; ++r) {
                        std::memcpy(pixels.data() + static_cast<std::size_t>(r) * gw,
                                    bm.buffer + static_cast<std::size_t>(r) * bm.pitch, gw);
                    }
                } else if (m_kind == GlyphBackendKind::FreeTypeSdf) {
                    if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_SDF) != 0) return nullptr;
                    const FT_Bitmap& bm = face->glyph->bitmap;
                    gw = static_cast<u16>(bm.width);
                    gh = static_cast<u16>(bm.rows);
                    bx = static_cast<f32>(face->glyph->bitmap_left);
                    by = static_cast<f32>(face->glyph->bitmap_top);
                    pixels.resize(static_cast<std::size_t>(gw) * gh);
                    for (u16 r = 0; r < gh; ++r) {
                        std::memcpy(pixels.data() + static_cast<std::size_t>(r) * gw,
                                    bm.buffer + static_cast<std::size_t>(r) * bm.pitch, gw);
                    }
                } else {
                    if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) != 0) return nullptr;
                    const FT_Bitmap& bm = face->glyph->bitmap;
                    if (bm.width > 0 && bm.rows > 0) {
                        const int pad = static_cast<int>(m_sdf_spread);
                        const int w = static_cast<int>(bm.width) + pad * 2;
                        const int h = static_cast<int>(bm.rows) + pad * 2;
                        gw = static_cast<u16>(w);
                        gh = static_cast<u16>(h);
                        bx = static_cast<f32>(face->glyph->bitmap_left - pad);
                        by = static_cast<f32>(face->glyph->bitmap_top + pad);

                        constexpr f32 kInf = 1e20f;
                        const std::size_t total = static_cast<std::size_t>(w) * h;
                        m_edt_out.assign(total, kInf);
                        m_edt_in.assign(total, kInf);
                        for (int y = 0; y < static_cast<int>(bm.rows); ++y) {
                            for (int x = 0; x < static_cast<int>(bm.width); ++x) {
                                const u8 v = bm.buffer[y * bm.pitch + x];
                                const std::size_t idx = static_cast<std::size_t>(y + pad) * w + (x + pad);
                                if (v >= 128) m_edt_out[idx] = 0.0f;
                                else m_edt_in[idx] = 0.0f;
                            }
                        }
                        for (int y = 0; y < h; ++y) {
                            for (int x = 0; x < w; ++x) {
                                if (x < pad || x >= pad + static_cast<int>(bm.width) ||
                                    y < pad || y >= pad + static_cast<int>(bm.rows)) {
                                    m_edt_in[static_cast<std::size_t>(y) * w + x] = 0.0f;
                                }
                            }
                        }

                        const int max_dim = std::max(w, h);
                        if (static_cast<int>(m_edt_tmp_f.size()) < max_dim) {
                            m_edt_tmp_f.resize(max_dim);
                            m_edt_tmp_d.resize(max_dim);
                            m_edt_v.resize(max_dim);
                            m_edt_z.resize(max_dim + 1);
                        }
                        compute_2d_edt(m_edt_out, w, h, m_edt_tmp_f, m_edt_tmp_d, m_edt_v, m_edt_z);
                        compute_2d_edt(m_edt_in, w, h, m_edt_tmp_f, m_edt_tmp_d, m_edt_v, m_edt_z);

                        const f32 inv_spread = 0.5f / static_cast<f32>(m_sdf_spread);
                        pixels.resize(total);
                        for (std::size_t i = 0; i < total; ++i) {
                            const f32 sd = std::sqrt(m_edt_in[i]) - std::sqrt(m_edt_out[i]);
                            const f32 norm = std::clamp(0.5f + sd * inv_spread, 0.0f, 1.0f);
                            pixels[i] = static_cast<u8>(std::lround(norm * 255.0f));
                        }
                    }
                }

                CachedGlyph cg {};
                cg.w = gw;
                cg.h = gh;
                cg.bearing_x = bx;
                cg.bearing_y = by;
                cg.advance = static_cast<f32>(face->glyph->advance.x) / 64.0f;
                cg.base_px = key.px_size;
                cg.last_used_frame = m_frame_counter;
                cg.heat = 1.0f;

                if (gw > 0 && gh > 0) {
                    u32 layer = 0;
                    u16 x = 0, y = 0;
                    if (!try_pack_rect(gw, gh, layer, x, y)) {
                        repack_by_heat();
                        if (!try_pack_rect(gw, gh, layer, x, y)) {
                            return nullptr;
                        }
                    }
                    cg.page_layer = layer;
                    cg.x = x;
                    cg.y = y;

                    auto& dst = m_pages[layer].cpu_pixels;
                    for (u16 r = 0; r < gh; ++r) {
                        std::memcpy(dst.data() + static_cast<std::size_t>(y + r) * m_page_size + x,
                                    pixels.data() + static_cast<std::size_t>(r) * gw, gw);
                    }
                    m_dirty_rects.push_back(DirtyRect { layer, x, y, gw, gh, false });
                }

                auto [ptr, _] = m_cache.insert_or_assign(key, cg);
                return ptr;
            }

            GlyphBackendKind m_kind;
            u32              m_page_size;
            u32              m_max_pages;
            u32              m_sdf_base_px;
            u32              m_sdf_spread;

            Device*                      m_device { nullptr };
            UploadContext*               m_upload_ctx { nullptr };
            std::shared_ptr<DeviceState> m_device_state {};
            FT_Library                   m_ft_lib { nullptr };
            std::vector<FT_Face>         m_faces {};

            VkDescriptorSetLayout m_ds_layout { VK_NULL_HANDLE };
            VkDescriptorPool      m_ds_pool { VK_NULL_HANDLE };
            VkDescriptorSet       m_ds { VK_NULL_HANDLE };
            Sampler               m_sampler {};
            Image                 m_image {};
            ImageView             m_view {};
            bool                  m_image_initialized { false };

            std::vector<AtlasPage>                              m_pages {};
            alib0::HashMap<GlyphKey, CachedGlyph, GlyphKeyHash> m_cache {};
            std::vector<DirtyRect>                              m_dirty_rects {};

            std::vector<f32> m_edt_out {};
            std::vector<f32> m_edt_in {};
            std::vector<f32> m_edt_tmp_f {};
            std::vector<f32> m_edt_tmp_d {};
            std::vector<int> m_edt_v {};
            std::vector<f32> m_edt_z {};

            u64 m_frame_counter { 0 };
            u64 m_generation { 1 };
            u64 m_stat_hits { 0 };
            u64 m_stat_misses { 0 };
            u64 m_stat_repacks { 0 };
            u64 m_stat_evicted { 0 };
            f64 m_stat_total_repack_ms { 0.0 };
        };

        // =====================================================================
        // Slug 风格 GPU 解析二次贝塞尔曲线存储（零图集、零重排、3 SSBO）
        // =====================================================================
        class CurveGlyphStorage final : public IGlyphStorage {
        public:
            ~CurveGlyphStorage() override { shutdown(); }

            [[nodiscard]] GlyphBackendKind kind() const noexcept override {
                return GlyphBackendKind::GpuVectorCurves;
            }

            bool init(Device& dev, UploadContext& upload_ctx, Reporter rep) override {
                shutdown();
                m_device = &dev;
                m_upload_ctx = &upload_ctx;
                m_device_state = dev.shared_state();
                if (!m_device_state || m_device_state->handle == VK_NULL_HANDLE) return false;

                if (FT_Init_FreeType(&m_ft_lib) != 0) {
                    rep.report(ErrorAve::InvalidArgument, "CurveGlyphStorage: FT_Init_FreeType failed");
                    return false;
                }

                VkDescriptorSetLayoutBinding bindings[3] {};
                for (u32 i = 0; i < 3; ++i) {
                    bindings[i].binding = i;
                    bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                    bindings[i].descriptorCount = 1;
                    bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
                }
                VkDescriptorSetLayoutCreateInfo dlci {};
                dlci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
                dlci.bindingCount = 3;
                dlci.pBindings = bindings;
                if (vkCreateDescriptorSetLayout(m_device_state->handle, &dlci, m_device_state->allocator, &m_ds_layout) != VK_SUCCESS) {
                    return false;
                }

                VkDescriptorPoolSize ps { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 };
                VkDescriptorPoolCreateInfo dpci {};
                dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
                dpci.maxSets = 1;
                dpci.poolSizeCount = 1;
                dpci.pPoolSizes = &ps;
                if (vkCreateDescriptorPool(m_device_state->handle, &dpci, m_device_state->allocator, &m_ds_pool) != VK_SUCCESS) {
                    return false;
                }

                VkDescriptorSetAllocateInfo dsai {};
                dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
                dsai.descriptorPool = m_ds_pool;
                dsai.descriptorSetCount = 1;
                dsai.pSetLayouts = &m_ds_layout;
                if (vkAllocateDescriptorSets(m_device_state->handle, &dsai, &m_ds) != VK_SUCCESS) {
                    return false;
                }

                auto make_ssbo = [&](Buffer& buf, VkDeviceSize bytes) -> bool {
                    BufferCreateInfo bci {};
                    bci.size = bytes;
                    bci.usage = BufferUsage::Storage;
                    bci.memory_usage = MemoryUsage::CpuToGpu;
                    bci.persistent_map = true;
                    return buf.create(dev, bci, rep);
                };

                if (!make_ssbo(m_curve_ssbo, kMaxCurves * sizeof(GpuCurveData)) ||
                    !make_ssbo(m_band_ssbo,  kMaxBandIndices * sizeof(u32)) ||
                    !make_ssbo(m_header_ssbo, kMaxHeaders * sizeof(GpuGlyphHeader))) {
                    return false;
                }

                VkDescriptorBufferInfo infos[3] {
                    { m_curve_ssbo.handle(),  0, VK_WHOLE_SIZE },
                    { m_band_ssbo.handle(),   0, VK_WHOLE_SIZE },
                    { m_header_ssbo.handle(), 0, VK_WHOLE_SIZE }
                };
                VkWriteDescriptorSet writes[3] {};
                for (u32 i = 0; i < 3; ++i) {
                    writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    writes[i].dstSet = m_ds;
                    writes[i].dstBinding = i;
                    writes[i].descriptorCount = 1;
                    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                    writes[i].pBufferInfo = &infos[i];
                }
                vkUpdateDescriptorSets(m_device_state->handle, 3, writes, 0, nullptr);
                return true;
            }

            void shutdown() noexcept override {
                if (m_device_state && m_device_state->handle != VK_NULL_HANDLE) {
                    vkDeviceWaitIdle(m_device_state->handle);
                    if (m_ds_pool != VK_NULL_HANDLE) {
                        vkDestroyDescriptorPool(m_device_state->handle, m_ds_pool, m_device_state->allocator);
                        m_ds_pool = VK_NULL_HANDLE;
                        m_ds = VK_NULL_HANDLE;
                    }
                    if (m_ds_layout != VK_NULL_HANDLE) {
                        vkDestroyDescriptorSetLayout(m_device_state->handle, m_ds_layout, m_device_state->allocator);
                        m_ds_layout = VK_NULL_HANDLE;
                    }
                }
                m_curve_ssbo.destroy();
                m_band_ssbo.destroy();
                m_header_ssbo.destroy();
                m_device_state.reset();
                for (auto& f : m_faces) {
                    if (f) FT_Done_Face(f);
                }
                m_faces.clear();
                if (m_ft_lib) {
                    FT_Done_FreeType(m_ft_lib);
                    m_ft_lib = nullptr;
                }
                m_cache.clear();
                m_curves.clear();
                m_band_data.clear();
                m_headers.clear();
                m_uploaded_curves = m_uploaded_bands = m_uploaded_headers = 0;
                m_device = nullptr;
                m_upload_ctx = nullptr;
            }

            bool register_font(FontId id, std::span<const u8> font_bytes, Reporter rep) override {
                if (!m_ft_lib || font_bytes.empty()) return false;
                if (id >= m_faces.size()) m_faces.resize(static_cast<std::size_t>(id) + 1, nullptr);
                if (m_faces[id]) {
                    FT_Done_Face(m_faces[id]);
                    m_faces[id] = nullptr;
                }
                if (FT_New_Memory_Face(m_ft_lib, font_bytes.data(), static_cast<FT_Long>(font_bytes.size()), 0, &m_faces[id]) != 0) {
                    rep.report(ErrorAve::InvalidArgument, "CurveGlyphStorage: FT_New_Memory_Face failed ({} bytes)", font_bytes.size());
                    return false;
                }
                FT_Select_Charmap(m_faces[id], FT_ENCODING_UNICODE);
                return true;
            }

            void begin_frame() noexcept override {}

            [[nodiscard]] ResolvedGlyph resolve(FontId font_id, char32_t codepoint, f32 font_size_px) override {
                if (font_id >= m_faces.size() || !m_faces[font_id]) return {};

                const CurveKey key { font_id, codepoint };
                auto it = m_cache.find(key);
                if (it != m_cache.end()) {
                    ++m_stat_hits;
                    return make_resolved(it->second, font_size_px);
                }

                ++m_stat_misses;
                const CachedCurveGlyph* g = decompose_and_insert(key);
                if (!g) return {};
                return make_resolved(*g, font_size_px);
            }

            void flush_uploads() override {
                if (m_curves.size() > m_uploaded_curves) {
                    const std::size_t n = m_curves.size() - m_uploaded_curves;
                    (void)m_curve_ssbo.write(m_curves.data() + m_uploaded_curves,
                                             n * sizeof(GpuCurveData),
                                             m_uploaded_curves * sizeof(GpuCurveData));
                    m_uploaded_curves = m_curves.size();
                }
                if (m_band_data.size() > m_uploaded_bands) {
                    const std::size_t n = m_band_data.size() - m_uploaded_bands;
                    (void)m_band_ssbo.write(m_band_data.data() + m_uploaded_bands,
                                            n * sizeof(u32),
                                            m_uploaded_bands * sizeof(u32));
                    m_uploaded_bands = m_band_data.size();
                }
                if (m_headers.size() > m_uploaded_headers) {
                    const std::size_t n = m_headers.size() - m_uploaded_headers;
                    (void)m_header_ssbo.write(m_headers.data() + m_uploaded_headers,
                                              n * sizeof(GpuGlyphHeader),
                                              m_uploaded_headers * sizeof(GpuGlyphHeader));
                    m_uploaded_headers = m_headers.size();
                }
            }

            void reset_cache() override {
                m_cache.clear();
                m_curves.clear();
                m_band_data.clear();
                m_headers.clear();
                m_uploaded_curves = m_uploaded_bands = m_uploaded_headers = 0;
                m_stat_hits = m_stat_misses = 0;
                ++m_generation;
            }

            [[nodiscard]] VkDescriptorSetLayout descriptor_set_layout() const noexcept override { return m_ds_layout; }
            [[nodiscard]] VkDescriptorSet descriptor_set() const noexcept override { return m_ds; }
            [[nodiscard]] u64 generation() const noexcept override { return m_generation; }

            [[nodiscard]] GlyphStorageMetrics metrics() const noexcept override {
                const u64 bytes = m_curves.size() * sizeof(GpuCurveData)
                                + m_band_data.size() * sizeof(u32)
                                + m_headers.size() * sizeof(GpuGlyphHeader);
                return GlyphStorageMetrics {
                    .cached_glyphs   = m_cache.size(),
                    .cache_hits      = m_stat_hits,
                    .cache_misses    = m_stat_misses,
                    .repacks         = 0,
                    .evicted_glyphs  = 0,
                    .vram_bytes      = bytes,
                    .total_repack_ms = 0.0
                };
            }

        private:
            static constexpr u32 kBandCount = 8;
            static constexpr std::size_t kMaxCurves = 262144;
            static constexpr std::size_t kMaxBandIndices = 1048576;
            static constexpr std::size_t kMaxHeaders = 32768;

            struct GpuCurveData {
                glm::vec4 p0_p1;
                glm::vec4 p2_pad;
            };
            struct GpuGlyphHeader {
                glm::vec4 bbox;
                u32 hband_offset;
                u32 vband_offset;
                u32 band_count;
                u32 pad;
            };

            struct CurveKey {
                FontId   font_id { 0 };
                char32_t codepoint { 0 };
                bool operator==(const CurveKey&) const noexcept = default;
            };
            struct CurveKeyHash {
                std::size_t operator()(const CurveKey& k) const noexcept {
                    return (static_cast<std::size_t>(k.font_id) << 32) ^ static_cast<std::size_t>(k.codepoint);
                }
            };

            struct CachedCurveGlyph {
                bool      drawable { false };
                u32       header_idx { 0 };
                glm::vec2 bbox_min { 0.0f };
                glm::vec2 bbox_max { 0.0f };
                f32       advance_em { 0.0f };
            };

            struct DecomposeCtx {
                std::vector<GpuCurveData>* out_curves { nullptr };
                f32                        inv_em { 1.0f };
                glm::vec2                  cur { 0.0f };
            };

            static int cb_move_to(const FT_Vector* to, void* user) {
                auto* ctx = static_cast<DecomposeCtx*>(user);
                ctx->cur = { to->x * ctx->inv_em, to->y * ctx->inv_em };
                return 0;
            }
            static int cb_line_to(const FT_Vector* to, void* user) {
                auto* ctx = static_cast<DecomposeCtx*>(user);
                const glm::vec2 p0 = ctx->cur;
                const glm::vec2 p2 { to->x * ctx->inv_em, to->y * ctx->inv_em };
                if (glm::dot(p2 - p0, p2 - p0) > 1e-10f) {
                    const glm::vec2 p1 = 0.5f * (p0 + p2);
                    ctx->out_curves->push_back(GpuCurveData { { p0.x, p0.y, p1.x, p1.y }, { p2.x, p2.y, 0.0f, 0.0f } });
                }
                ctx->cur = p2;
                return 0;
            }
            static int cb_conic_to(const FT_Vector* ctrl, const FT_Vector* to, void* user) {
                auto* ctx = static_cast<DecomposeCtx*>(user);
                const glm::vec2 p0 = ctx->cur;
                const glm::vec2 p1 { ctrl->x * ctx->inv_em, ctrl->y * ctx->inv_em };
                const glm::vec2 p2 { to->x * ctx->inv_em, to->y * ctx->inv_em };
                ctx->out_curves->push_back(GpuCurveData { { p0.x, p0.y, p1.x, p1.y }, { p2.x, p2.y, 0.0f, 0.0f } });
                ctx->cur = p2;
                return 0;
            }
            static int cb_cubic_to(const FT_Vector* c1, const FT_Vector* c2, const FT_Vector* to, void* user) {
                auto* ctx = static_cast<DecomposeCtx*>(user);
                const glm::vec2 p0 = ctx->cur;
                const glm::vec2 p1 { c1->x * ctx->inv_em, c1->y * ctx->inv_em };
                const glm::vec2 p2 { c2->x * ctx->inv_em, c2->y * ctx->inv_em };
                const glm::vec2 p3 { to->x * ctx->inv_em, to->y * ctx->inv_em };
                const glm::vec2 q0 = glm::mix(p0, p1, 0.75f);
                const glm::vec2 q1 = glm::mix(p3, p2, 0.75f);
                const glm::vec2 mid = (q0 + q1) * 0.5f;
                ctx->out_curves->push_back(GpuCurveData { { p0.x, p0.y, q0.x, q0.y }, { mid.x, mid.y, 0.0f, 0.0f } });
                ctx->out_curves->push_back(GpuCurveData { { mid.x, mid.y, q1.x, q1.y }, { p3.x, p3.y, 0.0f, 0.0f } });
                ctx->cur = p3;
                return 0;
            }

            [[nodiscard]] ResolvedGlyph make_resolved(const CachedCurveGlyph& g, f32 font_size_px) const noexcept {
                ResolvedGlyph r {};
                r.valid = true;
                r.drawable = g.drawable;
                r.advance = g.advance_em * font_size_px;
                if (g.drawable) {
                    r.bearing_x = g.bbox_min.x * font_size_px;
                    r.bearing_y = g.bbox_max.y * font_size_px;
                    r.width = (g.bbox_max.x - g.bbox_min.x) * font_size_px;
                    r.height = (g.bbox_max.y - g.bbox_min.y) * font_size_px;
                    r.uv_or_em = { g.bbox_min.x, g.bbox_max.y, g.bbox_max.x, g.bbox_min.y };
                    r.resource_id = g.header_idx;
                }
                return r;
            }

            const CachedCurveGlyph* decompose_and_insert(const CurveKey& key) {
                FT_Face face = m_faces[key.font_id];
                const FT_UInt glyph_index = FT_Get_Char_Index(face, static_cast<FT_ULong>(key.codepoint));
                if (FT_Load_Glyph(face, glyph_index, FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP) != 0) return nullptr;

                const f32 inv_em = 1.0f / static_cast<f32>(std::max<FT_UShort>(face->units_per_EM, 1));
                CachedCurveGlyph cg {};
                cg.advance_em = static_cast<f32>(face->glyph->metrics.horiAdvance) * inv_em;

                std::vector<GpuCurveData> local_curves;
                if (face->glyph->format == FT_GLYPH_FORMAT_OUTLINE && face->glyph->outline.n_contours > 0) {
                    DecomposeCtx ctx { &local_curves, inv_em, { 0.0f, 0.0f } };
                    FT_Outline_Funcs funcs {};
                    funcs.move_to  = cb_move_to;
                    funcs.line_to  = cb_line_to;
                    funcs.conic_to = cb_conic_to;
                    funcs.cubic_to = cb_cubic_to;
                    FT_Outline_Decompose(&face->glyph->outline, &funcs, &ctx);
                }

                if (!local_curves.empty()
                    && m_headers.size() + 1 <= kMaxHeaders
                    && m_curves.size() + local_curves.size() <= kMaxCurves) {
                    glm::vec2 bmin(std::numeric_limits<f32>::max());
                    glm::vec2 bmax(std::numeric_limits<f32>::lowest());
                    for (const auto& c : local_curves) {
                        const glm::vec2 pts[3] { { c.p0_p1.x, c.p0_p1.y }, { c.p0_p1.z, c.p0_p1.w }, { c.p2_pad.x, c.p2_pad.y } };
                        for (const auto& p : pts) {
                            bmin = glm::min(bmin, p);
                            bmax = glm::max(bmax, p);
                        }
                    }
                    const glm::vec2 pad = (bmax - bmin) * 0.04f + glm::vec2(0.01f);
                    bmin -= pad;
                    bmax += pad;

                    const auto base_curve = static_cast<u32>(m_curves.size());
                    m_curves.insert(m_curves.end(), local_curves.begin(), local_curves.end());

                    std::vector<u32> hbands[kBandCount];
                    std::vector<u32> vbands[kBandCount];
                    const glm::vec2 bsize = glm::max(bmax - bmin, glm::vec2(1e-5f));

                    for (std::size_t i = 0; i < local_curves.size(); ++i) {
                        const auto& c = local_curves[i];
                        const f32 min_y = std::min({ c.p0_p1.y, c.p0_p1.w, c.p2_pad.y });
                        const f32 max_y = std::max({ c.p0_p1.y, c.p0_p1.w, c.p2_pad.y });
                        const f32 min_x = std::min({ c.p0_p1.x, c.p0_p1.z, c.p2_pad.x });
                        const f32 max_x = std::max({ c.p0_p1.x, c.p0_p1.z, c.p2_pad.x });

                        const int hy0 = std::clamp(static_cast<int>(std::floor((min_y - bmin.y) / bsize.y * kBandCount)), 0, static_cast<int>(kBandCount) - 1);
                        const int hy1 = std::clamp(static_cast<int>(std::floor((max_y - bmin.y) / bsize.y * kBandCount)), 0, static_cast<int>(kBandCount) - 1);
                        for (int b = hy0; b <= hy1; ++b) hbands[b].push_back(base_curve + static_cast<u32>(i));

                        const int vx0 = std::clamp(static_cast<int>(std::floor((min_x - bmin.x) / bsize.x * kBandCount)), 0, static_cast<int>(kBandCount) - 1);
                        const int vx1 = std::clamp(static_cast<int>(std::floor((max_x - bmin.x) / bsize.x * kBandCount)), 0, static_cast<int>(kBandCount) - 1);
                        for (int b = vx0; b <= vx1; ++b) vbands[b].push_back(base_curve + static_cast<u32>(i));
                    }

                    const auto hband_offset = static_cast<u32>(m_band_data.size());
                    m_band_data.resize(m_band_data.size() + kBandCount * 2, 0u);
                    for (u32 b = 0; b < kBandCount; ++b) {
                        const auto start = static_cast<u32>(m_band_data.size());
                        m_band_data[hband_offset + b * 2] = start;
                        m_band_data[hband_offset + b * 2 + 1] = static_cast<u32>(hbands[b].size());
                        m_band_data.insert(m_band_data.end(), hbands[b].begin(), hbands[b].end());
                    }

                    const auto vband_offset = static_cast<u32>(m_band_data.size());
                    m_band_data.resize(m_band_data.size() + kBandCount * 2, 0u);
                    for (u32 b = 0; b < kBandCount; ++b) {
                        const auto start = static_cast<u32>(m_band_data.size());
                        m_band_data[vband_offset + b * 2] = start;
                        m_band_data[vband_offset + b * 2 + 1] = static_cast<u32>(vbands[b].size());
                        m_band_data.insert(m_band_data.end(), vbands[b].begin(), vbands[b].end());
                    }

                    const auto header_idx = static_cast<u32>(m_headers.size());
                    m_headers.push_back(GpuGlyphHeader {
                        .bbox         = { bmin.x, bmin.y, bmax.x, bmax.y },
                        .hband_offset = hband_offset,
                        .vband_offset = vband_offset,
                        .band_count   = kBandCount,
                        .pad          = 0
                    });

                    cg.drawable = true;
                    cg.header_idx = header_idx;
                    cg.bbox_min = bmin;
                    cg.bbox_max = bmax;
                }

                auto [ptr, _] = m_cache.insert_or_assign(key, cg);
                return ptr;
            }

            Device*                      m_device { nullptr };
            UploadContext*               m_upload_ctx { nullptr };
            std::shared_ptr<DeviceState> m_device_state {};
            FT_Library                   m_ft_lib { nullptr };
            std::vector<FT_Face>         m_faces {};

            VkDescriptorSetLayout m_ds_layout { VK_NULL_HANDLE };
            VkDescriptorPool      m_ds_pool { VK_NULL_HANDLE };
            VkDescriptorSet       m_ds { VK_NULL_HANDLE };
            Buffer                m_curve_ssbo {};
            Buffer                m_band_ssbo {};
            Buffer                m_header_ssbo {};

            alib0::HashMap<CurveKey, CachedCurveGlyph, CurveKeyHash> m_cache {};
            std::vector<GpuCurveData>   m_curves {};
            std::vector<u32>            m_band_data {};
            std::vector<GpuGlyphHeader> m_headers {};
            std::size_t                 m_uploaded_curves { 0 };
            std::size_t                 m_uploaded_bands { 0 };
            std::size_t                 m_uploaded_headers { 0 };

            u64 m_generation { 1 };
            u64 m_stat_hits { 0 };
            u64 m_stat_misses { 0 };
        };

    } // namespace

    std::unique_ptr<IGlyphStorage> create_glyph_storage(GlyphBackendKind kind) {
        if (kind == GlyphBackendKind::GpuVectorCurves) {
            return std::make_unique<CurveGlyphStorage>();
        }
        return std::make_unique<AtlasGlyphStorage>(kind);
    }

} // namespace ave0
