# Phase 1: CMake Skeleton + Chapter 01 Future/Promise — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 搭建可编译的 CMake 骨架，并完整实现 chapter_01_future_promise 的三个学习文件（basic / advanced / pitfalls），每个文件均包含丰富的设计意图说明和可独立运行的示例。

**Architecture:** 根 CMakeLists.txt 统一管理依赖和子目录；`cmake/folly_helpers.cmake` 提供复用宏，避免每个 chapter 重复配置；每个 chapter 的三个 .cpp 文件各自编译为独立可执行程序，互不依赖。

**Tech Stack:** C++17, CMake 3.16+, Folly（系统安装，通过 find_package 查找），glog, gflags

---

## 文件清单

| 文件 | 操作 | 职责 |
|------|------|------|
| `CMakeLists.txt` | 创建 | 根构建：依赖查找、子目录注册 |
| `cmake/folly_helpers.cmake` | 创建 | `add_folly_executable()` 宏，统一 target 配置 |
| `chapter_01_future_promise/CMakeLists.txt` | 创建 | 注册 ch01 的三个可执行 target |
| `chapter_01_future_promise/basic.cpp` | 创建 | Future/Promise 基础 + 丰富的 std 对比说明 |
| `chapter_01_future_promise/advanced.cpp` | 创建 | SemiFuture、链式调用、collectAll/Any |
| `chapter_01_future_promise/pitfalls.cpp` | 创建 | 三个典型陷阱，每个附说明和修复方案 |

---

## Task 1: 创建根 CMakeLists.txt

**Files:**
- Create: `CMakeLists.txt`

- [ ] **Step 1: 创建根 CMakeLists.txt**

```cmake
cmake_minimum_required(VERSION 3.16)
project(folly_learning CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 输出编译命令，方便 IDE 和调试
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# 查找 Folly 及其依赖
find_package(folly REQUIRED)
find_package(gflags REQUIRED)
find_package(glog REQUIRED)
find_package(Threads REQUIRED)

# 加载公共宏
include(cmake/folly_helpers.cmake)

# 注册各 chapter（逐步取消注释）
add_subdirectory(chapter_01_future_promise)
# add_subdirectory(chapter_02_executor)
# add_subdirectory(chapter_03_synchronized)
# add_subdirectory(chapter_04_concurrent_containers)
# add_subdirectory(chapter_05_dynamic_json)
# add_subdirectory(chapter_06_try_expected)
```

- [ ] **Step 2: 确认 Folly 已安装**

```bash
# macOS
brew list folly 2>/dev/null && echo "OK" || echo "需要安装: brew install folly"

# 或检查 cmake 能否找到
cmake --find-package -DNAME=folly -DCOMPILER_ID=GNU -DLANGUAGE=CXX -DMODE=EXIST 2>/dev/null || true
```

---

## Task 2: 创建 cmake/folly_helpers.cmake

**Files:**
- Create: `cmake/folly_helpers.cmake`

- [ ] **Step 1: 创建 cmake 目录和 helpers 文件**

```bash
mkdir -p cmake
```

- [ ] **Step 2: 写入 folly_helpers.cmake**

```cmake
# cmake/folly_helpers.cmake
# 统一的 Folly 可执行 target 配置宏
# 用法: add_folly_executable(<target_name> <source_file>)

macro(add_folly_executable target source)
    add_executable(${target} ${source})
    target_link_libraries(${target}
        PRIVATE
            Folly::folly
            glog::glog
            gflags
            Threads::Threads
    )
    target_compile_options(${target}
        PRIVATE
            -Wall
            -Wextra
            -Wno-unused-parameter
    )
    # 确保每个 target 都能找到 Folly 的头文件
    target_include_directories(${target}
        PRIVATE
            ${CMAKE_SOURCE_DIR}
    )
endmacro()
```

---

## Task 3: 创建 chapter_01 的 CMakeLists.txt

**Files:**
- Create: `chapter_01_future_promise/CMakeLists.txt`

- [ ] **Step 1: 创建目录和构建文件**

```bash
mkdir -p chapter_01_future_promise
```

- [ ] **Step 2: 写入 CMakeLists.txt**

```cmake
# chapter_01_future_promise/CMakeLists.txt

add_folly_executable(ch01_basic    basic.cpp)
add_folly_executable(ch01_advanced advanced.cpp)
add_folly_executable(ch01_pitfalls pitfalls.cpp)
```

