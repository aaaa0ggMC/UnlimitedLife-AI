#pragma once

#include "context_state.h"

#include <age0/context.h>
#include <alib0/io.h>

#include <span>
#include <string_view>

namespace age0::internal {

    bool parse_gltf_json_and_buffers(
        Context& ctx,
        std::string_view json_text,
        std::span<const u8> glb_bin_chunk,
        const alib0::Entry* parent_dir,
        std::string_view base_dir,
        std::string_view model_name,
        ModelState& out_state,
        NameConflictPolicy conflict,
        Reporter rep
    );

} // namespace age0::internal
