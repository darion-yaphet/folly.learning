// =============================================================================
// chapter_04_concurrent_containers/pitfalls.cpp
// 主题：并发容器三个高频陷阱
// =============================================================================

#include <folly/MPMCQueue.h>
#include <folly/concurrency/ConcurrentHashMap.h>
#include <glog/logging.h>

#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>
#include <vector>

// =============================================================================
// 陷阱 1：迭代器在并发修改下的弱一致性
// =============================================================================
//
// 问题描述：
//   ConcurrentHashMap 的迭代器是"弱一致的"（weakly consistent）：
//   遍历过程中其他线程的修改可能被看到也可能看不到，但不会崩溃。
//   这和 std::unordered_map 迭代器在并发修改时直接 UB/崩溃有本质区别。
//
//   但弱一致性也带来了陷阱：如果你依赖遍历结果的完整性（比如遍历求 sum），
//   在并发修改时结果是不可靠的——某些元素可能被计算两次，某些可能漏掉。
//
// 修复方法：
//   如果需要一致的快照，有两种做法：
//   1. 遍历前停止写入（业务层面的协调）
//   2. 改用 Synchronized<std::unordered_map>，遍历时持读锁

void pitfall1_iterator_consistency() {
    std::cout << "\n=== 陷阱 1: 迭代器弱一致性 ===\n";

    folly::ConcurrentHashMap<int, int> map;
    for (int i = 0; i < 100; ++i) {
        map.insert({i, 1});
    }

    std::atomic<bool> stop{false};

    // 并发修改线程
    std::thread modifier([&map, &stop]() {
        int key = 100;
        while (!stop.load(std::memory_order_acquire)) {
            map.insert({key++, 1});
            map.erase(key - 101);
        }
    });

    // 多次遍历求和，观察结果是否一致
    std::vector<int> sums;
    for (int trial = 0; trial < 5; ++trial) {
        int sum = 0;
        for (auto& [k, v] : map) {
            sum += v;
        }
        sums.push_back(sum);
    }

    stop.store(true, std::memory_order_release);
    modifier.join();

    std::cout << "  并发修改下的遍历 sum（5 次试验，期望 100）: ";
    for (int s : sums) std::cout << s << " ";
    std::cout << "\n  结论：sum 可能偏离 100，不要依赖并发遍历的精确性\n";

    // ✅ 正确做法：如果需要精确 sum，要停止写入或换用有锁 map
    std::cout << "  停止写入后遍历: sum = ";
    int final_sum = 0;
    for (auto& [k, v] : map) final_sum += v;
    std::cout << final_sum << "（此时无并发修改，结果准确）\n";
}

// =============================================================================
// 陷阱 2：MPMCQueue 容量不足导致生产者阻塞
// =============================================================================
//
// 问题描述：
//   MPMCQueue 是有界队列，容量在创建时固定。当队列满时：
//   - blockingWrite 会阻塞生产者直到有空间
//   - tryWrite 立即返回 false（任务被丢弃）
//
//   容量估算不足是常见错误。如果消费者处理速度慢（比如有 IO），
//   生产者很快就会把队列填满，导致：
//   - blockingWrite 模式：生产者线程被阻塞，可能引发死锁（如果生产者
//     和消费者在同一个线程池里）
//   - tryWrite 模式：任务被悄悄丢弃，产生数据丢失 bug
//
// 修复方法：
//   1. 容量设置为"峰值生产速率 × 消费者处理延迟"的 2-4 倍
//   2. 使用 tryWrite 时，监控失败率，失败率过高说明需要扩容或增加消费者
//   3. 避免在线程池内部使用 blockingWrite（容易死锁）

