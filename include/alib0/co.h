#pragma once

#include <alib0/error.h>

#include <atomic>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <future>
#include <generator>
#include <memory>
#include <optional>
#include <ranges>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>

namespace alib0 {

    /// 协程/纤程青春版模块错误码（以 ErrorXX 命名便于补全）
    enum class ErrorCo : std::int64_t {
        Ok = 0,
        TaskAlreadyStarted = 8001,
        TaskExpired = 8002,
        AllTasksExpired = 8003
    };

} // namespace alib0

namespace alib0::co {

    // =========================================================================
    // Concepts（统一登记于 REGISTRY.md）
    // =========================================================================

    /// 满足 `t.until() -> bool` 的可等待条件概念
    template<class T>
    concept CanUntil = requires(T& t) {
        { t.until() } -> std::convertible_to<bool>;
    };

    template<class T>
    struct Task;

    /// 满足任务步进接口（可构造为 Task 或提供 next()/should_next()）
    template<class T>
    concept IsTask =
        requires(T&& t) { Task(std::forward<T>(t)); } ||
        requires(std::remove_cvref_t<T>& t) {
            { t.next() };
            { t.should_next() } -> std::convertible_to<bool>;
        };

    // =========================================================================
    // Core Types
    // =========================================================================

    /// 基于 C++23/26 `std::generator<T>` 的轻量级协同任务包装（纤程青春版）
    template<class T>
    struct Task {
        using gen_t = std::generator<T>;
        using iterator = decltype(std::declval<gen_t&>().begin());

        gen_t handle;
        std::optional<iterator> current;
        bool inited { false };

        void reset() noexcept {
            current.reset();
            inited = false;
        }

        Task(const Task&) = delete;
        Task& operator=(const Task&) = delete;

        /// 移动构造：安全转移生成器与当前迭代状态（std::generator::iterator 内部仅持 coroutine_handle，移动后仍有效）
        Task(Task&& other) noexcept
            : handle(std::move(other.handle))
            , current(std::move(other.current))
            , inited(other.inited) {
            other.inited = false;
            other.current.reset();
        }

        Task& operator=(Task&& other) noexcept {
            if (this == &other) return *this;
            current.reset();
            handle = std::move(other.handle);
            current = std::move(other.current);
            inited = other.inited;
            other.inited = false;
            other.current.reset();
            return *this;
        }

        explicit Task(gen_t&& g) noexcept
            : handle(std::move(g)) {}

        /// 左值可调用对象构造（安全捕获）
        template<class Fn, class... Args>
            requires (
                !std::same_as<std::remove_cvref_t<Fn>, Task> &&
                !std::same_as<std::remove_cvref_t<Fn>, gen_t> &&
                std::is_lvalue_reference_v<Fn>
            )
        explicit Task(Fn&& fn, Args&&... args)
            : handle(std::forward<Fn>(fn)(std::forward<Args>(args)...)) {}

        /// 无捕获右值 lambda / 函数指针构造（可退化为函数指针，绝不悬空）
        template<class Fn, class... Args>
            requires (
                !std::same_as<std::remove_cvref_t<Fn>, Task> &&
                !std::same_as<std::remove_cvref_t<Fn>, gen_t> &&
                !std::is_lvalue_reference_v<Fn> &&
                requires(Fn f) { +f; }
            )
        explicit Task(Fn&& fn, Args&&... args)
            : handle((+fn)(std::forward<Args>(args)...)) {}

        /// 禁止传入带捕获的右值 lambda，防止协程帧挂起后引用悬空
        template<class Fn, class... Args>
            requires (
                !std::same_as<std::remove_cvref_t<Fn>, Task> &&
                !std::same_as<std::remove_cvref_t<Fn>, gen_t> &&
                !std::is_lvalue_reference_v<Fn> &&
                !requires(Fn f) { +f; }
            )
        Task(Fn&&, Args&&...) = delete;

        [[nodiscard]] bool should_next() const noexcept {
            if (!inited) return true;
            return current.has_value() && (*current != handle.end());
        }

        /// 推进协程到下一个 yield 点；若已结束则经由 Reporter 上报 ErrorCo::TaskExpired 并返回 false
        bool next(Reporter rep = Reporter::silent()) {
            if (!inited) {
                inited = true;
                current.emplace(handle.begin());
                return *current != handle.end();
            }
            if (!should_next()) [[unlikely]] {
                rep.report(ErrorCo::TaskExpired, "co::Task::next called on an expired generator");
                return false;
            }
            ++(*current);
            return *current != handle.end();
        }

        /// 读取当前 yield 值（仅在 inited && should_next() 时有效）
        [[nodiscard]] decltype(auto) value() {
            return **current;
        }
    };

