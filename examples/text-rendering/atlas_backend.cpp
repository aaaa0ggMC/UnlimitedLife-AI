#define STB_RECT_PACK_IMPLEMENTATION
#include "atlas_backend.h"
#include "curve_backend.h"
#include "fast_sdf_backend.h"
#include "instanced_backend.h"
#include "sdf_backend.h"

#include <alib0/io.h>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace text_playground {

    namespace {

        /// 迭代 UTF-8 解码为 UTF-32 codepoint（非法序列回退为 U+FFFD）
        [[nodiscard]] auto decode_utf8(std::string_view text) -> std::vector<ave0::u32> {
            std::vector<ave0::u32> out;
            out.reserve(text.size());
            std::size_t i = 0;
            while (i < text.size()) {
                const auto c0 = static_cast<ave0::u8>(text[i]);
                if (c0 < 0x80u) {
                    out.push_back(c0);
                    ++i;
                } else if ((c0 & 0xE0u) == 0xC0u && i + 1 < text.size()) {
                    const auto c1 = static_cast<ave0::u8>(text[i + 1]);
                    if ((c1 & 0xC0u) == 0x80u) {
                        out.push_back(((c0 & 0x1Fu) << 6) | (c1 & 0x3Fu));
                        i += 2;
                    } else {
                        out.push_back(0xFFFDu);
                        ++i;
                    }
                } else if ((c0 & 0xF0u) == 0xE0u && i + 2 < text.size()) {
                    const auto c1 = static_cast<ave0::u8>(text[i + 1]);
                    const auto c2 = static_cast<ave0::u8>(text[i + 2]);
                    if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u) {
                        out.push_back(((c0 & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu));
                        i += 3;
                    } else {
                        out.push_back(0xFFFDu);
                        ++i;
                    }
                } else if ((c0 & 0xF8u) == 0xF0u && i + 3 < text.size()) {
                    const auto c1 = static_cast<ave0::u8>(text[i + 1]);
                    const auto c2 = static_cast<ave0::u8>(text[i + 2]);
                    const auto c3 = static_cast<ave0::u8>(text[i + 3]);
                    if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u && (c3 & 0xC0u) == 0x80u) {
                        out.push_back(((c0 & 0x07u) << 18) | ((c1 & 0x3Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu));
                        i += 4;
                    } else {
                        out.push_back(0xFFFDu);
                        ++i;
                    }
                } else {
                    out.push_back(0xFFFDu);
                    ++i;
                }
            }
            return out;
        }

        constexpr ave0::u8 kFlagBold    = 1u << 0;
        constexpr ave0::u8 kFlagItalic  = 1u << 1;
        constexpr ave0::u8 kFlagHinting = 1u << 2;

    } // namespace

    auto create_all_backends() -> std::vector<std::unique_ptr<ITextRenderer>> {
        std::vector<std::unique_ptr<ITextRenderer>> out;
        out.push_back(std::make_unique<FreeTypeAtlasRenderer>());
        out.push_back(std::make_unique<FreeTypeSdfRenderer>());
        out.push_back(std::make_unique<FastEdtSdfRenderer>());
        out.push_back(std::make_unique<GpuCurveRenderer>());
        out.push_back(std::make_unique<InstancedTextBackend>(text_engine::GlyphBackendKind::BitmapAtlas));
        out.push_back(std::make_unique<InstancedTextBackend>(text_engine::GlyphBackendKind::FreeTypeSdf));
        out.push_back(std::make_unique<InstancedTextBackend>(text_engine::GlyphBackendKind::FastEdtSdf));
        out.push_back(std::make_unique<InstancedTextBackend>(text_engine::GlyphBackendKind::GpuVectorCurves));
        out.push_back(std::make_unique<NullTextRenderer>());
        return out;
    }

    auto FreeTypeAtlasRenderer::setup(ave0::RenderProfile& profile, bool enable_imgui_preview, alib0::Reporter rep) -> bool {
        m_profile = &profile;
        m_enable_imgui_preview = enable_imgui_preview;
        if (!init_freetype(rep)) return false;
        if (!init_pipeline(rep)) return false;
        if (!rebuild_atlas_resources(rep)) return false;
        return true;
    }

    auto FreeTypeAtlasRenderer::init_freetype(alib0::Reporter rep) -> bool {
        if (FT_Init_FreeType(&m_ft_lib) != 0) {
            rep.report(ave0::ErrorAve::ProfileStageFailed, "FreeTypeAtlasRenderer: FT_Init_FreeType failed");
            return false;
        }
        if (FT_New_Face(m_ft_lib, m_font_path.c_str(), 0, &m_ft_face) != 0) {
            rep.report(ave0::ErrorAve::ProfileStageFailed,
                "FreeTypeAtlasRenderer: failed to load font '{}'", m_font_path);
            return false;
        }
        FT_Select_Charmap(m_ft_face, FT_ENCODING_UNICODE);
        return true;
    }

    auto FreeTypeAtlasRenderer::init_pipeline(alib0::Reporter rep) -> bool {
        auto& dev = m_profile->device();

        const auto vertex_input = ave0::vertex_layout<TextVertex>().build();
        const auto push_layout = ave0::constant_layout<TextPushConstants>().build();

        ave0::GraphicsPassDesc desc {};
        desc.vertex_input = vertex_input;
        desc.bindings = ave0::parse_descriptor_bindings(R"([["sampler", 0, "fragment"]])", VK_SHADER_STAGE_FRAGMENT_BIT, rep);
        desc.push_constants = {
            VkPushConstantRange {
                .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                .offset = 0,
                .size = static_cast<ave0::u32>(push_layout.total_size)
            }
        };
        desc.cull_mode = VK_CULL_MODE_NONE;
        desc.depth_test = false;
        desc.depth_write = false;
        desc.blend_enable = true;
        if (m_profile->headless() && m_profile->has_offscreen_target()) {
            const auto& target = m_profile->offscreen_target();
            if (dev.using_dynamic_rendering()) {
                desc.color_format = target.color_format();
                if (target.has_depth()) desc.depth_format = target.depth_format();
            } else {
                desc.render_pass = target.render_pass();
            }
        } else {
            if (dev.using_dynamic_rendering()) {
                desc.color_format = m_profile->swapchain().format();
            } else {
                desc.render_pass = m_profile->render_pass().handle();
            }
        }

        auto vert_io = alib0::load_entry("assets/text-rendering/shaders/text-atlas-vert.spv", rep).open();
        auto frag_io = alib0::load_entry("assets/text-rendering/shaders/text-atlas-frag.spv", rep).open();
        if (!m_pass.create(dev, vert_io, frag_io, desc, rep)) {
            return false;
        }

        // 预分配可容纳 16384 个字形（98304 顶点）的持久映射顶点缓冲
        m_vertex_capacity = 16384u * 6u;
        if (!m_vertex_buffer.create(
                dev,
                ave0::BufferCreateInfo {
                    .size = m_vertex_capacity * sizeof(TextVertex),
                    .usage = ave0::BufferUsage::Vertex,
                    .memory_usage = ave0::MemoryUsage::CpuToGpu,
                    .persistent_map = true
                },
                rep)) {
            return false;
        }

        m_atlas_ds = m_profile->descriptor_pool().allocate(m_pass.descriptor_set_layout(), rep);
        if (m_atlas_ds == VK_NULL_HANDLE) {
            return false;
        }
        return true;
    }

    auto FreeTypeAtlasRenderer::destroy_atlas_resources() noexcept -> void {
        if (m_profile && m_profile->device().valid()) {
            (void)m_profile->device().wait_idle();
        }
        for (auto& ds : m_preview_ds) {
            ave0::imgui::unregister_texture(ds);
        }
        m_preview_ds.clear();

        if (m_profile && m_profile->device().valid()) {
            const VkDevice vk_dev = m_profile->device().handle();
            for (VkImageView v : m_preview_views) {
                if (v != VK_NULL_HANDLE) {
                    vkDestroyImageView(vk_dev, v, nullptr);
                }
            }
        }
        m_preview_views.clear();
        m_atlas_array_view.destroy();
        m_atlas_image.destroy();
        m_sampler.destroy();
    }

    auto FreeTypeAtlasRenderer::rebuild_atlas_resources(alib0::Reporter rep) -> bool {
        destroy_atlas_resources();
        auto& dev = m_profile->device();

        ave0::SamplerCreateInfo sci {};
        sci.mag_filter = m_linear_filter ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        sci.min_filter = m_linear_filter ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        sci.address_u = ave0::AddressMode::ClampToEdge;
        sci.address_v = ave0::AddressMode::ClampToEdge;
        sci.address_w = ave0::AddressMode::ClampToEdge;
        if (!m_sampler.create(dev, sci, rep)) {
            return false;
        }

        ave0::ImageCreateInfo ici {};
        ici.width = m_page_size;
        ici.height = m_page_size;
        ici.array_layers = m_max_pages;
        ici.format = ave0::Format::R8Unorm;
        ici.usage = ave0::ImageUsage::Sampled | ave0::ImageUsage::TransferDst;
        ici.create_view = false;
        if (!m_atlas_image.create(dev, ici, rep)) {
            return false;
        }

        ave0::ImageViewCreateInfo avci {};
        avci.image = m_atlas_image.handle();
        avci.format = ave0::Format::R8Unorm;
        avci.aspect = ave0::ImageAspect::Color;
        avci.view_type = ave0::ImageViewType::D2Array;
        avci.base_array_layer = 0;
        avci.layer_count = m_max_pages;
        if (!m_atlas_array_view.create(dev, avci, rep)) {
            return false;
        }

        // 更新主渲染 shader 的 sampler2DArray 描述符
        VkDescriptorImageInfo img_info {
            .sampler = m_sampler.handle(),
            .imageView = m_atlas_array_view.handle(),
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
        };
        VkWriteDescriptorSet write {};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = m_atlas_ds;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &img_info;
        vkUpdateDescriptorSets(dev.handle(), 1, &write, 0, nullptr);

        // 仅在交互模式下为每一页建立单层 2D ImageView（带 RRR1 Swizzle），供 ImGui 直观预览灰度图集
        if (m_enable_imgui_preview) {
            m_preview_views.resize(m_max_pages, VK_NULL_HANDLE);
            m_preview_ds.resize(m_max_pages, VK_NULL_HANDLE);
            for (ave0::u32 layer = 0; layer < m_max_pages; ++layer) {
                VkImageViewCreateInfo vci {};
                vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                vci.image = m_atlas_image.handle();
                vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
                vci.format = VK_FORMAT_R8_UNORM;
                vci.components = {
                    VK_COMPONENT_SWIZZLE_R,
                    VK_COMPONENT_SWIZZLE_R,
                    VK_COMPONENT_SWIZZLE_R,
                    VK_COMPONENT_SWIZZLE_ONE
                };
                vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1 };
                if (vkCreateImageView(dev.handle(), &vci, nullptr, &m_preview_views[layer]) == VK_SUCCESS) {
                    m_preview_ds[layer] = ave0::imgui::register_texture(
                        m_sampler.handle(), m_preview_views[layer], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                    );
                }
            }
        }

        // 重置所有页的 Skyline 打包器与 CPU 镜像
        m_pages.clear();
        m_pages.resize(m_max_pages);
        for (auto& page : m_pages) {
            page.rp_nodes.resize(m_page_size);
            stbrp_init_target(&page.rp_ctx, static_cast<int>(m_page_size), static_cast<int>(m_page_size),
                              page.rp_nodes.data(), static_cast<int>(page.rp_nodes.size()));
            page.cpu_pixels.assign(static_cast<std::size_t>(m_page_size) * m_page_size, 0u);
            page.used_pixels = 0;
            page.dirty = true;
        }
        m_cache.clear();
        m_dirty_rects.clear();
        m_preview_page = std::clamp(m_preview_page, 0, static_cast<int>(m_max_pages) - 1);

        // 将所有层清零并转换至 SHADER_READ_ONLY_OPTIMAL
        upload_all_pages();
        return true;
    }

    auto FreeTypeAtlasRenderer::shutdown() -> void {
        destroy_atlas_resources();
        m_vertex_buffer.destroy();
        m_pass.destroy();
        m_atlas_ds = VK_NULL_HANDLE;

        if (m_ft_face != nullptr) {
            FT_Done_Face(m_ft_face);
            m_ft_face = nullptr;
        }
        if (m_ft_lib != nullptr) {
            FT_Done_FreeType(m_ft_lib);
            m_ft_lib = nullptr;
        }
        m_pages.clear();
        m_cache.clear();
        m_profile = nullptr;
    }

    auto FreeTypeAtlasRenderer::rasterize_glyph(
        const GlyphKey& key,
        std::vector<ave0::u8>& out_bitmap,
        ave0::u16& out_w,
        ave0::u16& out_h,
        ave0::f32& out_bx,
        ave0::f32& out_by,
        ave0::f32& out_adv
    ) -> bool {
        if (!m_ft_face) return false;

        FT_Set_Pixel_Sizes(m_ft_face, 0, key.pixel_size);
        const FT_Int32 load_flags = (key.flags & kFlagHinting)
            ? FT_LOAD_DEFAULT
            : (FT_LOAD_NO_HINTING | FT_LOAD_NO_AUTOHINT);

        if (FT_Load_Char(m_ft_face, key.codepoint, load_flags) != 0) {
            return false;
        }

        FT_GlyphSlot slot = m_ft_face->glyph;
        if (slot->format == FT_GLYPH_FORMAT_OUTLINE) {
            if (key.flags & kFlagBold) {
                const FT_Pos strength = static_cast<FT_Pos>(std::max<ave0::u16>(1, key.pixel_size / 24)) * 64;
                FT_Outline_Embolden(&slot->outline, strength);
            }
            if (key.flags & kFlagItalic) {
                FT_Matrix shear { 1 << 16, static_cast<FT_Fixed>(0.22 * (1 << 16)), 0, 1 << 16 };
                FT_Outline_Transform(&slot->outline, &shear);
            }
        }
        if (FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL) != 0) {
            return false;
        }

        const FT_Bitmap& bmp = slot->bitmap;
        out_w = static_cast<ave0::u16>(bmp.width);
        out_h = static_cast<ave0::u16>(bmp.rows);
        out_bx = static_cast<ave0::f32>(slot->bitmap_left);
        out_by = static_cast<ave0::f32>(slot->bitmap_top);
        out_adv = static_cast<ave0::f32>(slot->advance.x) / 64.0f;

        out_bitmap.resize(static_cast<std::size_t>(out_w) * out_h);
        if (out_w > 0 && out_h > 0 && bmp.buffer != nullptr) {
            for (ave0::u16 row = 0; row < out_h; ++row) {
                const ave0::u8* src = bmp.buffer + static_cast<std::size_t>(row) * static_cast<std::size_t>(std::abs(bmp.pitch));
                std::memcpy(out_bitmap.data() + static_cast<std::size_t>(row) * out_w, src, out_w);
            }
        }
        return true;
    }

    auto FreeTypeAtlasRenderer::get_or_load_glyph(const GlyphKey& key, bool allow_repack) -> GlyphEntry* {
        if (auto it = m_cache.find(key); it != m_cache.end()) {
            ++m_stat_hits;
            ++it->second.use_count;
            it->second.last_used_frame = m_frame_counter;
            return &it->second;
        }

        ++m_stat_misses;
        std::vector<ave0::u8> bmp;
        ave0::u16 bw = 0, bh = 0;
        ave0::f32 bx = 0.0f, by = 0.0f, adv = 0.0f;
        if (!rasterize_glyph(key, bmp, bw, bh, bx, by, adv)) {
            return nullptr;
        }

        if (bw == 0 || bh == 0) {
            auto [it, _] = m_cache.emplace(key, GlyphEntry {
                .bearing_x = bx,
                .bearing_y = by,
                .advance = adv,
                .use_count = 1,
                .last_used_frame = m_frame_counter,
                .has_bitmap = false
            });
            return &it->second;
        }

        const ave0::u32 req_w = bw + m_padding * 2;
        const ave0::u32 req_h = bh + m_padding * 2;
        if (req_w > m_page_size || req_h > m_page_size) {
            return nullptr; // 单字超过整页尺寸
        }

        auto try_pack_into_pages = [&](ave0::u32& out_layer, ave0::u16& out_x, ave0::u16& out_y) -> bool {
            for (ave0::u32 layer = 0; layer < m_max_pages; ++layer) {
                stbrp_rect rect {};
                rect.w = static_cast<stbrp_coord>(req_w);
                rect.h = static_cast<stbrp_coord>(req_h);
                stbrp_pack_rects(&m_pages[layer].rp_ctx, &rect, 1);
                if (rect.was_packed) {
                    out_layer = layer;
                    out_x = static_cast<ave0::u16>(rect.x + m_padding);
                    out_y = static_cast<ave0::u16>(rect.y + m_padding);
                    m_pages[layer].used_pixels += static_cast<ave0::u64>(req_w) * req_h;
                    return true;
                }
            }
            return false;
        };

        ave0::u32 layer = 0;
        ave0::u16 gx = 0, gy = 0;
        if (!try_pack_into_pages(layer, gx, gy)) {
            if (!allow_repack) return nullptr;
            // 所有页已满：触发热度置顶重排（保留热字沉淀到前页，淘汰冷字）
            repack_by_heat(&key);
            if (!try_pack_into_pages(layer, gx, gy)) {
                return nullptr;
            }
        }

        // 拷贝到 CPU 页镜像并登记局部脏矩形
        auto& page = m_pages[layer];
        for (ave0::u16 r = 0; r < bh; ++r) {
            std::memcpy(
                page.cpu_pixels.data() + static_cast<std::size_t>(gy + r) * m_page_size + gx,
                bmp.data() + static_cast<std::size_t>(r) * bw,
                bw
            );
        }
        page.dirty = true;
        if (!m_full_upload_pending) {
            m_dirty_rects.push_back(DirtyRect { layer, gx, gy, bw, bh });
        }

        auto [it, _] = m_cache.emplace(key, GlyphEntry {
            .page_layer = layer,
            .x = gx,
            .y = gy,
            .w = bw,
            .h = bh,
            .bearing_x = bx,
            .bearing_y = by,
            .advance = adv,
            .use_count = 1,
            .last_used_frame = m_frame_counter,
            .has_bitmap = true
        });
        return &it->second;
    }

    auto FreeTypeAtlasRenderer::repack_by_heat(const GlyphKey* /*must_keep*/) -> void {
        const auto t0 = std::chrono::steady_clock::now();

        struct RankedGlyph {
            GlyphKey key;
            GlyphEntry entry;
            ave0::f64 heat;
            std::vector<ave0::u8> saved_pixels;
        };

        std::vector<RankedGlyph> ranked;
        ranked.reserve(m_cache.size());
        for (const auto& [k, e] : m_cache) {
            if (!e.has_bitmap) continue;
            const ave0::u64 age = (m_frame_counter >= e.last_used_frame)
                ? (m_frame_counter - e.last_used_frame)
                : 0u;
            const ave0::f64 recency = 1.0 / (1.0 + static_cast<ave0::f64>(age) * 0.05);
            const ave0::f64 heat = recency * 100.0 + std::log2(1.0 + static_cast<ave0::f64>(e.use_count)) * 20.0;
            ranked.push_back(RankedGlyph { k, e, heat, {} });
        }

        // 第一关键字：按热度降序，把高频/常用字顶到前页（Page 0）
        // 第二关键字：同热度档内按高度降序，提升 Skyline 装箱紧致度
        std::sort(ranked.begin(), ranked.end(), [](const RankedGlyph& a, const RankedGlyph& b) {
            const int bucket_a = static_cast<int>(a.heat / 10.0);
            const int bucket_b = static_cast<int>(b.heat / 10.0);
            if (bucket_a != bucket_b) return bucket_a > bucket_b;
            if (a.entry.h != b.entry.h) return a.entry.h > b.entry.h;
            return a.heat > b.heat;
        });

        // 保留前 keep_ratio 比例（上限 85%，防止单帧工作集超出图集容量时产生无限颠簸）
        const std::size_t target_keep = std::max<std::size_t>(
            1, static_cast<std::size_t>(static_cast<ave0::f64>(ranked.size()) * m_keep_ratio)
        );
        const std::size_t max_keep = std::max<std::size_t>(
            1, static_cast<std::size_t>(static_cast<ave0::f64>(ranked.size()) * 0.85)
        );
        std::vector<RankedGlyph> survivors;
        survivors.reserve(ranked.size());
        for (std::size_t i = 0; i < ranked.size() && survivors.size() < max_keep; ++i) {
            const bool active_now = (ranked[i].entry.last_used_frame + 2 >= m_frame_counter);
            if (i < target_keep || active_now) {
                auto& item = ranked[i];
                const auto& old_page = m_pages[item.entry.page_layer];
                item.saved_pixels.resize(static_cast<std::size_t>(item.entry.w) * item.entry.h);
                for (ave0::u16 r = 0; r < item.entry.h; ++r) {
                    std::memcpy(
                        item.saved_pixels.data() + static_cast<std::size_t>(r) * item.entry.w,
                        old_page.cpu_pixels.data() + static_cast<std::size_t>(item.entry.y + r) * m_page_size + item.entry.x,
                        item.entry.w
                    );
                }
                survivors.push_back(std::move(item));
            }
        }
        const ave0::u64 evicted_now = static_cast<ave0::u64>(ranked.size() - survivors.size());
        m_stat_evicted += evicted_now;

        // 重置所有页的 Skyline 与 CPU 镜像
        for (auto& page : m_pages) {
            stbrp_init_target(&page.rp_ctx, static_cast<int>(m_page_size), static_cast<int>(m_page_size),
                              page.rp_nodes.data(), static_cast<int>(page.rp_nodes.size()));
            std::fill(page.cpu_pixels.begin(), page.cpu_pixels.end(), ave0::u8{ 0 });
            page.used_pixels = 0;
            page.dirty = true;
        }
        m_cache.clear();
        m_dirty_rects.clear();

        // 直接搬运已有位图从 Page 0 开始重新紧凑装填（0 次 FreeType 重新光栅化）
        for (const auto& item : survivors) {
            const ave0::u16 bw = item.entry.w;
            const ave0::u16 bh = item.entry.h;
            const ave0::u32 req_w = bw + m_padding * 2;
            const ave0::u32 req_h = bh + m_padding * 2;
            bool packed = false;
            for (ave0::u32 layer = 0; layer < m_max_pages; ++layer) {
                stbrp_rect rect {};
                rect.w = static_cast<stbrp_coord>(req_w);
                rect.h = static_cast<stbrp_coord>(req_h);
                stbrp_pack_rects(&m_pages[layer].rp_ctx, &rect, 1);
                if (rect.was_packed) {
                    const ave0::u16 gx = static_cast<ave0::u16>(rect.x + m_padding);
                    const ave0::u16 gy = static_cast<ave0::u16>(rect.y + m_padding);
                    auto& page = m_pages[layer];
                    for (ave0::u16 r = 0; r < bh; ++r) {
                        std::memcpy(
                            page.cpu_pixels.data() + static_cast<std::size_t>(gy + r) * m_page_size + gx,
                            item.saved_pixels.data() + static_cast<std::size_t>(r) * bw,
                            bw
                        );
                    }
                    page.used_pixels += static_cast<ave0::u64>(req_w) * req_h;
                    GlyphEntry ne = item.entry;
                    ne.page_layer = layer;
                    ne.x = gx;
                    ne.y = gy;
                    ne.use_count = std::max<ave0::u64>(1, item.entry.use_count / 2);
                    m_cache.emplace(item.key, ne);
                    packed = true;
                    break;
                }
            }
            if (!packed) {
                ++m_stat_evicted;
            }
        }

        m_full_upload_pending = true;
        ++m_stat_repacks;
        const auto t1 = std::chrono::steady_clock::now();
        m_stat_last_repack_ms = std::chrono::duration<ave0::f64, std::milli>(t1 - t0).count();
        m_stat_total_repack_ms += m_stat_last_repack_ms;
    }

    auto FreeTypeAtlasRenderer::upload_all_pages() -> void {
        if (!m_profile || !m_atlas_image.valid()) return;
        auto& dev = m_profile->device();
        (void)dev.wait_idle();

        const std::size_t page_bytes = static_cast<std::size_t>(m_page_size) * m_page_size;
        const std::size_t total_bytes = page_bytes * m_max_pages;
        ave0::Buffer staging;
        if (!staging.create(dev, ave0::BufferCreateInfo {
                .size = total_bytes,
                .usage = ave0::BufferUsage::TransferSrc,
                .memory_usage = ave0::MemoryUsage::CpuToGpu,
                .persistent_map = true
            })) {
            return;
        }
        auto* dst = static_cast<ave0::u8*>(staging.map());
        if (!dst) return;
        for (ave0::u32 layer = 0; layer < m_max_pages; ++layer) {
            std::memcpy(dst + layer * page_bytes, m_pages[layer].cpu_pixels.data(), page_bytes);
            m_pages[layer].dirty = false;
        }

        (void)m_profile->upload_context().submit_immediate([&](VkCommandBuffer cmd) {
            ave0::UploadContext::cmd_image_barrier(
                cmd,
                m_atlas_image.handle(),
                VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                0,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT,
                { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, m_max_pages }
            );

            VkBufferImageCopy region {};
            region.bufferOffset = 0;
            region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, m_max_pages };
            region.imageExtent = { m_page_size, m_page_size, 1 };
            vkCmdCopyBufferToImage(cmd, staging.handle(), m_atlas_image.handle(),
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

            ave0::UploadContext::cmd_image_barrier(
                cmd,
                m_atlas_image.handle(),
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT,
                { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, m_max_pages }
            );
        });
        m_full_upload_pending = false;
        m_dirty_rects.clear();
    }

    auto FreeTypeAtlasRenderer::upload_dirty_regions() -> void {
        if (m_full_upload_pending) {
            upload_all_pages();
            return;
        }
        if (m_dirty_rects.empty() || !m_profile || !m_atlas_image.valid()) return;

        std::size_t total_bytes = 0;
        for (const auto& dr : m_dirty_rects) {
            total_bytes += static_cast<std::size_t>(dr.w) * dr.h;
        }
        if (total_bytes == 0) {
            m_dirty_rects.clear();
            return;
        }

        auto& dev = m_profile->device();
        ave0::Buffer staging;
        if (!staging.create(dev, ave0::BufferCreateInfo {
                .size = total_bytes,
                .usage = ave0::BufferUsage::TransferSrc,
                .memory_usage = ave0::MemoryUsage::CpuToGpu,
                .persistent_map = true
            })) {
            return;
        }

        auto* dst = static_cast<ave0::u8*>(staging.map());
        if (!dst) return;
        std::vector<VkBufferImageCopy> copies;
        copies.reserve(m_dirty_rects.size());
        std::size_t offset = 0;

        for (const auto& dr : m_dirty_rects) {
            const auto& page = m_pages[dr.layer];
            for (ave0::u16 r = 0; r < dr.h; ++r) {
                std::memcpy(
                    dst + offset + static_cast<std::size_t>(r) * dr.w,
                    page.cpu_pixels.data() + static_cast<std::size_t>(dr.y + r) * m_page_size + dr.x,
                    dr.w
                );
            }
            VkBufferImageCopy c {};
            c.bufferOffset = offset;
            c.bufferRowLength = dr.w;
            c.bufferImageHeight = dr.h;
            c.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, dr.layer, 1 };
            c.imageOffset = { static_cast<int32_t>(dr.x), static_cast<int32_t>(dr.y), 0 };
            c.imageExtent = { dr.w, dr.h, 1 };
            copies.push_back(c);
            offset += static_cast<std::size_t>(dr.w) * dr.h;
        }

        (void)m_profile->upload_context().submit_immediate([&](VkCommandBuffer cmd) {
            ave0::UploadContext::cmd_image_barrier(
                cmd,
                m_atlas_image.handle(),
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT,
                { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, m_max_pages }
            );
            vkCmdCopyBufferToImage(
                cmd, staging.handle(), m_atlas_image.handle(),
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                static_cast<ave0::u32>(copies.size()), copies.data()
            );
            ave0::UploadContext::cmd_image_barrier(
                cmd,
                m_atlas_image.handle(),
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT,
                { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, m_max_pages }
            );
        });
        m_dirty_rects.clear();
    }

    auto FreeTypeAtlasRenderer::inject_cjk_stress_batch(ave0::u32 count, ave0::u16 pixel_size) -> void {
        const ave0::u8 flags = (m_bold ? kFlagBold : 0u) | (m_italic ? kFlagItalic : 0u) | (m_hinting ? kFlagHinting : 0u);
        for (ave0::u32 i = 0; i < count; ++i) {
            const ave0::u32 cp = 0x4E00u + (i % 4096u); // CJK Unified Ideographs
            (void)get_or_load_glyph(GlyphKey { cp, pixel_size, flags }, true);
        }
    }

    auto FreeTypeAtlasRenderer::reset_for_benchmark() -> void {
        m_stat_hits = 0;
        m_stat_misses = 0;
        m_stat_repacks = 0;
        m_stat_evicted = 0;
        m_stat_last_repack_ms = 0.0;
        m_stat_total_repack_ms = 0.0;
        m_stat_last_layout_ms = 0.0;
        m_stat_total_layout_ms = 0.0;
        m_stat_layout_frames = 0;
        m_stat_last_quads = 0;
        m_frame_counter = 0;
        if (m_profile && m_atlas_image.valid()) {
            for (auto& page : m_pages) {
                stbrp_init_target(&page.rp_ctx, static_cast<int>(m_page_size), static_cast<int>(m_page_size),
                                  page.rp_nodes.data(), static_cast<int>(page.rp_nodes.size()));
                std::fill(page.cpu_pixels.begin(), page.cpu_pixels.end(), ave0::u8{ 0 });
                page.used_pixels = 0;
                page.dirty = true;
            }
            m_cache.clear();
            m_dirty_rects.clear();
            upload_all_pages();
        }
    }

    auto FreeTypeAtlasRenderer::collect_metrics() const -> BackendPerfMetrics {
        BackendPerfMetrics m {};
        m.cached_glyphs = m_cache.size();
        m.cache_hits = m_stat_hits;
        m.cache_misses = m_stat_misses;
        m.repacks = m_stat_repacks;
        m.evicted_glyphs = m_stat_evicted;
        m.last_repack_ms = m_stat_last_repack_ms;
        m.total_repack_ms = m_stat_total_repack_ms;
        m.last_layout_ms = m_stat_last_layout_ms;
        m.avg_layout_ms = m_stat_layout_frames > 0
            ? (m_stat_total_layout_ms / static_cast<ave0::f64>(m_stat_layout_frames))
            : 0.0;
        m.last_quads = m_stat_last_quads;
        m.vram_bytes = static_cast<ave0::u64>(m_page_size) * m_page_size * m_max_pages;
        return m;
    }

    auto FreeTypeAtlasRenderer::pre_render(const TextRenderContext& ctx) -> bool {
        if (!m_profile || !m_pass.valid()) return false;
        ++m_frame_counter;

        bool ui_dirty = false;
        if (m_pending_atlas_rebuild) {
            m_pending_atlas_rebuild = false;
            (void)rebuild_atlas_resources(alib0::Reporter::silent());
            ui_dirty = true;
        }
        if (m_pending_heat_repack) {
            m_pending_heat_repack = false;
            repack_by_heat();
            ui_dirty = true;
        }
        if (m_pending_stress_count > 0) {
            const ave0::u32 cnt = m_pending_stress_count;
            m_pending_stress_count = 0;
            inject_cjk_stress_batch(cnt, 28u);
            ui_dirty = true;
        }

        if (!m_atlas_image.valid()) return ui_dirty;

        const auto t_layout_0 = std::chrono::steady_clock::now();
        const ave0::u8 flags = (m_bold ? kFlagBold : 0u) | (m_italic ? kFlagItalic : 0u) | (m_hinting ? kFlagHinting : 0u);
        const ave0::f32 inv_page = 1.0f / static_cast<ave0::f32>(m_page_size);

        m_vertices.clear();
        ave0::u32 quad_count = 0;

        for (const auto& item : ctx.items) {
            if (item.text.empty()) continue;
            const auto px_size = static_cast<ave0::u16>(std::clamp(std::lround(item.font_size_px), 8L, 192L));
            const auto codepoints = decode_utf8(item.text);

            const ave0::f32 anchor_x = item.pos.x + ctx.pan_x;
            const ave0::f32 anchor_y = item.pos.y + ctx.pan_y + static_cast<ave0::f32>(px_size) * ctx.zoom;
            const ave0::f32 line_height = static_cast<ave0::f32>(px_size) * 1.38f * ctx.zoom;
            ave0::f32 local_x = 0.0f;
            ave0::f32 local_y = 0.0f;

            const bool has_rot = std::abs(item.rotation_rad) > 1e-5f;
            const ave0::f32 cos_r = has_rot ? std::cos(item.rotation_rad) : 1.0f;
            const ave0::f32 sin_r = has_rot ? std::sin(item.rotation_rad) : 0.0f;
            const auto to_screen = [&](ave0::f32 lx, ave0::f32 ly) -> glm::vec2 {
                if (!has_rot) return { anchor_x + lx, anchor_y + ly };
                return {
                    anchor_x + lx * cos_r - ly * sin_r,
                    anchor_y + lx * sin_r + ly * cos_r
                };
            };

            const glm::vec4 color(item.color[0], item.color[1], item.color[2], item.color[3]);
            ave0::u32 char_idx = 0;

            for (ave0::u32 cp : codepoints) {
                if (cp == '\r') continue;
                if (cp == '\n') {
                    local_x = 0.0f;
                    local_y += line_height;
                    ++char_idx;
                    continue;
                }
                if (cp == '\t') {
                    local_x += static_cast<ave0::f32>(px_size) * 2.0f * ctx.zoom;
                    ++char_idx;
                    continue;
                }

                GlyphEntry* g = get_or_load_glyph(GlyphKey { cp, px_size, flags }, true);
                if (!g) {
                    ++char_idx;
                    continue;
                }

                if (g->has_bitmap && m_vertices.size() + 6u <= m_vertex_capacity) {
                    const ave0::f32 wave_dy = (item.wave_amp_px > 0.0f)
                        ? (std::sin(item.wave_phase + static_cast<ave0::f32>(char_idx) * 0.45f) * item.wave_amp_px * ctx.zoom)
                        : 0.0f;
                    const ave0::f32 x0 = local_x + g->bearing_x * ctx.zoom;
                    const ave0::f32 y0 = local_y + wave_dy - g->bearing_y * ctx.zoom;
                    const ave0::f32 x1 = x0 + static_cast<ave0::f32>(g->w) * ctx.zoom;
                    const ave0::f32 y1 = y0 + static_cast<ave0::f32>(g->h) * ctx.zoom;

                    const ave0::f32 u0 = static_cast<ave0::f32>(g->x) * inv_page;
                    const ave0::f32 v0 = static_cast<ave0::f32>(g->y) * inv_page;
                    const ave0::f32 u1 = static_cast<ave0::f32>(g->x + g->w) * inv_page;
                    const ave0::f32 v1 = static_cast<ave0::f32>(g->y + g->h) * inv_page;
                    const ave0::f32 layer = static_cast<ave0::f32>(g->page_layer);

                    const glm::vec2 p00 = to_screen(x0, y0);
                    const glm::vec2 p10 = to_screen(x1, y0);
                    const glm::vec2 p11 = to_screen(x1, y1);
                    const glm::vec2 p01 = to_screen(x0, y1);

                    m_vertices.push_back(TextVertex { p00, { u0, v0 }, layer, color });
                    m_vertices.push_back(TextVertex { p10, { u1, v0 }, layer, color });
                    m_vertices.push_back(TextVertex { p11, { u1, v1 }, layer, color });
                    m_vertices.push_back(TextVertex { p00, { u0, v0 }, layer, color });
                    m_vertices.push_back(TextVertex { p11, { u1, v1 }, layer, color });
                    m_vertices.push_back(TextVertex { p01, { u0, v1 }, layer, color });
                    ++quad_count;
                }
                local_x += g->advance * ctx.zoom;
                ++char_idx;
            }
        }

        // 在主渲染 Pass 开始前完成所有局部/全页 Staging 上传与布局转换
        upload_dirty_regions();

        if (!m_vertices.empty()) {
            (void)m_vertex_buffer.write_span(std::span<const TextVertex>(m_vertices));
        }

        const auto t_layout_1 = std::chrono::steady_clock::now();
        m_stat_last_layout_ms = std::chrono::duration<ave0::f64, std::milli>(t_layout_1 - t_layout_0).count();
        m_stat_total_layout_ms += m_stat_last_layout_ms;
        ++m_stat_layout_frames;
        m_stat_last_quads = quad_count;
        return ui_dirty;
    }

    auto FreeTypeAtlasRenderer::render(const TextRenderContext& ctx) -> void {
        if (!m_profile || !m_pass.valid() || !m_atlas_image.valid()) return;
        if (m_vertices.empty() || ctx.viewport_width == 0 || ctx.viewport_height == 0) return;

        m_pass.bind(ctx.cmd);
        m_pass.bind_descriptor_set(ctx.cmd, m_atlas_ds, 0);

        const TextPushConstants pc {
            .inv_viewport = {
                1.0f / static_cast<ave0::f32>(ctx.viewport_width),
                1.0f / static_cast<ave0::f32>(ctx.viewport_height)
            },
            .alpha_gamma = m_alpha_gamma,
            .pad = 0.0f
        };
        m_pass.push_constant(ctx.cmd, pc);

        const VkBuffer vb = m_vertex_buffer.handle();
        const VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(ctx.cmd, 0, 1, &vb, &offset);
        vkCmdDraw(ctx.cmd, static_cast<ave0::u32>(m_vertices.size()), 1, 0, 0);
    }

    auto FreeTypeAtlasRenderer::on_ui() -> void {
        ImGui::Checkbox("Bold", &m_bold);
        ImGui::SameLine();
        ImGui::Checkbox("Italic", &m_italic);
        ImGui::SameLine();
        ImGui::Checkbox("Hinting", &m_hinting);

        if (ImGui::Checkbox("Linear Filter", &m_linear_filter)) {
            m_pending_atlas_rebuild = true;
        }
        ImGui::SliderFloat("Alpha Gamma", &m_alpha_gamma, 0.35f, 2.2f, "%.2f");
        ImGui::SliderFloat("Repack Keep Ratio", &m_keep_ratio, 0.25f, 0.90f, "%.0f%%");

        // 图集页大小 & 最大页数配置
        const int sizes[] = { 256, 512, 1024 };
        int cur_size_idx = (m_page_size == 256) ? 0 : (m_page_size == 512 ? 1 : 2);
        if (ImGui::Combo("Page Size", &cur_size_idx, "256x256\000512x512\0001024x1024\000")) {
            m_page_size = static_cast<ave0::u32>(sizes[cur_size_idx]);
            m_pending_atlas_rebuild = true;
        }
        int pages_i = static_cast<int>(m_max_pages);
        if (ImGui::SliderInt("Max Pages", &pages_i, 1, 8)) {
            m_max_pages = static_cast<ave0::u32>(pages_i);
            m_pending_atlas_rebuild = true;
        }

        if (ImGui::Button("Force Heat Repack")) {
            m_pending_heat_repack = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Stress +300 CJK")) {
            m_pending_stress_count = 300;
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear Atlas")) {
            m_pending_atlas_rebuild = true;
        }

        // 统计信息与每页填充率
        ImGui::SeparatorText("Atlas Stats");
        const ave0::u64 total_req = m_stat_hits + m_stat_misses;
        const ave0::f64 hit_rate = total_req > 0
            ? (100.0 * static_cast<ave0::f64>(m_stat_hits) / static_cast<ave0::f64>(total_req))
            : 100.0;
        const ave0::f64 vram_mib = static_cast<ave0::f64>(m_page_size) * m_page_size * m_max_pages / (1024.0 * 1024.0);
        ImGui::Text("Cached Glyphs: %zu | Quads: %u | VRAM: %.2f MiB", m_cache.size(), m_stat_last_quads, vram_mib);
        ImGui::Text("Hit Rate: %.2f%% (%llu / %llu)",
                    hit_rate,
                    static_cast<unsigned long long>(m_stat_hits),
                    static_cast<unsigned long long>(total_req));
        ImGui::Text("Repacks: %llu (last %.2f ms) | Evicted: %llu",
                    static_cast<unsigned long long>(m_stat_repacks),
                    m_stat_last_repack_ms,
                    static_cast<unsigned long long>(m_stat_evicted));
        ImGui::Text("Layout + Upload: %.3f ms", m_stat_last_layout_ms);

        const ave0::f64 page_area = static_cast<ave0::f64>(m_page_size) * m_page_size;
        for (ave0::u32 i = 0; i < m_pages.size(); ++i) {
            const float fill = page_area > 0.0
                ? static_cast<float>(static_cast<ave0::f64>(m_pages[i].used_pixels) / page_area)
                : 0.0f;
            char overlay[64];
            std::snprintf(overlay, sizeof(overlay), "Page %u: %.1f%%", i, fill * 100.0f);
            ImGui::ProgressBar(std::clamp(fill, 0.0f, 1.0f), ImVec2(-1.0f, 0.0f), overlay);
        }

        // 实时预览各页 GPU 纹理
        ImGui::SeparatorText("Atlas Page Preview");
        ImGui::SliderInt("Preview Page", &m_preview_page, 0, static_cast<int>(m_max_pages) - 1);
        if (m_preview_page >= 0 && static_cast<std::size_t>(m_preview_page) < m_preview_ds.size() &&
            m_preview_ds[m_preview_page] != VK_NULL_HANDLE) {
            const float avail_w = std::max(128.0f, ImGui::GetContentRegionAvail().x);
            const float side = std::min(avail_w, 340.0f);
            ImGui::Image(reinterpret_cast<ImTextureID>(m_preview_ds[m_preview_page]), ImVec2(side, side));
        }
    }

} // namespace text_playground
