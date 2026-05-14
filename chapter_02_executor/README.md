# Chapter 02 — Executor

Folly Executor 将"提交任务"与"在哪里执行"解耦，让 CPU 密集型和 IO 密集型任务各归其位。

## 为什么需要它？

`std::thread` 是单次使用的原语：创建线程、执行任务、线程退出。在 Linux 上创建一个线程需要约 10μs 的系统调用开销并分配 8MB 虚拟内存栈，高 QPS 场景下线程创建本身就会成为瓶颈。更根本的问题是缺乏背压机制——负载过高时无限创建线程会耗尽内存或压垮调度器。

Folly Executor 的核心抽象只有一个方法：`virtual void add(Func) = 0`。这个极简接口让 Future、Fiber、EventBase 等所有组件都能与任意 Executor 无缝协作，上层代码只关心"提交任务"，不关心具体执行细节。

`CPUThreadPoolExecutor` 针对 CPU 密集型任务，线程数默认为 2 倍 CPU 核数，任务队列有界提供背压。`IOThreadPoolExecutor` 每个线程内置一个 EventBase 事件循环，通过 epoll/kqueue 高效复用，任务数可以远超线程数。混用两种线程池——IO 层接收请求，通过 `.via(cpu_executor)` 切换到 CPU 池处理业务逻辑——是 Facebook 内部服务的标准架构。

## 文件说明

| 文件 | 内容摘要 |
|------|---------|
| `basic.cpp` | `CPUThreadPoolExecutor` 基础用法：任务提交、线程数配置、与 `Future::via()` 结合 |
| `advanced.cpp` | `IOThreadPoolExecutor` 用法、CPU/IO 线程池混用模式、`via()` 深度用法与多级切换 |
| `pitfalls.cpp` | 三个高频陷阱：忘记 `join()` 导致任务未完成、lambda 捕获悬空引用、线程池类型选错 |

## 核心 API

- `CPUThreadPoolExecutor(numThreads)` — 创建 CPU 线程池，适合计算密集型任务
- `IOThreadPoolExecutor(numThreads)` — 创建 IO 线程池，每线程一个 EventBase
- `executor->add(func)` — 向线程池提交任务（Executor 基础接口）
- `executor->getPoolStats()` — 获取线程池统计信息（活跃线程、待处理任务数等）
- `Future::via(executor)` — 将 continuation 绑定到指定 Executor，返回新 Future
- `executor->join()` — 阻塞等待所有已提交任务完成后再析构

## 运行

```bash
cd build
make ch02_basic ch02_advanced ch02_pitfalls
./chapter_02_executor/ch02_basic
./chapter_02_executor/ch02_advanced
./chapter_02_executor/ch02_pitfalls
```

## 关键收获

- Executor 析构时调用 `stop()` 是非阻塞的，不等待正在执行的任务；依赖任务副作用时必须显式调用 `join()`
- Lambda 捕获栈变量引用后，若 Executor 析构晚于捕获对象，访问悬空引用是 UB；优先用值捕获或 `shared_ptr`
- CPU 密集型任务放 `CPUThreadPoolExecutor`（线程数 ≈ 核数），IO 密集型放 `IOThreadPoolExecutor`；混用会让两类任务都性能不佳
- `.via()` 不只是"切线程"，它将所有后续 continuation 都绑定到目标 Executor，是控制异步流水线执行位置的核心机制
- `IOThreadPoolExecutor` 的每个线程内置 EventBase，不要在其上提交长时 CPU 计算任务，否则会阻塞该线程上的所有 IO 事件处理
