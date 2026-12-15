#pragma once

#include <ave0/core/vk_bindings.h>
#include <ave0/error.h>
#include <alib0/extra/table.h>
#include <alib0/log/targets.h>
#include <alib0/storage/bitset.h>

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <glm/glm.hpp>
#include <meta>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace ave0 {

    /// Vulkan 顶点输入属性最大支持 location 槽位数（登记于 REGISTRY.md）
    inline constexpr std::size_t ave0_max_vertex_locations = 64;

    // ==================== 归一化紧凑顶点类型 ====================

    struct unorm8x4  { u8  r { 0 }, g { 0 }, b { 0 }, a { 0 }; };
    struct snorm8x4  { i8  r { 0 }, g { 0 }, b { 0 }, a { 0 }; };
    struct unorm16x2 { u16 x { 0 }, y { 0 }; };
    struct unorm16x4 { u16 x { 0 }, y { 0 }, z { 0 }, w { 0 }; };
    struct snorm16x2 { i16 x { 0 }, y { 0 }; };
    struct snorm16x4 { i16 x { 0 }, y { 0 }, z { 0 }, w { 0 }; };

    // ==================== 类型到 VkFormat 的映射特征 ====================

    template<class T>
    struct vertex_format_trait;

    template<> struct vertex_format_trait<f32> { static constexpr VkFormat format = VK_FORMAT_R32_SFLOAT; static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(f32); };
    template<> struct vertex_format_trait<f64> { static constexpr VkFormat format = VK_FORMAT_R64_SFLOAT; static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(f64); };
    template<> struct vertex_format_trait<i32> { static constexpr VkFormat format = VK_FORMAT_R32_SINT;   static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(i32); };
    template<> struct vertex_format_trait<u32> { static constexpr VkFormat format = VK_FORMAT_R32_UINT;   static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(u32); };

    template<> struct vertex_format_trait<unorm8x4>  { static constexpr VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;     static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(unorm8x4); };
    template<> struct vertex_format_trait<snorm8x4>  { static constexpr VkFormat format = VK_FORMAT_R8G8B8A8_SNORM;     static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(snorm8x4); };
    template<> struct vertex_format_trait<unorm16x2> { static constexpr VkFormat format = VK_FORMAT_R16G16_UNORM;       static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(unorm16x2); };
    template<> struct vertex_format_trait<unorm16x4> { static constexpr VkFormat format = VK_FORMAT_R16G16B16A16_UNORM; static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(unorm16x4); };
    template<> struct vertex_format_trait<snorm16x2> { static constexpr VkFormat format = VK_FORMAT_R16G16_SNORM;       static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(snorm16x2); };
    template<> struct vertex_format_trait<snorm16x4> { static constexpr VkFormat format = VK_FORMAT_R16G16B16A16_SNORM; static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(snorm16x4); };

    // GLM 向量与矩阵
    template<glm::qualifier Q> struct vertex_format_trait<glm::vec<2, f32, Q>> { static constexpr VkFormat format = VK_FORMAT_R32G32_SFLOAT;       static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(glm::vec<2, f32, Q>); };
    template<glm::qualifier Q> struct vertex_format_trait<glm::vec<3, f32, Q>> { static constexpr VkFormat format = VK_FORMAT_R32G32B32_SFLOAT;    static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(glm::vec<3, f32, Q>); };
    template<glm::qualifier Q> struct vertex_format_trait<glm::vec<4, f32, Q>> { static constexpr VkFormat format = VK_FORMAT_R32G32B32A32_SFLOAT; static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(glm::vec<4, f32, Q>); };

    template<glm::qualifier Q> struct vertex_format_trait<glm::vec<2, f64, Q>> { static constexpr VkFormat format = VK_FORMAT_R64G64_SFLOAT;       static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(glm::vec<2, f64, Q>); };
    template<glm::qualifier Q> struct vertex_format_trait<glm::vec<3, f64, Q>> { static constexpr VkFormat format = VK_FORMAT_R64G64B64_SFLOAT;    static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(glm::vec<3, f64, Q>); };
    template<glm::qualifier Q> struct vertex_format_trait<glm::vec<4, f64, Q>> { static constexpr VkFormat format = VK_FORMAT_R64G64B64A64_SFLOAT; static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(glm::vec<4, f64, Q>); };

    template<glm::qualifier Q> struct vertex_format_trait<glm::vec<2, i32, Q>> { static constexpr VkFormat format = VK_FORMAT_R32G32_SINT;         static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(glm::vec<2, i32, Q>); };
    template<glm::qualifier Q> struct vertex_format_trait<glm::vec<3, i32, Q>> { static constexpr VkFormat format = VK_FORMAT_R32G32B32_SINT;      static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(glm::vec<3, i32, Q>); };
    template<glm::qualifier Q> struct vertex_format_trait<glm::vec<4, i32, Q>> { static constexpr VkFormat format = VK_FORMAT_R32G32B32A32_SINT;   static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(glm::vec<4, i32, Q>); };

    template<glm::qualifier Q> struct vertex_format_trait<glm::vec<2, u32, Q>> { static constexpr VkFormat format = VK_FORMAT_R32G32_UINT;         static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(glm::vec<2, u32, Q>); };
    template<glm::qualifier Q> struct vertex_format_trait<glm::vec<3, u32, Q>> { static constexpr VkFormat format = VK_FORMAT_R32G32B32_UINT;      static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(glm::vec<3, u32, Q>); };
    template<glm::qualifier Q> struct vertex_format_trait<glm::vec<4, u32, Q>> { static constexpr VkFormat format = VK_FORMAT_R32G32B32A32_UINT;   static constexpr u32 slots = 1; static constexpr u32 slot_stride = sizeof(glm::vec<4, u32, Q>); };

    template<glm::qualifier Q> struct vertex_format_trait<glm::mat<2, 2, f32, Q>> { static constexpr VkFormat format = VK_FORMAT_R32G32_SFLOAT;       static constexpr u32 slots = 2; static constexpr u32 slot_stride = sizeof(glm::vec<2, f32, Q>); };
    template<glm::qualifier Q> struct vertex_format_trait<glm::mat<3, 3, f32, Q>> { static constexpr VkFormat format = VK_FORMAT_R32G32B32_SFLOAT;    static constexpr u32 slots = 3; static constexpr u32 slot_stride = sizeof(glm::vec<3, f32, Q>); };
    template<glm::qualifier Q> struct vertex_format_trait<glm::mat<4, 4, f32, Q>> { static constexpr VkFormat format = VK_FORMAT_R32G32B32A32_SFLOAT; static constexpr u32 slots = 4; static constexpr u32 slot_stride = sizeof(glm::vec<4, f32, Q>); };

    template<> struct vertex_format_trait<f32[2]> : vertex_format_trait<vec2> {};
    template<> struct vertex_format_trait<f32[3]> : vertex_format_trait<vec3> {};
    template<> struct vertex_format_trait<f32[4]> : vertex_format_trait<vec4> {};
    template<> struct vertex_format_trait<std::array<f32, 2>> : vertex_format_trait<vec2> {};
    template<> struct vertex_format_trait<std::array<f32, 3>> : vertex_format_trait<vec3> {};
    template<> struct vertex_format_trait<std::array<f32, 4>> : vertex_format_trait<vec4> {};

    [[nodiscard]] inline constexpr std::string_view vk_format_to_string(VkFormat format) noexcept {
        switch (format) {
        case VK_FORMAT_R32_SFLOAT:          return "R32_SFLOAT (float)";
        case VK_FORMAT_R32G32_SFLOAT:       return "R32G32_SFLOAT (vec2)";
        case VK_FORMAT_R32G32B32_SFLOAT:    return "R32G32B32_SFLOAT (vec3)";
        case VK_FORMAT_R32G32B32A32_SFLOAT: return "R32G32B32A32_SFLOAT (vec4)";
        case VK_FORMAT_R64_SFLOAT:          return "R64_SFLOAT (double)";
        case VK_FORMAT_R64G64_SFLOAT:       return "R64G64_SFLOAT (dvec2)";
        case VK_FORMAT_R64G64B64_SFLOAT:    return "R64G64B64_SFLOAT (dvec3)";
        case VK_FORMAT_R64G64B64A64_SFLOAT: return "R64G64B64A64_SFLOAT (dvec4)";
        case VK_FORMAT_R32_SINT:            return "R32_SINT (i32)";
        case VK_FORMAT_R32G32_SINT:         return "R32G32_SINT (ivec2)";
        case VK_FORMAT_R32G32B32_SINT:      return "R32G32B32_SINT (ivec3)";
        case VK_FORMAT_R32G32B32A32_SINT:   return "R32G32B32A32_SINT (ivec4)";
        case VK_FORMAT_R32_UINT:            return "R32_UINT (u32)";
        case VK_FORMAT_R32G32_UINT:         return "R32G32_UINT (uvec2)";
        case VK_FORMAT_R32G32B32_UINT:      return "R32G32B32_UINT (uvec3)";
        case VK_FORMAT_R32G32B32A32_UINT:   return "R32G32B32A32_UINT (uvec4)";
        case VK_FORMAT_R8G8B8A8_UNORM:      return "R8G8B8A8_UNORM";
        case VK_FORMAT_R8G8B8A8_SNORM:      return "R8G8B8A8_SNORM";
        case VK_FORMAT_R16G16_UNORM:        return "R16G16_UNORM";
        case VK_FORMAT_R16G16B16A16_UNORM:  return "R16G16B16A16_UNORM";
        case VK_FORMAT_R16G16_SNORM:        return "R16G16_SNORM";
        case VK_FORMAT_R16G16B16A16_SNORM:  return "R16G16B16A16_SNORM";
        default:                            return "UNKNOWN";
        }
    }

    /// 自持 Vulkan 描述数组的 VertexInput 构建产物（彻底消除 AVE 旧版 static thread_local 悬垂风险！）
    struct VertexInputCreateInfo {
        std::vector<VkVertexInputBindingDescription> vk_bindings;
        std::vector<VkVertexInputAttributeDescription> vk_attributes;

        [[nodiscard]] inline VkPipelineVertexInputStateCreateInfo info() const noexcept {
            return VkPipelineVertexInputStateCreateInfo {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
                .pNext = nullptr,
                .flags = 0,
                .vertexBindingDescriptionCount = static_cast<u32>(vk_bindings.size()),
                .pVertexBindingDescriptions = vk_bindings.empty() ? nullptr : vk_bindings.data(),
                .vertexAttributeDescriptionCount = static_cast<u32>(vk_attributes.size()),
                .pVertexAttributeDescriptions = vk_attributes.empty() ? nullptr : vk_attributes.data()
            };
        }
    };

    /// 顶点输入状态构建结果
    struct VertexInputState {
        std::vector<VertexBinding> bindings;
        std::vector<VertexAttribute> attributes;
        std::vector<std::string> attribute_names;

        [[nodiscard]] inline VertexInputCreateInfo to_create_info() const {
            VertexInputCreateInfo out;
            out.vk_bindings.reserve(bindings.size());
            out.vk_attributes.reserve(attributes.size());
            for (const auto& b : bindings) out.vk_bindings.push_back(b);
            for (const auto& a : attributes) out.vk_attributes.push_back(a);
            return out;
        }

        [[nodiscard]] inline alib0::table::Table to_table(
            alib0::table::TableConfig cfg = alib0::table::TableConfig::unicode_rounded()
        ) const {
            alib0::table::Table tbl(std::move(cfg));
            tbl.register_tag_merger(0, &alib0::lot::merge_color_payload);
            const auto c_hdr = alib0::lot::color(alib0::lot::Color::LCyan, alib0::lot::Color::None, alib0::lot::Style::Bold);
            const auto c_rst = alib0::lot::reset_color();

            tbl[0][0] << c_hdr << "Location" << c_rst;
            tbl[0][1] << c_hdr << "Binding" << c_rst;
            tbl[0][2] << c_hdr << "Field" << c_rst;
            tbl[0][3] << c_hdr << "Format" << c_rst;
            tbl[0][4] << c_hdr << "Offset" << c_rst;

            for (std::size_t i = 0; i < attributes.size(); ++i) {
                const auto& a = attributes[i];
                const u32 row = static_cast<u32>(i + 1);
                tbl[row][0] << std::format("loc {}", a.location);
                tbl[row][1] << std::format("bind {}", a.binding);
                tbl[row][2] << ((i < attribute_names.size()) ? std::string_view(attribute_names[i]) : std::string_view("-"));
                tbl[row][3] << vk_format_to_string(a.format);
                tbl[row][4] << std::format("{}B", a.offset);
            }
            return tbl;
        }
    };

    namespace internal::reflect_vertex {

        template<class T>
        consteval std::size_t count_vertex_attributes() {
            static constexpr auto members = std::define_static_array([]() consteval {
                try {
                    return std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::unchecked());
                } catch (const std::meta::exception&) {
                    return std::vector<std::meta::info>{};
                }
            }());
            std::size_t total = 0;
            template for (constexpr auto m : members) {
                using M = std::remove_cvref_t<typename[:std::meta::type_of(m):]>;
                total += vertex_format_trait<M>::slots;
            }
            return total;
        }

        template<class T, auto MemberPtr>
        consteval int find_member_index_by_ptr() {
            static constexpr auto members = std::define_static_array([]() consteval {
                try {
                    return std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::unchecked());
                } catch (const std::meta::exception&) {
                    return std::vector<std::meta::info>{};
                }
            }());
            static constexpr T dummy {};
            const void* target = static_cast<const void*>(&(dummy.*MemberPtr));
            int idx = 0;
            template for (constexpr auto m : members) {
                if (static_cast<const void*>(&(dummy.[:m:])) == target) {
                    return idx;
                }
                ++idx;
            }
            return -1;
        }

    } // namespace internal::reflect_vertex

    template<class T>
    class VertexLayoutBuilder;

    /// 多绑定顶点布局复合容器（使用 alib0::BitSet 进行 location 冲突检测与空洞自动填充）
    class VertexLayoutComposite {
    public:
        struct CompositeAttr {
            std::string name;
            u32 location { 0 };
            u32 binding { 0 };
            VkFormat format { VK_FORMAT_UNDEFINED };
            u32 offset { 0 };
            bool has_explicit_location { false };
        };

        template<class T>
        void add(const VertexLayoutBuilder<T>& builder);

        [[nodiscard]] u32 next_available_binding() const noexcept {
            u32 max_b = 0;
            for (const auto& b : m_bindings) {
                if (b.binding >= max_b) max_b = b.binding + 1;
            }
            return max_b;
        }

        [[nodiscard]] VertexInputState build(Reporter rep = Reporter::silent()) const {
            alib0::BitSet occupied(ave0_max_vertex_locations);
            auto attrs = m_attributes;

            // Phase 1: 校验显式 location
            for (const auto& a : attrs) {
                if (!a.has_explicit_location) continue;
                if (a.location >= ave0_max_vertex_locations) {
                    rep.report(
                        ErrorAve::InvalidVertexLayout,
                        "Vertex attribute '{}' location {} exceeds limit {}",
                        a.name, a.location, ave0_max_vertex_locations
                    );
                    continue;
                }
                if (occupied.test(a.location)) {
                    rep.report(
                        ErrorAve::InvalidVertexLayout,
                        "Vertex attribute location collision at location {} (field '{}')",
                        a.location, a.name
                    );
                } else {
                    occupied.set(a.location);
                }
            }

            // Phase 2: 自动为空洞填充未显式指定 location 的属性
            std::size_t search_pos = 0;
            for (auto& a : attrs) {
                if (a.has_explicit_location) continue;
                auto free_slot = occupied.find_next_0(search_pos, ave0_max_vertex_locations);
                if (!free_slot.has_value()) {
                    rep.report(
                        ErrorAve::InvalidVertexLayout,
                        "Exhausted vertex input locations (limit {}) for field '{}'",
                        ave0_max_vertex_locations, a.name
                    );
                    continue;
                }
                a.location = static_cast<u32>(*free_slot);
                occupied.set(*free_slot);
                search_pos = *free_slot + 1;
            }

            VertexInputState state;
            state.bindings = m_bindings;
            state.attributes.reserve(attrs.size());
            state.attribute_names.reserve(attrs.size());
            for (const auto& a : attrs) {
                state.attributes.push_back(VertexAttribute {
                    .location = a.location,
                    .binding = a.binding,
                    .format = a.format,
                    .offset = a.offset
                });
                state.attribute_names.push_back(a.name);
            }
            return state;
        }

    private:
        std::vector<VertexBinding> m_bindings;
        std::vector<CompositeAttr> m_attributes;
    };

    /// C++26 静态反射顶点布局构建器
    template<class T>
    class VertexLayoutBuilder {
    public:
        static constexpr std::size_t AttrCount = internal::reflect_vertex::count_vertex_attributes<T>();

        struct AttributeInfo {
            std::string_view name {};
            u32 location { 0 };
            u32 binding { 0 };
            VkFormat format { VK_FORMAT_UNDEFINED };
            u32 offset { 0 };
            std::size_t member_index { 0 };
            bool has_explicit_location { false };
        };

        constexpr VertexLayoutBuilder() noexcept { init_attributes(); }

        [[nodiscard]] constexpr bool has_custom_binding() const noexcept { return m_has_custom_binding; }
        [[nodiscard]] constexpr const VertexBinding& binding_desc() const noexcept { return m_binding; }
        [[nodiscard]] constexpr std::span<const AttributeInfo> attributes() const noexcept { return m_attributes; }

        constexpr VertexLayoutBuilder& with_binding(u32 binding) noexcept {
            m_binding.binding = binding;
            for (auto& a : m_attributes) a.binding = binding;
            m_has_custom_binding = true;
            return *this;
        }

        constexpr VertexLayoutBuilder& as_instance() noexcept {
            m_binding.input_rate = VK_VERTEX_INPUT_RATE_INSTANCE;
            return *this;
        }

        constexpr VertexLayoutBuilder& with_start_location(u32 start_loc) noexcept {
            u32 cur = start_loc;
            for (auto& a : m_attributes) {
                a.location = cur++;
                a.has_explicit_location = true;
            }
            return *this;
        }

        template<auto MemberPtr>
        constexpr VertexLayoutBuilder& with_location(u32 loc) noexcept {
            constexpr int idx = internal::reflect_vertex::find_member_index_by_ptr<T, MemberPtr>();
            static_assert(idx >= 0, "MemberPtr must be a non-static data member of T");
            u32 cur = loc;
            for (auto& a : m_attributes) {
                if (a.member_index == static_cast<std::size_t>(idx)) {
                    a.location = cur++;
                    a.has_explicit_location = true;
                }
            }
            return *this;
        }

        [[nodiscard]] VertexInputState build(Reporter rep = Reporter::silent()) const {
            VertexLayoutComposite comp;
            comp.add(*this);
            return comp.build(rep);
        }

    private:
        consteval void init_attributes() {
            static constexpr auto members = std::define_static_array([]() consteval {
                try {
                    return std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::unchecked());
                } catch (const std::meta::exception&) {
                    return std::vector<std::meta::info>{};
                }
            }());
            std::size_t attr_idx = 0;
            std::size_t member_idx = 0;
            u32 curr_loc = 0;

            template for (constexpr auto m : members) {
                using M = std::remove_cvref_t<typename[:std::meta::type_of(m):]>;
                using Trait = vertex_format_trait<M>;
                constexpr std::string_view m_name = []() consteval -> std::string_view {
                    try {
                        return std::meta::identifier_of(m);
                    } catch (const std::meta::exception&) {
                        return "<unnamed>";
                    }
                }();
                constexpr std::size_t base_offset = []() consteval -> std::size_t {
                    try {
                        return std::meta::offset_of(m).bytes;
                    } catch (const std::meta::exception&) {
                        return 0;
                    }
                }();

                for (u32 s = 0; s < Trait::slots; ++s) {
                    m_attributes[attr_idx] = AttributeInfo {
                        .name = m_name,
                        .location = curr_loc++,
                        .binding = 0,
                        .format = Trait::format,
                        .offset = static_cast<u32>(base_offset + s * Trait::slot_stride),
                        .member_index = member_idx,
                        .has_explicit_location = false
                    };
                    ++attr_idx;
                }
                ++member_idx;
            }
        }

        VertexBinding m_binding { .binding = 0, .stride = static_cast<u32>(sizeof(T)), .input_rate = VK_VERTEX_INPUT_RATE_VERTEX };
        std::array<AttributeInfo, AttrCount> m_attributes {};
        bool m_has_custom_binding { false };
    };

    template<class T>
    inline void VertexLayoutComposite::add(const VertexLayoutBuilder<T>& builder) {
        VertexBinding b = builder.binding_desc();
        if (!builder.has_custom_binding()) {
            b.binding = next_available_binding();
        }
        m_bindings.push_back(b);

        for (const auto& a : builder.attributes()) {
            m_attributes.push_back(CompositeAttr {
                .name = std::string(a.name),
                .location = a.location,
                .binding = b.binding,
                .format = a.format,
                .offset = a.offset,
                .has_explicit_location = a.has_explicit_location
            });
        }
    }

    template<class T1, class T2>
    [[nodiscard]] inline VertexLayoutComposite operator+(
        const VertexLayoutBuilder<T1>& a,
        const VertexLayoutBuilder<T2>& b
    ) {
        VertexLayoutComposite comp;
        comp.add(a);
        comp.add(b);
        return comp;
    }

    template<class T>
    [[nodiscard]] inline VertexLayoutComposite operator+(
        VertexLayoutComposite comp,
        const VertexLayoutBuilder<T>& b
    ) {
        comp.add(b);
        return comp;
    }

    template<class T>
    [[nodiscard]] constexpr VertexLayoutBuilder<T> vertex_layout() noexcept {
        return VertexLayoutBuilder<T> {};
    }

} // namespace ave0
