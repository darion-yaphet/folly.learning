// =============================================================================
// chapter_01_future_promise/advanced.cpp
// 主题：SemiFuture、thenValue 链式调用、collectAll / collectAny
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  SemiFuture vs Future：Executor 绑定的时机                               │
// └─────────────────────────────────────────────────────────────────────────┘
//
// Folly 有两种 future 类型，这个设计是精心考量的结果：
//
// folly::Future<T>
//   - 已绑定 Executor。continuation（.thenValue 等）会在绑定的 executor 上执行。
//   - 适合已知执行上下文的场景：你知道这段代码跑在哪个线程池。
//
// folly::SemiFuture<T>
//   - 未绑定 Executor。不能直接加 .thenValue()，必须先 .via(executor) 才能链式。
//   - 这是刻意的设计：库作者返回 SemiFuture，确保调用方自己决定执行线程，
//     而不是被库强制绑定到某个 executor。这避免了"库内线程池"和"业务线程池"
//     混用的问题，是 Folly 异步接口设计的最佳实践。
//
// 规则：库函数返回 SemiFuture，业务代码通过 .via() 绑定执行器后得到 Future。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  链式调用的设计哲学                                                       │
// └─────────────────────────────────────────────────────────────────────────┘
//
// Folly Future 的链式 API 借鉴了函数式编程中的 monad 概念：
//
// .thenValue(F)  — 正常路径：前一步成功时，用值调用 F
// .thenError(F)  — 错误路径：前一步抛异常时，用异常调用 F，可选择恢复或继续传播
// .ensure(F)     — 无论成功/失败都执行 F（类似 finally），不改变链的值
//
// 异常会自动沿链"跳过"正常节点，直到遇到 .thenError() 才被处理。
// 这和 Promise 链在 JavaScript / Java 中的行为一致，但类型安全性更强。
// =============================================================================

#include <folly/executors/CPUThreadPoolExecutor.h>
#include <folly/futures/Future.h>
#include <folly/futures/Promise.h>
#include <glog/logging.h>

#include <iostream>
#include <string>
#include <vector>

// -----------------------------------------------------------------------------
// 示例 1：SemiFuture → via(executor) → Future 链
// 演示 SemiFuture 的正确使用模式：库侧返回，调用侧绑定 executor
// -----------------------------------------------------------------------------

// 模拟"库函数"：异步获取用户名，返回 SemiFuture（不绑定 executor）
folly::SemiFuture<std::string> fetchUserName(int userId) {
    folly::Promise<std::string> p;
    auto f = p.getSemiFuture();

    std::thread([p = std::move(p), userId]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        p.setValue("user_" + std::to_string(userId));
    }).detach();

    return f;
}

void example_semifuture_via() {
    std::cout << "\n=== 示例 1: SemiFuture + via(executor) ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);

    // 库返回 SemiFuture，调用方通过 .via() 绑定 executor，得到可链式的 Future
    auto result = fetchUserName(42)
        .via(executor.get())
        .thenValue([](std::string name) {
            std::cout << "  获取到用户名: " << name << "\n";
            return name + "_processed";
        })
        .thenValue([](std::string processed) {
            std::cout << "  处理后: " << processed << "\n";
            return processed.size();
        });

    size_t len = std::move(result).get();
    std::cout << "  最终长度: " << len << "\n";

    executor->join();
}

// -----------------------------------------------------------------------------
// 示例 2：thenError 捕获链中的异常
// 异常在链中"跳过"正常节点，只被 thenError 处理
// -----------------------------------------------------------------------------
void example_then_error() {
    std::cout << "\n=== 示例 2: thenError 异常处理链 ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);

    folly::Promise<int> p;
    auto f = p.getFuture().via(executor.get());
    p.setValue(10);

    auto result = std::move(f)
        .thenValue([](int x) -> int {
            std::cout << "  Step 1: x=" << x << "\n";
            if (x == 10) {
                throw std::runtime_error("故意抛出的错误");
            }
            return x * 2;
        })
        .thenValue([](int x) -> int {
            // 上一步抛了异常，这里会被跳过
            std::cout << "  Step 2 (不会执行): x=" << x << "\n";
            return x + 1;
        })
        .thenError(folly::tag_t<std::runtime_error>{},
                   [](const std::runtime_error& e) -> int {
                       std::cout << "  捕获错误: " << e.what() << "，返回默认值 -1\n";
                       return -1;
                   })
        .thenValue([](int x) -> int {
            std::cout << "  Step 3 (错误恢复后): x=" << x << "\n";
            return x;
        });

    int val = std::move(result).get();
    std::cout << "  最终值: " << val << "\n";

    executor->join();
}

