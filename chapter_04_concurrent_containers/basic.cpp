// =============================================================================
// chapter_04_concurrent_containers/basic.cpp
// 主题：folly::ConcurrentHashMap 基础用法
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  为什么需要专门的并发 HashMap？                                           │
// └─────────────────────────────────────────────────────────────────────────┘
//
// std::unordered_map 是单线程安全的。在多线程场景下，有两种常见做法：
//
// 1. 用 Synchronized<std::unordered_map<K,V>> 包裹
//    简单可靠，但整个 map 共享一把锁。每次读写都需要独占或共享锁，
//    在高并发时锁竞争成为瓶颈。8 个线程竞争一把写锁，7 个都在等待。
//
// 2. 用 folly::ConcurrentHashMap<K,V>
//    内部实现了细粒度锁（分段锁 + hazard pointer），不同 key 的操作
//    几乎不会互相阻塞。读操作通常是无锁的（lock-free），写操作只锁住
//    对应的 bucket，不影响其他 bucket 上的并发操作。
//
// 性能对比（Facebook 内部基准，16 核机器，读写混合 80/20）：
//   Synchronized<unordered_map>：~2M ops/s（受限于单锁吞吐）
//   ConcurrentHashMap：           ~50M ops/s（随核数近线性扩展）
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  ConcurrentHashMap 的设计取舍                                             │
// └─────────────────────────────────────────────────────────────────────────┘
//
// 为了实现高并发，ConcurrentHashMap 做了一些与 std::unordered_map 不同的
// 设计决策：
//
// - 迭代器有效性：迭代器在并发修改时是弱一致的（weakly consistent），
//   不会失效崩溃，但可能看到修改前的旧值或跳过新插入的值。
//
// - 不支持 operator[]：为了避免"不存在则插入默认值"的隐式行为带来并发问题，
//   必须使用 insert/assign/find 等显式方法。
//
// - 内存回收用 hazard pointer：读者不需要加锁，通过 hazard pointer 机制
//   保证被删除的节点在所有读者完成后才真正释放。
// =============================================================================

#include <folly/concurrency/ConcurrentHashMap.h>
#include <glog/logging.h>

#include <atomic>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

// -----------------------------------------------------------------------------
// 示例 1：基本增删改查
// -----------------------------------------------------------------------------
void example_crud() {
    std::cout << "\n=== 示例 1: ConcurrentHashMap 增删改查 ===\n";

    folly::ConcurrentHashMap<std::string, int> map;

    // 插入
    map.insert({"alice", 30});
    map.insert({"bob", 25});
    map.insert({"carol", 35});

    // 查找
    auto it = map.find("alice");
    if (it != map.end()) {
        std::cout << "  find alice: " << it->second << "\n";
    }

    // 不存在的 key
    auto it2 = map.find("dave");
    std::cout << "  find dave: " << (it2 == map.end() ? "not found" : "found") << "\n";

    // 更新：assign 覆盖现有值
    map.assign("alice", 31);
    std::cout << "  assign alice=31: " << map.find("alice")->second << "\n";

    // 删除
    map.erase("bob");
    std::cout << "  erase bob, size=" << map.size() << "\n";

    // insert_or_assign：不存在则插入，存在则更新
    map.insert_or_assign("carol", 36);
    map.insert_or_assign("dave", 28);
    std::cout << "  carol=" << map.find("carol")->second
              << " dave=" << map.find("dave")->second << "\n";
}

// -----------------------------------------------------------------------------
// 示例 2：并发读写，验证线程安全
// -----------------------------------------------------------------------------
void example_concurrent_rw() {
    std::cout << "\n=== 示例 2: 并发读写安全性验证 ===\n";

    folly::ConcurrentHashMap<int, int> map;

    // 预填充数据
    for (int i = 0; i < 100; ++i) {
        map.insert({i, i * 2});
    }

    std::atomic<int> read_count{0};
    std::atomic<int> write_count{0};

    std::vector<std::thread> threads;

    // 4 个写线程
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&map, &write_count, t]() {
            for (int i = t * 25; i < (t + 1) * 25; ++i) {
                map.assign(i, i * 3);
                write_count.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    // 4 个读线程
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&map, &read_count]() {
            for (int i = 0; i < 100; ++i) {
                auto it = map.find(i);
                if (it != map.end()) {
                    read_count.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }

    for (auto& thr : threads) thr.join();

    std::cout << "  写操作: " << write_count << " 次\n";
    std::cout << "  读操作: " << read_count << " 次（无崩溃，线程安全）\n";
}

// -----------------------------------------------------------------------------
// 示例 3：insert_if_absent — 原子性 check-then-insert
// 只有 key 不存在时才插入，成功返回 true。这是原子操作，不存在竞态窗口。
// -----------------------------------------------------------------------------
void example_insert_if_absent() {
    std::cout << "\n=== 示例 3: insert_if_absent 原子插入 ===\n";

    folly::ConcurrentHashMap<std::string, int> counters;

    // 模拟：多线程初始化计数器（只初始化一次）
    std::atomic<int> init_count{0};
    std::vector<std::thread> threads;

    for (int i = 0; i < 10; ++i) {
        threads.emplace_back([&counters, &init_count]() {
            // 只有第一个线程能插入成功
            auto [it, inserted] = counters.insert({"global_counter", 0});
            if (inserted) {
                init_count.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }
    for (auto& t : threads) t.join();

    std::cout << "  10 个线程竞争插入，实际初始化次数: "
              << init_count << "（期望 1）\n";
    std::cout << "  global_counter = "
              << counters.find("global_counter")->second << "\n";
}

// -----------------------------------------------------------------------------
// 示例 4：遍历（弱一致迭代器）
// 并发修改时迭代器不会失效崩溃，但可能看到部分修改。
// -----------------------------------------------------------------------------
void example_iteration() {
    std::cout << "\n=== 示例 4: 弱一致迭代器 ===\n";

    folly::ConcurrentHashMap<int, std::string> map;
    for (int i = 0; i < 5; ++i) {
        map.insert({i, "val_" + std::to_string(i)});
    }

    // 遍历时可以安全地（不崩溃）并发修改
    std::thread modifier([&map]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        map.insert({99, "new"});
        map.erase(0);
    });

    int seen = 0;
    for (auto& [k, v] : map) {
        (void)k; (void)v;
        ++seen;
    }

    modifier.join();
    std::cout << "  遍历看到 " << seen << " 个元素（弱一致，不保证精确数量）\n";
    std::cout << "  最终 map 大小: " << map.size() << "\n";
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "================================================\n";
    std::cout << "  Chapter 04: Concurrent Containers — Basic     \n";
    std::cout << "================================================\n";

    example_crud();
    example_concurrent_rw();
    example_insert_if_absent();
    example_iteration();

    std::cout << "\n完成。运行 ch04_advanced 查看 MPMCQueue 用法。\n";
    return 0;
}