void pitfall2_queue_capacity() {
    std::cout << "\n=== 陷阱 2: MPMCQueue 容量不足 ===\n";

    // ❌ 容量过小的队列
    folly::MPMCQueue<int> small_queue(4);
    int dropped = 0;

    for (int i = 0; i < 20; ++i) {
        bool ok = small_queue.write(i);  // 非阻塞 tryWrite
        if (!ok) {
            ++dropped;
        }
    }
    std::cout << "  容量 4 的队列，写入 20 个，丢弃: " << dropped << " 个\n";

    // ✅ 正确做法：监控队列积压，动态判断
    folly::MPMCQueue<int> proper_queue(64);
    std::atomic<int> total_dropped{0};
    std::atomic<int> total_written{0};

    std::atomic<bool> warned{false};
    std::thread fast_producer([&]() {
        for (int i = 0; i < 200; ++i) {
            if (!proper_queue.write(i)) {
                total_dropped.fetch_add(1, std::memory_order_relaxed);
            } else {
                total_written.fetch_add(1, std::memory_order_relaxed);
            }
            // 检查队列使用率，超过 80% 时报警（只报一次）
            if (proper_queue.size() > 50 && !warned.exchange(true)) {
                std::cout << "  [警告] 队列积压 " << proper_queue.size()
                          << "，考虑增加消费者\n";
            }
        }
    });

    std::thread slow_consumer([&]() {
        int val;
        int consumed = 0;
        while (consumed < total_written.load()) {
            if (proper_queue.read(val)) {
                ++consumed;
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
        }
    });

    fast_producer.join();
    slow_consumer.join();
    std::cout << "  写入 " << total_written << " 个，丢弃 " << total_dropped << " 个\n";
}

// =============================================================================
// 陷阱 3：ConcurrentHashMap 初始容量对性能的影响
// =============================================================================
//
// 问题描述：
//   ConcurrentHashMap 和 std::unordered_map 一样，需要在内部维护一个桶数组。
//   当元素数量超过负载因子（load factor）时，会触发 rehash：分配更大的桶数组，
//   将所有元素重新 hash 到新桶里。
//
//   rehash 的代价：
//   - 内存分配：新桶数组可能是原来的 2 倍
//   - 时间开销：O(n) 重新 hash 所有元素
//   - 并发阻塞：rehash 期间写操作会短暂停顿
//
//   如果你知道大概要存多少元素，在创建时指定 initial_capacity 可以完全
//   避免 rehash。这在 Facebook 的配置加载场景下尤其重要——一次性加载
//   数十万条配置，不指定容量会触发多次 rehash。
//
// 修复方法：
//   估算峰值元素数量，创建时传给构造函数：
//   ConcurrentHashMap<K, V> map(expected_size);

void pitfall3_initial_capacity() {
    std::cout << "\n=== 陷阱 3: 初始容量估算对性能的影响 ===\n";

    constexpr int kItems = 100000;

    auto bench = [](size_t initial_capacity) -> long {
        folly::ConcurrentHashMap<int, int> map(initial_capacity);
        auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < kItems; ++i) {
            map.insert({i, i});
        }
        return std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count();
    };

    long us_default  = bench(16);       // 默认小初始容量，多次 rehash
    long us_reserved = bench(kItems);   // 预估容量，无 rehash

    std::cout << "  插入 " << kItems << " 个元素:\n";
    std::cout << "  默认初始容量(16): " << us_default  << "μs\n";
    std::cout << "  预估容量(" << kItems << "): " << us_reserved << "μs\n";
    double speedup = static_cast<double>(us_default) / (us_reserved + 1);
    std::cout << "  预估容量快约 " << static_cast<int>(speedup * 10) / 10
              << "." << static_cast<int>(speedup * 10) % 10
              << "x（避免了 rehash）\n";
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "================================================\n";
    std::cout << "  Chapter 04: Concurrent Containers — Pitfalls  \n";
    std::cout << "================================================\n";

    pitfall1_iterator_consistency();
    pitfall2_queue_capacity();
    pitfall3_initial_capacity();

    std::cout << "\n完成。已覆盖并发容器三个核心陷阱。\n";
    std::cout << "下一章：运行 chapter_05_dynamic_json 学习 folly::dynamic。\n";
    return 0;
}
