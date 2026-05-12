// =============================================================================
// chapter_01_future_promise/pitfalls.cpp
// 主题：Future/Promise 三个高频陷阱
// =============================================================================
//
// 这三个陷阱在初学 Folly Future 时几乎人人都会踩，理解它们能节省大量调试时间。
// 每个陷阱：先展示"错误用法"（已注释掉，防止真的死锁），再展示"正确修复"。
// =============================================================================

#include <folly/executors/CPUThreadPoolExecutor.h>
#include <folly/futures/Future.h>
#include <folly/futures/Promise.h>
#include <glog/logging.h>

#include <iostream>

// =============================================================================
// 陷阱 1：Future 没有 Executor，.thenValue() 在设置值的线程上同步执行
// =============================================================================
//
// 问题描述：
//   当你调用 .thenValue() 时，如果 Future 没有绑定 Executor，
//   continuation 会在"设置值的那个线程"上直接（同步）执行。
//   这看起来无害，但在以下场景会造成死锁：
//   - 设置值的线程持有锁，continuation 也试图获取同一把锁
//   - continuation 本身会阻塞等待另一个 Future，而那个 Future 也等这个线程
//
// 为什么这是设计问题：
//   std::future 强制你用 .get() 阻塞，反而避免了这个问题。
//   Folly Future 的 continuation 机制功能更强，但需要你意识到"在哪里执行"。
//
// 修复方法：
//   始终通过 .via(executor) 显式指定 continuation 的执行线程。
//   或者使用 SemiFuture（不能直接 .thenValue()，强制你绑定 executor）。

void pitfall1_no_executor() {
    std::cout << "\n=== 陷阱 1: 无 Executor 的 continuation 执行位置 ===\n";

    // ❌ 危险示例（已注释，展示错误模式）：
    // folly::Promise<int> p;
    // auto f = p.getFuture();
    // // 如果在持锁的线程里调用 p.setValue()，而 continuation 里也加锁，则死锁
    // auto result = std::move(f).thenValue([](int x) { return x * 2; });
    // p.setValue(5);  // continuation 在这里同步执行，当前线程不能被阻塞

    // ✅ 正确做法：绑定 Executor，continuation 异步执行
    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);

    folly::Promise<int> p;
    auto f = p.getFuture()
        .via(executor.get())
        .thenValue([](int x) {
            std::cout << "  continuation 在线程池中执行，线程安全\n";
            return x * 2;
        });

    p.setValue(5);
    // 先 get() 拿到值，再打印——避免主线程 cout 和 continuation 的 cout 交错输出
    int val = std::move(f).get();
    std::cout << "  结果: " << val << "\n";

    executor->join();
}

// =============================================================================
// 陷阱 2：Future 是 move-only 类型，复制会导致编译错误
// =============================================================================
//
// 问题描述：
//   folly::Future<T> 是 move-only 类型，不可复制。
//   这是刻意的设计：一个 Future 代表一个唯一的异步结果，复制没有语义意义。
//   但初学者常见的错误是：
//   1. 把 Future 传给函数时忘记 std::move
//   2. 调用 .thenValue() 后还持有对原 Future 的引用（原 Future 已被消耗）
//   3. 在 lambda 里按值捕获 Future（需要 move capture）
//
// 修复方法：
//   - 链式调用直接写，不要把中间步骤存成变量
//   - 必须存变量时，用 std::move() 传递所有权
//   - lambda 捕获用 [f = std::move(future)]

