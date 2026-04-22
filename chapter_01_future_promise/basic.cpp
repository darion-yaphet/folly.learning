// =============================================================================
// chapter_01_future_promise/basic.cpp
// 主题：folly::Future 与 folly::Promise 基础用法
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  为什么 std::future 不够用？                                             │
// └─────────────────────────────────────────────────────────────────────────┘
//
// C++11 引入了 std::future / std::promise，解决了"如何在线程间传递结果"的基本
// 问题。但在实际的大规模并发系统中，std::future 很快暴露出几个根本性的局限：
//
// 1. 不可组合（Non-composable）
//    std::future 没有 .then() 方法。你拿到一个 future，唯一能做的就是调用
//    .get() 阻塞等待。想在结果到达后继续处理？只能另起一个线程或手写回调。
//    这导致异步代码要么充斥着阻塞调用，要么退化成难以维护的回调地狱。
//
// 2. 缺乏执行器概念（No Executor）
//    std::future 不知道"谁来执行后续逻辑"。continuation 的调度完全由程序员
//    手动管理，很容易把 IO 密集型任务和 CPU 密集型任务混在同一个线程池里，
//    造成资源争用。
//
// 3. 异常处理笨拙
//    std::future 会在 .get() 时重新抛出异常，但无法在链式调用中优雅地捕获
//    和传递异常。每一个 .get() 调用都是一个潜在的 try/catch 陷阱。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  Folly 的解决方案                                                        │
// └─────────────────────────────────────────────────────────────────────────┘
//
// folly::Future 在 std::future 的基础上做了彻底的重新设计，核心改进有三点：
//
// - 可组合：提供 .thenValue()、.thenError()、.ensure() 等方法，支持声明式的
//   异步流水线。结果到达时自动触发 continuation，不需要手动线程管理。
//
// - Executor 感知：每个 continuation 可以通过 .via(executor) 指定在哪个
//   线程池上执行，IO 任务和 CPU 任务各归其位。
//
// - 统一的错误处理：异常在链中传播，.thenError() 可以在任意位置捕获，
//   不影响链的其余部分继续执行。
//
// 本文件展示最基础的用法：Promise 创建、Future 获取、同步等待。
// advanced.cpp 将展示链式调用和并发组合。
// =============================================================================

#include <folly/futures/Future.h>
#include <folly/futures/Promise.h>
#include <glog/logging.h>

#include <iostream>
#include <string>
#include <thread>

// -----------------------------------------------------------------------------
// 示例 1：最基本的 Promise → Future 流程
// Promise 是"写端"，Future 是"读端"，二者通过共享状态连接。
// -----------------------------------------------------------------------------
void example_basic_promise_future() {
    std::cout << "\n=== 示例 1: 基本 Promise/Future ===\n";

    // Promise<T> 持有"承诺"：我将来会给你一个 T 类型的值
    folly::Promise<int> promise;

    // getFuture() 从 Promise 中取出对应的 Future（只能调用一次）
    folly::Future<int> future = promise.getFuture();

    // 在另一个线程中"兑现承诺"
    std::thread producer([p = std::move(promise)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::cout << "  [producer] 设置值 42\n";
        p.setValue(42);  // 兑现承诺，触发 Future 变为 ready
    });

    // 主线程阻塞等待，直到 Future 变为 ready
    // 注意：.get() 会移动走 Future 内部的值，只能调用一次
    int result = std::move(future).get();
    std::cout << "  [consumer] 收到值: " << result << "\n";

    producer.join();
}

// -----------------------------------------------------------------------------
// 示例 2：用 folly::makeFuture() 创建已就绪的 Future
// 当值已经在手，不需要 Promise，直接包装成 Future 即可。
// 这在测试和同步逻辑与异步接口对接时非常有用。
// -----------------------------------------------------------------------------
void example_make_future() {
    std::cout << "\n=== 示例 2: makeFuture — 直接创建就绪的 Future ===\n";

    // 立即就绪的 Future，不涉及任何异步操作
    folly::Future<std::string> f = folly::makeFuture<std::string>("hello folly");

    std::string value = std::move(f).get();
    std::cout << "  值: " << value << "\n";

    // makeFuture 是标准写法，直接构造已就绪的 Future
    auto f2 = folly::makeFuture<int>(100);
    std::cout << "  makeFuture(100) 值: " << std::move(f2).get() << "\n";
}

// -----------------------------------------------------------------------------
// 示例 3：Promise 传递异常
// 除了传值，Promise 也可以传递异常。Future 端通过 .get() 会重新抛出异常，
// 或者通过 .hasException() 检查状态后再处理，避免不必要的异常开销。
// -----------------------------------------------------------------------------
void example_promise_exception() {
    std::cout << "\n=== 示例 3: Promise 传递异常 ===\n";

    folly::Promise<int> promise;
    folly::Future<int> future = promise.getFuture();

    std::thread producer([p = std::move(promise)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        // 用 setException 传递异常，而不是值
        p.setException(std::runtime_error("计算失败：除零错误"));
    });

    try {
        int result = std::move(future).get();
        std::cout << "  值: " << result << "\n";  // 不会到这里
    } catch (const std::exception& e) {
        std::cout << "  捕获异常: " << e.what() << "\n";
    }

    producer.join();
}

// -----------------------------------------------------------------------------
// 示例 4：检查 Future 状态而不阻塞
// isReady() 用于非阻塞地轮询 Future 状态。
// 实际生产中更推荐 .thenValue() 而非轮询，但轮询在某些嵌入式或调试场景有用。
// -----------------------------------------------------------------------------
void example_check_ready() {
    std::cout << "\n=== 示例 4: isReady() 非阻塞检查 ===\n";

    folly::Promise<int> promise;
    folly::Future<int> future = promise.getFuture();

    std::cout << "  设置值前 isReady(): " << future.isReady() << "\n";

    promise.setValue(99);

    std::cout << "  设置值后 isReady(): " << future.isReady() << "\n";
    std::cout << "  值: " << std::move(future).get() << "\n";
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "======================================\n";
    std::cout << "  Chapter 01: Future/Promise — Basic  \n";
    std::cout << "======================================\n";

    example_basic_promise_future();
    example_make_future();
    example_promise_exception();
    example_check_ready();

    std::cout << "\n完成。运行 ch01_advanced 查看链式调用示例。\n";
    return 0;
}