// -----------------------------------------------------------------------------
// 示例 3：ensure — 无论成功失败都执行的清理逻辑
// 类似 try/finally，常用于资源释放、日志记录
// -----------------------------------------------------------------------------
void example_ensure() {
    std::cout << "\n=== 示例 3: ensure — 类 finally 清理 ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);

    auto run = [&](bool should_throw) {
        folly::Promise<int> p;
        auto f = p.getFuture().via(executor.get());

        if (should_throw) {
            p.setException(std::runtime_error("模拟失败"));
        } else {
            p.setValue(42);
        }

        return std::move(f)
            .thenValue([](int x) { return x * 2; })
            .ensure([]() {
                std::cout << "  [ensure] 清理资源（无论成败）\n";
            });
    };

    // 成功路径
    try {
        int val = run(false).get();
        std::cout << "  成功，值: " << val << "\n";
    } catch (...) {}

    // 失败路径
    try {
        run(true).get();
    } catch (const std::exception& e) {
        std::cout << "  失败，异常: " << e.what() << "\n";
    }

    executor->join();
}

// -----------------------------------------------------------------------------
// 示例 4：collectAll — 等待所有 Future 完成
// 无论单个 Future 成功还是失败，collectAll 都会等全部完成。
// 结果是 std::vector<folly::Try<T>>，每个 Try 包含成功值或异常。
// -----------------------------------------------------------------------------
void example_collect_all() {
    std::cout << "\n=== 示例 4: collectAll — 等待所有 Future ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(4);

    std::vector<folly::Future<int>> futures;
    for (int i = 0; i < 3; ++i) {
        folly::Promise<int> p;
        auto f = p.getFuture().via(executor.get());

        std::thread([p = std::move(p), i]() mutable {
            std::this_thread::sleep_for(std::chrono::milliseconds(50 * (i + 1)));
            if (i == 1) {
                p.setException(std::runtime_error("任务 1 失败"));
            } else {
                p.setValue(i * 100);
            }
        }).detach();

        futures.push_back(std::move(f));
    }

    auto all = folly::collectAll(futures.begin(), futures.end()).get();

    for (size_t i = 0; i < all.size(); ++i) {
        if (all[i].hasValue()) {
            std::cout << "  任务 " << i << " 成功: " << all[i].value() << "\n";
        } else {
            std::cout << "  任务 " << i << " 失败: "
                      << all[i].exception().what() << "\n";
        }
    }

    executor->join();
}

// -----------------------------------------------------------------------------
// 示例 5：collectAny — 返回最先完成的 Future
// 适合"赛马"场景：多个数据源，取最快响应
// -----------------------------------------------------------------------------
void example_collect_any() {
    std::cout << "\n=== 示例 5: collectAny — 取最先完成的 Future ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(4);

    std::vector<folly::Future<std::string>> futures;
    std::vector<std::string> sources = {"慢数据源(200ms)", "快数据源(50ms)", "中数据源(100ms)"};
    std::vector<int> delays = {200, 50, 100};

    for (int i = 0; i < 3; ++i) {
        folly::Promise<std::string> p;
        auto f = p.getFuture().via(executor.get());

        std::thread([p = std::move(p), src = sources[i], delay = delays[i]]() mutable {
            std::this_thread::sleep_for(std::chrono::milliseconds(delay));
            p.setValue(src);
        }).detach();

        futures.push_back(std::move(f));
    }

    // collectAny 返回 Future<std::pair<size_t, Try<T>>>
    auto [idx, result] = folly::collectAny(futures.begin(), futures.end()).get();
    std::cout << "  最先完成的是[" << idx << "]: " << result.value() << "\n";

    executor->join();
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "=========================================\n";
    std::cout << "  Chapter 01: Future/Promise — Advanced  \n";
    std::cout << "=========================================\n";

    example_semifuture_via();
    example_then_error();
    example_ensure();
    example_collect_all();
    example_collect_any();

    std::cout << "\n完成。运行 ch01_pitfalls 查看常见陷阱。\n";
    return 0;
}
