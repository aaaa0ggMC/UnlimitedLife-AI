#pragma once

#include <ave0/error.h>
#include <alib0/extra/table.h>
#include <alib0/log/targets.h>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <glm/glm.hpp>
#include <meta>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace ave0 {

    /// 着色器缓冲区内存布局规范
    enum class BufferLayoutStandard : u8 {
        Std140 = 0, ///< UBO (Uniform Buffer Object) 对齐规范
        Std430 = 1  ///< SSBO (Shader Storage Buffer Object) 对齐规范
    };

    /// 4 字节对齐与大小的 GLSL 兼容布尔类型（对应 VkBool32 / SPIR-V bool）
    using glsl_bool = u32;

    /// 着色器矩阵类型概念（兼容 GLM mat2/mat3/mat4 等；登记于 REGISTRY.md）
    template<class T>
    concept ShaderMatrix = requires {
        typename std::remove_cvref_t<T>::col_type;
        typename std::remove_cvref_t<T>::row_type;
        { std::remove_cvref_t<T>::length() } -> std::convertible_to<int>;
    };

    /// 着色器向量类型概念（兼容 GLM vec2/vec3/vec4 等；登记于 REGISTRY.md）
    template<class T>
    concept ShaderVector =
        !ShaderMatrix<T> &&
        requires {
            typename std::remove_cvref_t<T>::value_type;
            { std::remove_cvref_t<T>::length() } -> std::convertible_to<int>;
        };

    namespace internal {

        [[nodiscard]] consteval std::size_t align_up(std::size_t offset, std::size_t alignment) noexcept {
            if (alignment <= 1) return offset;
            return (offset + alignment - 1) & ~(alignment - 1);
        }

        template<class T>
        struct is_std_array : std::false_type {};
        template<class U, std::size_t N>
        struct is_std_array<std::array<U, N>> : std::true_type {};

        template<class T, BufferLayoutStandard Std>
        consteval std::size_t glsl_base_alignment() noexcept {
            using U = std::remove_cvref_t<T>;
            if constexpr (std::same_as<U, float> || std::same_as<U, i32> || std::same_as<U, u32>) {
                return 4;
            } else if constexpr (std::same_as<U, double> || std::same_as<U, i64> || std::same_as<U, u64>) {
                return 8;
            } else if constexpr (ShaderVector<U>) {
                using Elem = typename U::value_type;
                constexpr std::size_t n = static_cast<std::size_t>(U::length());
                constexpr std::size_t elem_sz = sizeof(Elem);
                if constexpr (n == 2) return 2 * elem_sz;
                else return 4 * elem_sz; // vec3 与 vec4 均按 4*N 对齐
            } else if constexpr (ShaderMatrix<U>) {
                using Col = typename U::col_type;
                constexpr std::size_t col_align = glsl_base_alignment<Col, Std>();
                if constexpr (Std == BufferLayoutStandard::Std140) {
                    return col_align < 16 ? 16 : col_align;
                } else {
                    return col_align;
                }
            } else if constexpr (std::is_array_v<U>) {
                using Elem = std::remove_extent_t<U>;
                constexpr std::size_t elem_align = glsl_base_alignment<Elem, Std>();
                if constexpr (Std == BufferLayoutStandard::Std140) {
                    return align_up(elem_align, 16);
                } else {
                    return elem_align;
                }
            } else if constexpr (is_std_array<U>::value) {
                using Elem = typename U::value_type;
                constexpr std::size_t elem_align = glsl_base_alignment<Elem, Std>();
                if constexpr (Std == BufferLayoutStandard::Std140) {
                    return align_up(elem_align, 16);
                } else {
                    return elem_align;
                }
            } else {
                return alignof(U);
            }
        }

        template<class T, BufferLayoutStandard Std>
        consteval std::size_t glsl_size_of() noexcept {
            using U = std::remove_cvref_t<T>;
            if constexpr (ShaderMatrix<U>) {
                using Col = typename U::col_type;
                constexpr std::size_t cols = static_cast<std::size_t>(U::length());
                constexpr std::size_t stride = align_up(sizeof(Col), glsl_base_alignment<U, Std>());
                return cols * stride;
            } else if constexpr (std::is_array_v<U>) {
                using Elem = std::remove_extent_t<U>;
                constexpr std::size_t count = std::extent_v<U>;
                constexpr std::size_t stride = align_up(glsl_size_of<Elem, Std>(), glsl_base_alignment<U, Std>());
                return count * stride;
            } else if constexpr (is_std_array<U>::value) {
                using Elem = typename U::value_type;
                constexpr std::size_t count = std::tuple_size_v<U>;
                constexpr std::size_t stride = align_up(glsl_size_of<Elem, Std>(), glsl_base_alignment<U, Std>());
                return count * stride;
            } else {
                return sizeof(U);
            }
        }

        template<class T, BufferLayoutStandard Std>
        consteval bool check_shader_layout_consteval() noexcept {
            if constexpr (!std::is_standard_layout_v<T> || !std::is_trivially_copyable_v<T>) {
                return false;
            }
            static constexpr auto members = std::define_static_array([]() consteval {
                try {
                    return std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::unchecked());
                } catch (const std::meta::exception&) {
                    return std::vector<std::meta::info>{};
                }
            }());
            if constexpr (members.empty()) {
                return false;
            }

            std::size_t cursor = 0;
            std::size_t max_align = (Std == BufferLayoutStandard::Std140) ? 16 : 1;
            bool ok = true;

            template for (constexpr auto m : members) {
                using M = std::remove_cvref_t<typename[:std::meta::type_of(m):]>;
                constexpr std::size_t cpp_off = []() consteval -> std::size_t {
                    try {
                        return std::meta::offset_of(m).bytes;
                    } catch (const std::meta::exception&) {
                        return static_cast<std::size_t>(-1);
                    }
                }();
                constexpr std::size_t req_align = glsl_base_alignment<M, Std>();
                constexpr std::size_t req_size = glsl_size_of<M, Std>();
                if (req_align > max_align) max_align = req_align;
                const std::size_t exp_off = align_up(cursor, req_align);
                if (cpp_off != exp_off || sizeof(M) != req_size) {
                    ok = false;
                }
                cursor = exp_off + req_size;
            }

            const std::size_t expected_total = align_up(cursor, max_align);
            return ok && (sizeof(T) == expected_total);
        }

    } // namespace internal

    /// C++26 编译期反射校验：结构体是否严格满足 GLSL std140 布局（登记于 REGISTRY.md）
    template<class T>
    inline constexpr bool is_std140_compatible_v =
        internal::check_shader_layout_consteval<std::remove_cvref_t<T>, BufferLayoutStandard::Std140>();

    /// C++26 编译期反射校验：结构体是否严格满足 GLSL std430 布局（登记于 REGISTRY.md）
    template<class T>
    inline constexpr bool is_std430_compatible_v =
        internal::check_shader_layout_consteval<std::remove_cvref_t<T>, BufferLayoutStandard::Std430>();

    /// GLSL std140 布局兼容概念（登记于 REGISTRY.md）
    template<class T>
    concept Std140Compatible = is_std140_compatible_v<T>;

    /// GLSL std430 布局兼容概念（登记于 REGISTRY.md）
    template<class T>
    concept Std430Compatible = is_std430_compatible_v<T>;

    /// 单字段 GLSL 布局校验记录
    struct LayoutFieldReport {
        std::string name {};
        std::size_t cpp_offset { 0 };
        std::size_t expected_offset { 0 };
        std::size_t cpp_size { 0 };
        std::size_t expected_size { 0 };
        bool ok { true };
    };

    /// 结构体 GLSL std140 / std430 布局校验报告
    struct LayoutReport {
        BufferLayoutStandard standard { BufferLayoutStandard::Std140 };
        std::size_t cpp_total_size { 0 };
        std::size_t expected_total_size { 0 };
        bool ok { true };
        std::vector<LayoutFieldReport> fields {};

        [[nodiscard]] alib0::table::Table to_table(
            alib0::table::TableConfig cfg = alib0::table::TableConfig::unicode_rounded()
        ) const {
            alib0::table::Table tbl(std::move(cfg));
            tbl.register_tag_merger(0, &alib0::lot::merge_color_payload);
            const auto c_hdr = alib0::lot::color(alib0::lot::Color::LCyan, alib0::lot::Color::None, alib0::lot::Style::Bold);
            const auto c_ok  = alib0::lot::color(alib0::lot::Color::LGreen);
            const auto c_bad = alib0::lot::color(alib0::lot::Color::LRed, alib0::lot::Color::None, alib0::lot::Style::Bold);
            const auto c_rst = alib0::lot::reset_color();

            tbl[0][0] << c_hdr << "Field" << c_rst;
            tbl[0][1] << c_hdr << "C++ Off" << c_rst;
            tbl[0][2] << c_hdr << "GLSL Off" << c_rst;
            tbl[0][3] << c_hdr << "C++ Size" << c_rst;
            tbl[0][4] << c_hdr << "GLSL Size" << c_rst;
            tbl[0][5] << c_hdr << "Status" << c_rst;

            u32 row = 1;
            for (const auto& f : fields) {
                tbl[row][0] << f.name;
                tbl[row][1] << std::format("{}B", f.cpp_offset);
                tbl[row][2] << std::format("{}B", f.expected_offset);
                tbl[row][3] << std::format("{}B", f.cpp_size);
                tbl[row][4] << std::format("{}B", f.expected_size);
                tbl[row][5] << (f.ok ? c_ok : c_bad) << (f.ok ? "OK" : "MISMATCH") << c_rst;
                ++row;
            }
            return tbl;
        }
    };

    /// C++26 编译期反射校验结构体是否满足 GLSL std140 / std430 内存布局
    template<class T, BufferLayoutStandard Std = BufferLayoutStandard::Std140>
    [[nodiscard]] inline LayoutReport verify_shader_layout(Reporter rep = Reporter::silent()) {
        LayoutReport report;
        report.standard = Std;
        report.cpp_total_size = sizeof(T);

        static constexpr auto members = std::define_static_array([]() consteval {
            try {
                return std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::unchecked());
            } catch (const std::meta::exception&) {
                return std::vector<std::meta::info>{};
            }
        }());

        std::size_t cursor = 0;
        std::size_t max_align = (Std == BufferLayoutStandard::Std140) ? 16 : 1;

        template for (constexpr auto m : members) {
            using M = std::remove_cvref_t<typename[:std::meta::type_of(m):]>;
            constexpr std::string_view fname = []() consteval -> std::string_view {
                try {
                    return std::meta::identifier_of(m);
                } catch (const std::meta::exception&) {
                    return "<unnamed>";
                }
            }();
            constexpr std::size_t cpp_off = []() consteval -> std::size_t {
                try {
                    return std::meta::offset_of(m).bytes;
                } catch (const std::meta::exception&) {
                    return 0;
                }
            }();
            constexpr std::size_t req_align = internal::glsl_base_alignment<M, Std>();
            constexpr std::size_t req_size = internal::glsl_size_of<M, Std>();

            if (req_align > max_align) max_align = req_align;
            const std::size_t exp_off = (cursor + req_align - 1) & ~(req_align - 1);
            const bool field_ok = (cpp_off == exp_off) && (sizeof(M) == req_size);

            report.fields.push_back(LayoutFieldReport {
                .name = std::string(fname),
                .cpp_offset = cpp_off,
                .expected_offset = exp_off,
                .cpp_size = sizeof(M),
                .expected_size = req_size,
                .ok = field_ok
            });
            if (!field_ok) {
                report.ok = false;
                rep.report(
                    ErrorAve::InvalidShaderLayout,
                    "Shader layout mismatch on field '{}': C++(off={}, size={}) vs GLSL(off={}, size={})",
                    fname, cpp_off, sizeof(M), exp_off, req_size
                );
            }
            cursor = exp_off + req_size;
        }

        report.expected_total_size = (cursor + max_align - 1) & ~(max_align - 1);
        if (report.cpp_total_size != report.expected_total_size) {
            report.ok = false;
            rep.report(
                ErrorAve::InvalidShaderLayout,
                "Shader struct total size mismatch: C++({}B) vs GLSL({}B)",
                report.cpp_total_size, report.expected_total_size
            );
        }
        return report;
    }

} // namespace ave0
