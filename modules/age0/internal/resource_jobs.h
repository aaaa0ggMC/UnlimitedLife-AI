#pragma once

#include <array>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <thread>

namespace age0::internal {

    // 所有 Context 共用少量工作线程。任务持有 ContextState，避免在工作线程上析构自己的线程池。
    class ResourceJobs {
        std::mutex mutex;
        std::condition_variable_any ready;
        std::deque<std::move_only_function<void()>> pending;
        std::array<std::jthread, 2> workers;

        ResourceJobs() {
            for (auto& worker : workers) {
                worker = std::jthread([this](std::stop_token stop) {
                    for (;;) {
                        std::move_only_function<void()> job;
                        {
                            std::unique_lock lock(mutex);
                            ready.wait(lock, stop, [this] { return !pending.empty(); });
                            if (pending.empty()) return;
                            job = std::move(pending.front());
                            pending.pop_front();
                        }
                        job();
                    }
                });
            }
        }

    public:
        static ResourceJobs& instance() {
            static ResourceJobs jobs;
            return jobs;
        }

        template<class Fn>
        auto submit(Fn fn) {
            using Result = std::invoke_result_t<Fn>;
            std::packaged_task<Result()> task(std::move(fn));
            auto future = task.get_future();
            {
                std::lock_guard lock(mutex);
                if (pending.size() >= 64) {
                    std::promise<Result> rejected;
                    rejected.set_value(Result{});
                    return rejected.get_future();
                }
                pending.emplace_back(std::move(task));
            }
            ready.notify_one();
            return future;
        }
    };

}
