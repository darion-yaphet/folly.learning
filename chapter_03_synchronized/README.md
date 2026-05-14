# Chapter 03 — Synchronized

`folly::Synchronized<T>` 将数据与保护它的锁绑定为不可分割的类型，通过编译器强制"不加锁就无法访问"。

## 为什么需要它？

`std::mutex` 有一个根本性设计缺陷：锁和被保护的数据是分离的。它们之间的关联只存在于程序员的脑子里，编译器无法强制执行。大型代码库中，新增一条访问路径时忘记加锁、或者加了错误的锁，极难通过代码审查发现，只有在高并发时偶发。Facebook 内部统计，超过 30% 的并发 bug 属于"忘记加锁"这类。

`Synchronized<T>` 将数据和锁封装成一个类型，任何访问都必须经过 `.wlock()` / `.rlock()` 或 `.withWLock()` / `.withRLock()` 接口，RAII 自动管理锁的生命周期。不经过这些接口就无法拿到内部数据的引用，编译器在类型系统层面堵死了"忘记加锁"的可能性。

底层锁可以通过第二个模板参数替换：默认 `std::shared_mutex`（支持多读单写），也可以指定 `std::mutex`（纯互斥）或 `folly::SpinLock`（极短临界区）。这让同一套接口适应从高读写比缓存到简单计数器的各种场景。

## 文件说明

| 文件 | 内容摘要 |
|------|---------|
| `basic.cpp` | `Synchronized` 基础用法：读写锁获取、lambda 风格访问、与裸 mutex 的对比 |
| `advanced.cpp` | 先读后写的 double-check 模式、自定义锁类型（`SpinLock`）、与 Future 组合的并发访问 |
| `pitfalls.cpp` | 三个高频陷阱：嵌套锁死锁、持锁期间执行耗时操作、从 `LockedPtr` 中泄漏内部引用 |

## 核心 API

- `Synchronized<T>` — 将数据 T 与默认 `std::shared_mutex` 绑定
- `Synchronized<T, MutexType>` — 指定底层锁类型
- `.wlock()` — 获取写锁（独占），返回 `LockedPtr`，离开作用域自动释放
- `.rlock()` — 获取读锁（共享），多个读者可同时持有
- `.withWLock(lambda)` — lambda 风格写锁，自动传入对内部数据的引用
- `.withRLock(lambda)` — lambda 风格读锁
- `folly::SpinLock` — 自旋锁，低争用下比 mutex 快 3-5 倍，适合保护极短临界区

## 运行

```bash
cd build
make ch03_basic ch03_advanced ch03_pitfalls
./chapter_03_synchronized/ch03_basic
./chapter_03_synchronized/ch03_advanced
./chapter_03_synchronized/ch03_pitfalls
```

## 关键收获

- `Synchronized<T>` 的锁是不可重入的，在已持锁作用域内再次尝试获取同一对象的锁会立即死锁——辅助函数若内部加锁，调用方绝不能在持锁时调用它
- "先读检查，再写入"模式必须在写锁内做二次检查（double-check），rlock 释放到 wlock 获取之间有窗口，另一个线程可能已完成写入
- 持锁期间不要做 IO、网络调用或任何耗时操作，否则锁竞争会阻塞所有其他读写者
- `LockedPtr` 的生命周期就是锁的持有时间，不要将其内部数据的引用或指针传出 LockedPtr 的作用域
- `SpinLock` 高争用时 CPU 空转开销反而超过 mutex，只适合临界区极短（纳秒级）且线程数不多的场景
