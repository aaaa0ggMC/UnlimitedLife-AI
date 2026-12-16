#pragma once

#include <ave0/error.h>
#include <string>

namespace text_playground {

    struct PerfTestConfig {
        ave0::u32 width { 1280 };
        ave0::u32 height { 720 };
        ave0::u32 warmup_frames { 10 };
        ave0::u32 measured_frames { 120 };
        bool enable_validation { false };
        std::string output_json_path {};
    };

    /// 无 ImGui、纯 GPU 离屏自动化性能基准测试：遍历所有后端 × 所有场景 Case，输出结构化 JSON 与汇总表
    [[nodiscard]] auto run_perf_test(const PerfTestConfig& cfg) -> int;

} // namespace text_playground
