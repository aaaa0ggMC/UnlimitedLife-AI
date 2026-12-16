#pragma once

#include <ave0/error.h>

#include <alib0/data/kernel.h>
#include <alib0/extra/table.h>
#include <alib0/log/targets.h>

#include <algorithm>
#include <array>
#include <format>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace ave0 {

    /// RenderProfile 构建流水线阶段枚举（顺序即标准执行依赖顺序：前置设备常驻段 + 尾部 Swapchain 依赖段）
    enum class RenderBuildStageId : u8 {
        // ---- 前置常驻段（不依赖 Swapchain，仅构建一次） ----
        InstanceExtensions = 0,
        InstanceLayers,
        CreateInstance,
        DebugMessenger,
        CreateSurface,
        SelectPhysicalDevice,
        CreateDevice,
        CreateCommandPool,
        AllocateCommandBuffers,
        CreateDescriptorPool,
        CreateOffscreenTarget,
        // ---- 尾部 Swapchain 依赖段（recreate_swapchain 经 run_from(CreateSwapchain) 整段自动重建） ----
        CreateSwapchain,
        CreateImages,
        CreateSyncObjects,
        CreateRenderPass,
        CreateFramebuffers
    };

    [[nodiscard]] inline constexpr std::string_view to_string(RenderBuildStageId id) noexcept {
        switch (id) {
        case RenderBuildStageId::InstanceExtensions:     return "instance_extensions";
        case RenderBuildStageId::InstanceLayers:         return "instance_layers";
        case RenderBuildStageId::CreateInstance:         return "create_instance";
        case RenderBuildStageId::DebugMessenger:         return "debug_messenger";
        case RenderBuildStageId::CreateSurface:          return "create_surface";
        case RenderBuildStageId::SelectPhysicalDevice:   return "select_physical_device";
        case RenderBuildStageId::CreateDevice:           return "create_device";
        case RenderBuildStageId::CreateCommandPool:      return "create_command_pool";
        case RenderBuildStageId::AllocateCommandBuffers: return "allocate_command_buffers";
        case RenderBuildStageId::CreateDescriptorPool:   return "create_descriptor_pool";
        case RenderBuildStageId::CreateOffscreenTarget:  return "create_offscreen_target";
        case RenderBuildStageId::CreateSwapchain:        return "create_swapchain";
        case RenderBuildStageId::CreateImages:           return "create_images";
        case RenderBuildStageId::CreateSyncObjects:      return "create_sync_objects";
        case RenderBuildStageId::CreateRenderPass:       return "create_render_pass";
        case RenderBuildStageId::CreateFramebuffers:     return "create_framebuffers";
        }
        return "unknown";
    }

    enum class RenderBuildStageStatus : u8 {
        NotRun = 0,
        Succeeded,
        Partial,
        Failed,
        Skipped
    };

    [[nodiscard]] inline constexpr std::string_view to_string(RenderBuildStageStatus s) noexcept {
        switch (s) {
        case RenderBuildStageStatus::NotRun:    return "NotRun";
        case RenderBuildStageStatus::Succeeded: return "Succeeded";
        case RenderBuildStageStatus::Partial:   return "Partial";
        case RenderBuildStageStatus::Failed:    return "Failed";
        case RenderBuildStageStatus::Skipped:   return "Skipped";
        }
        return "Unknown";
    }

    /// 标准阶段顺序表（共 16 阶段：前置设备常驻段 11 阶段 + Swapchain 依赖尾部 5 阶段）
    inline constexpr std::array ave0_render_build_stage_order {
        RenderBuildStageId::InstanceExtensions,
        RenderBuildStageId::InstanceLayers,
        RenderBuildStageId::CreateInstance,
        RenderBuildStageId::DebugMessenger,
        RenderBuildStageId::CreateSurface,
        RenderBuildStageId::SelectPhysicalDevice,
        RenderBuildStageId::CreateDevice,
        RenderBuildStageId::CreateCommandPool,
        RenderBuildStageId::AllocateCommandBuffers,
        RenderBuildStageId::CreateDescriptorPool,
        RenderBuildStageId::CreateOffscreenTarget,
        RenderBuildStageId::CreateSwapchain,
        RenderBuildStageId::CreateImages,
        RenderBuildStageId::CreateSyncObjects,
        RenderBuildStageId::CreateRenderPass,
        RenderBuildStageId::CreateFramebuffers
    };

    /// 单个构建阶段的诊断与结构化数据记录（内置 alib0::Data）
    struct RenderBuildStage {
        RenderBuildStageId id { RenderBuildStageId::InstanceExtensions };
        RenderBuildStageStatus status { RenderBuildStageStatus::NotRun };
        f64 duration_ms { 0.0 };
        alib0::Data content;

        RenderBuildStage() = default;
        explicit RenderBuildStage(
            RenderBuildStageId stage_id,
            std::pmr::memory_resource* mem = std::pmr::get_default_resource()
        )
            : id(stage_id)
            , content(mem) {}

        inline RenderBuildStage& set_status(RenderBuildStageStatus s) noexcept {
            status = s;
            return *this;
        }

        inline RenderBuildStage& mark_succeeded() noexcept {
            status = RenderBuildStageStatus::Succeeded;
            return *this;
        }
        inline RenderBuildStage& succeed() noexcept { return mark_succeeded(); }

        inline RenderBuildStage& mark_failed(std::string_view reason = {}) {
            status = RenderBuildStageStatus::Failed;
            if (!reason.empty()) content["error"] = reason;
            return *this;
        }
        inline RenderBuildStage& fail(std::string_view reason = {}) { return mark_failed(reason); }

        inline RenderBuildStage& mark_skipped(std::string_view reason = {}) {
            status = RenderBuildStageStatus::Skipped;
            if (!reason.empty()) content["reason"] = reason;
            return *this;
        }
        inline RenderBuildStage& skip(std::string_view reason = {}) { return mark_skipped(reason); }

        inline RenderBuildStage& mark_partial(std::string_view reason = {}) {
            status = RenderBuildStageStatus::Partial;
            if (!reason.empty()) content["note"] = reason;
            return *this;
        }
        /// 仅带显式 reason 参数时用于标为 Partial，避免与无参 const 查询 `partial()` 重载二义性
        inline RenderBuildStage& partial(std::string_view reason) { return mark_partial(reason); }

        inline alib0::Data& operator[](std::string_view key) { return content[key]; }
        inline const alib0::Data& operator[](std::string_view key) const { return content[key]; }

        [[nodiscard]] inline bool is_succeeded() const noexcept { return status == RenderBuildStageStatus::Succeeded; }
        [[nodiscard]] inline bool is_failed()    const noexcept { return status == RenderBuildStageStatus::Failed; }
        [[nodiscard]] inline bool is_skipped()   const noexcept { return status == RenderBuildStageStatus::Skipped; }
        [[nodiscard]] inline bool is_partial()   const noexcept { return status == RenderBuildStageStatus::Partial; }

        [[nodiscard]] inline bool succeeded() const noexcept { return is_succeeded(); }
        [[nodiscard]] inline bool failed()    const noexcept { return is_failed(); }
        [[nodiscard]] inline bool skipped()   const noexcept { return is_skipped(); }
        [[nodiscard]] inline bool partial()   const noexcept { return is_partial(); }
    };

    /// RenderProfile 构建总报告（支持导出为完整 alib0::Data 树或渲染为彩色 Table）
    struct RenderBuildReport {
        using StageId     = RenderBuildStageId;
        using StageStatus = RenderBuildStageStatus;

        RenderBuildStageStatus status { RenderBuildStageStatus::NotRun };
        f64 total_duration_ms { 0.0 };
        f64 last_run_duration_ms { 0.0 };
        std::vector<RenderBuildStage> stages;

        RenderBuildReport() { reset(); }

        void reset(std::pmr::memory_resource* mem = std::pmr::get_default_resource()) {
            status = RenderBuildStageStatus::NotRun;
            total_duration_ms = 0.0;
            last_run_duration_ms = 0.0;
            stages.clear();
            stages.reserve(ave0_render_build_stage_order.size());
            for (const auto id : ave0_render_build_stage_order) {
                stages.emplace_back(id, mem);
            }
        }

        [[nodiscard]] RenderBuildStage* find(RenderBuildStageId id) noexcept {
            const auto it = std::ranges::find(stages, id, &RenderBuildStage::id);
            return it == stages.end() ? nullptr : std::addressof(*it);
        }

        [[nodiscard]] const RenderBuildStage* find(RenderBuildStageId id) const noexcept {
            const auto it = std::ranges::find(stages, id, &RenderBuildStage::id);
            return it == stages.end() ? nullptr : std::addressof(*it);
        }

        [[nodiscard]] RenderBuildStage& stage(RenderBuildStageId id) {
            if (auto* p = find(id)) return *p;
            stages.emplace_back(id);
            return stages.back();
        }
        [[nodiscard]] const RenderBuildStage& stage(RenderBuildStageId id) const {
            if (const auto* p = find(id)) return *p;
            static const RenderBuildStage kEmpty {};
            return kEmpty;
        }

        [[nodiscard]] inline RenderBuildStage& operator[](RenderBuildStageId id) { return stage(id); }
        [[nodiscard]] inline const RenderBuildStage& operator[](RenderBuildStageId id) const { return stage(id); }

        inline RenderBuildStage& succeed(RenderBuildStageId id) { return stage(id).succeed(); }
        inline RenderBuildStage& fail(RenderBuildStageId id, std::string_view reason = {}) { return stage(id).fail(reason); }
        inline RenderBuildStage& skip(RenderBuildStageId id, std::string_view reason = {}) { return stage(id).skip(reason); }
        inline RenderBuildStage& partial(RenderBuildStageId id, std::string_view reason = {}) { return stage(id).partial(reason); }
        inline RenderBuildStage& set_status(RenderBuildStageId id, RenderBuildStageStatus s) { return stage(id).set_status(s); }

        inline void skip(std::initializer_list<RenderBuildStageId> ids, std::string_view reason = {}) {
            for (const auto id : ids) skip(id, reason);
        }

        inline RenderBuildStage* skip_if(bool condition, RenderBuildStageId id, std::string_view reason = {}) {
            return condition ? &skip(id, reason) : nullptr;
        }

        void finish(f64 slice_duration_ms = -1.0) noexcept {
            bool has_failure = false;
            bool has_partial = false;
            bool any_executed = false;
            f64 sum_ms = 0.0;
            for (const auto& st : stages) {
                sum_ms += st.duration_ms;
                if (st.status == RenderBuildStageStatus::Failed)  has_failure = true;
                if (st.status == RenderBuildStageStatus::Partial) has_partial = true;
                if (st.status != RenderBuildStageStatus::NotRun)  any_executed = true;
            }
            total_duration_ms = sum_ms;
            last_run_duration_ms = (slice_duration_ms >= 0.0) ? slice_duration_ms : sum_ms;
            if (has_failure) {
                status = RenderBuildStageStatus::Failed;
            } else if (!any_executed) {
                status = RenderBuildStageStatus::NotRun;
            } else if (has_partial) {
                status = RenderBuildStageStatus::Partial;
            } else {
                status = RenderBuildStageStatus::Succeeded;
            }
        }

        [[nodiscard]] inline bool succeeded() const noexcept {
            return status == RenderBuildStageStatus::Succeeded || status == RenderBuildStageStatus::Partial;
        }
        [[nodiscard]] inline bool failed() const noexcept { return status == RenderBuildStageStatus::Failed; }

        [[nodiscard]] inline RenderBuildStageStatus stage_status(RenderBuildStageId id) const noexcept {
            const auto* found = find(id);
            return found ? found->status : RenderBuildStageStatus::NotRun;
        }

        /// 将整份报告导出为 alib0::Data 树（便于序列化为 JSON/TOML 或落盘诊断）
        [[nodiscard]] alib0::Data to_data(
            std::pmr::memory_resource* mem = std::pmr::get_default_resource()
        ) const {
            alib0::Data root(mem);
            root["status"] = to_string(status);
            root["total_duration_ms"] = total_duration_ms;
            auto& stages_node = root["stages"];
            for (const auto& st : stages) {
                auto& s = stages_node[to_string(st.id)];
                s["status"] = to_string(st.status);
                s["duration_ms"] = st.duration_ms;
                if (!st.content.is_null()) {
                    s["detail"] = st.content;
                }
            }
            return root;
        }

        /// 生成彩色终端诊断表格
        [[nodiscard]] alib0::table::Table to_table(
            alib0::table::TableConfig cfg = alib0::table::TableConfig::unicode_rounded()
        ) const {
            using namespace alib0::table;
            using alib0::lot::Color;
            using alib0::lot::Style;

            Table tbl(std::move(cfg));
            tbl.config.col_align = ColAlign::Left;

            tbl[0][0] << alib0::lot::color(Color::Cyan, Color::None, Style::Bold) << "Stage";
            tbl[0][1] << alib0::lot::color(Color::Cyan, Color::None, Style::Bold) << "Status";
            tbl[0][2] << alib0::lot::color(Color::Cyan, Color::None, Style::Bold) << "Time (ms)";
            tbl[0][3] << alib0::lot::color(Color::Cyan, Color::None, Style::Bold) << "Summary";

            usize row = 1;
            for (const auto& st : stages) {
                tbl[row][0] << to_string(st.id);

                switch (st.status) {
                case RenderBuildStageStatus::Succeeded:
                    tbl[row][1] << alib0::lot::color(Color::Green) << "OK";
                    break;
                case RenderBuildStageStatus::Partial:
                    tbl[row][1] << alib0::lot::color(Color::Yellow) << "PARTIAL";
                    break;
                case RenderBuildStageStatus::Failed:
                    tbl[row][1] << alib0::lot::color(Color::Red, Color::None, Style::Bold) << "FAILED";
                    break;
                case RenderBuildStageStatus::Skipped:
                    tbl[row][1] << alib0::lot::color(Color::White, Color::None, Style::Dim) << "SKIPPED";
                    break;
                case RenderBuildStageStatus::NotRun:
                    tbl[row][1] << alib0::lot::color(Color::White, Color::None, Style::Dim) << "NOT_RUN";
                    break;
                }

                tbl[row][2] << std::format("{:.3f}", st.duration_ms);

                std::string summary;
                if (const auto* obj = st.content.try_object()) {
                    const auto pick = [&](std::string_view key) -> bool {
                        if (const auto* node = obj->try_at(key); node && node->is_value()) {
                            summary = std::string(node->value().as_string_view());
                            return true;
                        }
                        return false;
                    };
                    (void)(pick("error") || pick("reason") || pick("note") || pick("summary"));
                }
                tbl[row][3] << summary;
                ++row;
            }

            tbl[row][0] << alib0::lot::color(Color::Cyan, Color::None, Style::Bold) << "TOTAL";
            tbl[row][1] << alib0::lot::color(failed() ? Color::Red : Color::Green, Color::None, Style::Bold)
                        << to_string(status);
            tbl[row][2] << std::format("{:.3f}", total_duration_ms);
            tbl[row][3] << "";
            return tbl;
        }
    };

    using StageId     = RenderBuildStageId;
    using StageStatus = RenderBuildStageStatus;

} // namespace ave0
