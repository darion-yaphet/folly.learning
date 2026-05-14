# Chapter 01 — Future / Promise

`std::future` 只能阻塞等待，folly::Future 让异步结果可以像函数一样组合和流转。

## 为什么需要它？

`std::future` 解决了线程间传递结果的基本问题，但拿到 future 后唯一能做的就是调用 `.get()` 阻塞等待。想在结果到达后继续处理，只能另起线程或手写回调，代码要么充斥阻塞调用，要么退化成回调地狱。

`folly::Future` 引入了 `.thenValue() / .thenError() / .ensure()` 等链式 API，异步逻辑可以声明式地串联成流水线。异常沿链自动传播，在任意位置用 `.thenError()` 捕获，不打断链的其余节点。

Folly 还区分了 `SemiFuture`（未绑定 Executor）和 `Future`（已绑定 Executor）。库函数返回 `SemiFuture`，让调用方通过 `.via()` 自行决定执行线程，彻底避免了"库内线程池"与"业务线程池"混用的问题。

## 文件说明

| 文件 | 内容摘要 |
|------|---------|
| `basic.cpp` | Promise 创建、Future 获取、同步等待；对比 `std::future` 的局限 |
| `advanced.cpp` | `SemiFuture` 与 `Future` 的区别、`.via()` 绑定 Executor、`collectAll` / `collectAny` 并发组合 |
| `pitfalls.cpp` | 三个高频陷阱：无 Executor 导致 continuation 同步执行引发死锁、Promise 析构前未 setValue 触发 BrokenPromise、多次 `.get()` 的未定义行为 |

## 核心 API

- `folly::Promise<T>` — 结果的写入端，通过 `.setValue()` / `.setException()` 设置值
- `Promise::getFuture()` — 获取对应的 Future，只能调用一次
- `Future::thenValue(F)` — 正常路径的 continuation，前一步成功时用值调用 F
- `Future::thenError(F)` — 异常路径的 continuation，捕获并可选择恢复
- `Future::ensure(F)` — 无论成功/失败都执行，不改变链的值（类似 finally）
- `SemiFuture::via(executor)` — 绑定 Executor，返回可链式调用的 `Future`
- `folly::collectAll(futures)` — 等待所有 Future 完成，收集全部结果
- `folly::collectAny(futures)` — 等待任意一个 Future 完成，返回最先到达的结果

## 运行

```bash
cd build
make ch01_basic ch01_advanced ch01_pitfalls
./chapter_01_future_promise/ch01_basic
./chapter_01_future_promise/ch01_advanced
./chapter_01_future_promise/ch01_pitfalls
```

## 关键收获

- `SemiFuture` 是库接口的正确返回类型，强制调用方显式绑定 Executor，避免隐式线程依赖
- 没有绑定 Executor 的 `Future`，continuation 在设置值的线程上同步执行，持锁时调用 `.setValue()` 会死锁
- 异常在链中自动"跳过"正常节点，只有 `.thenError()` 才会处理它，这让错误处理路径和正常路径完全分离
- `Promise` 析构前必须设置值或异常，否则所有等待方收到 `BrokenPromise` 异常
- `collectAll` 等待全部完成（结果中可含异常），`collectAny` 只要第一个到达即可，选型取决于业务对失败的容忍度
