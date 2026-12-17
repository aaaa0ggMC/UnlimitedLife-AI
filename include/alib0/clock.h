#pragma once

#include <chrono>
#include <concepts>
#include <format>
#include <generator>
#include <iterator>
#include <thread>
#include <utility>

namespace alib0 {

    /// 默认单调时钟源
    using clock_source = std::chrono::steady_clock;

    /// 支持暂停/恢复/分段计时的单调高精度时钟（对外时间单位统一为毫秒 double）
    struct Clock {
        enum class Status : std::uint8_t {
            Running,
            Paused,
            Stopped
        };

    private:
        Status m_status { Status::Stopped };
        std::chrono::nanoseconds m_start { 0 };
        std::chrono::nanoseconds m_pre { 0 };
        std::chrono::nanoseconds m_total_gained { 0 };

    public:
        explicit inline Clock(bool start_clock = true) noexcept {
            if (start_clock) start();
        }

        inline void start() noexcept {
            if (m_status == Status::Running) return;
            const auto now_ns = clock_source::now().time_since_epoch();
            if (m_status == Status::Stopped) {
                m_total_gained = std::chrono::nanoseconds(0);
            }
            m_start = now_ns;
            m_pre = now_ns;
            m_status = Status::Running;
        }

        inline void pause() noexcept {
            if (m_status == Status::Running) {
                m_total_gained += (clock_source::now().time_since_epoch() - m_start);
                m_status = Status::Paused;
            }
        }

        inline void stop() noexcept {
            m_status = Status::Stopped;
            m_total_gained = std::chrono::nanoseconds(0);
            m_start = std::chrono::nanoseconds(0);
            m_pre = std::chrono::nanoseconds(0);
        }

        inline void resume() noexcept {
            start();
        }

        inline void reset() noexcept {
            stop();
            start();
        }

        /// 返回 {累计有效运行时长(ms), 距上次 clear_offset 的偏移时长(ms)}
        [[nodiscard]] inline std::pair<double, double> now() const noexcept {
            if (m_status == Status::Stopped) {
                return { 0.0, 0.0 };
            }
            const auto now_ns = clock_source::now().time_since_epoch();
            std::chrono::nanoseconds all = m_total_gained;
            std::chrono::nanoseconds offset { 0 };
            if (m_status == Status::Running) {
                all += (now_ns - m_start);
                offset = now_ns - m_pre;
            }
            return {
                static_cast<double>(all.count()) / 1'000'000.0,
                static_cast<double>(offset.count()) / 1'000'000.0
            };
        }

        inline void clear_offset() noexcept {
            if (m_status == Status::Running) {
                m_pre = clock_source::now().time_since_epoch();
            }
        }

        [[nodiscard]] inline double get_all() const noexcept {
            return now().first;
        }

        [[nodiscard]] inline double get_offset() const noexcept {
            return now().second;
        }

