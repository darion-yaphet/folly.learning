// =============================================================================
// chapter_03_synchronized/basic.cpp
// 主题：folly::Synchronized<T> 基础用法
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  为什么 std::mutex 不够用？                                               │
// └─────────────────────────────────────────────────────────────────────────┘
//
// std::mutex 是 C++ 并发的基础原语，但它存在一个根本性的设计缺陷：**锁和被
// 保护的数据是分离的**。你有一个 `std::mutex mtx` 和一个 `int counter`，
// 二者之间的关联只存在于程序员的脑子里，编译器无法强制执行。
//
// 这导致了几类普遍存在的 bug：
//
// 1. 忘记加锁（Forgotten Lock）
//    在大型代码库中，一个共享变量可能被几十个函数访问。新来的工程师加了一个
//    访问路径，忘记加锁。TSan（ThreadSanitizer）能检测到，但只有在测试覆盖
//    到那条路径时才报警。Facebook 内部统计，超过 30% 的并发 bug 属于这类。
//
// 2. 锁错了（Wrong Lock）
//    大型系统里可能有 m1, m2, m3 保护不同的数据。粗心的代码用 m1 保护了
//    本该用 m2 保护的数据。这种 bug 极难发现，因为程序大部分时间运行正常，
//    只有在高并发时偶发数据竞争。
//
// 3. 锁的粒度不对（Wrong Granularity）
//    加锁范围太大：持锁期间做了 IO 或其他耗时操作，阻塞其他线程。
//    加锁范围太小：check-then-act 之间的窗口导致 TOCTOU 竞态。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  folly::Synchronized<T> 的设计哲学                                       │
// └─────────────────────────────────────────────────────────────────────────┘
//
// Synchronized<T> 将"数据"和"保护它的锁"绑定成一个不可分割的类型。
// 你无法在不经过锁的情况下访问内部数据——编译器通过类型系统强制执行这一约束。
//
// 核心访问方式：
//   .wlock()  →  获取写锁（独占），返回 LockedPtr<T>，RAII 管理锁的生命周期
//   .rlock()  →  获取读锁（共享），多个读者可同时持有
//   .withWLock(lambda)  →  lambda 风格，自动获取/释放写锁
//   .withRLock(lambda)  →  lambda 风格，自动获取/释放读锁
//
// 默认底层锁是 std::shared_mutex（读写锁），允许多读单写，比 mutex 更高效。
// 你也可以指定其他锁类型：Synchronized<T, std::mutex> 或自定义锁。
//
// 在 Facebook，Synchronized<T> 是共享可变状态的标准写法，几乎完全取代了
// 裸 mutex + 数据的组合。
// =============================================================================

#include <folly/Synchronized.h>
#include <glog/logging.h>

#include <iostream>
#include <string>
#include <thread>
#include <vector>

// -----------------------------------------------------------------------------
// 示例 1：最基本的写锁用法
// wlock() 返回 LockedPtr，通过 -> 或 * 访问内部数据，离开作用域自动释放锁。
// -----------------------------------------------------------------------------
void example_basic_wlock() {
    std::cout << "\n=== 示例 1: wlock() 基础写锁 ===\n";

    folly::Synchronized<int> counter{0};

    // 多个线程并发递增
    std::vector<std::thread> threads;
    for (int i = 0; i < 10; ++i) {
        threads.emplace_back([&counter]() {
            for (int j = 0; j < 1000; ++j) {
                // wlock() 返回 LockedPtr<int>，作用域结束自动解锁
                auto locked = counter.wlock();
                *locked += 1;
                // locked 析构 → 写锁释放
            }
        });
    }

    for (auto& t : threads) t.join();

    // 读取最终值：rlock() 获取共享读锁
    std::cout << "  10 线程各递增 1000 次，最终值: " << *counter.rlock()
              << "（期望 10000）\n";
}

// -----------------------------------------------------------------------------
// 示例 2：读写锁——多读单写
// rlock() 允许多个线程同时持有读锁；wlock() 是独占的，必须等所有读锁释放。
// -----------------------------------------------------------------------------
void example_rlock_wlock() {
    std::cout << "\n=== 示例 2: rlock() 多读单写 ===\n";

    folly::Synchronized<std::string> shared_str{"hello"};

    // 3 个读线程并发读取
    std::vector<std::thread> readers;
    for (int i = 0; i < 3; ++i) {
        readers.emplace_back([&shared_str, i]() {
            auto locked = shared_str.rlock();  // 共享读锁，不阻塞其他读者
            std::cout << "  读者 " << i << " 读到: " << *locked << "\n";
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            // locked 析构 → 读锁释放
        });
    }

    for (auto& t : readers) t.join();

    // 写者独占写锁
    {
        auto locked = shared_str.wlock();
        *locked = "hello folly";
        std::cout << "  写者更新为: " << *locked << "\n";
    }

    std::cout << "  最终值: " << *shared_str.rlock() << "\n";
}

// -----------------------------------------------------------------------------
// 示例 3：withWLock / withRLock — lambda 风格
// 比手动 wlock()/rlock() 更简洁，适合简短的临界区。
// -----------------------------------------------------------------------------
void example_with_lock() {
    std::cout << "\n=== 示例 3: withWLock / withRLock lambda 风格 ===\n";

    struct Config {
        std::string host = "localhost";
        int port = 8080;
        bool debug = false;
    };

    folly::Synchronized<Config> config;

    // withWLock 传入 lambda，参数是解锁后的 Config 引用
    config.withWLock([](Config& c) {
        c.host = "prod.example.com";
        c.port = 443;
        c.debug = false;
    });

    // withRLock 传入 lambda，参数是 const Config 引用
    config.withRLock([](const Config& c) {
        std::cout << "  host=" << c.host
                  << " port=" << c.port
                  << " debug=" << c.debug << "\n";
    });

    // withWLock 可以有返回值
    auto old_port = config.withWLock([](Config& c) {
        auto prev = c.port;
        c.port = 9090;
        return prev;
    });
    std::cout << "  旧 port: " << old_port
              << "，新 port: " << config.rlock()->port << "\n";
}

// -----------------------------------------------------------------------------
// 示例 4：保护复杂数据结构
// Synchronized<T> 对任意 T 都有效，包括 vector、map、自定义结构体。
// -----------------------------------------------------------------------------
void example_complex_data() {
    std::cout << "\n=== 示例 4: 保护 vector<string> ===\n";

    folly::Synchronized<std::vector<std::string>> log_entries;

    // 多线程并发写入日志
    std::vector<std::thread> writers;
    for (int i = 0; i < 5; ++i) {
        writers.emplace_back([&log_entries, i]() {
            log_entries.withWLock([i](std::vector<std::string>& log) {
                log.push_back("entry from thread " + std::to_string(i));
            });
        });
    }
    for (auto& t : writers) t.join();

    // 读取所有条目
    log_entries.withRLock([](const std::vector<std::string>& log) {
        std::cout << "  日志条目数: " << log.size() << "\n";
        for (const auto& entry : log) {
            std::cout << "    " << entry << "\n";
        }
    });
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "==========================================\n";
    std::cout << "  Chapter 03: Synchronized — Basic        \n";
    std::cout << "==========================================\n";

    example_basic_wlock();
    example_rlock_wlock();
    example_with_lock();
    example_complex_data();

    std::cout << "\n完成。运行 ch03_advanced 查看升级锁和高级用法。\n";
    return 0;
}
