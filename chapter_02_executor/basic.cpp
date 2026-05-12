// =============================================================================
// chapter_02_executor/basic.cpp
// 主题：folly::CPUThreadPoolExecutor 基础用法
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  为什么需要 Executor？std::thread 的局限                                  │
// └─────────────────────────────────────────────────────────────────────────┘
//
// C++ 标准库提供了 std::thread，但它是"单次使用"的原语：创建一个线程，执行
// 一个任务，线程退出。在服务端高并发场景下，这有几个严重的问题：
//
// 1. 线程创建开销极高
//    在 Linux 上，创建一个线程需要 ~10μs 的系统调用开销，并为栈分配通常 8MB
//    的虚拟内存。高 QPS 服务如果每个请求都创建线程，光是线程创建就会成为瓶颈。
//    Facebook 的服务通常需要处理百万级 QPS，"来一个任务创建一个线程"完全不可行。
//
// 2. 缺乏背压（Backpressure）机制
//    std::thread 没有任务队列的概念。系统负载过高时，无限制地创建线程会导致
//    内存耗尽或调度器被压垮（Linux 的 CFS 调度器在线程数 >CPU 核数的 4-8 倍
//    时，上下文切换开销会显著增加）。
//
// 3. 无法控制"在哪里执行"
//    IO 密集型和 CPU 密集型任务的最优线程数差异巨大：CPU 密集型最优是核数，
//    IO 密集型可以是核数的 10-100 倍。混用同一个线程池会导致两类任务都性能
//    不佳。std::thread 无法区分这两种需求。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  Folly Executor 的设计                                                   │
// └─────────────────────────────────────────────────────────────────────────┘
//
// Folly 提供了一套完整的 Executor 抽象层，核心接口只有一个方法：
//
//   virtual void add(Func) = 0;
//
// 这个极简接口让所有 Folly 组件（Future、Fiber、EventBase）都能与任意
// Executor 实现无缝协作。上层代码不关心任务在哪个线程上跑，只关心"提交任务"
// 这个动作。
//
// 两个主要实现：
//
// - CPUThreadPoolExecutor：为 CPU 密集型任务优化，默认线程数 = 2 × CPU 核数，
//   任务队列有界，支持优先级和任务统计。
//
// - IOThreadPoolExecutor：每个线程绑定一个 EventBase，专为 IO 密集型和网络
//   IO 任务设计，任务数可以远超线程数而不引起性能问题。
//
// 本文件展示 CPUThreadPoolExecutor 的基础用法。
// =============================================================================

#include <folly/executors/CPUThreadPoolExecutor.h>
#include <folly/futures/Future.h>
#include <glog/logging.h>

#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>

// -----------------------------------------------------------------------------
// 示例 1：创建线程池，提交任务
// add() 是提交任务的基础接口，任务是一个无返回值的 callable。
// -----------------------------------------------------------------------------
void example_basic_add() {
    std::cout << "\n=== 示例 1: 创建线程池，提交任务 ===\n";

    // 创建有 4 个工作线程的 CPU 线程池
    folly::CPUThreadPoolExecutor executor(4);

    std::atomic<int> counter{0};

    // 提交 10 个任务，每个任务递增计数器
    for (int i = 0; i < 10; ++i) {
        executor.add([&counter, i]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            counter.fetch_add(1, std::memory_order_relaxed);
            std::cout << "  任务 " << i << " 执行完毕，线程 id: "
                      << std::this_thread::get_id() << "\n";
        });
    }

    // join() 等待所有已提交的任务完成，然后关闭线程池
    // 注意：join() 之后不能再提交新任务
    executor.join();

    std::cout << "  所有任务完成，计数: " << counter << "\n";
}

// -----------------------------------------------------------------------------
// 示例 2：查看线程池统计信息
// Folly Executor 内置了任务队列深度、执行次数等统计，便于监控和调优。
// -----------------------------------------------------------------------------
void example_stats() {
    std::cout << "\n=== 示例 2: 线程池统计信息 ===\n";

    folly::CPUThreadPoolExecutor executor(2);

    // 提交一批任务
    for (int i = 0; i < 20; ++i) {
        executor.add([i]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            (void)i;
        });
    }

    // 在任务执行过程中查看统计
    auto stats = executor.getPoolStats();
    std::cout << "  线程总数: " << stats.threadCount << "\n";
    std::cout << "  空闲线程: " << stats.idleThreadCount << "\n";
    std::cout << "  活跃线程: " << stats.activeThreadCount << "\n";
    std::cout << "  队列中任务数: " << stats.pendingTaskCount << "\n";

    executor.join();
    std::cout << "  执行完成后队列中任务数: " << executor.getPoolStats().pendingTaskCount << "\n";
}

// -----------------------------------------------------------------------------
// 示例 3：与 Future 组合
// add() 是底层接口；实际使用中更常见的是通过 .via(executor) 将 Executor
// 与 Future chain 绑定，让 continuation 在指定线程池上执行。
// -----------------------------------------------------------------------------
void example_with_future() {
    std::cout << "\n=== 示例 3: Executor + Future 基础组合 ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);

    // makeFuture 产生一个立即就绪的 Future
    // .via(executor) 将后续 continuation 调度到线程池
    auto result = folly::makeFuture(10)
        .via(executor.get())
        .thenValue([](int x) {
            std::cout << "  第一步在线程 " << std::this_thread::get_id()
                      << " 执行，值: " << x << "\n";
            return x * 2;
        })
        .thenValue([](int x) {
            std::cout << "  第二步在线程 " << std::this_thread::get_id()
                      << " 执行，值: " << x << "\n";
            return x + 1;
        })
        .get();

    std::cout << "  最终结果: " << result << "\n";
    executor->join();
}

// -----------------------------------------------------------------------------
// 示例 4：动态调整线程池大小
// CPUThreadPoolExecutor 支持在运行时修改最大线程数，
// 适合根据负载动态扩缩容的场景。
// -----------------------------------------------------------------------------
void example_resize() {
    std::cout << "\n=== 示例 4: 动态调整线程池大小 ===\n";

    folly::CPUThreadPoolExecutor executor(2);
    std::cout << "  初始线程数: " << executor.numThreads() << "\n";

    // 扩容到 8 个线程
    executor.setNumThreads(8);
    std::cout << "  扩容后线程数: " << executor.numThreads() << "\n";

    // 提交一批任务以充分利用线程池
    std::atomic<int> done{0};
    for (int i = 0; i < 16; ++i) {
        executor.add([&done]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            done.fetch_add(1, std::memory_order_relaxed);
        });
    }

    executor.join();
    std::cout << "  完成任务数: " << done << "\n";
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "======================================\n";
    std::cout << "  Chapter 02: Executor — Basic         \n";
    std::cout << "======================================\n";

    example_basic_add();
    example_stats();
    example_with_future();
    example_resize();

    std::cout << "\n完成。运行 ch02_advanced 查看 IOThreadPoolExecutor 和 via() 深度用法。\n";
    return 0;
}