        [[nodiscard]] inline Status status() const noexcept {
            return m_status;
        }

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            const auto [all_ms, off_ms] = now();
            std::format_to(std::back_inserter(ctx.cache_str), "Clock(all={:.3f}ms, offset={:.3f}ms)", all_ms, off_ms);
            return std::move(ctx);
        }
    };

    /// 固定间隔触发器（支持自动相位推进与 co::CanUntil 协议）
    struct Trigger {
        Clock* m_clock { nullptr };
        double m_recorded_time { 0.0 };
        double duration { 0.0 };

        inline Trigger(Clock& clock, double ms) noexcept
            : m_clock(&clock)
            , m_recorded_time(clock.get_all())
            , duration(ms) {}

        [[nodiscard]] inline bool test(bool reset_if_succeeds = true) noexcept {
            if (duration < 0.0) return true;
            if (m_clock == nullptr) return false;

            const double now_time = m_clock->get_all();
            if (now_time - m_recorded_time >= duration) {
                if (reset_if_succeeds) {
                    m_recorded_time += duration;
                }
                return true;
            }
            return false;
        }

        inline void reset() noexcept {
            if (m_clock != nullptr) {
                m_recorded_time = m_clock->get_all();
            }
        }

        [[nodiscard]] inline bool until() noexcept {
            return test(true);
        }

        inline void set_clock(Clock& clock) noexcept {
            m_clock = &clock;
        }
    };

    /// 帧率/速率限制器（支持补偿睡眠、空闲回调以及在空闲时间片推进 co::Task 协同任务）
    struct RateLimiter {
        Clock clk;
        Trigger trig;
        double desire_fps { 0.0 };

        explicit inline RateLimiter(double fps) noexcept
            : clk(true)
            , trig(clk, fps > 0.0 ? 1000.0 / fps : -1.0)
            , desire_fps(fps) {}

        inline RateLimiter(const RateLimiter& other) noexcept
            : clk(other.clk), trig(other.trig), desire_fps(other.desire_fps) {
            trig.set_clock(clk);
        }

        inline RateLimiter(RateLimiter&& other) noexcept
            : clk(other.clk), trig(other.trig), desire_fps(other.desire_fps) {
            trig.set_clock(clk);
        }

        inline RateLimiter& operator=(const RateLimiter& other) noexcept {
            if (this == &other) return *this;
            clk = other.clk;
            trig = other.trig;
            desire_fps = other.desire_fps;
            trig.set_clock(clk);
            return *this;
        }

        inline RateLimiter& operator=(RateLimiter&& other) noexcept {
            if (this == &other) return *this;
            clk = other.clk;
            trig = other.trig;
            desire_fps = other.desire_fps;
            trig.set_clock(clk);
            return *this;
        }

        inline void wait() {
            if (desire_fps <= 0.0) return;
            while (!trig.test()) {
                const double remaining = trig.duration - (clk.get_all() - trig.m_recorded_time);
                if (remaining > 1.0) {
                    std::this_thread::sleep_for(
                        std::chrono::microseconds(static_cast<long long>(remaining * 500.0))
                    );
                } else {
                    std::this_thread::yield();
                }
            }
        }

        [[nodiscard]] inline bool until() noexcept {
            return trig.test();
        }

        template<class Fn>
            requires (!requires(Fn& t) {
                { t.should_next() } -> std::convertible_to<bool>;
                t.next();
            })
        inline void wait(Fn&& fn) {
            if (desire_fps <= 0.0) return;
            while (!trig.test()) {
                if constexpr (requires { fn(0.1); }) {
                    const double remaining = trig.duration - (clk.get_all() - trig.m_recorded_time);
                    fn(remaining);
                } else {
                    fn();
                }
            }
        }

        template<class TaskT>
            requires requires(TaskT& t) {
                { t.should_next() } -> std::convertible_to<bool>;
                t.next();
            }
        inline void wait(TaskT& task) {
            if (desire_fps <= 0.0) return;
            while (!trig.test()) {
                if (!task.should_next()) [[unlikely]] {
                    wait();
                    return;
                }
                task.next();
            }
        }

        inline void reset(double fps) noexcept {
            desire_fps = fps;
            trig.duration = fps > 0.0 ? 1000.0 / fps : -1.0;
            clk.reset();
            trig.reset();
        }
    };

    /// 一次性/可复用的倒计时定时器（支持 co::CanUntil 与空闲期间推进 co::Task）
    struct Timer {
    private:
        clock_source::time_point time_point {};
        std::chrono::nanoseconds time { 0 };
        bool waiting { false };

    public:
        explicit inline Timer(std::chrono::nanoseconds nanos = std::chrono::nanoseconds(0)) noexcept
            : time(nanos) {}

        explicit inline Timer(double milliseconds) noexcept
            : time(std::chrono::nanoseconds(
                milliseconds > 0.0 ? static_cast<long long>(milliseconds * 1'000'000.0) : 0LL
            )) {}

        inline void set(std::chrono::nanoseconds nanos) noexcept {
            time = nanos;
            waiting = false;
        }

        inline void set(double milli) noexcept {
            time = std::chrono::nanoseconds(
                milli > 0.0 ? static_cast<long long>(milli * 1'000'000.0) : 0LL
            );
            waiting = false;
        }

        [[nodiscard]] inline std::chrono::nanoseconds get() const noexcept {
            return time;
        }

        [[nodiscard]] inline bool trigger(bool reset_if_triggered = true) noexcept {
            if (!waiting) {
                waiting = true;
                time_point = clock_source::now();
            }
            const auto diff = clock_source::now() - time_point;
            if (diff >= time) {
                if (reset_if_triggered) waiting = false;
                return true;
            }
            return false;
        }

        [[nodiscard]] inline bool until() noexcept {
            return trigger(true);
        }

        inline void wait() {
            if (waiting) {
                std::this_thread::sleep_until(time_point + time);
            } else {
                std::this_thread::sleep_for(time);
            }
            waiting = false;
        }

        template<class Fn>
            requires (!requires(Fn& t) {
                { t.should_next() } -> std::convertible_to<bool>;
                t.next();
            })
        inline void wait(Fn&& fn) {
            while (!trigger()) {
                fn();
            }
        }

        template<class TaskT>
            requires requires(TaskT& t) {
                { t.should_next() } -> std::convertible_to<bool>;
                t.next();
            }
        inline void wait(TaskT& task) {
            while (!trigger()) {
                if (!task.should_next()) [[unlikely]] {
                    wait();
                    return;
                }
                task.next();
            }
        }
    };

    /// 协同小睡生成器：每次步进睡眠指定纳秒
    [[nodiscard]] inline std::generator<int> nap(std::chrono::nanoseconds nap_time) {
        while (true) {
            std::this_thread::sleep_for(nap_time);
            co_yield 0;
        }
    }

    /// 协同小睡生成器：每次步进睡眠指定毫秒
    [[nodiscard]] inline std::generator<int> nap(double millisecs) {
        const auto t = std::chrono::nanoseconds(
            millisecs > 0.0 ? static_cast<long long>(millisecs * 1'000'000.0) : 0LL
        );
        while (true) {
            std::this_thread::sleep_for(t);
            co_yield 0;
        }
    }

    /// 协同让出生成器：每次步进 yield 当前线程
    [[nodiscard]] inline std::generator<int> nap0() {
        while (true) {
            std::this_thread::yield();
            co_yield 0;
        }
    }

} // namespace alib0

template<>
struct std::formatter<alib0::Clock, char> {
    template<class ParseContext>
    constexpr auto parse(ParseContext& ctx) {
        return ctx.begin();
    }

    template<class FmtContext>
    auto format(const alib0::Clock& clk, FmtContext& ctx) const {
        const auto [all_ms, off_ms] = clk.now();
        return std::format_to(ctx.out(), "Clock(all={:.3f}ms, offset={:.3f}ms)", all_ms, off_ms);
    }
};
