// =============================================================================
// chapter_06_try_expected/basic.cpp
// 主题：folly::Try<T> 基础用法
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  C++ 异常机制的痛点                                                       │
// └─────────────────────────────────────────────────────────────────────────┎
//
// C++ 异常在许多场景下工作良好，但在以下场景有明显缺陷：
//
// 1. 异步代码中异常难以传递
//    std::future 可以跨线程捕获异常，但捕获时机只有 .get()，中间无法检查。
//    Future chain 里的异常处理更是需要额外的 .thenError() 节点，逻辑分散。
//
// 2. 性能敏感路径上异常开销不可预测
//    异常路径涉及栈展开（stack unwinding），即使开启了 zero-cost exceptions
//    优化，异常路径的执行时间也是正常路径的数百倍。在高 QPS 服务中，
//    如果错误是"预期"的（如请求超时、key 不存在），用异常传递会导致
//    可观测到的延迟波动。
//
// 3. 函数签名不表达失败可能性
//    int parse(string) 的签名不告诉调用者这个函数可能失败。调用者只有
//    查阅文档或踩坑才知道需要 try/catch。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  folly::Try<T>：显式的成功/失败容器                                       │
// └─────────────────────────────────────────────────────────────────────────┘
//
// folly::Try<T> 是一个持有"值或异常"的容器，类似 std::variant<T, exception>：
//   - 成功时持有一个 T 类型的值
//   - 失败时持有一个 folly::exception_wrapper（封装任意异常）
//
// Try<T> 在 Folly 中的核心作用：
//   - Future<T> 内部用 Try<T> 存储结果，所以 collectAll 返回 vector<Try<T>>
//   - 让失败路径在类型系统中可见：返回 Try<T> 的函数明确告诉调用者"我可能失败"
//   - 避免异常在不期望的地方传播：Try 让错误以值的形式流动，而不是通过栈展开
//
// std::expected<T, E>（C++23）是标准化的类似设施，但 Folly 的 Try<T> 在
// Folly 的 Future 生态中更原生，且支持封装任意类型的异常（不只是预定义的 E）。
// =============================================================================

#include <folly/Try.h>
#include <folly/executors/CPUThreadPoolExecutor.h>
#include <folly/futures/Future.h>
#include <glog/logging.h>

#include <iostream>
#include <string>

// -----------------------------------------------------------------------------
// 示例 1：构造 Try — 成功路径和失败路径
// -----------------------------------------------------------------------------
void example_construct() {
    std::cout << "\n=== 示例 1: 构造 Try ===\n";

    // 成功值
    folly::Try<int> ok = folly::Try<int>(42);
    std::cout << "  hasValue: " << ok.hasValue() << "\n";
    std::cout << "  value:    " << ok.value()    << "\n";

    // 包含异常
    folly::Try<int> err = folly::Try<int>(
        folly::make_exception_wrapper<std::runtime_error>("计算失败")
    );
    std::cout << "  hasException: " << err.hasException() << "\n";

    // 从 Try 中安全取值
    if (err.hasValue()) {
        std::cout << "  值: " << err.value() << "\n";
    } else {
        std::cout << "  错误: " << err.exception().what() << "\n";
    }
}

// -----------------------------------------------------------------------------
// 示例 2：makeTryWith — 将可能抛异常的代码包装为 Try
// 这是将现有"抛异常"代码接入 Try 体系的标准方式。
// -----------------------------------------------------------------------------
void example_make_try_with() {
    std::cout << "\n=== 示例 2: makeTryWith — 安全包装可能抛异常的代码 ===\n";

    auto safe_divide = [](int a, int b) -> folly::Try<int> {
        return folly::makeTryWith([a, b]() -> int {
            if (b == 0) throw std::domain_error("除零错误");
            return a / b;
        });
    };

    auto r1 = safe_divide(10, 2);
    auto r2 = safe_divide(10, 0);

    std::cout << "  10/2: hasValue=" << r1.hasValue()
              << " val=" << (r1.hasValue() ? r1.value() : -1) << "\n";
    std::cout << "  10/0: hasException=" << r2.hasException()
              << " msg=" << (r2.hasException() ? r2.exception().what() : "") << "\n";
}

// -----------------------------------------------------------------------------
// 示例 3：Try 与 Future — collectAll 返回 vector<Try<T>>
// collectAll 不会因为某个 Future 失败而整体失败，而是让每个结果单独可检查。
// -----------------------------------------------------------------------------
void example_try_with_future() {
    std::cout << "\n=== 示例 3: collectAll 返回 vector<Try<T>> ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);

    std::vector<folly::Future<int>> futures;
    for (int i = 0; i < 5; ++i) {
        futures.push_back(
            folly::makeFuture(i)
                .via(executor.get())
                .thenValue([](int x) -> int {
                    if (x == 2) throw std::runtime_error("任务 2 故意失败");
                    return x * 10;
                })
        );
    }

    // collectAll 即使有任务失败也会等待所有任务，返回 Try 数组
    auto results = folly::collectAll(futures.begin(), futures.end()).get();

    for (size_t i = 0; i < results.size(); ++i) {
        if (results[i].hasValue()) {
            std::cout << "  任务 " << i << " 成功: " << results[i].value() << "\n";
        } else {
            std::cout << "  任务 " << i << " 失败: "
                      << results[i].exception().what() << "\n";
        }
    }

    executor->join();
}

// -----------------------------------------------------------------------------
// 示例 4：value() 在失败时重新抛出异常
// 如果你确定 Try 一定成功（比如已经检查过 hasValue()），可以直接 value()。
// 否则 value() 在失败时会重新抛出封装的异常。
// -----------------------------------------------------------------------------
void example_value_throws() {
    std::cout << "\n=== 示例 4: value() 重新抛出异常 ===\n";

    folly::Try<std::string> failed{
        folly::make_exception_wrapper<std::invalid_argument>("参数无效")
    };

    // ✅ 先检查再取值
    if (failed.hasValue()) {
        std::cout << "  值: " << failed.value() << "\n";
    } else {
        std::cout << "  跳过取值，错误: " << failed.exception().what() << "\n";
    }

    // ❌ 直接 value() 会抛出异常（演示）
    try {
        std::string v = failed.value();
        (void)v;
    } catch (const std::invalid_argument& e) {
        std::cout << "  value() 抛出: " << e.what() << "\n";
    }
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "==========================================\n";
    std::cout << "  Chapter 06: Try/Expected — Basic        \n";
    std::cout << "==========================================\n";

    example_construct();
    example_make_try_with();
    example_try_with_future();
    example_value_throws();

    std::cout << "\n完成。运行 ch06_advanced 查看 Expected 和错误链传播。\n";
    return 0;
}