    template<class Fn, class... Args>
    Task(Fn&&, Args&&...) -> Task<std::ranges::range_value_t<std::remove_cvref_t<decltype(std::declval<Fn>()(std::declval<Args>()...))>>>;

    template<class T>
    Task(std::generator<T>&&) -> Task<T>;

    /// 兜底任务包装器（用于 combine_tasks 主任务全部耗尽时的回退调度）
    template<class U>
    struct OnErr {
        U task;

        template<class T>
        explicit OnErr(T&& v)
            : task(Task(std::forward<T>(v))) {}
    };

    template<class T>
    OnErr(T&& v) -> OnErr<decltype(Task(std::forward<T>(v)))>;

    // =========================================================================
    // Waitable Primitives (CanUntil)
    // =========================================================================

    /// 线程安全原子信号量
    struct Signal {
    private:
        std::atomic<bool> m_state { false };

    public:
        Signal() noexcept = default;
        Signal(const Signal&) = delete;
        Signal& operator=(const Signal&) = delete;

        void fire() noexcept {
            m_state.store(true, std::memory_order_release);
            m_state.notify_all();
        }

        void reset() noexcept {
            m_state.store(false, std::memory_order_release);
        }

        [[nodiscard]] bool ready() const noexcept {
            return m_state.load(std::memory_order_acquire);
        }

        [[nodiscard]] explicit operator bool() const noexcept {
            return ready();
        }

        [[nodiscard]] bool until() const noexcept {
            return ready();
        }

        void wait() const noexcept {
            while (!m_state.load(std::memory_order_acquire)) {
                m_state.wait(false, std::memory_order_acquire);
            }
        }
    };

    /// 计数同步原语（配合 RAII Guard 避免遗漏 done）
    class WaitGroup {
        std::atomic<int> m_count { 0 };

        void add(int n) noexcept {
            m_count.fetch_add(n, std::memory_order_relaxed);
        }

        void done() noexcept {
            if (m_count.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                m_count.notify_all();
            }
        }

    public:
        struct Guard {
        private:
            WaitGroup* m_wg { nullptr };

        public:
            explicit Guard(WaitGroup& wg) noexcept : m_wg(&wg) { m_wg->add(1); }
            ~Guard() {
                if (m_wg != nullptr) m_wg->done();
            }

            Guard(Guard&& other) noexcept : m_wg(other.m_wg) { other.m_wg = nullptr; }
            Guard& operator=(Guard&&) = delete;
            Guard(const Guard&) = delete;
            Guard& operator=(const Guard&) = delete;
        };

        WaitGroup() noexcept = default;

        [[nodiscard]] Guard make_guard() noexcept { return Guard(*this); }

        [[nodiscard]] bool ready() const noexcept {
            return m_count.load(std::memory_order_acquire) <= 0;
        }

        [[nodiscard]] bool until() const noexcept {
            return ready();
        }

        bool reset() noexcept {
            if (!ready()) return false;
            m_count.store(0, std::memory_order_release);
            return true;
        }
    };

    /// 后台循环工作线程（支持 cancel() 协作停止与 CanUntil 轮询）
    struct RepetitiveWork {
        std::shared_ptr<std::atomic<bool>> done;
        std::jthread th;

        template<class Fn>
        explicit RepetitiveWork(Fn&& f)
            : done(std::make_shared<std::atomic<bool>>(false)) {
            th = std::jthread([fn = std::forward<Fn>(f), d = done](std::stop_token st) mutable {
                while (!st.stop_requested()) {
                    fn();
                }
                d->store(true, std::memory_order_release);
                d->notify_all();
            });
        }

        [[nodiscard]] bool until() const noexcept {
            return done->load(std::memory_order_acquire);
        }

        void cancel() noexcept {
            th.request_stop();
        }

        void wait() const noexcept {
            while (!done->load(std::memory_order_acquire)) {
                done->wait(false, std::memory_order_acquire);
            }
        }
    };

    /// 一次性后台异步任务（基于 std::async，满足 CanUntil）
    struct ThreadingWork {
        std::future<void> fut;

        template<class Fn>
        explicit ThreadingWork(Fn&& f)
            : fut(std::async(std::launch::async, std::forward<Fn>(f))) {}

        [[nodiscard]] bool until() const {
            if (!fut.valid()) return true;
            return fut.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        }

        void wait() {
            if (fut.valid()) fut.wait();
        }
    };

    /// 竞速条件：任意一个 CanUntil 就绪即返回 true，winner 记录最先胜出者下标
    template<class... Vs>
    struct Race {
        std::tuple<Vs...> values;
        std::size_t winner { 0 };

