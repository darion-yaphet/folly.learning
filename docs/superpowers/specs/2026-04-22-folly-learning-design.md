# Folly Learning Project — Design Spec

**Date:** 2026-04-22  
**Status:** Approved  
**Audience:** 完全新手，有 C++ 基础，第一次接触 Folly

---

## 学习理念

**核心目标：理解设计意图，而非仅会用 API。**

Folly 代码质量极高，每一个设计决策背后都有充分的工程理由。学习 Folly 的正确姿势不是背 API，
而是理解：`std` 在哪里力不从心、Folly 做了什么权衡、这个设计在大规模并发系统里解决了什么真实问题。

**`std` 对比风格：每个模块开头有一段丰富的说明**，覆盖：
- `std` 的局限或缺失
- Folly 的设计决策和取舍
- 在 Facebook/Meta 规模下这个设计的实际意义

不需要并排代码对比，叙述性说明即可，但要有深度（2–4 段），不能一两句话带过。

---

## 目标

1. 系统性深度学习 Folly 核心模块（ch01–06），每个模块覆盖 basic → advanced → pitfalls
2. 广度扩展至常用周边模块（ch07–12）
3. 构建综合小型应用（`app/`），将多个模块串联成真实场景

---

## 项目结构

```
folly.learning/
├── CMakeLists.txt
├── cmake/
│   └── folly_helpers.cmake
├── chapter_01_future_promise/
│   ├── CMakeLists.txt
│   ├── basic.cpp
│   ├── advanced.cpp
│   └── pitfalls.cpp
├── chapter_02_executor/
│   ├── CMakeLists.txt
│   ├── basic.cpp
│   ├── advanced.cpp
│   └── pitfalls.cpp
├── chapter_03_synchronized/
│   ├── CMakeLists.txt
│   ├── basic.cpp
│   ├── advanced.cpp
│   └── pitfalls.cpp
├── chapter_04_concurrent_containers/
│   ├── CMakeLists.txt
│   ├── basic.cpp
│   ├── advanced.cpp
│   └── pitfalls.cpp
├── chapter_05_dynamic_json/
│   ├── CMakeLists.txt
│   ├── basic.cpp
│   ├── advanced.cpp
│   └── pitfalls.cpp
├── chapter_06_try_expected/
│   ├── CMakeLists.txt
│   ├── basic.cpp
│   ├── advanced.cpp
│   └── pitfalls.cpp
├── chapter_07_iobuf/
├── chapter_08_eventbase/
├── chapter_09_fibers/
├── chapter_10_format_string/
├── chapter_11_logging/
├── chapter_12_benchmark/
└── app/
    ├── CMakeLists.txt
    ├── task_scheduler/
    └── kv_cache/
```

---

## 各章节详细内容

### 深度核心（ch01–06）

#### Chapter 01 — Future / Promise

| 文件 | 内容 |
|------|------|
| `basic.cpp` | `folly::Promise<T>` 创建、`folly::Future<T>` 获取值、`.get()` 阻塞等待 |
| `advanced.cpp` | `SemiFuture`、`.thenValue()` 链式调用、`collectAll` / `collectAny`、异常在链中传播 |
| `pitfalls.cpp` | executor 未绑定导致 hang、then 后 move 语义陷阱、Future 析构时的行为 |

#### Chapter 02 — Executor

| 文件 | 内容 |
|------|------|
| `basic.cpp` | `ThreadPoolExecutor` 创建、`add()` 提交任务、等待完成 |
| `advanced.cpp` | `IOThreadPoolExecutor`、`.via(executor)` 切换执行线程、与 Future 组合 |
| `pitfalls.cpp` | 忘记 join/stop、任务逃逸（executor 销毁后任务仍在跑）、线程数设置 |

#### Chapter 03 — Synchronized

| 文件 | 内容 |
|------|------|
| `basic.cpp` | `folly::Synchronized<T>` 包装共享数据、`.wlock()` / `.rlock()` RAII 锁 |
| `advanced.cpp` | 升级锁（读→写）、`withWLock` lambda 风格、与 `std::mutex` 对比 |
| `pitfalls.cpp` | 嵌套锁死锁、锁粒度过大影响并发度、锁持有期间做 IO |

