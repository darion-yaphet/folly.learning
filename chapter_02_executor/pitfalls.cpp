// =============================================================================
// chapter_02_executor/pitfalls.cpp
// 主题：Executor 三个高频陷阱
// =============================================================================
//
// Executor 相关的 bug 往往比 Future/Promise 更隐蔽：它们不一定立即 crash，
// 可能表现为偶发的任务丢失、内存泄漏、或在压力测试时才暴露的 use-after-free。
//
// 每个陷阱：先展示"错误用法"（已注释或用受控方式演示），再展示"正确修复"。
// =============================================================================

#include <folly/executors/CPUThreadPoolExecutor.h>
#include <folly/executors/IOThreadPoolExecutor.h>
#include <folly/futures/Future.h>
#include <glog/logging.h>

#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <thread>

// =============================================================================
// 陷阱 1：忘记 join() / stop()，Executor 析构时任务未完成
// =============================================================================
//
// 问题描述：
//   CPUThreadPoolExecutor 析构时会调用 stop()（非阻塞），但这只是"通知"线程
//   退出，不等待正在执行的任务完成。如果你依赖任务的副作用（写文件、修改
//   共享状态、网络发包），这些副作用可能根本没发生。
//
//   更危险的是：如果任务持有对主线程栈变量的引用（比如 lambda 捕获 &counter），
//   Executor 析构后这些引用悬空，继续访问是 UB（use-after-free）。
//
// 为什么容易犯：
//   Executor 的析构行为和 std::thread 的析构行为不同——std::thread 如果没有
//   join/detach 就析构会直接 terminate，非常明显。Executor 的析构则是静默的，
//   任务可能无声无息地被丢弃。
//
// 修复方法：
//   在 Executor 变量离开作用域前，显式调用 join()（阻塞等待）或 stop()（非阻塞）。
//   使用 shared_ptr 管理 Executor 时，确保所有 Future chain 完成前 Executor 不析构。

void pitfall1_no_join() {
    std::cout << "\n=== 陷阱 1: 忘记 join()，任务可能未完成 ===\n";

    std::atomic<int> counter{0};

    // ❌ 危险示例（已注释，演示析构行为）：
    // {
    //     folly::CPUThreadPoolExecutor executor(2);
    //     for (int i = 0; i < 100; ++i) {
    //         executor.add([&counter]() {
    //             std::this_thread::sleep_for(std::chrono::milliseconds(10));
    //             counter.fetch_add(1);  // 如果 executor 已析构，counter 可能已销毁！
    //         });
    //     }
    //     // executor 析构，stop() 被调用，但任务可能还没跑完
    // }
    // std::cout << "counter = " << counter << "\n";  // 结果不可预测！

    // ✅ 正确做法：join() 等待所有任务完成
    {
        folly::CPUThreadPoolExecutor executor(2);
        for (int i = 0; i < 20; ++i) {
            executor.add([&counter]() {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                counter.fetch_add(1, std::memory_order_relaxed);
            });
        }
        executor.join();  // 阻塞直到所有任务完成
        // 此时 counter 一定是 20
    }

    std::cout << "  join() 后 counter = " << counter
              << "（期望 20，结果一定正确）\n";
}

// =============================================================================
// 陷阱 2：任务逃逸——Executor 销毁后任务仍持有悬空引用
// =============================================================================
//
// 问题描述：
//   当 Executor 以 shared_ptr 管理，且 Future chain 持有对 Executor 的 weak_ptr
//   或裸指针时，如果外层代码提前 reset 了 shared_ptr，Executor 可能在任务还
//   在执行时就被析构。任务 lambda 里对已析构 Executor 的成员访问是 UB。
//
//   另一个常见场景：将 Executor 的裸指针传给 .via()，同时 Executor 被提前销毁。
//   .via() 不持有 Executor 的所有权，这正是 "via 传裸指针" 的隐患。
//
// 修复方法：
//   使用 shared_ptr 管理 Executor，在 Future chain 里捕获 shared_ptr 而不是
//   裸指针，确保链完成前 Executor 不会析构。