        explicit Race(Vs&&... races)
            : values(std::forward<Vs>(races)...) {}

        [[nodiscard]] bool until() {
            std::size_t idx = 0;
            return std::apply([&](auto&... v) {
                return ((v.until() ? (winner = idx, true) : (++idx, false)) || ...);
            }, values);
        }
    };

    template<class... Ts>
    Race(Ts&&...) -> Race<Ts...>;

    /// 全量等待条件：所有 CanUntil 全部就绪才返回 true
    template<class... Vs>
    struct All {
        std::tuple<Vs...> values;

        explicit All(Vs&&... items)
            : values(std::forward<Vs>(items)...) {}

        [[nodiscard]] bool until() {
            return std::apply([](auto&... v) {
                return (static_cast<bool>(v.until()) && ...);
            }, values);
        }
    };

    template<class... Ts>
    All(Ts&&...) -> All<Ts...>;

    // =========================================================================
    // Algorithms
    // =========================================================================

    /// 持续推进协同任务 t 直到条件 ut 就绪；若任务提前耗尽则上报 ErrorCo::TaskExpired 并返回 false
    template<class T, CanUntil Until>
    inline bool wait_until(Task<T>& t, Until& ut, Reporter rep = Reporter::silent()) {
        while (!ut.until()) {
            if (!t.should_next()) [[unlikely]] {
                rep.report(ErrorCo::TaskExpired, "co::wait_until: task expired before condition became ready");
                return false;
            }
            t.next(rep);
        }
        return true;
    }

    /// 推进协同任务直到任意一个 CanUntil 就绪，返回胜出者下标；若任务提前耗尽返回 nullopt
    template<class T, CanUntil... Ts>
    inline std::optional<std::size_t> any(Task<T>& task, Reporter rep, Ts&&... ts) {
        Race race(std::forward<Ts>(ts)...);
        while (!race.until()) {
            if (!task.should_next()) [[unlikely]] {
                rep.report(ErrorCo::TaskExpired, "co::any: task expired before any condition became ready");
                return std::nullopt;
            }
            task.next(rep);
        }
        return race.winner;
    }

    template<class T, CanUntil... Ts>
    inline std::optional<std::size_t> any(Task<T>& task, Ts&&... ts) {
        return any(task, Reporter::silent(), std::forward<Ts>(ts)...);
    }

    /// 将多个协同任务合成为单一轮询 Task（全部子任务结束时自然 co_return，不崩溃）
    template<IsTask... Ts>
    [[nodiscard]] inline auto combine_tasks(Ts&&... itasks) {
        auto to_task = []<class U>(U&& u) {
            if constexpr (requires { u.next(); u.should_next(); }) {
                return std::forward<U>(u);
            } else {
                return Task(std::forward<U>(u));
            }
        };

        auto combined_gen = [](auto tup) -> std::generator<int> {
            while (true) {
                bool any_alive = false;
                std::apply([&any_alive](auto&... sub_tasks) {
                    auto step = [&any_alive](auto& st) {
                        if (st.should_next()) {
                            st.next();
                            if (st.should_next()) {
                                any_alive = true;
                            }
                        }
                    };
                    (step(sub_tasks), ...);
                }, tup);

                if (!any_alive) {
                    co_return;
                }
                co_yield 0;
            }
        }(std::make_tuple(to_task(std::forward<Ts>(itasks))...));

        return Task(std::move(combined_gen));
    }

    /// 带 OnErr 兜底任务的协同合成：所有主任务耗尽后自动切换推进兜底任务
    template<IsTask L, IsTask... Ts>
    [[nodiscard]] inline auto combine_tasks(OnErr<L> fallback, Ts&&... itasks) {
        auto to_task = []<class U>(U&& u) {
            if constexpr (requires { u.next(); u.should_next(); }) {
                return std::forward<U>(u);
            } else {
                return Task(std::forward<U>(u));
            }
        };

        auto combined_gen = [](auto fb, auto tup) -> std::generator<int> {
            while (true) {
                bool any_primary = false;
                std::apply([&any_primary](auto&... sub_tasks) {
                    auto step = [&any_primary](auto& st) {
                        if (st.should_next()) {
                            st.next();
                            any_primary = true;
                        }
                    };
                    (step(sub_tasks), ...);
                }, tup);

                if (!any_primary) {
                    if (!fb.should_next()) {
                        co_return;
                    }
                    fb.next();
                }
                co_yield 0;
            }
        }(std::move(fallback.task), std::make_tuple(to_task(std::forward<Ts>(itasks))...));

        return Task(std::move(combined_gen));
    }

} // namespace alib0::co
