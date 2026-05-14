// =============================================================================
// chapter_08_eventbase/eventbase.cpp
// 主题：folly::EventBase 事件循环与异步定时器
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  为什么直接用 select/epoll 很痛苦？                                       │
// └─────────────────────────────────────────────────────────────────────────┘
//
// Linux 的 epoll 虽然在性能上远胜 select，但其 API 设计极度底层：你需要手动
// 维护 fd 的注册（epoll_ctl）、处理 EPOLLET 边缘触发的读空逻辑、在回调里区分
// 可读/可写/错误事件，还要自己实现定时器堆（timerfd 或 timespec）。多个关注点
// 混在一个 event loop 里，代码很快变成意大利面。libevent 对 epoll/kqueue/IOCP
// 做了跨平台抽象，folly 在 libevent 之上又封装了 C++ 友好的接口，提供更高层的
// 事件注册、定时器、以及跨线程任务投递原语。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  EventBase：单线程事件循环与 runInEventBaseThread                         │
// └─────────────────────────────────────────────────────────────────────────┘
//
// folly::EventBase 封装一个 libevent event_base，是严格单线程的：所有回调都在
// 调用 loop()/loopForever() 的那个线程上执行，无需锁保护。
//
//   - loop()：处理所有当前待办事件后返回，适合"注册好事件再驱动一轮"的模式。
//   - loopForever()：持续运行直到 terminateLoopSoon() 被调用，适合后台 IO 线程。
//   - runInEventBaseThread(fn)：将 fn 投递到 EventBase 所在线程的任务队列，
//     线程安全，是跨线程与 EventBase 通信的标准方式。
//   - runAfterDelay(fn, ms)：在 ms 毫秒后在 EventBase 线程调用 fn，底层用
//     libevent 的定时器实现，精度受限于 OS 调度，但对网络超时场景足够。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  AsyncTimeout：面向对象的定时器回调                                       │
// └─────────────────────────────────────────────────────────────────────────┘
//
// runAfterDelay 适合简单的一次性延迟，但如果需要可取消、可重置、或者有状态的
// 定时器，folly::AsyncTimeout 更合适。继承 AsyncTimeout 并重写 timeoutExpired()，
// 调用 scheduleTimeout(ms) 激活定时器，cancelTimeout() 取消。
// AsyncTimeout::make(eb, fn) 是工厂方法，不需要子类，适合匿名一次性定时器。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  Facebook 实战：Thrift IO 线程                                            │
// └─────────────────────────────────────────────────────────────────────────┘
//
// Facebook 的 Thrift 服务器（ThriftServer）为每个 IO 线程分配一个 EventBase。
// 网络连接的读写、连接超时检测、Keep-Alive 定时器都跑在该线程的 EventBase 上，
// 避免了锁竞争。业务逻辑通过 runInEventBaseThread 或 Executor 跨越线程边界，
// 向 IO 线程投递"写响应"任务。这种架构让单个 Thrift 进程能以极少的线程数
// 处理数万并发连接，是 Facebook 服务高密度部署的基础。
// =============================================================================

#include <folly/io/async/AsyncTimeout.h>
#include <folly/io/async/EventBase.h>
#include <glog/logging.h>

#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>

// -----------------------------------------------------------------------------
// 示例 1：runAfterDelay — 延迟执行任务
// loop() 在没有更多待处理事件时自动退出，不需要手动 terminateLoopSoon()。
// 这是"注册若干定时任务，然后驱动 EventBase 直到所有任务完成"的标准模式。
// -----------------------------------------------------------------------------
void example_run_in_eventbase_thread() {
    std::cout << "\n=== 示例 1: runAfterDelay + loop() ===\n";

    folly::EventBase evb;

    // 记录 loop 开始时间，用于验证延迟
    auto t0 = std::chrono::steady_clock::now();

    // 在 50ms 后执行第一个任务
    evb.runAfterDelay([&t0]() {
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        std::cout << "  [+" << elapsed << "ms] 任务 A 执行\n";
    }, 50);

    // 在 120ms 后执行第二个任务
    evb.runAfterDelay([&t0]() {
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        std::cout << "  [+" << elapsed << "ms] 任务 B 执行\n";
    }, 120);

    std::cout << "  开始 loop()，等待定时任务...\n";
    // loop() 会驱动 libevent 直到没有更多待处理事件（定时器全部触发）后返回
    evb.loop();
    std::cout << "  loop() 返回，所有定时任务已执行\n";
}

