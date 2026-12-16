#include "perf_test.h"
#include "renderer_backend.h"
#include "text_scene.h"

#include <alib0/data.h>
#include <alib0/extra/table.h>
#include <alib0/io.h>
#include <alib0/log.h>
#include <ave0/ave0.h>

#include <cstdio>
#include <format>
#include <vector>

using enum alib0::LogLevel;

namespace text_playground {

    auto run_perf_test(const PerfTestConfig& cfg) -> int {
        alib0::LogSystem log_sys;
        log_sys.add_mod<alib0::ConsoleTarget>("console");
        alib0::Logger lg(log_sys, "TextPerfTest");

        ave0::Context ctx;
        ave0::RenderProfile profile;
        auto spec = ave0::ProfileSpec::offscreen(
            cfg.width, cfg.height, ave0::Format::R8G8B8A8Unorm, &ctx, cfg.enable_validation
        );
        spec.target.enable_depth = false;

        alib0::Error err;
        if (!profile.build(spec, alib0::Reporter(err))) {
            lg(Error) << "Offscreen RenderProfile::build failed: "
                      << alib0::format_error_summary(err) << alib0::endlog;
            return 1;
        }
        ave0::Renderer renderer(profile);

        auto backends = create_all_backends();
        for (auto& backend : backends) {
            alib0::Error b_err;
            if (!backend->setup(profile, false, alib0::Reporter(b_err))) {
                lg(Error) << "Backend '" << backend->id() << "' setup failed: "
                          << alib0::format_error_summary(b_err) << alib0::endlog;
                return 1;
            }
        }

        const auto cases = TextScene::all_cases();
        TextScene scene;
        std::vector<TextDrawItem> draw_items;

        alib0::Data root;
        root["tool"] = "text-rendering perf-test";
        root["device"] = profile.physical_device().info().device_name();
        root["dynamic_rendering"] = profile.device().using_dynamic_rendering();
        root["viewport_width"] = static_cast<ave0::i64>(cfg.width);
        root["viewport_height"] = static_cast<ave0::i64>(cfg.height);
        root["warmup_frames"] = static_cast<ave0::i64>(cfg.warmup_frames);
        root["measured_frames"] = static_cast<ave0::i64>(cfg.measured_frames);

        alib0::Table tbl(alib0::TableConfig::unicode_rounded());
        tbl[0][0] << "Backend";
        tbl[0][1] << "Case";
        tbl[0][2] << "Avg FPS";
        tbl[0][3] << "Avg ms";
        tbl[0][4] << "P95 ms";
        tbl[0][5] << "P99 ms";
        tbl[0][6] << "Layout ms";
        tbl[0][7] << "Hit %";
        tbl[0][8] << "Repacks";
        tbl[0][9] << "Quads";

        std::size_t row = 1;
        auto& results_arr = root["results"];
        results_arr.set_array();

        constexpr double kFixedDt = 1.0 / 60.0;

        for (auto& backend : backends) {
            for (const auto& c : cases) {
                backend->reset_for_benchmark();
                scene.load_case(c.id, 32.0f);

                double sim_time = 0.0;
                const auto run_one_frame = [&](bool record_fps, ave0::FPSDetective& det) {
                    scene.update(kFixedDt, sim_time);
                    scene.collect_draw_items(draw_items, 1.0f);
                    sim_time += kFixedDt;

                    TextRenderContext rctx {};
                    rctx.viewport_width = cfg.width;
                    rctx.viewport_height = cfg.height;
                    rctx.time_sec = sim_time;
                    rctx.dt_sec = kFixedDt;
                    rctx.items = draw_items;
                    rctx.zoom = 1.0f;
                    rctx.headless_bench = true;

                    (void)backend->pre_render(rctx);
                    (void)renderer.render_offscreen(0.09f, 0.10f, 0.13f, 1.0f, [&](ave0::OffscreenRecorder& rec) {
                        rctx.cmd = rec.cmd();
                        backend->render(rctx);
                    });
                    if (record_fps) {
                        det.next_frame();
                    }
                };

                ave0::FPSDetective dummy_det;
                for (ave0::u32 i = 0; i < cfg.warmup_frames; ++i) {
                    run_one_frame(false, dummy_det);
                }

                ave0::FPSDetective det;
                det.start();
                for (ave0::u32 i = 0; i < cfg.measured_frames; ++i) {
                    run_one_frame(true, det);
                }
                const auto fps = det.calc();
                const auto bm = backend->collect_metrics();

                alib0::Data entry;
                entry["backend_id"] = backend->id();
                entry["backend_name"] = backend->name();
                entry["case_key"] = c.key;
                entry["case_title"] = c.title;
                entry["avg_fps"] = fps.avg_fps;
                entry["avg_frame_ms"] = fps.avg_frame_time_ms;
                entry["p50_ms"] = fps.p50;
                entry["p95_ms"] = fps.p95;
                entry["p99_ms"] = fps.p99;
                entry["max_ms"] = fps.max_frame_time_ms;
                entry["avg_layout_ms"] = bm.avg_layout_ms;
                entry["cached_glyphs"] = static_cast<ave0::i64>(bm.cached_glyphs);
                entry["cache_hits"] = static_cast<ave0::i64>(bm.cache_hits);
                entry["cache_misses"] = static_cast<ave0::i64>(bm.cache_misses);
                entry["hit_rate_pct"] = bm.hit_rate_pct();
                entry["repacks"] = static_cast<ave0::i64>(bm.repacks);
                entry["total_repack_ms"] = bm.total_repack_ms;
                entry["evicted_glyphs"] = static_cast<ave0::i64>(bm.evicted_glyphs);
                entry["last_quads"] = static_cast<ave0::i64>(bm.last_quads);
                entry["vram_bytes"] = static_cast<ave0::i64>(bm.vram_bytes);
                results_arr.array().push_back(std::move(entry));

                tbl[row][0] << backend->id();
                tbl[row][1] << c.key;
                tbl[row][2] << std::format("{:.1f}", fps.avg_fps);
                tbl[row][3] << std::format("{:.3f}", fps.avg_frame_time_ms);
                tbl[row][4] << std::format("{:.3f}", fps.p95);
                tbl[row][5] << std::format("{:.3f}", fps.p99);
                tbl[row][6] << std::format("{:.3f}", bm.avg_layout_ms);
                tbl[row][7] << std::format("{:.2f}%", bm.hit_rate_pct());
                tbl[row][8] << bm.repacks;
                tbl[row][9] << bm.last_quads;
                ++row;
            }
        }

        // 先打印人眼友好的汇总表到 stderr，再输出干净的 JSON 到 stdout（方便管道重定向或 jq 解析）
        std::fprintf(stderr, "%s\n", tbl.str().c_str());

        if (!cfg.output_json_path.empty()) {
            alib0::Error io_err;
            auto io = alib0::load_entry(cfg.output_json_path, alib0::Reporter(io_err)).open(alib0::OpenMode::Write);
            if (!io.is_open() || !alib0::data::JSON{}.dump(io, root, alib0::Reporter(io_err))) {
                lg(Error) << "Failed to write JSON report to '" << cfg.output_json_path << "'" << alib0::endlog;
                return 1;
            }
            std::fprintf(stderr, "[text-rendering] JSON report written to %s\n", cfg.output_json_path.c_str());
        } else {
            std::pmr::string json_out;
            alib0::Error dump_err;
            if (!alib0::data::JSON{}.dump(json_out, root, alib0::Reporter(dump_err))) {
                lg(Error) << "JSON dump failed: " << alib0::format_error_summary(dump_err) << alib0::endlog;
                return 1;
            }
            std::printf("%s\n", json_out.c_str());
        }

        for (auto& backend : backends) {
            backend->shutdown();
        }
        return 0;
    }

} // namespace text_playground
