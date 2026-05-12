// =============================================================================
// chapter_03_synchronized/advanced.cpp
// 主题：读写锁进阶、SpinLock、条件变量、与 Future 组合
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  "先读后写"模式与二次检查（Double-Checked Locking）                       │
// └─────────────────────────────────────────────────────────────────────────┘
//
// 一个常见的模式是"先读检查，条件满足时再写"。正确做法是在写锁内部做二次
// 检查（double-check），原因是：
//
//   rlock 阶段：多个线程同时发现 cache miss
//   rlock 释放：进入写锁竞争
//   wlock 获得：此时另一个线程可能已经填充了 cache
//   二次检查：避免重复写入
//
// 这是一个普遍的并发设计模式，不需要语言层面的升级锁即可正确实现。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  自定义锁类型                                                             │
// └─────────────────────────────────────────────────────────────────────────┘
//
// Synchronized<T, Mutex> 第二个模板参数允许替换底层锁：
//   Synchronized<T>                   默认 std::shared_mutex（读写锁）
//   Synchronized<T, std::mutex>       只有互斥锁，不支持 rlock()
//   Synchronized<T, folly::SpinLock>  自旋锁，适合极短临界区
//
// SpinLock 在低争用下比 mutex 快 3-5 倍（避免了系统调用），但高争用时
// 会让 CPU 空转，反而更差。Facebook 内部主要用于保护简单计数器和标志位。
//
// 注意：SpinLock 不支持读写分离（没有 rlock/wlock），只有 withLock/lock。
// =============================================================================

#include <folly/Synchronized.h>
#include <folly/SpinLock.h>
#include <folly/executors/CPUThreadPoolExecutor.h>
#include <folly/futures/Future.h>
#include <glog/logging.h>

#include <chrono>
#include <iostream>
#include <map>
#include <string>
#include <thread>
#include <vector>

// -----------------------------------------------------------------------------
// 示例 1：先读后写——正确的 double-check 模式
// rlock 检查 → 发现 miss → wlock 写入前再次检查，避免重复填充。
// -----------------------------------------------------------------------------
void example_read_then_write() {
    std::cout << "\n=== 示例 1: 先读后写——double-check 模式 ===\n";

    folly::Synchronized<std::map<std::string, int>> cache;

    auto get_or_compute = [&cache](const std::string& key) -> int {
        // 第一步：读锁检查（允许并发读）
        {
            auto rlock = cache.rlock();
            auto it = rlock->find(key);
            if (it != rlock->end()) {
                std::cout << "  [cache hit] " << key << " = " << it->second << "\n";
                return it->second;
            }
        }  // rlock 释放

        // 第二步：写锁填充（独占）
        auto wlock = cache.wlock();
        // double-check：另一个线程可能在我等写锁时已经填充了
        auto it = wlock->find(key);
        if (it != wlock->end()) {
            std::cout << "  [double-check hit] " << key << " = " << it->second << "\n";
            return it->second;
        }

        int value = static_cast<int>(key.size()) * 10;
        (*wlock)[key] = value;
        std::cout << "  [cache miss] 计算并写入 " << key << " = " << value << "\n";
        return value;
    };

    // 多线程并发访问，验证正确性
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&get_or_compute]() {
            get_or_compute("hello");
            get_or_compute("world");
            get_or_compute("folly");
        });
    }
    for (auto& t : threads) t.join();

    std::cout << "  cache 最终大小: " << cache.rlock()->size() << "（期望 3）\n";
}

// -----------------------------------------------------------------------------
// 示例 2：SpinLock 保护轻量数据
// SpinLock 没有 rlock/wlock，只有 withLock/lock（互斥语义）。
// -----------------------------------------------------------------------------
void example_spinlock() {
    std::cout << "\n=== 示例 2: SpinLock 保护轻量计数器 ===\n";

    // SpinLock 只支持 withLock/lock，不区分读写
    folly::Synchronized<int, folly::SpinLock> spin_counter{0};

    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&spin_counter]() {
            for (int j = 0; j < 10000; ++j) {
                // withLock（不是 withWLock）是 SpinLock 的正确用法
                spin_counter.withLock([](int& c) { ++c; });
            }
        });
    }
    for (auto& t : threads) t.join();

    // lock()（不是 rlock/wlock）读取值
    std::cout << "  SpinLock 计数结果: " << *spin_counter.lock()
              << "（期望 80000）\n";
}

// -----------------------------------------------------------------------------
// 示例 3：std::mutex 配合条件变量——生产者消费者
// std::mutex 不支持读写分离，使用 withLock/lock。
// -----------------------------------------------------------------------------
void example_condition_variable() {
    std::cout << "\n=== 示例 3: 生产者-消费者（条件变量）===\n";

    struct Queue {
        std::vector<int> items;
        bool done = false;
    };

    // std::mutex 版本：只有 withLock/lock，不支持 ulock/rlock
    folly::Synchronized<Queue, std::mutex> sync_queue;
    std::condition_variable cv;

    std::thread consumer([&sync_queue, &cv]() {
        int total = 0;
        while (true) {
            std::vector<int> batch;
            bool finished = false;

            // lock() 返回 LockedPtr，as_lock() 获取底层 unique_lock 供 cv.wait 使用
            auto locked = sync_queue.lock();
            cv.wait(locked.as_lock(), [&locked]() {
                return !locked->items.empty() || locked->done;
            });

            batch = std::move(locked->items);
            locked->items.clear();
            finished = locked->done && batch.empty();
            // 锁在 locked 析构时释放

            for (int v : batch) total += v;
            if (finished) break;
        }
        std::cout << "  消费者合计: " << total << "\n";
    });

    // 生产者
    for (int batch = 0; batch < 5; ++batch) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        sync_queue.withLock([batch](Queue& q) {
            for (int i = 0; i < 4; ++i) {
                q.items.push_back(batch * 4 + i + 1);
            }
        });
        cv.notify_one();
    }

    sync_queue.withLock([](Queue& q) { q.done = true; });
    cv.notify_one();
    consumer.join();
}

// -----------------------------------------------------------------------------
// 示例 4：Synchronized + Future 异步聚合结果
// 在多个并发 continuation 中安全地写入共享结果集。
// -----------------------------------------------------------------------------
void example_with_future() {
    std::cout << "\n=== 示例 4: Synchronized + Future 异步聚合 ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(4);
    folly::Synchronized<std::vector<int>> results;

    std::vector<folly::Future<folly::Unit>> futures;
    for (int i = 0; i < 8; ++i) {
        futures.push_back(
            folly::makeFuture(i)
                .via(executor.get())
                .thenValue([&results](int x) {
                    int computed = x * x;
                    results.withWLock([computed](std::vector<int>& v) {
                        v.push_back(computed);
                    });
                    return folly::unit;
                })
        );
    }

    folly::collectAll(futures.begin(), futures.end()).get();

    results.withRLock([](const std::vector<int>& v) {
        int sum = 0;
        for (int x : v) sum += x;
        std::cout << "  收集到 " << v.size() << " 个结果，sum = "
                  << sum << "（期望 0²+…+7² = 140）\n";
    });

    executor->join();
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "==========================================\n";
    std::cout << "  Chapter 03: Synchronized — Advanced     \n";
    std::cout << "==========================================\n";

    example_read_then_write();
    example_spinlock();
    example_condition_variable();
    example_with_future();

    std::cout << "\n完成。运行 ch03_pitfalls 了解常见锁陷阱。\n";
    return 0;
}
