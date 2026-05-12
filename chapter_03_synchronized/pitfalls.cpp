// =============================================================================
// chapter_03_synchronized/pitfalls.cpp
// 主题：Synchronized 三个高频陷阱
// =============================================================================
//
// Synchronized<T> 大幅降低了忘记加锁的概率，但并不能消灭所有并发 bug。
// 以下三个陷阱是在真实代码库中反复出现的模式。
// =============================================================================

#include <folly/Synchronized.h>
#include <folly/executors/CPUThreadPoolExecutor.h>
#include <folly/futures/Future.h>
#include <glog/logging.h>

#include <chrono>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

// =============================================================================
// 陷阱 1：嵌套锁导致死锁
// =============================================================================
//
// 问题描述：
//   Synchronized<T> 的锁是不可重入的（non-reentrant / non-recursive）。
//   如果在已经持有锁的作用域内，再次尝试获取同一个 Synchronized 对象的锁，
//   会立即死锁（线程等待自己释放自己持有的锁）。
//
//   这比裸 mutex 更容易犯，因为 withWLock / wlock() 让"加锁"变得很轻松，
//   容易在不经意间嵌套调用了也会加锁的辅助函数。
//
// 常见场景：
//   void helper(Synchronized<T>& obj) { obj.withWLock(...); }  // 内部加锁
//   void caller(Synchronized<T>& obj) {
//       obj.withWLock([&](...) { helper(obj); });  // 死锁！
//   }
//
// 修复方法：
//   1. 将 helper 改为接受已解锁的引用（不再自己加锁）
//   2. 使用 wlock() 并在函数间传递 LockedPtr
//   3. 重构，避免在持锁时调用需要同一把锁的函数

void pitfall1_nested_lock() {
    std::cout << "\n=== 陷阱 1: 嵌套锁死锁（演示正确做法）===\n";

    folly::Synchronized<int> counter{0};

    // ❌ 错误模式（已注释，会死锁）：
    // auto increment = [&counter]() {
    //     counter.withWLock([&](int& c) {
    //         // 这里已经持有写锁，再次调用 withWLock 会死锁
    //         counter.withWLock([](int& c2) { c2 += 1; });
    //     });
    // };

    // ✅ 正确做法 1：helper 接受已解锁的引用，不自己加锁
    auto increment_helper = [](int& c, int amount) {
        c += amount;  // 不加锁，调用方负责持锁
    };

    counter.withWLock([&increment_helper](int& c) {
        increment_helper(c, 5);   // 安全：helper 不再加锁
        increment_helper(c, 10);
    });

    std::cout << "  正确嵌套调用结果: " << *counter.rlock() << "（期望 15）\n";

    // ✅ 正确做法 2：在持锁时用 LockedPtr 传递给内部逻辑
    {
        auto locked = counter.wlock();
        *locked += 100;
        // 内部逻辑可以直接用 locked，不需要再次加锁
        std::cout << "  LockedPtr 传递结果: " << *locked << "\n";
    }
}

// =============================================================================
// 陷阱 2：持锁期间做耗时操作，阻塞所有等待者
// =============================================================================
//
// 问题描述：
//   锁的临界区越长，其他线程等待的时间就越长，系统整体吞吐量越低。
//   常见错误：在持锁期间做 IO（网络请求、磁盘读写）、重度计算、或 sleep。
//
//   Synchronized<T> 让加锁变得非常方便，反而容易让人在 withWLock lambda 里
//   写下一大段业务逻辑，无意间持锁太长。
//
// 性能影响（以 100μs 的锁持有时间为例）：
//   8 个线程竞争同一把锁，理论最大吞吐 = 1 / 100μs = 10,000 ops/s（单线程级别）
//   如果临界区缩短到 1μs，吞吐可提升 100x。
//
// 修复方法：
//   "最小化临界区"原则：只在锁保护下读写数据，计算逻辑移到锁外面。
//   典型模式：锁内读取数据副本 → 锁外计算 → 锁内写回结果。

