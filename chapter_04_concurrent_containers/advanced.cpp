// =============================================================================
// chapter_04_concurrent_containers/advanced.cpp
// 主题：folly::MPMCQueue — 多生产者多消费者无锁队列
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  为什么需要 MPMCQueue？std::queue 的局限                                  │
// └─────────────────────────────────────────────────────────────────────────┘
//
// std::queue 是非线程安全的，多线程场景下通常需要配合 mutex 使用。
// 这带来了几个问题：
//
// 1. 生产者和消费者互相阻塞
//    每次 push/pop 都需要独占锁，生产者和消费者无法真正并行。
//    在"4 生产者 + 4 消费者"的场景下，8 个线程竞争一把锁，吞吐量
//    和单线程几乎没有区别。
//
// 2. 唤醒风暴（Thundering Herd）
//    使用 condition_variable 时，每次 push 都要 notify_all，
//    唤醒所有消费者线程，大部分线程发现队列为空后再次睡眠，
//    造成大量无效的上下文切换。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  MPMCQueue 的设计                                                         │
// └─────────────────────────────────────────────────────────────────────────┘
//
// folly::MPMCQueue<T> 是一个有界的多生产者多消费者无锁队列，基于经典的
// "ticket-based" 算法实现：
//
// - 每个槽位有一个 sequence number，生产者和消费者通过 CAS 原子操作
//   竞争对应的槽位，无需全局锁
// - 队列有界（创建时指定容量），这是设计决策：有界队列能提供背压机制
//   （生产者速度超过消费者时，enqueue 会阻塞而不是无限增长内存）
// - 支持 blocking（等待） 和 non-blocking（立即返回成功/失败）两种模式
//
// 性能：在 16 核机器上，MPMCQueue 在多线程场景下比 mutex+queue 快 10-20 倍。
// Facebook 在 Thrift 服务的请求队列、日志 pipeline 中大量使用。
// =============================================================================

#include <folly/MPMCQueue.h>
#include <folly/executors/CPUThreadPoolExecutor.h>
#include <folly/futures/Future.h>
#include <glog/logging.h>

#include <atomic>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

// -----------------------------------------------------------------------------
// 示例 1：基本的 blocking enqueue/dequeue
// -----------------------------------------------------------------------------
void example_basic_mpmc() {
    std::cout << "\n=== 示例 1: MPMCQueue 基础 blocking 操作 ===\n";

    // 容量为 32 的有界队列
    folly::MPMCQueue<int> queue(32);

    // 生产者线程
    std::thread producer([&queue]() {
        for (int i = 0; i < 10; ++i) {
            queue.blockingWrite(i);  // 队列满时阻塞
            std::cout << "  生产: " << i << "\n";
        }
        queue.blockingWrite(-1);  // 哨兵值，通知消费者结束
    });

    // 消费者线程
    std::thread consumer([&queue]() {
        while (true) {
            int val;
            queue.blockingRead(val);  // 队列空时阻塞
            if (val == -1) break;
            std::cout << "  消费: " << val << "\n";
        }
    });

    producer.join();
    consumer.join();
    std::cout << "  队列最终大小: " << queue.size() << "\n";
}

// -----------------------------------------------------------------------------
// 示例 2：tryWrite / tryRead — 非阻塞操作
// 立即返回成功或失败，适合不能阻塞的实时任务。
// -----------------------------------------------------------------------------
void example_non_blocking() {
    std::cout << "\n=== 示例 2: tryWrite / tryRead 非阻塞 ===\n";

    folly::MPMCQueue<std::string> queue(4);  // 容量仅 4

    // 尝试写入（不阻塞）
    int written = 0;
    for (int i = 0; i < 8; ++i) {
        bool ok = queue.write("item_" + std::to_string(i));
        if (ok) {
            ++written;
        } else {
            std::cout << "  tryWrite item_" << i << " 失败（队列已满）\n";
        }
    }
    std::cout << "  成功写入: " << written << " 个（队列容量 4）\n";

    // 尝试读取
    std::string val;
    int read = 0;
    while (queue.read(val)) {
        std::cout << "  tryRead: " << val << "\n";
        ++read;
    }
    std::cout << "  tryRead 读取失败（队列为空），共读 " << read << " 个\n";
}