// -----------------------------------------------------------------------------
// 示例 2：AsyncTimeout — 面向对象的有状态定时器
// 继承 AsyncTimeout 并重写 timeoutExpired()，可以在回调里访问成员变量，
// 也可以在回调里重新 scheduleTimeout() 实现重复定时器。
// -----------------------------------------------------------------------------

// 自定义定时器类：每次触发时递减计数器，归零后不再重调度
class CountdownTimer : public folly::AsyncTimeout {
  public:
    // AsyncTimeout 需要与一个 EventBase 绑定
    CountdownTimer(folly::EventBase* evb, int count)
        : folly::AsyncTimeout(evb), remaining_(count) {}

    void timeoutExpired() noexcept override {
        std::cout << "  倒计时剩余: " << --remaining_ << "\n";
        if (remaining_ > 0) {
            // 重新调度，实现重复定时器（间隔 30ms）
            scheduleTimeout(30);
        } else {
            std::cout << "  倒计时结束\n";
        }
    }

  private:
    int remaining_;
};

void example_async_timeout() {
    std::cout << "\n=== 示例 2: AsyncTimeout 有状态定时器 ===\n";

    folly::EventBase evb;

    // 创建并激活定时器，从 3 开始倒计时，每 30ms 触发一次
    CountdownTimer timer(&evb, 3);
    timer.scheduleTimeout(30);  // 第一次触发在 30ms 后

    // loop() 驱动事件循环，直到没有更多事件（定时器全部完成，不再重调度）
    evb.loop();
    std::cout << "  loop() 返回\n";
}

// -----------------------------------------------------------------------------
// 示例 3：跨线程投递任务
// EventBase 运行在后台线程，主线程通过 runInEventBaseThread() 安全地投递任务。
// terminateLoopSoon() 让后台的 loopForever() 在当前事件处理完毕后退出。
// -----------------------------------------------------------------------------
void example_cross_thread_dispatch() {
    std::cout << "\n=== 示例 3: 跨线程任务投递 ===\n";

    folly::EventBase evb;
    std::atomic<int> counter{0};

    // 在后台线程启动 EventBase 的永久循环
    std::thread io_thread([&evb]() {
        std::cout << "  [IO线程] loopForever() 开始\n";
        evb.loopForever();
        std::cout << "  [IO线程] loopForever() 退出\n";
    });

    // 稍等后台线程启动
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    // 从主线程向 IO 线程的 EventBase 投递三个任务
    for (int i = 0; i < 3; ++i) {
        // runInEventBaseThread 是线程安全的；fn 将在 IO 线程上执行
        evb.runInEventBaseThread([i, &counter]() {
            ++counter;
            std::cout << "  [IO线程] 执行投递任务 " << i << "，counter=" << counter << "\n";
        });
    }

    // 等待任务有机会执行
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // 通知 EventBase 退出 loopForever()
    // terminateLoopSoon() 也是线程安全的
    evb.terminateLoopSoon();

    io_thread.join();
    std::cout << "  主线程：IO线程已退出，最终 counter=" << counter << "\n";
}

// =============================================================================
// main
// =============================================================================
int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "============================================\n";
    std::cout << "  Chapter 08: EventBase & AsyncTimeout      \n";
    std::cout << "============================================\n";

    example_run_in_eventbase_thread();
    example_async_timeout();
    example_cross_thread_dispatch();

    std::cout << "\n完成。\n";
    return 0;
}