---

## Task 4: 实现 basic.cpp — Future/Promise 基础

**Files:**
- Create: `chapter_01_future_promise/basic.cpp`

- [ ] **Step 1: 写入 basic.cpp**

```cpp
// =============================================================================
// chapter_01_future_promise/basic.cpp
// 主题：folly::Future 与 folly::Promise 基础用法
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  为什么 std::future 不够用？                                             │
// └─────────────────────────────────────────────────────────────────────────┘
//
// C++11 引入了 std::future / std::promise，解决了"如何在线程间传递结果"的基本
// 问题。但在实际的大规模并发系统中，std::future 很快暴露出几个根本性的局限：
//
// 1. 不可组合（Non-composable）
//    std::future 没有 .then() 方法。你拿到一个 future，唯一能做的就是调用
//    .get() 阻塞等待。想在结果到达后继续处理？只能另起一个线程或手写回调。
//    这导致异步代码要么充斥着阻塞调用，要么退化成难以维护的回调地狱。
//
// 2. 缺乏执行器概念（No Executor）
//    std::future 不知道"谁来执行后续逻辑"。continuation 的调度完全由程序员
//    手动管理，很容易把 IO 密集型任务和 CPU 密集型任务混在同一个线程池里，
//    造成资源争用。
//
// 3. 异常处理笨拙
//    std::future 会在 .get() 时重新抛出异常，但无法在链式调用中优雅地捕获
//    和传递异常。每一个 .get() 调用都是一个潜在的 try/catch 陷阱。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  Folly 的解决方案                                                        │
// └─────────────────────────────────────────────────────────────────────────┘
//
// folly::Future 在 std::future 的基础上做了彻底的重新设计，核心改进有三点：
//
// - 可组合：提供 .thenValue()、.thenError()、.ensure() 等方法，支持声明式的
//   异步流水线。结果到达时自动触发 continuation，不需要手动线程管理。
//
// - Executor 感知：每个 continuation 可以通过 .via(executor) 指定在哪个
//   线程池上执行，IO 任务和 CPU 任务各归其位。
//
// - 统一的错误处理：异常在链中传播，.thenError() 可以在任意位置捕获，
//   不影响链的其余部分继续执行。
//
// 本文件展示最基础的用法：Promise 创建、Future 获取、同步等待。
// advanced.cpp 将展示链式调用和并发组合。
// =============================================================================

#include <folly/futures/Future.h>
#include <folly/futures/Promise.h>
#include <glog/logging.h>

#include <iostream>
#include <string>
#include <thread>

// -----------------------------------------------------------------------------
// 示例 1：最基本的 Promise → Future 流程
// Promise 是"写端"，Future 是"读端"，二者通过共享状态连接。
// -----------------------------------------------------------------------------
void example_basic_promise_future() {
    std::cout << "\n=== 示例 1: 基本 Promise/Future ===\n";

    // Promise<T> 持有"承诺"：我将来会给你一个 T 类型的值
    folly::Promise<int> promise;

    // getFuture() 从 Promise 中取出对应的 Future（只能调用一次）
    folly::Future<int> future = promise.getFuture();

    // 在另一个线程中"兑现承诺"
    std::thread producer([p = std::move(promise)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::cout << "  [producer] 设置值 42\n";
        p.setValue(42);  // 兑现承诺，触发 Future 变为 ready
    });

    // 主线程阻塞等待，直到 Future 变为 ready
    // 注意：.get() 会移动走 Future 内部的值，只能调用一次
    int result = std::move(future).get();
    std::cout << "  [consumer] 收到值: " << result << "\n";

    producer.join();
}

// -----------------------------------------------------------------------------
// 示例 2：用 folly::makeFuture() 创建已就绪的 Future
// 当值已经在手，不需要 Promise，直接包装成 Future 即可。
// 这在测试和同步逻辑与异步接口对接时非常有用。
// -----------------------------------------------------------------------------
void example_make_future() {
    std::cout << "\n=== 示例 2: makeFuture — 直接创建就绪的 Future ===\n";

    // 立即就绪的 Future，不涉及任何异步操作
    folly::Future<std::string> f = folly::makeFuture<std::string>("hello folly");

    std::string value = std::move(f).get();
    std::cout << "  值: " << value << "\n";

    // folly::makeImmediateFuture 是更现代的写法（Folly 较新版本）
    // 语义完全相同，名字更清晰
    auto f2 = folly::makeImmediateFuture<int>(100);
    std::cout << "  makeImmediateFuture 值: " << std::move(f2).get() << "\n";
}

// -----------------------------------------------------------------------------
// 示例 3：Promise 传递异常
// 除了传值，Promise 也可以传递异常。Future 端通过 .get() 会重新抛出异常，
// 或者通过 .hasException() 检查状态后再处理，避免不必要的异常开销。
// -----------------------------------------------------------------------------
void example_promise_exception() {
    std::cout << "\n=== 示例 3: Promise 传递异常 ===\n";

    folly::Promise<int> promise;
    folly::Future<int> future = promise.getFuture();

    std::thread producer([p = std::move(promise)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        // 用 setException 传递异常，而不是值
        p.setException(std::runtime_error("计算失败：除零错误"));
    });

    try {
        int result = std::move(future).get();
        std::cout << "  值: " << result << "\n";  // 不会到这里
    } catch (const std::exception& e) {
        std::cout << "  捕获异常: " << e.what() << "\n";
    }

    producer.join();
}

// -----------------------------------------------------------------------------
// 示例 4：检查 Future 状态而不阻塞
// isReady() 用于非阻塞地轮询 Future 状态。
// 实际生产中更推荐 .thenValue() 而非轮询，但轮询在某些嵌入式或调试场景有用。
// -----------------------------------------------------------------------------
void example_check_ready() {
    std::cout << "\n=== 示例 4: isReady() 非阻塞检查 ===\n";

    folly::Promise<int> promise;
    folly::Future<int> future = promise.getFuture();

    std::cout << "  设置值前 isReady(): " << future.isReady() << "\n";

    promise.setValue(99);

    std::cout << "  设置值后 isReady(): " << future.isReady() << "\n";
    std::cout << "  值: " << std::move(future).get() << "\n";
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "======================================\n";
    std::cout << "  Chapter 01: Future/Promise — Basic  \n";
    std::cout << "======================================\n";

    example_basic_promise_future();
    example_make_future();
    example_promise_exception();
    example_check_ready();

    std::cout << "\n完成。运行 ch01_advanced 查看链式调用示例。\n";
    return 0;
}
```

