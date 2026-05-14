# Chapter 08 — folly::EventBase 事件循环

`folly::EventBase` 是对 libevent 的 C++ 封装，提供单线程事件循环、毫秒级定时器和线程安全的跨线程任务投递，是 Folly 异步 IO 体系的核心驱动器。

## 为什么需要它？

Linux epoll 虽然性能远胜 select，但 API 极度底层：需要手动管理 fd 注册（`epoll_ctl`）、处理边缘触发的读空逻辑、实现定时器堆（timerfd 或 timespec），多个关注点混在同一个 event loop 里代码迅速变成意大利面。libevent 抹平了 epoll / kqueue / IOCP 的跨平台差异，而 `folly::EventBase` 在此之上提供了 C++ 友好的接口：事件注册、定时器、以及跨线程任务投递原语，开发者无需直接接触底层系统调用。

`EventBase` 是严格单线程的——所有回调都在调用 `loop()` / `loopForever()` 的那个线程上执行，无需锁保护。`runInEventBaseThread(fn)` 是跨线程与 EventBase 通信的标准方式，它将任务投递到 EventBase 所在线程的队列，线程安全。`runAfterDelay(fn, ms)` 提供简单的一次性延迟，底层由 libevent 定时器实现，精度受限于 OS 调度，但对网络超时场景足够用。

在 Facebook 生产系统中，Thrift 服务器（ThriftServer）为每个 IO 线程分配一个 EventBase，网络连接的读写、连接超时检测、Keep-Alive 定时器都跑在该线程上，避免锁竞争。业务逻辑通过 `runInEventBaseThread` 或 Executor 跨越线程边界向 IO 线程投递"写响应"任务，让单个 Thrift 进程以极少线程数处理数万并发连接。

## 示例内容

- `loop()` 驱动一次性事件：注册定时器后调用 `loop()` 处理完所有待办事件后返回
- `loopForever()` + `terminateLoopSoon()`：后台 IO 线程的典型启停模式
- `runInEventBaseThread(fn)`：从外部线程安全地向 EventBase 投递任务
- `runAfterDelay(fn, ms)`：一次性延迟回调，模拟连接超时检测
- `AsyncTimeout` 子类化：可取消、可重置、有状态的定时器实现
- `AsyncTimeout::make(eb, fn)` 工厂方法：不需要子类的匿名一次性定时器

## 核心 API

- `EventBase::loop()` — 处理所有当前待办事件后返回
- `EventBase::loopForever()` — 持续运行直到 `terminateLoopSoon()` 被调用
- `EventBase::terminateLoopSoon()` — 线程安全地请求 loop 退出
- `EventBase::runInEventBaseThread(fn)` — 跨线程投递任务（线程安全）
- `EventBase::runAfterDelay(fn, ms)` — 延迟 ms 毫秒后在 EventBase 线程执行 fn
- `AsyncTimeout::scheduleTimeout(ms)` — 激活定时器
- `AsyncTimeout::cancelTimeout()` — 取消定时器
- `AsyncTimeout::make(eb, fn)` — 工厂方法，创建匿名一次性定时器

## 运行

```bash
cd build
make ch08_eventbase
./chapter_08_eventbase/ch08_eventbase
```

## 关键收获

- EventBase 是严格单线程的，回调中不需要加锁；线程安全的跨线程通信只能通过 `runInEventBaseThread`
- `loop()` 和 `loopForever()` 适用于不同场景：前者用于测试或批量处理，后者用于持久运行的 IO 线程
- `runAfterDelay` 不保证精确时间，OS 调度延迟会影响触发时机，不适合高精度时序场景
- `AsyncTimeout` 支持取消和重置，是生产代码中实现超时检测的推荐方式，比 `runAfterDelay` 更可控
- Facebook Thrift 的"一个 IO 线程一个 EventBase"架构是理解高并发服务设计的经典范式，核心在于无锁单线程模型加跨线程任务投递
