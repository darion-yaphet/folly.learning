// =============================================================================
// chapter_02_executor/advanced.cpp
// 主题：IOThreadPoolExecutor、via() 深度用法、与 Future 高级组合
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  CPUThreadPoolExecutor vs IOThreadPoolExecutor                           │
// └─────────────────────────────────────────────────────────────────────────┘
//
// 两个线程池的核心区别在于它们对任务类型的假设：
//
// CPUThreadPoolExecutor 假设任务是 CPU 密集型的，即任务大部分时间在做计算，
// 几乎不阻塞。最优线程数等于 CPU 核数（超出后上下文切换开销超过并发收益）。
// 适合：JSON 序列化/反序列化、加密解密、数据处理 pipeline。
//
// IOThreadPoolExecutor 假设任务是 IO 密集型的，即任务大部分时间在等待 IO
// 完成（网络、磁盘），线程大多数时候是空闲的。每个线程绑定一个 EventBase，
// 形成一个完整的事件循环。任务数可以远超线程数，Folly 内部通过 EventBase 的
// epoll/kqueue 机制高效复用。适合：网络请求、异步文件 IO、定时器。
//
// 混用两种线程池是 Folly 异步架构的基础模式：
//   网络 IO 任务  →  IOThreadPoolExecutor（等 IO 不占 CPU）
//   CPU 计算任务  →  CPUThreadPoolExecutor（不阻塞，充分利用核心）
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  via() 的本质：Executor 与 Future 的绑定点                               │
// └─────────────────────────────────────────────────────────────────────────┘
//
// .via(executor) 做了两件事：
// 1. 将当前 Future 转换为绑定了 executor 的新 Future（所有权转移）
// 2. 后续所有 .thenValue() / .thenError() 的 continuation 都将在这个
//    executor 上调度执行
//
// 这是 Folly 异步编程中控制"任务在哪里跑"的核心机制。在 Facebook 内部，
// 所有服务请求的处理流程都是：IO 层用 IOThreadPoolExecutor 接收请求，
// 通过 .via(cpu_executor) 将 CPU 密集的业务逻辑切换到 CPUThreadPoolExecutor。
// =============================================================================

#include <folly/executors/CPUThreadPoolExecutor.h>
#include <folly/executors/IOThreadPoolExecutor.h>
#include <folly/futures/Future.h>
#include <folly/futures/Promise.h>
#include <glog/logging.h>

#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>
#include <vector>

// -----------------------------------------------------------------------------
// 示例 1：IOThreadPoolExecutor 基础用法
// 每个工作线程内置一个 EventBase，适合事件驱动型任务。
// -----------------------------------------------------------------------------
void example_io_executor() {
    std::cout << "\n=== 示例 1: IOThreadPoolExecutor ===\n";

    // 4 个 IO 线程，每个线程有独立的 EventBase
    folly::IOThreadPoolExecutor io_executor(4);

    std::atomic<int> counter{0};

    for (int i = 0; i < 8; ++i) {
        io_executor.add([&counter, i]() {
            // 模拟 IO 等待（真实场景下是网络 read/write）
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            counter.fetch_add(1, std::memory_order_relaxed);
            std::cout << "  IO 任务 " << i << " 完成，线程: "
                      << std::this_thread::get_id() << "\n";
        });
    }

    io_executor.join();
    std::cout << "  完成 IO 任务数: " << counter << "\n";
}

// -----------------------------------------------------------------------------
// 示例 2：通过 via() 在两个 Executor 之间切换
// 这是 Folly 异步架构的核心模式：IO 层和 CPU 层各用各自适合的线程池。
// -----------------------------------------------------------------------------
void example_via_switch() {
    std::cout << "\n=== 示例 2: via() 在 Executor 间切换 ===\n";

    auto cpu_ex = std::make_shared<folly::CPUThreadPoolExecutor>(2);
    auto io_ex  = std::make_shared<folly::IOThreadPoolExecutor>(2);

    // 模拟：IO 线程接收请求 → 切换到 CPU 线程处理 → 切换回 IO 线程发送响应
    auto result = folly::makeFuture(std::string("raw_request"))
        .via(io_ex.get())
        .thenValue([](std::string req) {
            std::cout << "  [IO 线程 " << std::this_thread::get_id()
                      << "] 接收请求: " << req << "\n";
            return req + "_parsed";
        })
        .via(cpu_ex.get())
        .thenValue([](std::string req) {
            std::cout << "  [CPU 线程 " << std::this_thread::get_id()
                      << "] 处理业务逻辑: " << req << "\n";
            // 模拟 CPU 密集型计算
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            return req + "_processed";
        })
        .via(io_ex.get())
        .thenValue([](std::string resp) {
            std::cout << "  [IO 线程 " << std::this_thread::get_id()
                      << "] 发送响应: " << resp << "\n";
            return resp;
        })
        .get();

    std::cout << "  最终结果: " << result << "\n";

    cpu_ex->join();
    io_ex->join();
}

