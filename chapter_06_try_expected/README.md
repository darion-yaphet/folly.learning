# Chapter 06 — folly::Try 与 folly::Expected

`folly::Try<T>` 和 `folly::Expected<T, E>` 是两种以"值"形式传递错误的容器，让失败路径在类型系统中可见，避免异常在不期望的地方传播。

## 为什么需要它？

C++ 异常在同步代码中工作良好，但在异步场景下暴露出明显缺陷：`std::future` 的异常只能在 `.get()` 时捕获，Future chain 里的错误处理逻辑分散。更重要的是，函数签名 `int parse(string)` 完全不告诉调用者它可能失败，调用者只有查文档或踩坑才知道需要 `try/catch`。性能敏感路径上，异常的栈展开开销是正常路径的数百倍，在高 QPS 服务中使用异常传递"预期"错误（如请求超时、key 不存在）会引起可观测的延迟波动。

`folly::Try<T>` 是持有"值或异常"的容器，是 `Future<T>` 的内部存储类型——`collectAll` 返回 `vector<Try<T>>`，正是因此才能对每个结果单独处理失败。`Try<T>` 让错误以值的形式在 Future chain 中流动，而不是通过栈展开跨越线程边界。

当错误类型已知且固定（如业务错误码 enum）、不涉及异步、且需要极低开销时，`folly::Expected<T, E>` 是更轻量的选择，接近 Rust 的 `Result<T, E>` 或 C++23 的 `std::expected<T, E>`。选择标准：与 Future 深度集成或错误类型来自外部时用 `Try`；错误类型固定且明确、性能敏感时用 `Expected`。

## 文件说明

| 文件 | 内容摘要 |
|------|---------|
| `basic.cpp` | 构造 Try 的成功与失败路径；`hasValue()` / `hasException()` 状态检查；`makeTryWith` 捕获 lambda 异常；与 Future collectAll 组合使用 |
| `advanced.cpp` | `folly::Expected<T, E>` 基础用法；自定义错误 enum；Future chain 中 `thenValue` / `thenError` 的错误传播语义 |
| `pitfalls.cpp` | 三个高频陷阱：不检查 Try 直接取值导致析构/回调中 terminate、Expected 错误分支未处理、thenError 吞掉异常后链式调用类型不匹配 |

## 核心 API

- `folly::Try<T>` — 持有 T 或 exception_wrapper 的容器
- `folly::makeTryWith(fn)` — 执行 fn，捕获所有异常并包装为 Try
- `try.hasValue() / hasException()` — 状态检查
- `try.value()` — 取值（持有异常时重新抛出）
- `try.exception()` — 取 exception_wrapper
- `folly::Expected<T, E>` — 持有 T 或 E 的轻量容器，E 为任意错误类型
- `folly::makeExpected<E>(val)` / `folly::makeUnexpected(err)` — 构造 Expected
- `expected.hasValue() / hasError()` — 状态检查
- `future.thenValue(fn)` / `future.thenError(fn)` — Future chain 中的成功/错误处理节点

## 运行

```bash
cd build
make ch06_basic ch06_advanced ch06_pitfalls
./chapter_06_try_expected/ch06_basic
./chapter_06_try_expected/ch06_advanced
./chapter_06_try_expected/ch06_pitfalls
```

## 关键收获

- `Try<T>` 是 `Future<T>` 的内部表示，理解 Try 是理解 Future 错误处理的前提
- 在析构函数或线程池 callback 中调用未检查的 `try.value()` 可能触发 `terminate()`，是最危险的陷阱
- 始终先调用 `hasValue()` 再取值，或使用 `try.value_or(default)` 提供安全默认值
- Future chain 中一旦某个 `thenValue` 抛异常，后续所有 `thenValue` 都被跳过直至 `thenError`，与同步 try/catch 语义一致
- 业务错误码场景优先选 `Expected<T, E>`：错误类型明确、无 exception 开销、签名自文档化
