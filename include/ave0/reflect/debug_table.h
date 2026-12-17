#pragma once

#include <alib0/log/targets.h>
#include <alib0/table.h>
#include <ave0/reflect/constant.h>
#include <ave0/reflect/layout.h>
#include <ave0/reflect/vertex.h>

#include <format>
#include <string_view>
#include <utility>

namespace ave0 {

    [[nodiscard]] inline alib0::table::Table to_table(
        const LayoutReport& report,
        alib0::table::TableConfig cfg = alib0::table::TableConfig::unicode_rounded()
    ) {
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
        for (const auto& f : report.fields) {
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

    [[nodiscard]] inline alib0::table::Table to_table(
        const VertexInputState& state,
        alib0::table::TableConfig cfg = alib0::table::TableConfig::unicode_rounded()
    ) {
        alib0::table::Table tbl(std::move(cfg));
        tbl.register_tag_merger(0, &alib0::lot::merge_color_payload);
        const auto c_hdr = alib0::lot::color(alib0::lot::Color::LCyan, alib0::lot::Color::None, alib0::lot::Style::Bold);
        const auto c_rst = alib0::lot::reset_color();

        tbl[0][0] << c_hdr << "Location" << c_rst;
        tbl[0][1] << c_hdr << "Binding" << c_rst;
        tbl[0][2] << c_hdr << "Field" << c_rst;
        tbl[0][3] << c_hdr << "Format" << c_rst;
        tbl[0][4] << c_hdr << "Offset" << c_rst;

        for (std::size_t i = 0; i < state.attributes.size(); ++i) {
            const auto& a = state.attributes[i];
            const u32 row = static_cast<u32>(i + 1);
            tbl[row][0] << std::format("loc {}", a.location);
            tbl[row][1] << std::format("bind {}", a.binding);
            tbl[row][2] << ((i < state.attribute_names.size()) ? std::string_view(state.attribute_names[i]) : std::string_view("-"));
            tbl[row][3] << vk_format_to_string(a.format);
            tbl[row][4] << std::format("{}B", a.offset);
        }
        return tbl;
    }

    [[nodiscard]] inline alib0::table::Table to_table(
        const ConstantLayout& layout,
        alib0::table::TableConfig cfg = alib0::table::TableConfig::unicode_rounded()
    ) {
        alib0::table::Table tbl(std::move(cfg));
        tbl.register_tag_merger(0, &alib0::lot::merge_color_payload);
        const auto c_hdr = alib0::lot::color(alib0::lot::Color::LCyan, alib0::lot::Color::None, alib0::lot::Style::Bold);
        const auto c_rst = alib0::lot::reset_color();

        tbl[0][0] << c_hdr << "Offset" << c_rst;
        tbl[0][1] << c_hdr << "Size" << c_rst;
        tbl[0][2] << c_hdr << "Field" << c_rst;
        tbl[0][3] << c_hdr << "Stages" << c_rst;

        for (std::size_t i = 0; i < layout.attributes.size(); ++i) {
            const auto& a = layout.attributes[i];
            const u32 row = static_cast<u32>(i + 1);
            tbl[row][0] << std::format("{}B", a.offset);
            tbl[row][1] << std::format("{}B", a.size);
            tbl[row][2] << a.name;
            tbl[row][3] << vk_shader_stages_to_string(a.stage_flags);
        }
        return tbl;
    }

} // namespace ave0