#### Chapter 04 — Concurrent Containers

| 文件 | 内容 |
|------|------|
| `basic.cpp` | `ConcurrentHashMap<K,V>` 增删改查，并发安全 CRUD |
| `advanced.cpp` | `MPMCQueue<T>` 多生产者多消费者、blocking vs tryEnqueue/tryDequeue |
| `pitfalls.cpp` | 迭代器在并发修改下失效、初始容量估算不足的性能影响 |

#### Chapter 05 — dynamic / JSON

| 文件 | 内容 |
|------|------|
| `basic.cpp` | `folly::dynamic` 构建对象/数组、`folly::parseJson`、`folly::toJson` |
| `advanced.cpp` | 嵌套结构访问、类型检查 `isString/isInt`、JSON → 结构体映射 |
| `pitfalls.cpp` | 类型不匹配抛异常、null 未检查、大 JSON 的内存开销 |

#### Chapter 06 — Try / Expected

| 文件 | 内容 |
|------|------|
| `basic.cpp` | `folly::Try<T>` 包装可能抛异常的值、`.hasValue()` / `.hasException()` |
| `advanced.cpp` | `folly::Expected<T, E>` 无异常错误处理、与 Future 的 `.then()` 配合 |
| `pitfalls.cpp` | 忘记检查 Try 状态直接取值、Expected 的 Error 类型设计 |

---

### 广度扩展（ch07–12）

| Chapter | 模块 | 重点内容 |
|---------|------|---------|
| 07 | IOBuf | 零拷贝 buffer 链、`IOBufQueue`、适合网络/序列化场景 |
| 08 | EventBase | 事件循环、`runInEventBaseThread`、`AsyncTimeout` 定时器 |
| 09 | Fibers | `FiberManager` + `Task`，协程式并发，避免回调地狱 |
| 10 | Format/String | `folly::format`、`sformat`、`StringPiece` 零拷贝字符串视图 |
| 11 | Logging | `XLOG` / `FOLLY_LOG` 宏、日志级别、`LoggerDB` 配置 |
| 12 | Benchmark | `BENCHMARK` 宏、`BenchmarkRunner`、与 `std` 实现对比基准 |

---

## 综合应用 `app/`

### task_scheduler — 异步任务调度器

**使用组件：** Future/Promise（ch01）+ Executor（ch02）+ MPMCQueue（ch04）  
**功能：**
- 任务提交：接受带优先级的异步任务
- 并发执行：线程池执行，Future 跟踪结果
- 结果收集：`collectAll` 等待批量任务完成

### kv_cache — 并发 KV 缓存

**使用组件：** Synchronized（ch03）+ ConcurrentHashMap（ch04）+ dynamic/JSON（ch05）+ Try（ch06）  
**功能：**
- 线程安全的 Get/Set/Delete
- TTL 过期自动清理
- JSON 序列化缓存内容导出

---

## 构建方式

- **编译器：** Clang 或 GCC，C++17
- **构建系统：** CMake 3.16+
- **依赖：** Folly（通过系统包管理器或 vcpkg 安装）
- **每个 chapter 独立可执行**，互不依赖
- 根 `CMakeLists.txt` 通过 `add_subdirectory` 统一管理

---

## 学习路径建议

```
ch01 → ch02 → ch03 → ch04 → ch05 → ch06
                                        ↓
                                    app/ (综合应用)
                                        ↓
                             ch07 → ch08 → ch09 → ch10 → ch11 → ch12
```

先跑通 ch01–06，再做 app/，最后按兴趣扩展广度章节。

---

## 实现优先级

| 阶段 | 内容 | 状态 |
|------|------|------|
| Phase 1 | CMake 构建基础骨架 + ch01 全部 | 待实现 |
| Phase 2 | ch02 – ch04 | 待实现 |
| Phase 3 | ch05 – ch06 + app/ | 待实现 |
| Phase 4 | ch07 – ch12 广度扩展 | 待实现 |
