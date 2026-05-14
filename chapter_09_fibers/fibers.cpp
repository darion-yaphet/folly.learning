// =============================================================================
// chapter_09_fibers/fibers.cpp
// 主题：Folly FiberManager —— 协程式异步编程
// =============================================================================
//
// 异步代码最大的痛点是"回调地狱"（callback hell）：一旦 IO 操作需要嵌套，
// 代码层级迅速膨胀，错误处理逻辑散落各处，可读性与可维护性急剧下降。
// 协程（coroutine）的核心思想是"让异步代码看起来像同步代码"——调用者写
// 顺序语句，底层自动在等待点挂起，将线程让给其他工作，等 IO 就绪再恢复执行。
//
// Folly FiberManager 是一个用户态协程调度器：它在单个线程（通常是 EventBase
// 的 IO 线程）上多路复用大量 fiber。每个 fiber 有自己的栈（默认 4 KB，可配置），
// 调用 folly::fibers::await() 时主动挂起，FiberManager 切换到下一个可运行的
// fiber，直到被挂起的 fiber 的条件满足后再将其唤醒。整个过程无需系统调用，
// 上下文切换开销极低。
//
// 与 std::coroutine（C++20）的关键区别在于执行器生态的深度集成：
// FiberManager 通过 folly::fibers::getFiberManager(evb) 直接绑定到 EventBase，
// 天然兼容 Folly 的 Future/Promise、AsyncSocket、Thrift 等异步设施。
// std::coroutine 是语言层机制，需要开发者自己对接调度器，灵活但底层。
// 在 Folly 生态内部，FiberManager 是更省力的选择。
//
// Facebook 生产实践：Thrift 服务端的 handler 线程大量使用 FiberManager，
// 每个 RPC 请求被包装成一个 fiber。handler 代码可以像写同步代码一样调用
// 下游 RPC，底层由 FiberManager 自动处理挂起与恢复，极大降低了服务端
// 代码的复杂度，同时保持了高并发吞吐量。
// =============================================================================

#include <folly/fibers/FiberManager.h>
#include <folly/fibers/FiberManagerMap.h>
#include <folly/futures/Promise.h>
#include <folly/io/async/EventBase.h>
#include <glog/logging.h>

#include <atomic>
#include <chrono>
#include <iostream>

// =============================================================================
// 示例 1：基础 FiberManager 用法
// =============================================================================
//
// 展示如何将 FiberManager 绑定到 EventBase，并通过 addTask() 调度两个 fiber。
// evb.loop() 驱动事件循环直到所有 fiber 完成。
// 注意：两个 fiber 运行在同一线程，FiberManager 协作式调度它们。

void example_basic_fiber() {
    std::cout << "\n=== 示例 1: 基础 FiberManager ===\n";

    folly::EventBase evb;
    // getFiberManager 返回与该 EventBase 绑定的 FiberManager 单例引用
    auto& fm = folly::fibers::getFiberManager(evb);

    // 调度第一个 fiber：打印消息后自然结束
    fm.addTask([] {
        std::cout << "  [fiber A] 开始执行\n";
        std::cout << "  [fiber A] 完成\n";
    });

    // 调度第二个 fiber：同样顺序执行
    fm.addTask([] {
        std::cout << "  [fiber B] 开始执行\n";
        std::cout << "  [fiber B] 完成\n";
    });

    // loop() 驱动 EventBase，直到所有已添加的 fiber 都执行完毕
    // 由于没有 IO 事件，loopOnce() 也可以，但 loop() 更通用
    evb.loop();

    std::cout << "  EventBase 循环结束，所有 fiber 完成\n";
}

// =============================================================================
// 示例 2：fiber 间通过 Promise/await 通信
// =============================================================================
//
// folly::fibers::await() 是 fiber 挂起的核心原语：
//   await([](Promise<T> p) { /* 在某处 fulfill p */ });
// 当前 fiber 挂起，FiberManager 切换去运行其他 fiber。
// 当 Promise 被 fulfill 时，挂起的 fiber 自动恢复并获得返回值。
//
// 本示例展示两个 fiber 通过共享的 folly::Promise<int> 传递数据。