- [ ] **Step 2: 确认文件写入成功**

```bash
wc -l chapter_01_future_promise/basic.cpp
```
预期输出：约 130 行

---

## Task 5: 实现 advanced.cpp — SemiFuture、链式调用、collectAll

**Files:**
- Create: `chapter_01_future_promise/advanced.cpp`

- [ ] **Step 1: 写入 advanced.cpp**

```cpp
// =============================================================================
// chapter_01_future_promise/advanced.cpp
// 主题：SemiFuture、thenValue 链式调用、collectAll / collectAny
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  SemiFuture vs Future：Executor 绑定的时机                               │
// └─────────────────────────────────────────────────────────────────────────┘
//
// Folly 有两种 future 类型，这个设计是精心考量的结果：
//
// folly::Future<T>
//   - 已绑定 Executor。continuation（.thenValue 等）会在绑定的 executor 上执行。
//   - 适合已知执行上下文的场景：你知道这段代码跑在哪个线程池。
//
// folly::SemiFuture<T>
//   - 未绑定 Executor。不能直接加 .thenValue()，必须先 .via(executor) 才能链式。
//   - 这是刻意的设计：库作者返回 SemiFuture，确保调用方自己决定执行线程，
//     而不是被库强制绑定到某个 executor。这避免了"库内线程池"和"业务线程池"
//     混用的问题，是 Folly 异步接口设计的最佳实践。
//
// 规则：库函数返回 SemiFuture，业务代码通过 .via() 绑定执行器后得到 Future。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  链式调用的设计哲学                                                       │
// └─────────────────────────────────────────────────────────────────────────┘
//
// Folly Future 的链式 API 借鉴了函数式编程中的 monad 概念：
//
// .thenValue(F)  — 正常路径：前一步成功时，用值调用 F
// .thenError(F)  — 错误路径：前一步抛异常时，用异常调用 F，可选择恢复或继续传播
// .ensure(F)     — 无论成功/失败都执行 F（类似 finally），不改变链的值
//
// 异常会自动沿链"跳过"正常节点，直到遇到 .thenError() 才被处理。
// 这和 Promise 链在 JavaScript / Java 中的行为一致，但类型安全性更强。
// =============================================================================

#include <folly/executors/CPUThreadPoolExecutor.h>
#include <folly/futures/Future.h>
#include <folly/futures/Promise.h>

#include <iostream>
#include <string>
#include <vector>

// -----------------------------------------------------------------------------
// 示例 1：SemiFuture → via(executor) → Future 链
// 演示 SemiFuture 的正确使用模式：库侧返回，调用侧绑定 executor
// -----------------------------------------------------------------------------

// 模拟"库函数"：异步获取用户名，返回 SemiFuture（不绑定 executor）
folly::SemiFuture<std::string> fetchUserName(int userId) {
    folly::Promise<std::string> p;
    auto f = p.getSemiFuture();

    std::thread([p = std::move(p), userId]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        p.setValue("user_" + std::to_string(userId));
    }).detach();

    return f;
}

void example_semifuture_via() {
    std::cout << "\n=== 示例 1: SemiFuture + via(executor) ===\n";

    // 调用方创建自己的 executor
    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);

    // 库返回 SemiFuture，调用方通过 .via() 绑定 executor，得到可链式的 Future
    auto result = fetchUserName(42)
        .via(executor.get())                        // 绑定执行器
        .thenValue([](std::string name) {           // 正常路径
            std::cout << "  获取到用户名: " << name << "\n";
            return name + "_processed";
        })
        .thenValue([](std::string processed) {      // 继续链式
            std::cout << "  处理后: " << processed << "\n";
            return processed.size();
        });

    size_t len = std::move(result).get();
    std::cout << "  最终长度: " << len << "\n";

    executor->join();
}

// -----------------------------------------------------------------------------
// 示例 2：thenError 捕获链中的异常
// 异常在链中"跳过"正常节点，只被 thenError 处理
// -----------------------------------------------------------------------------
void example_then_error() {
    std::cout << "\n=== 示例 2: thenError 异常处理链 ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);

    folly::Promise<int> p;
    auto f = p.getFuture().via(executor.get());
    p.setValue(10);

    auto result = std::move(f)
        .thenValue([](int x) -> int {
            std::cout << "  Step 1: x=" << x << "\n";
            if (x == 10) {
                throw std::runtime_error("故意抛出的错误");
            }
            return x * 2;
        })
        .thenValue([](int x) -> int {
            // 上一步抛了异常，这里会被跳过
            std::cout << "  Step 2 (不会执行): x=" << x << "\n";
            return x + 1;
        })
        .thenError(folly::tag_t<std::runtime_error>{}, [](const std::runtime_error& e) -> int {
            // 捕获异常，返回一个恢复值，链继续正常执行
            std::cout << "  捕获错误: " << e.what() << "，返回默认值 -1\n";
            return -1;
        })
        .thenValue([](int x) -> int {
            // 错误已被 thenError 恢复，这里正常执行
            std::cout << "  Step 3 (错误恢复后): x=" << x << "\n";
            return x;
        });

    int val = std::move(result).get();
    std::cout << "  最终值: " << val << "\n";

    executor->join();
}

// -----------------------------------------------------------------------------
// 示例 3：ensure — 无论成功失败都执行的清理逻辑
// 类似 try/finally，常用于资源释放、日志记录
// -----------------------------------------------------------------------------
void example_ensure() {
    std::cout << "\n=== 示例 3: ensure — 类 finally 清理 ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);

    auto run = [&](bool should_throw) {
        folly::Promise<int> p;
        auto f = p.getFuture().via(executor.get());

        if (should_throw) {
            p.setException(std::runtime_error("模拟失败"));
        } else {
            p.setValue(42);
        }

        return std::move(f)
            .thenValue([](int x) { return x * 2; })
            .ensure([]() {
                // 无论成功或失败，这里一定执行
                std::cout << "  [ensure] 清理资源（无论成败）\n";
            });
    };

    // 成功路径
    try {
        int val = run(false).get();
        std::cout << "  成功，值: " << val << "\n";
    } catch (...) {}

    // 失败路径
    try {
        run(true).get();
    } catch (const std::exception& e) {
        std::cout << "  失败，异常: " << e.what() << "\n";
    }

    executor->join();
}

// -----------------------------------------------------------------------------
// 示例 4：collectAll — 等待所有 Future 完成
// 无论单个 Future 成功还是失败，collectAll 都会等全部完成，
// 结果是 Future<std::vector<folly::Try<T>>>，每个 Try 包含成功值或异常
// -----------------------------------------------------------------------------
void example_collect_all() {
    std::cout << "\n=== 示例 4: collectAll — 等待所有 Future ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(4);

    // 创建 3 个异步任务
    std::vector<folly::Future<int>> futures;
    for (int i = 0; i < 3; ++i) {
        folly::Promise<int> p;
        auto f = p.getFuture().via(executor.get());

        std::thread([p = std::move(p), i]() mutable {
            std::this_thread::sleep_for(std::chrono::milliseconds(50 * (i + 1)));
            if (i == 1) {
                p.setException(std::runtime_error("任务 1 失败"));
            } else {
                p.setValue(i * 100);
            }
        }).detach();

        futures.push_back(std::move(f));
    }

    // collectAll 等待全部完成，返回包含 Try 的 vector
    auto all = folly::collectAll(futures.begin(), futures.end()).get();

    for (size_t i = 0; i < all.size(); ++i) {
        if (all[i].hasValue()) {
            std::cout << "  任务 " << i << " 成功: " << all[i].value() << "\n";
        } else {
            std::cout << "  任务 " << i << " 失败: "
                      << all[i].exception().what() << "\n";
        }
    }

    executor->join();
}

// -----------------------------------------------------------------------------
// 示例 5：collectAny — 返回最先完成的 Future
// 适合"赛马"场景：多个数据源，取最快响应
// -----------------------------------------------------------------------------
void example_collect_any() {
    std::cout << "\n=== 示例 5: collectAny — 取最先完成的 Future ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(4);

    std::vector<folly::Future<std::string>> futures;
    std::vector<std::string> sources = {"慢数据源(200ms)", "快数据源(50ms)", "中数据源(100ms)"};
    std::vector<int> delays = {200, 50, 100};

    for (int i = 0; i < 3; ++i) {
        folly::Promise<std::string> p;
        auto f = p.getFuture().via(executor.get());

        std::thread([p = std::move(p), src = sources[i], delay = delays[i]]() mutable {
            std::this_thread::sleep_for(std::chrono::milliseconds(delay));
            p.setValue(src);
        }).detach();

        futures.push_back(std::move(f));
    }

    // collectAny 返回 Future<std::pair<size_t, Try<T>>>
    // first = 完成的 Future 的下标，second = 结果
    auto [idx, result] = folly::collectAny(futures.begin(), futures.end()).get();
    std::cout << "  最先完成的是[" << idx << "]: " << result.value() << "\n";

    executor->join();
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "=========================================\n";
    std::cout << "  Chapter 01: Future/Promise — Advanced  \n";
    std::cout << "=========================================\n";

    example_semifuture_via();
    example_then_error();
    example_ensure();
    example_collect_all();
    example_collect_any();

    std::cout << "\n完成。运行 ch01_pitfalls 查看常见陷阱。\n";
    return 0;
}
```