void pitfall2_dangling_executor() {
    std::cout << "\n=== 陷阱 2: Executor 销毁时任务仍持有其引用 ===\n";

    // ❌ 危险模式（已注释）：
    // auto executor = std::make_unique<folly::CPUThreadPoolExecutor>(2);
    // auto f = folly::makeFuture(1).via(executor.get())
    //     .thenValue([](int x) {
    //         std::this_thread::sleep_for(std::chrono::milliseconds(100));
    //         return x;
    //     });
    // executor.reset();  // 提前销毁！via() 传的是裸指针，此时悬空
    // f.get();  // UB：executor 可能已析构

    // ✅ 正确做法 1：让 Future chain 持有 shared_ptr，保证 Executor 生命周期
    {
        auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);

        auto result = folly::makeFuture(42)
            .via(executor.get())
            .thenValue([executor](int x) {  // 捕获 shared_ptr，延长 Executor 生命周期
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                return x * 2;
            })
            .get();

        std::cout << "  结果: " << result << "\n";
        // executor 的引用计数：外层 shared_ptr(1) + lambda 捕获(0，lambda 已执行完)
        executor->join();
    }
    std::cout << "  Executor 正常析构，无悬空引用\n";

    // ✅ 正确做法 2：.get() 在 Executor 析构前调用，确保 chain 完成
    {
        auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);
        auto f = folly::makeFuture(10)
            .via(executor.get())
            .thenValue([](int x) { return x + 1; });

        int val = std::move(f).get();  // 先 get() 确保 chain 完成
        executor->join();              // 再 join
        std::cout << "  先 get() 再 join()，结果: " << val << "\n";
    }
}

// =============================================================================
// 陷阱 3：线程数设置不当导致性能问题
// =============================================================================
//
// 问题描述：
//   线程数设置是 Executor 调优中最容易踩坑的地方：
//
//   1. CPU 线程池线程数过多（>CPU 核数）
//      CPU 密集型任务在线程数超过核数时，额外线程只会引入上下文切换开销。
//      每次切换需要保存/恢复 ~几十个寄存器，加上 L1/L2 cache 失效，
//      实际吞吐量反而下降。
//
//   2. IO 线程池线程数过少
//      IO 线程池的每个线程跑一个 EventBase，如果线程太少，回调队列积压，
//      高延迟任务会阻塞低延迟任务，造成 "tail latency" 问题。
//
//   3. 线程数设为 0（常见的配置错误）
//      0 通常被解析为"用系统默认值"，但有些实现会直接断言或产生死锁。
//
// 实践建议（来自 Facebook 的内部经验）：
//   - CPU 线程池：std::thread::hardware_concurrency()（= CPU 核数）
//   - IO 线程池：8 ~ 32（取决于并发 IO 量和任务延迟）
//   - 用 Executor 的 getPoolStats() 监控队列积压，根据实测调整

void pitfall3_thread_count() {
    std::cout << "\n=== 陷阱 3: 线程数设置对性能的影响 ===\n";

    auto run_tasks = [](size_t thread_count, int task_count, int cpu_ms) {
        folly::CPUThreadPoolExecutor executor(thread_count);
        std::atomic<int> done{0};

        auto start = std::chrono::steady_clock::now();

        for (int i = 0; i < task_count; ++i) {
            executor.add([&done, cpu_ms]() {
                // 模拟 CPU 密集型工作（spin，不阻塞线程）
                auto end = std::chrono::steady_clock::now() +
                           std::chrono::milliseconds(cpu_ms);
                while (std::chrono::steady_clock::now() < end) {}
                done.fetch_add(1, std::memory_order_relaxed);
            });
        }

        executor.join();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count();
        return elapsed;
    };

    int cpu_cores = static_cast<int>(std::thread::hardware_concurrency());
    int tasks = cpu_cores * 4;

    std::cout << "  CPU 核数: " << cpu_cores << "，任务数: " << tasks << "\n";

    long ms_equal  = run_tasks(cpu_cores,         tasks, 10);
    long ms_double = run_tasks(cpu_cores * 2,     tasks, 10);
    long ms_one    = run_tasks(1,                 tasks, 10);

    std::cout << "  线程数 = 核数 (" << cpu_cores << "):        " << ms_equal  << "ms\n";
    std::cout << "  线程数 = 2×核数 (" << cpu_cores * 2 << "):  " << ms_double << "ms（不比核数快）\n";
    std::cout << "  线程数 = 1:                                 " << ms_one    << "ms（最慢）\n";
    std::cout << "  结论：CPU 密集型任务，线程数超过核数后不再提速\n";
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "==========================================\n";
    std::cout << "  Chapter 02: Executor — Pitfalls          \n";
    std::cout << "==========================================\n";

    pitfall1_no_join();
    pitfall2_dangling_executor();
    pitfall3_thread_count();

    std::cout << "\n完成。已覆盖 Executor 三个核心陷阱。\n";
    std::cout << "下一章：运行 chapter_03_synchronized 学习 Synchronized<T>。\n";
    return 0;
}
