// =============================================================================
// app/task_scheduler/main.cpp
// 综合应用：带优先级的异步任务调度器
// =============================================================================
//
// 使用组件：
//   - folly::CPUThreadPoolExecutor  (ch02) — 执行 CPU 任务
//   - folly::Future / Promise       (ch01) — 跟踪每个任务的执行结果
//   - folly::MPMCQueue              (ch04) — 任务提交队列（有界，带背压）
//   - folly::collectAll             (ch01) — 批量等待所有任务完成
//   - folly::Try<T>                 (ch06) — 安全处理任务结果（含失败情况）
//
// 设计要点：
//   1. 任务有三个优先级：HIGH / NORMAL / LOW
//   2. 提交端通过 MPMCQueue 将任务放入调度器，非阻塞（tryWrite）
//   3. 内部工作线程从队列里取任务，通过 CPUThreadPoolExecutor 执行
//   4. 每个任务对应一个 Future<TaskResult>，调用方可等待结果
//   5. collectAll 等待一批任务完成，统计成功/失败数量
// =============================================================================

#include <folly/MPMCQueue.h>
#include <folly/Try.h>
#include <folly/executors/CPUThreadPoolExecutor.h>
#include <folly/futures/Future.h>
#include <folly/futures/Promise.h>
#include <glog/logging.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

// -----------------------------------------------------------------------------
// 任务定义
// -----------------------------------------------------------------------------
enum class Priority { HIGH = 0, NORMAL = 1, LOW = 2 };

std::string to_string(Priority p) {
    switch (p) {
        case Priority::HIGH:   return "HIGH";
        case Priority::NORMAL: return "NORMAL";
        case Priority::LOW:    return "LOW";
    }
    return "";
}

struct TaskResult {
    std::string task_id;
    int value;
    long elapsed_ms;
};

struct Task {
    std::string id;
    Priority priority;
    std::function<int()> work;
    folly::Promise<TaskResult> promise;
};

// -----------------------------------------------------------------------------
// TaskScheduler：带优先级的异步调度器
// -----------------------------------------------------------------------------
class TaskScheduler {
public:
    explicit TaskScheduler(int worker_threads = 4, int queue_capacity = 256)
        : executor_(worker_threads)
        , queue_(queue_capacity)
        , running_(true) {
        // 分发线程：从队列取任务，提交给 executor
        dispatcher_ = std::thread([this]() {
            while (running_.load(std::memory_order_acquire) ||
                   !queue_.isEmpty()) {
                Task* task = nullptr;
                if (queue_.read(task) && task) {
                    executor_.add([t = task]() mutable {
                        auto start = std::chrono::steady_clock::now();
                        try {
                            int val = t->work();
                            long ms = std::chrono::duration_cast<
                                std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - start).count();
                            t->promise.setValue(TaskResult{t->id, val, ms});
                        } catch (...) {
                            t->promise.setException(
                                folly::exception_wrapper(std::current_exception()));
                        }
                        delete t;
                    });
                } else {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }
        });
    }

    ~TaskScheduler() {
        running_.store(false, std::memory_order_release);
        if (dispatcher_.joinable()) dispatcher_.join();
        executor_.join();
    }

    // 提交任务，返回 Future<TaskResult>
    // 失败时（队列满）返回已失败的 Future
    folly::Future<TaskResult> submit(
        std::string id,
        Priority priority,
        std::function<int()> work)
    {
        auto* task = new Task{
            std::move(id), priority, std::move(work), {}
        };
        auto future = task->promise.getFuture();

        if (!queue_.write(task)) {
            // 队列已满，立即返回失败
            task->promise.setException(
                folly::make_exception_wrapper<std::runtime_error>(
                    "调度器队列已满，任务被拒绝: " + task->id));
            // promise 已被设置，future 有效
            auto rejected_future = task->promise.getFuture();
            delete task;
            return rejected_future;
        }

        return future;
    }

    size_t queue_size() const { return queue_.size(); }

private:
    folly::CPUThreadPoolExecutor executor_;
    folly::MPMCQueue<Task*>      queue_;
    std::atomic<bool>            running_;
    std::thread                  dispatcher_;
};

// -----------------------------------------------------------------------------
// 演示：提交一批任务，等待结果，统计成功/失败
// -----------------------------------------------------------------------------
int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "=========================================\n";
    std::cout << "  App: Task Scheduler                    \n";
    std::cout << "=========================================\n\n";

    TaskScheduler scheduler(4, 64);

    std::cout << "[1] 提交 12 个任务（不同优先级）...\n";

    std::vector<folly::Future<TaskResult>> futures;
    int submitted = 0;

    for (int i = 0; i < 12; ++i) {
        Priority prio = (i % 3 == 0) ? Priority::HIGH
                      : (i % 3 == 1) ? Priority::NORMAL
                                      : Priority::LOW;

        futures.push_back(scheduler.submit(
            "task_" + std::to_string(i),
            prio,
            [i, prio]() -> int {
                // 模拟不同优先级不同执行时间
                int delay = (prio == Priority::HIGH)   ? 10
                          : (prio == Priority::NORMAL) ? 20 : 30;
                std::this_thread::sleep_for(std::chrono::milliseconds(delay));
                // 模拟 task_7 失败
                if (i == 7) throw std::runtime_error("task_7 模拟失败");
                return i * i;
            }
        ));
        ++submitted;
    }

    std::cout << "  提交了 " << submitted << " 个任务\n\n";

    std::cout << "[2] 等待所有任务完成（collectAll）...\n";
    auto results = folly::collectAll(futures.begin(), futures.end()).get();

    int success = 0, failed = 0;
    long total_ms = 0;

    for (const auto& r : results) {
        if (r.hasValue()) {
            const auto& res = r.value();
            std::cout << "  ✓ " << res.task_id
                      << " → value=" << res.value
                      << " (" << res.elapsed_ms << "ms)\n";
            ++success;
            total_ms += res.elapsed_ms;
        } else {
            std::cout << "  ✗ 失败: " << r.exception().what() << "\n";
            ++failed;
        }
    }

    std::cout << "\n[3] 汇总:\n";
    std::cout << "  成功: " << success << " / " << submitted << "\n";
    std::cout << "  失败: " << failed  << "\n";
    if (success > 0) {
        std::cout << "  平均执行时间: " << total_ms / success << "ms\n";
    }

    return 0;
}