// -----------------------------------------------------------------------------
// 示例 3：多生产者多消费者 — 标准 pipeline 模式
// 4 个生产者 + 4 个消费者，测试并发吞吐。
// -----------------------------------------------------------------------------
void example_multi_producer_consumer() {
    std::cout << "\n=== 示例 3: 多生产者多消费者 pipeline ===\n";

    constexpr int kProducers = 4;
    constexpr int kConsumers = 4;
    constexpr int kItemsPerProducer = 1000;
    constexpr int kTotal = kProducers * kItemsPerProducer;

    folly::MPMCQueue<int> queue(128);
    std::atomic<int> consumed{0};
    std::atomic<int> sum{0};

    auto start = std::chrono::steady_clock::now();

    // 启动消费者
    std::vector<std::thread> consumers;
    for (int c = 0; c < kConsumers; ++c) {
        consumers.emplace_back([&queue, &consumed, &sum]() {
            int val;
            while (true) {
                queue.blockingRead(val);
                if (val == -1) {
                    // 重新放回一个哨兵，让其他消费者也能退出
                    queue.blockingWrite(-1);
                    break;
                }
                sum.fetch_add(val, std::memory_order_relaxed);
                consumed.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    // 启动生产者
    std::vector<std::thread> producers;
    for (int p = 0; p < kProducers; ++p) {
        producers.emplace_back([&queue, p]() {
            for (int i = 0; i < kItemsPerProducer; ++i) {
                queue.blockingWrite(p * kItemsPerProducer + i);
            }
        });
    }

    for (auto& t : producers) t.join();
    queue.blockingWrite(-1);  // 发送结束哨兵
    for (auto& t : consumers) t.join();

    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();

    std::cout << "  消费总数: " << consumed << "（期望 " << kTotal << "）\n";
    // 0+1+...+(kTotal-1) = kTotal*(kTotal-1)/2
    int expected_sum = kTotal * (kTotal - 1) / 2;
    std::cout << "  sum = " << sum << "（期望 " << expected_sum << "）\n";
    std::cout << "  耗时: " << elapsed << "ms，吞吐: "
              << kTotal * 1000 / (elapsed + 1) << " ops/s\n";
}

// -----------------------------------------------------------------------------
// 示例 4：MPMCQueue 作为 Future 任务调度的中间层
// 生产者提交带 Promise 的任务，消费者执行并设置值。
// -----------------------------------------------------------------------------
void example_task_queue() {
    std::cout << "\n=== 示例 4: MPMCQueue 作为任务队列 ===\n";

    struct Task {
        int input;
        folly::Promise<int> promise;
    };

    folly::MPMCQueue<Task*> task_queue(32);
    std::atomic<bool> stop{false};

    // 工作线程：消费任务队列
    std::thread worker([&task_queue, &stop]() {
        while (!stop.load(std::memory_order_acquire)) {
            Task* task = nullptr;
            if (task_queue.read(task) && task) {
                task->promise.setValue(task->input * task->input);
                delete task;
            } else {
                std::this_thread::yield();
            }
        }
        // 处理剩余任务
        Task* task = nullptr;
        while (task_queue.read(task) && task) {
            task->promise.setValue(task->input * task->input);
            delete task;
        }
    });

    // 提交 5 个任务，每个返回一个 Future
    std::vector<folly::Future<int>> futures;
    for (int i = 1; i <= 5; ++i) {
        auto* task = new Task{i, {}};
        futures.push_back(task->promise.getFuture());
        task_queue.blockingWrite(task);
    }

    // 等待所有结果
    auto results = folly::collectAll(futures.begin(), futures.end()).get();
    stop.store(true, std::memory_order_release);
    worker.join();

    for (size_t i = 0; i < results.size(); ++i) {
        std::cout << "  " << (i + 1) << "² = " << results[i].value() << "\n";
    }
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "================================================\n";
    std::cout << "  Chapter 04: Concurrent Containers — Advanced  \n";
    std::cout << "================================================\n";

    example_basic_mpmc();
    example_non_blocking();
    example_multi_producer_consumer();
    example_task_queue();

    std::cout << "\n完成。运行 ch04_pitfalls 了解并发容器常见陷阱。\n";
    return 0;
}