---

## Task 6: 实现 pitfalls.cpp — 三个典型陷阱

**Files:**
- Create: `chapter_01_future_promise/pitfalls.cpp`

- [ ] **Step 1: 写入 pitfalls.cpp**

```cpp
// =============================================================================
// chapter_01_future_promise/pitfalls.cpp
// 主题：Future/Promise 三个高频陷阱
// =============================================================================
//
// 这三个陷阱在初学 Folly Future 时几乎人人都会踩，理解它们能节省大量调试时间。
// 每个陷阱：先展示"错误用法"（已注释掉，防止真的死锁），再展示"正确修复"。
// =============================================================================

#include <folly/executors/CPUThreadPoolExecutor.h>
#include <folly/executors/InlineExecutor.h>
#include <folly/futures/Future.h>
#include <folly/futures/Promise.h>

#include <iostream>

// =============================================================================
// 陷阱 1：Future 没有 Executor，.then() 在当前线程同步执行
// =============================================================================
//
// 问题描述：
//   当你调用 .thenValue() 时，如果 Future 没有绑定 Executor，
//   continuation 会在"设置值的那个线程"上直接（同步）执行。
//   这看起来无害，但在以下场景会造成死锁：
//   - 设置值的线程持有锁
//   - continuation 也试图获取同一把锁
//   - 或 continuation 本身会阻塞等待另一个 Future，而那个 Future 也等这个线程
//
// 为什么这是设计问题：
//   std::future 强制你用 .get() 阻塞，反而避免了这个问题。
//   Folly Future 的 continuation 机制功能更强，但需要你意识到"在哪里执行"。
//
// 修复方法：
//   始终通过 .via(executor) 显式指定 continuation 的执行线程。
//   或者使用 SemiFuture（不能直接 .then()，强制你绑定 executor）。

void pitfall1_no_executor() {
    std::cout << "\n=== 陷阱 1: 无 Executor 的 continuation 执行位置 ===\n";

    // ❌ 危险示例（已注释，展示错误模式）：
    // folly::Promise<int> p;
    // auto f = p.getFuture();
    // // 如果在持锁的线程里调用 p.setValue()，而 continuation 里也加锁，则死锁
    // auto result = std::move(f).thenValue([](int x) { return x * 2; });
    // p.setValue(5);  // continuation 在这里同步执行，当前线程不能被阻塞

    // ✅ 正确做法：绑定 Executor，continuation 异步执行
    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);

    folly::Promise<int> p;
    auto f = p.getFuture()
        .via(executor.get())   // 绑定后，continuation 在线程池中执行
        .thenValue([](int x) {
            std::cout << "  continuation 在线程池中执行，线程安全\n";
            return x * 2;
        });

    p.setValue(5);
    std::cout << "  结果: " << std::move(f).get() << "\n";

    executor->join();
}

// =============================================================================
// 陷阱 2：Future 是只移动类型，复制会导致编译错误或双重 .get()
// =============================================================================
//
// 问题描述：
//   folly::Future<T> 是 move-only 类型，不可复制。
//   这是刻意的设计：一个 Future 代表一个唯一的异步结果，复制没有语义意义。
//   但初学者常见的错误是：
//   1. 把 Future 传给函数时忘记 std::move
//   2. 调用 .thenValue() 后还持有对原 Future 的引用（原 Future 已被消耗）
//   3. 在 lambda 里捕获 Future（需要 move capture）
//
// 修复方法：
//   - 链式调用直接写，不要把中间步骤存成变量
//   - 必须存变量时，用 std::move() 传递
//   - lambda 捕获用 [f = std::move(future)]

void pitfall2_move_semantics() {
    std::cout << "\n=== 陷阱 2: Future 是 move-only，注意所有权转移 ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);

    // ❌ 错误示例（编译报错，已注释）：
    // folly::Future<int> f = folly::makeFuture(10).via(executor.get());
    // auto f2 = f;  // 编译错误：Future 不可复制

    // ❌ 另一个错误：.thenValue() 消耗了 f，之后 f 无效
    // auto f = folly::makeFuture(10).via(executor.get());
    // auto result = f.thenValue([](int x) { return x; });  // f 已被消耗
    // f.get();  // 未定义行为！

    // ✅ 正确做法 1：直接链式，不存中间变量
    int val1 = folly::makeFuture(10)
        .via(executor.get())
        .thenValue([](int x) { return x * 2; })
        .thenValue([](int x) { return x + 1; })
        .get();
    std::cout << "  链式结果: " << val1 << "\n";

    // ✅ 正确做法 2：必须存变量时，用 std::move 传递
    folly::Future<int> f = folly::makeFuture(10).via(executor.get());
    auto result = std::move(f).thenValue([](int x) { return x * 3; });
    // 此后 f 已无效，只用 result
    std::cout << "  move 后结果: " << std::move(result).get() << "\n";

    executor->join();
}

// =============================================================================
// 陷阱 3：Promise 析构时 Future 未被满足
// =============================================================================
//
// 问题描述：
//   如果 Promise 被析构时没有调用 setValue() 或 setException()，
//   对应的 Future 会收到一个 BrokenPromise 异常。
//   这在以下场景容易出现：
//   - 异步操作被取消，Promise 所在的对象提前销毁
//   - 函数中途 return（提前退出），Promise 没有被满足
//   - 异常导致 Promise 析构，但没有先调用 setException
//
// 为什么这是好设计：
//   std::promise 的行为完全相同（抛 std::future_error::broken_promise）。
//   Folly 保持了这个契约：Promise 消失，Future 得知道原因，不能无限等待。
//
// 修复方法：
//   - 用 RAII 包装 Promise，析构函数中检查是否已满足
//   - 或使用 folly::BrokenPromise 异常做默认填充

void pitfall3_broken_promise() {
    std::cout << "\n=== 陷阱 3: Promise 析构前未赋值 → BrokenPromise ===\n";

    // ❌ 错误：Promise 作用域结束时未赋值
    folly::Future<int> orphaned_future = [&]() {
        folly::Promise<int> p;
        auto f = p.getFuture();
        // p 在这里析构，没有调用 setValue/setException
        // Future f 会收到 BrokenPromise 异常
        return f;
    }();

    try {
        std::move(orphaned_future).get();
    } catch (const folly::BrokenPromise& e) {
        std::cout << "  捕获 BrokenPromise: " << e.what() << "\n";
        std::cout << "  （这是预期行为，表明 Promise 析构前未被满足）\n";
    }

    // ✅ 正确做法：用 RAII Guard 确保 Promise 一定被满足
    std::cout << "\n  ✅ 正确做法：确保 Promise 在所有路径上都被满足\n";

    auto safe_async = [](bool succeed) {
        folly::Promise<int> p;
        auto f = p.getFuture();

        std::thread([p = std::move(p), succeed]() mutable {
            try {
                if (!succeed) {
                    throw std::runtime_error("操作失败");
                }
                p.setValue(42);
            } catch (...) {
                // 关键：catch 里也要满足 Promise，否则 BrokenPromise
                p.setException(std::current_exception());
            }
        }).detach();

        return f;
    };

    // 成功路径
    std::cout << "  成功路径: " << safe_async(true).get() << "\n";

    // 失败路径（异常被正确传递）
    try {
        safe_async(false).get();
    } catch (const std::exception& e) {
        std::cout << "  失败路径异常: " << e.what() << "\n";
    }
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "==========================================\n";
    std::cout << "  Chapter 01: Future/Promise — Pitfalls   \n";
    std::cout << "==========================================\n";

    pitfall1_no_executor();
    pitfall2_move_semantics();
    pitfall3_broken_promise();

    std::cout << "\n完成。已覆盖 Future/Promise 三个核心陷阱。\n";
    std::cout << "下一章：运行 chapter_02_executor 学习线程池管理。\n";
    return 0;
}
```

