#pragma once

#include <alib0/log/system.h>
#include <alib0/log/targets.h>

#include <type_traits>
#include <utility>

namespace alib0 {

    /// 获取进程级全局内置 LogSystem 单例（默认挂载 ConsoleTarget，对齐 alib5::__get_internal_logger）
    LogSystem& internal_log_system();

    /// 全局内置日志系统引用（对齐 alib5::alogger）
    inline LogSystem& alogger = internal_log_system();

    /// 无附加头信息的全局流式 Logger（供 aout 使用）
    inline Logger& internal_aout_logger() {
        static Logger s_logger(internal_log_system(), [] {
            LoggerConfig cfg {};
            cfg.msg.disable_extra_information = true;
            return cfg;
        }());
        return s_logger;
    }

    /// 线程局部 aout 流式上下文（自动复用/重建）
    inline StreamedContext<Logger>&& internal_aout_ctx(bool auto_create = true) {
        thread_local StreamedContext<Logger> ctx = internal_aout_logger()();
        if (auto_create && ctx.context_used) {
            ctx.~StreamedContext();
            new (&ctx) StreamedContext<Logger>(internal_aout_logger()());
        }
        return std::move(ctx);
    }

    /// 全局流式输出代理：`alib0::aout << "hello" << alib0::endlog;`（对齐 alib5::aout）
    struct AoutProxy {
        template<class T>
        decltype(auto) operator<<(T&& val) {
            using RetT = decltype(internal_aout_ctx() << std::forward<T>(val));
            if constexpr (std::is_same_v<RetT, StreamedContext<Logger>&&>) {
                return std::move(internal_aout_ctx() << std::forward<T>(val));
            } else {
                return internal_aout_ctx() << std::forward<T>(val);
            }
        }

        void flush() {
            auto&& ctx = internal_aout_ctx();
            std::move(ctx) << fls;
        }

        ~AoutProxy() {
            auto&& ctx = internal_aout_ctx(false);
            if (!ctx.context_used && ctx.context_valid) {
                std::move(ctx) << endlog;
            }
        }
    };

    /// 全局流式输出对象
    inline AoutProxy aout {};

} // namespace alib0
