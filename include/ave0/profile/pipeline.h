#pragma once

#include <ave0/error.h>
#include <ave0/profile/report.h>

#include <alib0/clock.h>

#include <exception>
#include <format>
#include <functional>
#include <string_view>
#include <utility>
#include <vector>

namespace ave0 {

    /// 单个声明式构建阶段描述符
    template<class BuildContext>
    struct BuildStage {
        using RunFn  = std::function<bool(BuildContext&, RenderBuildStage&, Reporter)>;
        using SkipFn = std::function<bool(const BuildContext&)>;

        RenderBuildStageId id { RenderBuildStageId::InstanceExtensions };
        std::string_view name {};
        RunFn run;
        SkipFn should_skip {};
        std::string_view skip_reason { "disabled by configuration" };
    };

    /// 声明式阶段化构建流水线（零 Vulkan 强依赖，可独立单测；支持全量运行与子流水线重建）
    template<class BuildContext>
    class BuildPipeline {
    public:
        using Stage = BuildStage<BuildContext>;

        BuildPipeline& add_stage(Stage stage) {
            if (stage.name.empty()) {
                stage.name = to_string(stage.id);
            }
            // 保证阶段 ID 唯一：若重复注册同一 ID 则原地替换，避免 run_from / run_range 索引歧义
            for (auto& existing : m_stages) {
                if (existing.id == stage.id) {
                    existing = std::move(stage);
                    return *this;
                }
            }
            m_stages.push_back(std::move(stage));
            return *this;
        }

        BuildPipeline& add_stage(
            RenderBuildStageId id,
            typename Stage::RunFn run,
            typename Stage::SkipFn should_skip = {},
            std::string_view skip_reason = "disabled by configuration"
        ) {
            return add_stage(Stage {
                .id          = id,
                .name        = to_string(id),
                .run         = std::move(run),
                .should_skip = std::move(should_skip),
                .skip_reason = skip_reason
            });
        }

        [[nodiscard]] usize stage_count() const noexcept { return m_stages.size(); }

        /// 执行全部阶段（自动计时、记录状态、遇错短路并跳过后续阶段）
        [[nodiscard]] bool run(
            BuildContext& ctx,
            RenderBuildReport& report,
            Reporter rep = Reporter::silent()
        ) const {
            report.reset();
            return run_slice(0, m_stages.size(), ctx, report, rep);
        }

        /// 从指定阶段开始执行尾部子流水线（典型用法：Swapchain 重建复用 CreateSwapchain 起的尾部阶段）
        [[nodiscard]] bool run_from(
            RenderBuildStageId start_id,
            BuildContext& ctx,
            RenderBuildReport& report,
            Reporter rep = Reporter::silent()
        ) const {
            usize start_idx = m_stages.size();
            for (usize i = 0; i < m_stages.size(); ++i) {
                if (m_stages[i].id == start_id) {
                    start_idx = i;
                    break;
                }
            }
            if (start_idx >= m_stages.size()) {
                rep.report(ErrorAve::ProfileStageFailed,
                    "BuildPipeline::run_from: stage '{}' not found", to_string(start_id));
                return false;
            }
            // 仅重置目标尾部阶段的报告条目，保留前置阶段历史
            for (usize i = start_idx; i < m_stages.size(); ++i) {
                if (auto* entry = report.find(m_stages[i].id)) {
                    entry->status = RenderBuildStageStatus::NotRun;
                    entry->duration_ms = 0.0;
                    entry->content.set_null();
                }
            }
            return run_slice(start_idx, m_stages.size(), ctx, report, rep);
        }