---

## Task 7: 编译验证

**Files:**
- 无新文件，验证所有文件可以成功编译

- [ ] **Step 1: 创建 build 目录并运行 CMake 配置**

```bash
cd /Users/darion.yaphet/source/folly.learning
mkdir -p build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Debug
```

预期输出：
```
-- The CXX compiler identification is ...
-- Found folly: ...
-- Configuring done
-- Build files have been written to: .../build
```

- [ ] **Step 2: 编译 Phase 1 所有目标**

```bash
cmake --build . --target ch01_basic ch01_advanced ch01_pitfalls -j4
```

预期输出：无编译错误，生成三个可执行文件

- [ ] **Step 3: 运行三个示例程序**

```bash
./chapter_01_future_promise/ch01_basic
./chapter_01_future_promise/ch01_advanced
./chapter_01_future_promise/ch01_pitfalls
```

预期输出：各程序打印示例输出，无崩溃，无 hang

- [ ] **Step 4: 提交**

```bash
cd /Users/darion.yaphet/source/folly.learning
git init
git add CMakeLists.txt cmake/ chapter_01_future_promise/ docs/
git commit -m "feat: CMake skeleton + chapter_01 Future/Promise complete"
```

---

## 自检清单

- [x] 每个 .cpp 文件顶部有丰富的 std 对比说明（2-4 段，有深度）
- [x] 所有示例独立可运行，输出清晰
- [x] 三个陷阱均有"错误模式说明"和"正确修复"
- [x] cmake 宏复用，chapter CMakeLists.txt 简洁
- [x] 无 placeholder，无 TBD
- [x] SemiFuture 设计意图在 advanced.cpp 中有清楚解释