void example_fiber_await() {
    std::cout << "\n=== 示例 2: fiber await 挂起与唤醒 ===\n";

    folly::EventBase evb;
    auto& fm = folly::fibers::getFiberManager(evb);

    // 用于在两个 fiber 间传递数据的 Promise
    // 使用 shared_ptr 保证生命周期安全
    auto sharedPromise = std::make_shared<folly::Promise<int>>();

    // fiber 消费者：通过 await 等待数据
    fm.addTask([sharedPromise] {
        std::cout << "  [consumer fiber] 等待数据...\n";

        // await 接受一个 lambda，lambda 的参数是一个 Promise<T>
        // 调用此 lambda 后，当前 fiber 立即挂起
        // 当 promise 被 setValue 时，fiber 恢复并获得返回值
        int value = folly::fibers::await(
            [sharedPromise](folly::fibers::Promise<int> p) {
                // 将 fiber-level Promise 与外部 Promise 关联
                sharedPromise->getFuture().thenValue(
                    [p = std::move(p)](int v) mutable {
                        p.setValue(v);
                    });
            });

        std::cout << "  [consumer fiber] 收到数据: " << value << "\n";
    });

    // fiber 生产者：设置 Promise，唤醒消费者
    fm.addTask([sharedPromise] {
        std::cout << "  [producer fiber] 发送数据 42\n";
        // 设置值，触发消费者 fiber 恢复
        sharedPromise->setValue(42);
        std::cout << "  [producer fiber] 完成\n";
    });

    evb.loop();
}

// =============================================================================
// 示例 3：fiber 的轻量级对比线程
// =============================================================================
//
// 1000 个 fiber 的总栈内存约 4 MB（默认每个 4 KB）；
// 1000 个 OS 线程的栈内存通常约 8 GB（Linux 默认每线程 8 MB）。
// fiber 的创建开销也远低于线程：无系统调用、无内核调度器介入。
//
// 本示例创建 1000 个 fiber，统计总创建+运行时间，直观感受其轻量程度。

void example_fiber_vs_thread() {
    std::cout << "\n=== 示例 3: 1000 个 fiber 的轻量级创建 ===\n";

    folly::EventBase evb;
    auto& fm = folly::fibers::getFiberManager(evb);

    constexpr int kNumFibers = 1000;
    std::atomic<int> counter{0};

    auto start = std::chrono::steady_clock::now();

    // 创建 1000 个 fiber，每个 fiber 做简单的原子计数
    for (int i = 0; i < kNumFibers; ++i) {
        fm.addTask([&counter] {
            // 模拟轻量工作：原子加一
            counter.fetch_add(1, std::memory_order_relaxed);
        });
    }

    // 运行所有 fiber 直到完成
    evb.loop();

    auto elapsed = std::chrono::steady_clock::now() - start;
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();

    std::cout << "  " << kNumFibers << " 个 fiber 完成，计数器 = " << counter.load() << "\n";
    std::cout << "  总耗时: " << ms << " ms\n";
    std::cout << "  对比：1000 个 OS 线程约需 8 GB 栈内存，fiber 仅需 ~4 MB\n";
    std::cout << "  （线程创建本身也需要系统调用，每次约 10-100 µs）\n";
}

// =============================================================================
// main
// =============================================================================

int main(int argc, char* argv[]) {
    gflags::ParseCommandLineFlags(&argc, &argv, true);
    google::InitGoogleLogging(argv[0]);

    std::cout << "========================================\n";
    std::cout << "  Folly FiberManager 示例\n";
    std::cout << "========================================\n";

    example_basic_fiber();
    example_fiber_await();
    example_fiber_vs_thread();

    std::cout << "\n所有示例完成。\n";
    return 0;
}