// -----------------------------------------------------------------------------
// 示例 3：collectAll — 并发等待多个 Future
// 将 N 个异步任务同时提交，等待所有结果收集完毕。
// 这是 Folly 中"扇出-聚合"（fan-out/gather）模式的标准实现。
// -----------------------------------------------------------------------------
void example_collect_all() {
    std::cout << "\n=== 示例 3: collectAll — 并发等待多个 Future ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(4);

    // 启动 5 个并发任务
    std::vector<folly::Future<int>> futures;
    futures.reserve(5);
    for (int i = 0; i < 5; ++i) {
        futures.push_back(
            folly::makeFuture(i)
                .via(executor.get())
                .thenValue([](int x) {
                    std::this_thread::sleep_for(
                        std::chrono::milliseconds(10 * (x + 1)));
                    return x * x;  // 计算平方
                })
        );
    }

    auto start = std::chrono::steady_clock::now();

    // collectAll 并发等待所有 Future，返回 vector<Try<int>>
    // 使用 Try<T> 是因为某些任务可能失败，需要逐个检查
    auto all_results = folly::collectAll(futures.begin(), futures.end()).get();

    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();

    std::cout << "  并发执行耗时: " << elapsed << "ms（顺序执行约需 150ms）\n";
    for (size_t i = 0; i < all_results.size(); ++i) {
        if (all_results[i].hasValue()) {
            std::cout << "  任务 " << i << " 结果: " << all_results[i].value() << "\n";
        }
    }

    executor->join();
}

// -----------------------------------------------------------------------------
// 示例 4：collectAny — 取最快完成的 Future
// 当多个数据源都能满足请求时（如多个副本），selectAny 返回最快响应的那个。
// Facebook 的 Thrift 服务中大量使用这个模式实现"对冲请求"（Hedged Requests）。
// -----------------------------------------------------------------------------
void example_collect_any() {
    std::cout << "\n=== 示例 4: collectAny — 取最快完成的 Future ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(4);

    // 模拟 3 个副本，响应时间不同
    std::vector<folly::Future<std::string>> futures;
    for (int delay_ms : {50, 20, 80}) {
        futures.push_back(
            folly::makeFuture(delay_ms)
                .via(executor.get())
                .thenValue([](int delay) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(delay));
                    return std::string("replica_") + std::to_string(delay) + "ms";
                })
        );
    }

    // collectAny 返回 pair<size_t, Try<T>>：第一个完成的 Future 的索引和 Try 包装的值
    auto winner = folly::collectAny(futures.begin(), futures.end()).get();
    std::cout << "  最快响应来自副本 " << winner.first
              << "，值: " << winner.second.value() << "\n";

    executor->join();
}

// -----------------------------------------------------------------------------
// 示例 5：getFiberManager + Executor 手动调度
// 直接通过 Executor 指针调度 Future，更底层的控制方式。
// -----------------------------------------------------------------------------
void example_manual_scheduling() {
    std::cout << "\n=== 示例 5: 手动任务调度与 Promise 配合 ===\n";

    folly::CPUThreadPoolExecutor executor(2);

    // 通过 Promise 手动控制异步结果的时序
    folly::Promise<int> p;
    folly::Future<int> f = p.getFuture().via(&executor);

    // 在线程池里设置值
    executor.add([p = std::move(p)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        std::cout << "  工作线程 " << std::this_thread::get_id()
                  << " 设置值 99\n";
        p.setValue(99);
    });

    auto result = std::move(f).thenValue([](int x) {
        std::cout << "  continuation 在线程 " << std::this_thread::get_id()
                  << " 执行，值: " << x << "\n";
        return x * 2;
    }).get();

    std::cout << "  结果: " << result << "\n";
    executor.join();
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "========================================\n";
    std::cout << "  Chapter 02: Executor — Advanced        \n";
    std::cout << "========================================\n";

    example_io_executor();
    example_via_switch();
    example_collect_all();
    example_collect_any();
    example_manual_scheduling();

    std::cout << "\n完成。运行 ch02_pitfalls 了解常见陷阱。\n";
    return 0;
}