void pitfall2_long_critical_section() {
    std::cout << "\n=== 陷阱 2: 持锁期间做耗时操作 ===\n";

    folly::Synchronized<int> shared_value{0};

    auto run_with_timing = [&shared_value](bool long_lock, int ops) {
        auto start = std::chrono::steady_clock::now();
        std::vector<std::thread> threads;

        for (int i = 0; i < 4; ++i) {
            threads.emplace_back([&shared_value, long_lock, ops]() {
                for (int j = 0; j < ops; ++j) {
                    if (long_lock) {
                        // ❌ 错误：持锁期间 sleep（模拟 IO 或重计算）
                        shared_value.withWLock([](int& v) {
                            std::this_thread::sleep_for(std::chrono::microseconds(50));
                            v += 1;
                        });
                    } else {
                        // ✅ 正确：锁外计算，锁内只做最小操作
                        std::this_thread::sleep_for(std::chrono::microseconds(50));  // 锁外
                        shared_value.withWLock([](int& v) {
                            v += 1;  // 临界区只有这一行
                        });
                    }
                }
            });
        }

        for (auto& t : threads) t.join();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count();
        return elapsed;
    };

    int ops = 20;
    long ms_long  = run_with_timing(true,  ops);
    long ms_short = run_with_timing(false, ops);

    std::cout << "  持锁期间做耗时操作: " << ms_long  << "ms\n";
    std::cout << "  最小临界区（锁外计算）: " << ms_short << "ms\n";
    std::cout << "  结论：临界区越短，并发吞吐越高\n";
}

// =============================================================================
// 陷阱 3：LockedPtr 逃逸——锁比预期持有时间更长
// =============================================================================
//
// 问题描述：
//   wlock() 返回的 LockedPtr 是 RAII 对象，只要它存在，锁就被持有。
//   如果你把 LockedPtr 存入了一个生命周期更长的容器，或者无意间延长了
//   它的作用域，锁会比你预期的持有更长时间。
//
//   最常见的"意外延长"：
//   1. auto locked = obj.wlock(); 然后在大 if-else 末尾才用到 locked
//   2. 把 LockedPtr 存入 tuple/pair/optional
//   3. 在调试时添加了日志，日志函数内部也会加锁（如果日志系统也是 Synchronized）
//
//   另一个陷阱：.copy() 和 .swap() 是 Synchronized 的便捷方法，
//   但初学者可能不知道它们内部会短暂加锁——这通常不是问题，但在锁排序
//   敏感的场景下需要注意调用顺序。
//
// 修复方法：
//   使用最小作用域原则：{ auto locked = obj.wlock(); ... }（括号限定范围）
//   优先用 withWLock/withRLock，它们自然地限制了锁的持有范围。

void pitfall3_lockedptr_escape() {
    std::cout << "\n=== 陷阱 3: LockedPtr 作用域控制 ===\n";

    folly::Synchronized<std::string> shared_str{"initial"};

    // ❌ 错误：LockedPtr 生命周期超出需要
    // auto locked = shared_str.wlock();
    // // ... 大量其他代码 ...
    // *locked = "updated";  // 锁持有了很长时间，期间所有读者都被阻塞

    // ✅ 正确做法 1：用最小括号作用域
    {
        auto locked = shared_str.wlock();
        *locked = "updated by scope";
    }  // locked 析构，锁立即释放
    std::cout << "  最小作用域后的值: " << *shared_str.rlock() << "\n";

    // ✅ 正确做法 2：withWLock 自然限制作用域
    shared_str.withWLock([](std::string& s) {
        s = "updated by withWLock";
    });
    std::cout << "  withWLock 后的值: " << *shared_str.rlock() << "\n";

    // ✅ 使用 copy() 获取值的快照，完全不持锁
    // copy() 内部短暂加锁读取，立刻返回副本
    std::string snapshot = shared_str.copy();
    // 此后对 snapshot 的任何操作都不持锁
    std::cout << "  copy() 快照: " << snapshot << "\n";
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "==========================================\n";
    std::cout << "  Chapter 03: Synchronized — Pitfalls    \n";
    std::cout << "==========================================\n";

    pitfall1_nested_lock();
    pitfall2_long_critical_section();
    pitfall3_lockedptr_escape();

    std::cout << "\n完成。已覆盖 Synchronized 三个核心陷阱。\n";
    std::cout << "下一章：运行 chapter_04_concurrent_containers 学习无锁容器。\n";
    return 0;
}
