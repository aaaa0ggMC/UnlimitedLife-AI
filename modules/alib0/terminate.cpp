#include <alib0/terminate.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <string>

namespace alib0 {

    namespace {
        std::atomic<PanicHandler> g_panic_handler { nullptr };
        std::atomic<FILE*> g_panic_output { stderr };
        std::atomic<TerminateAction> g_terminate_action {
#if ALIB0_TERMINATE_USE_EXCEPTION
            TerminateAction::Throw
#else
            TerminateAction::Abort
#endif
        };
    } // namespace

    PanicHandler set_panic_handler(PanicHandler handler) noexcept {
        return g_panic_handler.exchange(handler, std::memory_order_acq_rel);
    }

    PanicHandler get_panic_handler() noexcept {
        return g_panic_handler.load(std::memory_order_acquire);
    }

    FILE* set_panic_output_target(FILE* target) noexcept {
        return g_panic_output.exchange(target, std::memory_order_acq_rel);
    }

    FILE* get_panic_output_target() noexcept {
        return g_panic_output.load(std::memory_order_acquire);
    }

    TerminateAction set_terminate_action(TerminateAction action) noexcept {
        return g_terminate_action.exchange(action, std::memory_order_acq_rel);
    }

    TerminateAction get_terminate_action() noexcept {
        return g_terminate_action.load(std::memory_order_acquire);
    }

    namespace internal {

#if !ALIB0_TERMINATE_NO_STACKTRACE
        std::string simplify_stacktrace(const std::stacktrace& st, std::size_t skip) {
            std::string out;
            std::size_t index = 0;
            std::size_t shown = 0;
            for (const auto& entry : st) {
                if (index++ < skip) {
                    continue;
                }
                const auto file = entry.source_file();
                const auto line = entry.source_line();
                if (file.empty() && line == 0) {
                    continue;
                }
#if ALIB0_TERMINATE_SKIP_CPP_NATIVE
                if (file.find("c++") != std::string::npos) {
                    continue;
                }
#endif
                std::format_to(
                    std::back_inserter(out),
                    "  {}# {}:{} at {}\n",
                    shown++,
                    file,
                    line,
                    entry.description()
                );
            }
            if (out.empty()) {
                out = "  <empty>\n";
            }
            return out;
        }
#endif

        [[noreturn]] void trigger_panic(
            std::string_view message,
            std::source_location location,
            std::size_t extra_skip,
            std::string_view condition
        ) {
#if !ALIB0_TERMINATE_NO_STACKTRACE
            const std::string trace = simplify_stacktrace(
                std::stacktrace::current(),
                panic_st_skip + extra_skip
            );
#else
            const std::string trace = "  <DISABLED>\n";
#endif
            const std::string_view raw_msg = message.empty() ? std::string_view("<no message>") : message;
            std::string msg_with_cond;
            std::string_view display_msg = raw_msg;
            if (!condition.empty()) {
                msg_with_cond = std::format("{}\nCondition: {}", raw_msg, condition);
                display_msg = msg_with_cond;
            }
            std::string formatted = std::format(
                panic_fmt,
                display_msg,
                location.file_name(),
                location.function_name(),
                location.line(),
                location.column(),
                trace
            );

#if !ALIB0_TERMINATE_NO_OUTPUT
            if (FILE* out = g_panic_output.load(std::memory_order_acquire); out != nullptr) {
                std::fwrite(formatted.data(), 1, formatted.size(), out);
                std::fflush(out);
            }
#endif

            if (PanicHandler handler = g_panic_handler.load(std::memory_order_acquire); handler != nullptr) {
                const PanicInfo info {
                    .message    = raw_msg,
                    .condition  = condition,
                    .location   = location,
                    .stacktrace = trace,
                    .formatted  = formatted
                };
                handler(info);
            }

            if (g_terminate_action.load(std::memory_order_acquire) == TerminateAction::Throw) {
                throw PanicException(
                    std::move(formatted),
                    std::string(raw_msg),
                    std::string(condition),
                    trace,
                    location
                );
            }

            std::abort();
        }

    } // namespace internal

} // namespace alib0
