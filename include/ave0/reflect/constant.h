#pragma once

#include <ave0/core/vk_bindings.h>
#include <ave0/error.h>
#include <alib0/extra/table.h>
#include <alib0/log/targets.h>

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <meta>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ave0 {

    [[nodiscard]] inline std::string vk_shader_stages_to_string(VkShaderStageFlags flags) {
        if (flags == VK_SHADER_STAGE_ALL_GRAPHICS) return "ALL_GRAPHICS";
        if (flags == VK_SHADER_STAGE_ALL) return "ALL";
        std::string res;
        auto add = [&](VkShaderStageFlagBits bit, std::string_view name) {
            if (flags & bit) {
                if (!res.empty()) res += " | ";
                res += name;
            }
        };
        add(VK_SHADER_STAGE_VERTEX_BIT, "VERTEX");
        add(VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, "TESS_CTRL");
        add(VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, "TESS_EVAL");
        add(VK_SHADER_STAGE_GEOMETRY_BIT, "GEOMETRY");
        add(VK_SHADER_STAGE_FRAGMENT_BIT, "FRAGMENT");
        add(VK_SHADER_STAGE_COMPUTE_BIT, "COMPUTE");
        return res.empty() ? "NONE" : res;
    }

    /// Push Constant 布局构建结果
    struct ConstantLayout {
        std::vector<ConstantAttribute> attributes;
        u32 base_offset { 0 };
        u32 total_size { 0 };
        VkShaderStageFlags stage_flags { VK_SHADER_STAGE_ALL_GRAPHICS };

        [[nodiscard]] constexpr VkPushConstantRange to_range() const noexcept {
            return VkPushConstantRange { .stageFlags = stage_flags, .offset = base_offset, .size = total_size };
        }

        [[nodiscard]] std::vector<VkPushConstantRange> to_ranges() const {
            if (attributes.empty()) {
                return total_size > 0 ? std::vector<VkPushConstantRange>{ to_range() } : std::vector<VkPushConstantRange>{};
            }
            bool all_same = true;
            for (const auto& a : attributes) {
                if (a.stage_flags != stage_flags) { all_same = false; break; }
            }
            if (all_same) return { to_range() };

            std::unordered_map<VkShaderStageFlags, std::pair<u32, u32>> grouped;
            for (const auto& a : attributes) {
                auto [it, inserted] = grouped.emplace(a.stage_flags, std::pair<u32, u32>{ a.offset, a.offset + a.size });
                if (!inserted) {
                    it->second.first  = std::min(it->second.first, a.offset);
                    it->second.second = std::max(it->second.second, a.offset + a.size);
                }
            }
            std::vector<VkPushConstantRange> out;
            out.reserve(grouped.size());
            for (const auto& [st, rng] : grouped) {
                out.push_back(VkPushConstantRange { .stageFlags = st, .offset = rng.first, .size = rng.second - rng.first });
            }
            return out;
        }

        [[nodiscard]] alib0::table::Table to_table(
            alib0::table::TableConfig cfg = alib0::table::TableConfig::unicode_rounded()
        ) const {
            alib0::table::Table tbl(std::move(cfg));
            tbl.register_tag_merger(0, &alib0::lot::merge_color_payload);
            const auto c_hdr = alib0::lot::color(alib0::lot::Color::LCyan, alib0::lot::Color::None, alib0::lot::Style::Bold);
            const auto c_rst = alib0::lot::reset_color();

            tbl[0][0] << c_hdr << "Offset" << c_rst;
            tbl[0][1] << c_hdr << "Size" << c_rst;
            tbl[0][2] << c_hdr << "Field" << c_rst;
            tbl[0][3] << c_hdr << "Stages" << c_rst;

            for (std::size_t i = 0; i < attributes.size(); ++i) {
                const auto& a = attributes[i];
                const u32 row = static_cast<u32>(i + 1);
                tbl[row][0] << std::format("{}B", a.offset);
                tbl[row][1] << std::format("{}B", a.size);
                tbl[row][2] << a.name;
                tbl[row][3] << vk_shader_stages_to_string(a.stage_flags);
            }
            return tbl;
        }
    };

    template<class T>
    struct member_pointer_traits;

    template<class ClassT, class MemberT>
    struct member_pointer_traits<MemberT ClassT::*> {
        using class_type = ClassT;
        using member_type = MemberT;
    };

    struct MemberRangeInfo {
        std::size_t offset { 0 };
        std::size_t size { 0 };
    };

    /// 编译期反射计算成员指针闭区间 [BeginPtr, EndPtr] 的偏移与总大小（满足 Vulkan 4 字节对齐）
    template<auto BeginPtr, auto EndPtr = BeginPtr>
    [[nodiscard]] consteval MemberRangeInfo get_member_range_info() {
        using BeginTraits = member_pointer_traits<decltype(BeginPtr)>;
        using EndTraits = member_pointer_traits<decltype(EndPtr)>;
        static_assert(
            std::same_as<typename BeginTraits::class_type, typename EndTraits::class_type>,
            "BeginPtr and EndPtr must belong to the same struct type"
        );
        using T = typename BeginTraits::class_type;

        constexpr MemberRangeInfo info = []() consteval -> MemberRangeInfo {
            static constexpr auto members = std::define_static_array([]() consteval {
                try {
                    return std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::unchecked());
                } catch (const std::meta::exception&) {
                    return std::vector<std::meta::info>{};
                }
            }());
            constexpr T dummy {};
            const void* begin_ptr = static_cast<const void*>(&(dummy.*BeginPtr));
            const void* end_ptr   = static_cast<const void*>(&(dummy.*EndPtr));

            std::size_t begin_off = 0, end_off = 0, end_sz = 0;
            bool got_b = false, got_e = false;
            template for (constexpr auto m : members) {
                const void* cur = static_cast<const void*>(&(dummy.[:m:]));
                if (cur == begin_ptr) {
                    begin_off = std::meta::offset_of(m).bytes;
                    got_b = true;
                }
                if (cur == end_ptr) {
                    end_off = std::meta::offset_of(m).bytes;
                    using M = std::remove_cvref_t<typename[:std::meta::type_of(m):]>;
                    end_sz = sizeof(M);
                    got_e = true;
                }
            }
            if (!got_b || !got_e || end_off < begin_off) {
                return MemberRangeInfo { 1, 1 }; // 触发下方 4 字节对齐 static_assert
            }
            return MemberRangeInfo { begin_off, (end_off + end_sz) - begin_off };
        }();

        static_assert(info.offset % 4 == 0, "Push constant offset must be 4-byte aligned");
        static_assert(info.size % 4 == 0 && info.size > 0, "Push constant size must be a positive multiple of 4 bytes");
        return info;
    }

    template<auto MemberPtr>
    [[nodiscard]] consteval MemberRangeInfo get_member_info() {
        return get_member_range_info<MemberPtr, MemberPtr>();
    }

    namespace internal::reflect_constant {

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
                if (static_cast<const void*>(&(dummy.[:m:])) == target) return idx;
                ++idx;
            }
            return -1;
        }

    } // namespace internal::reflect_constant

    /// Push Constant 结构体反射构建器
    template<class T>
    class ConstantLayoutBuilder {
        static_assert(sizeof(T) % 4 == 0, "Push constant struct size must be a multiple of 4 bytes");
        static_assert(alignof(T) >= 4, "Push constant struct alignment must be at least 4 bytes");

    public:
        static constexpr auto members_array = std::define_static_array([]() consteval {
            try {
                return std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::unchecked());
            } catch (const std::meta::exception&) {
                return std::vector<std::meta::info>{};
            }
        }());
        static constexpr std::size_t MemberCount = members_array.size();

        struct AttributeInfo {
            std::string_view name {};
            u32 offset { 0 };
            u32 size { 0 };
            VkShaderStageFlags stage_flags { VK_SHADER_STAGE_ALL_GRAPHICS };
        };

        constexpr ConstantLayoutBuilder() noexcept { init_attributes(); }

        constexpr ConstantLayoutBuilder& with_stage(VkShaderStageFlags stages) noexcept {
            m_default_stages = stages;
            for (auto& a : m_attributes) a.stage_flags = stages;
            return *this;
        }

        constexpr ConstantLayoutBuilder& with_offset(u32 offset) noexcept {
            m_base_offset = offset;
            return *this;
        }

        template<auto MemberPtr>
        constexpr ConstantLayoutBuilder& with_stage(VkShaderStageFlags stages) noexcept {
            constexpr int idx = internal::reflect_constant::find_member_index_by_ptr<T, MemberPtr>();
            static_assert(idx >= 0, "MemberPtr must belong to struct T");
            m_attributes[idx].stage_flags = stages;
            return *this;
        }

        [[nodiscard]] ConstantLayout build() const {
            ConstantLayout layout;
            layout.base_offset = m_base_offset;
            layout.total_size = static_cast<u32>(sizeof(T));
            layout.stage_flags = m_default_stages;
            layout.attributes.reserve(MemberCount);
            for (const auto& a : m_attributes) {
                layout.attributes.push_back(ConstantAttribute {
                    .name = std::string(a.name),
                    .offset = a.offset + m_base_offset,
                    .size = a.size,
                    .stage_flags = a.stage_flags
                });
            }
            return layout;
        }

        [[nodiscard]] constexpr VkPushConstantRange to_range() const noexcept {
            return VkPushConstantRange {
                .stageFlags = m_default_stages,
                .offset = m_base_offset,
                .size = static_cast<u32>(sizeof(T))
            };
        }

    private:
        consteval void init_attributes() {
            std::size_t idx = 0;
            template for (constexpr auto m : members_array) {
                using M = std::remove_cvref_t<typename[:std::meta::type_of(m):]>;
                m_attributes[idx] = AttributeInfo {
                    .name = []() consteval -> std::string_view {
                        try { return std::meta::identifier_of(m); } catch (const std::meta::exception&) { return "<unnamed>"; }
                    }(),
                    .offset = static_cast<u32>(std::meta::offset_of(m).bytes),
                    .size = static_cast<u32>(sizeof(M)),
                    .stage_flags = m_default_stages
                };
                ++idx;
            }
        }

        std::array<AttributeInfo, MemberCount> m_attributes {};
        VkShaderStageFlags m_default_stages { VK_SHADER_STAGE_ALL_GRAPHICS };
        u32 m_base_offset { 0 };
    };

    template<class T>
    [[nodiscard]] constexpr ConstantLayoutBuilder<T> constant_layout() noexcept {
        return ConstantLayoutBuilder<T> {};
    }

} // namespace ave0
