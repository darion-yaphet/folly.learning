# Chapter 04 — Concurrent Containers

Folly 提供了专为高并发设计的容器，让多线程读写吞吐量随核数近线性扩展，而不是卡在单把全局锁上。

## 为什么需要它？

用 `Synchronized<std::unordered_map>` 保护 HashMap 简单可靠，但整个 map 共享一把锁。8 个线程竞争一把写锁，7 个都在等待，吞吐量不随核数增加。Facebook 内部基准显示，16 核机器上 80/20 读写混合场景下，`Synchronized<unordered_map>` 约 2M ops/s，而 `ConcurrentHashMap` 可达约 50M ops/s。

`ConcurrentHashMap` 通过细粒度分段锁和 hazard pointer 实现读操作无锁，写操作只锁住对应 bucket，不同 key 的操作几乎互不阻塞。为此做了有意识的取舍：迭代器是弱一致的（并发修改时不崩溃但可能看到旧值），并且去掉了 `operator[]`（避免"不存在则插入默认值"的隐式并发问题）。

`MPMCQueue` 用 ticket-based 无锁算法解决多生产者多消费者场景下 mutex+queue 的两大问题：生产者与消费者互相阻塞、`notify_all` 引发的唤醒风暴。有界设计是刻意的——队列满时生产者阻塞，提供天然的背压，避免消费者来不及处理时内存无限增长。

## 文件说明

| 文件 | 内容摘要 |
|------|---------|
| `basic.cpp` | `ConcurrentHashMap` 基础用法：`insert` / `assign` / `find` / `erase`，多线程并发读写对比 |
| `advanced.cpp` | `MPMCQueue` 的阻塞与非阻塞模式、多生产者多消费者 pipeline、与 Future 结合的异步队列模式 |
| `pitfalls.cpp` | 三个高频陷阱：迭代器弱一致性导致统计不准、MPMCQueue 满队列阻塞死锁、误用 `operator[]` |

## 核心 API

- `ConcurrentHashMap<K, V>` — 细粒度锁 HashMap，读操作无锁
- `.insert({k, v})` — 插入，key 已存在时返回 false，不覆盖
- `.assign(k, v)` — 插入或覆盖（upsert 语义）
- `.find(k)` — 查找，返回迭代器，不存在返回 `.cend()`
- `.erase(k)` — 删除指定 key
- `MPMCQueue<T>(capacity)` — 有界多生产者多消费者无锁队列
- `.blockingWrite(val)` — 阻塞写入，队列满时等待
- `.blockingRead(val)` — 阻塞读取，队列空时等待
- `.write(val)` — 非阻塞写入，队列满时立即返回 false
- `.read(val)` — 非阻塞读取，队列空时立即返回 false

## 运行

```bash
cd build
make ch04_basic ch04_advanced ch04_pitfalls
./chapter_04_concurrent_containers/ch04_basic
./chapter_04_concurrent_containers/ch04_advanced
./chapter_04_concurrent_containers/ch04_pitfalls
```

## 关键收获

- `ConcurrentHashMap` 迭代器并发修改下不会崩溃，但结果是弱一致的；需要精确快照时改用 `Synchronized<unordered_map>` 持读锁遍历
- `ConcurrentHashMap` 没有 `operator[]`，必须用 `insert` / `assign` / `find` 显式操作，这是防止隐式插入引发并发问题的设计决策
- `MPMCQueue` 是有界队列，容量必须在构建时确定；生产者速率长期超过消费者时 `blockingWrite` 会永久阻塞，需要配合超时版本或监控队列深度
- hazard pointer 让 `ConcurrentHashMap` 的读操作真正无锁，但被删除的节点不会立刻释放内存，高频删除场景需关注内存占用
- `MPMCQueue` 在单生产者单消费者场景下不如 `folly::ProducerConsumerQueue`（专为 SPSC 优化的无锁环形缓冲区），选型时需根据生产者/消费者数量决定
