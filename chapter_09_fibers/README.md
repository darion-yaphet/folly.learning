# Chapter 09 — FiberManager

用户态协程调度器，让异步代码以同步风格书写，彻底告别回调地狱。

## 为什么需要它？

传统异步编程依赖回调（callback）：每一层 IO 等待都需要嵌套一个回调函数，
错误处理逻辑随之散落各处，代码层级迅速膨胀。即便引入 Future/Promise 链式调用，
多步异步逻辑读起来仍然不直观，与人脑习惯的顺序思维相悖。

C++20 引入了 `std::coroutine`，从语言层面提供了协程原语，但它只是机制，
不包含调度器。开发者需要自行对接事件循环，并确保与已有异步设施兼容，成本较高。

Folly FiberManager 通过 `getFiberManager(evb)` 直接绑定到 EventBase，
天然与 Folly 的 Future/Promise、AsyncSocket、Thrift 等异步设施集成。
每个 fiber 有独立栈（默认 4 KB），调用 `folly::fibers::await()` 时主动挂起，
将线程让给其他 fiber，无需系统调用，上下文切换开销极低。
Facebook 的 Thrift 服务端大量使用 FiberManager，handler 代码以同步风格调用下游 RPC，
底层挂起与恢复完全透明，在保持高并发吞吐的同时大幅降低了代码复杂度。

## 示例内容

- `example_basic_fibers()` — 绑定 FiberManager 到 EventBase，调度两个 fiber 并发运行
- `example_fiber_await()` — 演示 await() 挂起点：fiber 主动让出线程，条件满足后恢复
- `example_fiber_promise()` — fiber 与 Folly Promise 协作，模拟异步 IO 完成回调

## 核心 API

`folly::fibers::getFiberManager(evb)` — 获取与 EventBase 绑定的 FiberManager 单例  
`FiberManager::addTask(func)` — 向调度器提交一个 fiber 任务  
`folly::fibers::await(func)` — 在 fiber 内挂起，等待 func 中的条件满足后恢复  
`evb.loop()` — 驱动事件循环直到所有 fiber 完成  

## 运行

```bash
cd build
make ch09_fibers
./chapter_09_fibers/ch09_fibers
```

## 关键收获

- FiberManager 是协作式调度：fiber 必须主动调用 `await()` 才会让出 CPU，不会被抢占
- 每个 fiber 的栈默认仅 4 KB，可通过 `FiberManager::Options` 调整，适合大规模并发场景
- `await()` 与系统调用无关，上下文切换发生在用户态，开销远低于线程切换
- 与 `std::coroutine` 的核心区别：FiberManager 已深度集成 Folly 异步生态，无需自建调度器
- Facebook 生产实践：Thrift handler 线程以 fiber 承载每个 RPC 请求，同步写法即高并发