void pitfall2_move_semantics() {
    std::cout << "\n=== 陷阱 2: Future 是 move-only，注意所有权转移 ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);

    // ❌ 错误示例（编译报错，已注释）：
    // folly::Future<int> f = folly::makeFuture(10).via(executor.get());
    // auto f2 = f;  // 编译错误：use of deleted function 'Future(const Future&)'

    // ❌ 另一个错误：.thenValue() 消耗了 f，之后 f 处于 moved-from 状态
    // auto f = folly::makeFuture(10).via(executor.get());
    // auto result = f.thenValue([](int x) { return x; });  // f 已被消耗
    // f.get();  // 未定义行为！

    // ✅ 正确做法 1：直接链式，不存中间变量
    int val1 = folly::makeFuture(10)
        .via(executor.get())
        .thenValue([](int x) { return x * 2; })
        .thenValue([](int x) { return x + 1; })
        .get();
    std::cout << "  链式结果: " << val1 << "\n";

    // ✅ 正确做法 2：必须存变量时，用 std::move 转移所有权
    folly::Future<int> f = folly::makeFuture(10).via(executor.get());
    auto result = std::move(f).thenValue([](int x) { return x * 3; });
    std::cout << "  move 后结果: " << std::move(result).get() << "\n";

    executor->join();
}

// =============================================================================
// 陷阱 3：Promise 析构时未被满足 → BrokenPromise
// =============================================================================
//
// 问题描述：
//   如果 Promise 被析构时没有调用 setValue() 或 setException()，
//   对应的 Future 会收到一个 folly::BrokenPromise 异常。
//   这在以下场景容易出现：
//   - 异步操作被取消，Promise 所在的对象提前销毁
//   - 函数中途 return（提前退出），Promise 没有被满足
//   - 异常导致 Promise 析构，但没有先调用 setException
//
// 为什么这是好设计：
//   std::promise 的行为完全相同（抛 std::future_error::broken_promise）。
//   Folly 保持了这个契约：Promise 消失，Future 得知道原因，不能无限等待。
//   这比让 Future 永远 hang 住要好得多——至少你能在 catch 里知道发生了什么。
//
// 修复方法：
//   确保 Promise 在所有代码路径（包括异常路径）上都被满足。
//   常见模式：在 catch(...) 里调用 p.setException(std::current_exception())。

void pitfall3_broken_promise() {
    std::cout << "\n=== 陷阱 3: Promise 析构前未赋值 → BrokenPromise ===\n";

    // ❌ 错误：Promise 作用域结束时未赋值
    folly::Future<int> orphaned_future = [&]() {
        folly::Promise<int> p;
        auto f = p.getFuture();
        // p 在这里析构，没有调用 setValue/setException
        // Future f 会收到 BrokenPromise 异常
        return f;
    }();

    try {
        std::move(orphaned_future).get();
    } catch (const folly::BrokenPromise& e) {
        std::cout << "  捕获 BrokenPromise: " << e.what() << "\n";
        std::cout << "  （这是预期行为，表明 Promise 析构前未被满足）\n";
    }

    // ✅ 正确做法：确保 Promise 在所有路径上都被满足
    std::cout << "\n  ✅ 正确做法：catch 里也要满足 Promise\n";

    auto safe_async = [](bool succeed) {
        folly::Promise<int> p;
        auto f = p.getFuture();

        std::thread([p = std::move(p), succeed]() mutable {
            try {
                if (!succeed) {
                    throw std::runtime_error("操作失败");
                }
                p.setValue(42);
            } catch (...) {
                // 关键：catch 里也要满足 Promise，否则 BrokenPromise
                // folly::Promise::setException 接受 exception_wrapper，需要显式构造
                p.setException(folly::exception_wrapper(std::current_exception()));
            }
        }).detach();

        return f;
    };

    std::cout << "  成功路径: " << safe_async(true).get() << "\n";

    try {
        safe_async(false).get();
    } catch (const std::exception& e) {
        std::cout << "  失败路径异常: " << e.what() << "\n";
    }
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "==========================================\n";
    std::cout << "  Chapter 01: Future/Promise — Pitfalls   \n";
    std::cout << "==========================================\n";

    pitfall1_no_executor();
    pitfall2_move_semantics();
    pitfall3_broken_promise();

    std::cout << "\n完成。已覆盖 Future/Promise 三个核心陷阱。\n";
    std::cout << "下一章：运行 chapter_02_executor 学习线程池管理。\n";
    return 0;
}