        /// 仅执行 [start_id, end_id] 闭区间内的阶段
        [[nodiscard]] bool run_range(
            RenderBuildStageId start_id,
            RenderBuildStageId end_id,
            BuildContext& ctx,
            RenderBuildReport& report,
            Reporter rep = Reporter::silent()
        ) const {
            usize start_idx = m_stages.size();
            usize end_idx   = m_stages.size();
            for (usize i = 0; i < m_stages.size(); ++i) {
                if (m_stages[i].id == start_id) start_idx = i;
                if (m_stages[i].id == end_id)   end_idx   = i;
            }
            if (start_idx >= m_stages.size() || end_idx >= m_stages.size() || start_idx > end_idx) {
                rep.report(ErrorAve::ProfileStageFailed,
                    "BuildPipeline::run_range: invalid range [{}..{}]",
                    to_string(start_id), to_string(end_id));
                return false;
            }
            for (usize i = start_idx; i <= end_idx; ++i) {
                if (auto* entry = report.find(m_stages[i].id)) {
                    entry->status = RenderBuildStageStatus::NotRun;
                    entry->duration_ms = 0.0;
                    entry->content.set_null();
                }
            }
            return run_slice(start_idx, end_idx + 1, ctx, report, rep);
        }

    private:
        [[nodiscard]] bool run_slice(
            usize begin_idx,
            usize end_idx,
            BuildContext& ctx,
            RenderBuildReport& report,
            Reporter rep
        ) const {
            bool aborted = false;
            f64 slice_ms = 0.0;

            for (usize i = begin_idx; i < end_idx; ++i) {
                const auto& stage = m_stages[i];
                auto* entry = report.find(stage.id);
                if (!entry) {
                    rep.report(ErrorAve::ProfileStageFailed,
                        "BuildPipeline: stage '{}' missing from RenderBuildReport", stage.name);
                    aborted = true;
                    continue;
                }

                if (aborted) {
                    entry->mark_skipped("aborted due to prior failure");
                    continue;
                }

                bool skip_stage = false;
                if (stage.should_skip) {
                    try {
                        skip_stage = stage.should_skip(ctx);
                    } catch (const std::exception& e) {
                        entry->mark_failed(std::format("should_skip threw exception: {}", e.what()));
                        rep.report(ErrorAve::ProfileStageFailed,
                            "BuildPipeline stage '{}' should_skip threw: {}", stage.name, e.what());
                        aborted = true;
                        continue;
                    } catch (...) {
                        entry->mark_failed("should_skip threw unknown exception");
                        rep.report(ErrorAve::ProfileStageFailed,
                            "BuildPipeline stage '{}' should_skip threw unknown exception", stage.name);
                        aborted = true;
                        continue;
                    }
                }
                if (skip_stage) {
                    entry->mark_skipped(stage.skip_reason);
                    continue;
                }

                if (!stage.run) {
                    entry->mark_failed("no handler registered");
                    rep.report(ErrorAve::ProfileStageFailed,
                        "BuildPipeline stage '{}' has no handler registered", stage.name);
                    aborted = true;
                    continue;
                }

                alib0::Clock clk(true);
                bool ok = false;
                try {
                    ok = stage.run(ctx, *entry, rep);
                } catch (const std::exception& e) {
                    entry->duration_ms = clk.now().first;
                    slice_ms += entry->duration_ms;
                    entry->mark_failed(std::format("exception: {}", e.what()));
                    rep.report(ErrorAve::ProfileStageFailed,
                        "BuildPipeline stage '{}' threw exception: {}", stage.name, e.what());
                    aborted = true;
                    continue;
                } catch (...) {
                    entry->duration_ms = clk.now().first;
                    slice_ms += entry->duration_ms;
                    entry->mark_failed("unknown exception");
                    rep.report(ErrorAve::ProfileStageFailed,
                        "BuildPipeline stage '{}' threw unknown exception", stage.name);
                    aborted = true;
                    continue;
                }
                entry->duration_ms = clk.now().first;
                slice_ms += entry->duration_ms;

                // 消除返回值与阶段状态的双重真相：返回 false 或阶段主动标 Failed 均视为失败
                if (!ok || entry->is_failed()) {
                    if (!entry->is_failed()) {
                        entry->mark_failed("stage returned false");
                    }
                    aborted = true;
                } else if (entry->status == RenderBuildStageStatus::NotRun) {
                    entry->mark_succeeded();
                }
            }

            report.finish(slice_ms);
            return !aborted;
        }

        std::vector<Stage> m_stages;
    };

} // namespace ave0
