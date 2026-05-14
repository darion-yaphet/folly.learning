# folly.learning

系统性学习 [Facebook Folly](https://github.com/facebook/folly) 核心模块的 C++20 示例项目。

**学习理念**：理解设计意图，而非仅会用 API。每个模块开头都有深度说明，覆盖 `std` 的局限、Folly 的设计决策与取舍、以及在 Facebook/Meta 规模下的实际意义。

---

## 项目结构

```
folly.learning/
├── chapter_01_future_promise/   # Future / Promise
├── chapter_02_executor/         # Executor 线程池
├── chapter_03_synchronized/     # Synchronized<T> 锁封装
├── chapter_04_concurrent_containers/  # ConcurrentHashMap + MPMCQueue
├── chapter_05_dynamic_json/     # dynamic / JSON
├── chapter_06_try_expected/     # Try<T> / Expected<T,E>
├── chapter_07_iobuf/            # IOBuf 零拷贝缓冲区
├── chapter_08_eventbase/        # EventBase 事件循环
├── chapter_09_fibers/           # FiberManager 协程
├── chapter_10_format_string/    # sformat / StringPiece / Conv
├── chapter_11_logging/          # XLOG 分层日志
├── chapter_12_benchmark/        # Benchmark 微基准
└── app/
    ├── task_scheduler/          # 综合应用：带优先级的异步任务调度器
    └── kv_cache/                # 综合应用：并发 KV 缓存
```

深度核心章节（ch01–06）每章包含三个文件：`basic.cpp` → `advanced.cpp` → `pitfalls.cpp`。广度扩展章节（ch07–12）各一个示例文件。

---

## 环境要求

| 依赖 | 版本 |
|------|------|
| 编译器 | Clang 15+ 或 GCC 12+，需支持 C++20 |
| CMake | 3.16+ |
| Folly | 通过 Homebrew 安装（macOS）或系统包管理器 |
| glog / gflags | 随 Folly 一同安装 |

macOS 安装：

```bash
brew install folly
```

---

## 构建与运行

```bash
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Debug
make -j$(nproc)
```

运行单个示例：

```bash
./chapter_01_future_promise/ch01_basic
./chapter_01_future_promise/ch01_advanced
./chapter_01_future_promise/ch01_pitfalls
```

运行综合应用：

```bash
./app/app_task_scheduler
./app/app_kv_cache
```

---

## 各章内容

### ch01 — Future / Promise

`std::future` 不可组合、没有 Executor 概念、异常处理笨拙。Folly 重新设计了 Future/Promise，提供链式调用、Executor 感知和统一的错误传播。

| 文件 | 内容 |
|------|------|
| `basic.cpp` | Promise 创建与值传递、makeFuture、异常传递、isReady() |
| `advanced.cpp` | SemiFuture、thenValue 链式调用、collectAll / collectAny、异常在链中传播 |
| `pitfalls.cpp` | 无 Executor 的 continuation 执行位置、Future move-only 语义、BrokenPromise |

### ch02 — Executor

`std::thread` 是一次性原语，缺乏背压机制和任务类型区分。Folly Executor 以 `add(Func)` 为核心接口，与 Future 体系无缝协作。

| 文件 | 内容 |
|------|------|
| `basic.cpp` | CPUThreadPoolExecutor、add()、getPoolStats()、setNumThreads() |
| `advanced.cpp` | IOThreadPoolExecutor、via() 跨 Executor 切换、collectAll / collectAny |
| `pitfalls.cpp` | 忘记 join()、任务逃逸/悬空引用、线程数与 CPU 密集型任务的关系（实测） |

### ch03 — Synchronized\<T\>

`std::mutex` 将锁与数据分离，编译器无法强制访问规范。`Synchronized<T>` 把锁和数据绑定为一个类型，不加锁就无法访问数据。

| 文件 | 内容 |
|------|------|
| `basic.cpp` | wlock() / rlock()、withWLock / withRLock lambda 风格 |
| `advanced.cpp` | double-check 先读后写模式、SpinLock、条件变量、Future 异步聚合 |
| `pitfalls.cpp` | 嵌套锁死锁、持锁期间耗时操作（6x 性能差实测）、LockedPtr 作用域控制 |

### ch04 — Concurrent Containers

`Synchronized<unordered_map>` 全局单锁，高并发下是瓶颈。`ConcurrentHashMap` 分段锁无锁读；`MPMCQueue` ticket-based 无锁多生产者多消费者队列。

| 文件 | 内容 |
|------|------|
| `basic.cpp` | ConcurrentHashMap CRUD、insert_if_absent 原子插入、弱一致迭代器 |
| `advanced.cpp` | MPMCQueue blocking / tryWrite、多生产多消费 pipeline、任务队列模式 |
| `pitfalls.cpp` | 迭代器弱一致性陷阱、队列容量不足与背压监控、初始容量对 rehash 的影响 |

### ch05 — dynamic / JSON

Folly `dynamic` 是 JSON 的 C++ 内存表示，持有 6 种 JSON 类型。`parseJson` / `toJson` 无需预定义 schema 即可处理任意 JSON 结构。

| 文件 | 内容 |
|------|------|
| `basic.cpp` | 构造各种类型、array/object、parseJson / toPrettyJson、遍历 |
| `advanced.cpp` | 类型检查、getDefault 安全取值、dynamic↔struct 双向映射 |
| `pitfalls.cpp` | TypeError / null 未检查、operator[] 插入陷阱、`asDouble` vs `getDouble`、大 JSON 内存策略 |

### ch06 — Try / Expected

`Try<T>` 持有"值或异常"，是 Future 链内部的结果容器。`Expected<T,E>` 是无异常的轻量错误处理，错误类型在签名中可见。

| 文件 | 内容 |
|------|------|
| `basic.cpp` | Try 构造、makeTryWith、collectAll 返回 vector\<Try\>、value() 重新抛出 |
| `advanced.cpp` | Expected\<T,E\> 手动短路链、thenError 恢复与降级、Try↔Expected 互转 |
| `pitfalls.cpp` | 不检查直接 value()、Error 类型设计原则（enum vs string）、thenError 作用域 |

### ch07 — IOBuf

三分区缓冲区（headroom / data / tailroom）+ 双向链表 chain，实现零拷贝协议栈。Facebook Thrift / Proxygen 的网络帧缓冲标准。

`iobuf.cpp`：create/write/append、链式 IOBuf、clone 写时复制、IOBufQueue 追加与 split 消费。

### ch08 — EventBase

单线程事件循环，每个 IO 线程一个 EventBase。`runInEventBaseThread` 实现跨线程安全投递；`AsyncTimeout` 管理定时器生命周期。

`eventbase.cpp`：runAfterDelay + loop()、AsyncTimeout 倒计时、跨线程任务投递。

### ch09 — Fibers

用户态协程调度器，`getFiberManager(evb)` 绑定 EventBase。`await()` 挂起当前 fiber，FiberManager 切换到其他 fiber，无系统调用。1000 个 fiber 仅需 3ms 和 ~4MB 栈内存。

`fibers.cpp`：addTask 基础调度、Promise/await 挂起唤醒、1000 fiber 轻量级实测。

### ch10 — Format / StringPiece / Conv

`sformat` 类型安全格式化；`StringPiece` 零拷贝字符串视图（`std::string_view` 的 Folly 前身）；`to<T>` / `tryTo<T>` 带溢出检测的类型转换。

`format_string.cpp`：sformat 宽度/精度/对齐/进制、StringPiece subpiece/split、to/tryTo 转换与错误处理。

### ch11 — XLOG

以 `__FILE__` 为天然类别的层次化日志。运行时通过 `LoggerDB::setLevel` 按前缀独立控制级别；`XLOG_EVERY_N` 限流高频路径。

`logging.cpp`：XLOG 基础级别、XLOG_IF / XLOG_EVERY_N、XLOGF 格式化、运行时级别切换。

### ch12 — Benchmark

`BENCHMARK(name, n)` 注册基准，`BENCHMARK_RELATIVE` 对比相对吞吐，`doNotOptimizeAway` 防止编译器消除计算，`runBenchmarks()` 打印对齐结果表。

**实测结果**（Apple M 系列）：

| 对比 | 结果 |
|------|------|
| `vector::reserve` vs 无 reserve | reserve 快 **1.68x** |
| `string +=` vs `sformat` | += 快 **7.7x**（格式化有解析开销） |
| `StringPiece::find` vs `string::find` | 相当（标准库已高度优化） |

---

## 综合应用

### app/task_scheduler — 带优先级的异步任务调度器

**组件**：MPMCQueue（提交）+ CPUThreadPoolExecutor（执行）+ Future/Promise（追踪）+ collectAll（聚合）+ Try（错误处理）

- 任务通过 `MPMCQueue` 提交，非阻塞（tryWrite），队列满时立即返回失败 Future
- 工作线程从队列取任务，在线程池执行，通过 `Promise::setValue` 通知完成
- `collectAll` 等待所有任务，统计成功/失败数量（task_7 故意失败演示 Try）

### app/kv_cache — 并发 KV 缓存

**组件**：ConcurrentHashMap（主存储）+ Synchronized（统计）+ TTL 过期 + dynamic JSON 导出 + 后台清理线程

- Get/Set/Delete 线程安全，返回 `Try<string>`
- TTL 支持毫秒级精度，后台线程定期扫描清理过期条目
- `dump()` 将所有有效条目序列化为 JSON

---

## 学习路径

```
ch01 → ch02 → ch03 → ch04 → ch05 → ch06
                                        ↓
                                    app/ 综合应用
                                        ↓
                             ch07 → ch08 → ch09 → ch10 → ch11 → ch12
```

ch01–06 深度优先，夯实并发异步基础；app/ 串联所学；ch07–12 按兴趣扩展广度。
