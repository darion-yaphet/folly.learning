# Chapter 07 — folly::IOBuf 零拷贝缓冲区

`folly::IOBuf` 是一种链式、引用计数的缓冲区，通过指针操作替代 memcpy，为高吞吐网络代码提供零拷贝的数据管理原语。

## 为什么需要它？

`char` 数组、`std::vector<uint8_t>` 或 `std::string` 在高吞吐网络栈中代价昂贵：拼接数据帧需要 memcpy，截取消息头需要重新分配内存，协议栈每层（TLS、HTTP/2 framing、应用层序列化）各自持有一份数据副本，内存带宽迅速成为瓶颈。这些容器也不区分"已写入数据"和"预留空间"，网络代码无法直接表达"在缓冲区尾部写入 N 字节、告诉我下一段可写空间在哪里"这类操作。

`folly::IOBuf` 把一块堆内存分为三段：headroom（data 前的预留空间）、data（当前有效数据）、tailroom（尾部未使用空间）。协议栈在数据前加帧头时只需移动 `data_` 指针，无需 memcpy。多个 IOBuf 可组成双向链表 chain，表示逻辑连续但物理分散的缓冲区；`clone()` 实现写时复制，克隆出的 IOBuf 与原始共享底层内存（引用计数），修改时才分配新内存。

`IOBufQueue` 在 chain 之上提供队列语义：`append()` 零拷贝追加到链尾，`split(n)` 从链头切出 n 字节（适合解帧），`preallocate()`/`postallocate()` 支持 scatter/gather IO（如 `readv` 返回后再告知实际写入量）。在 Facebook 的生产系统中，Thrift 序列化直接写入 IOBuf，上层协议通过 `prepend()` 零拷贝插入帧头；Proxygen 用 IOBuf chain 表示 HTTP body，零拷贝传递给 `sendmsg` 的 iovec 数组。

## 示例内容

- 创建 IOBuf 并使用 `writableData()` + `append(n)` 写入数据，对比 tailroom 的变化
- 链式操作：`prependChain()` 拼接多个 IOBuf，遍历 chain 统计总字节数
- `clone()` 写时复制：验证克隆后共享内存、修改后各自独立
- `prepend()` 零拷贝插入帧头：模拟协议层在数据前添加 header 的典型场景
- `IOBufQueue::append()` + `split(n)` 模拟解帧：从接收队列中切出完整消息
- `preallocate()` / `postallocate()` 模式：预留空间供系统调用写入，再确认实际写入量

## 核心 API

- `IOBuf::create(capacity)` — 分配指定容量的 IOBuf
- `IOBuf::wrapBuffer(ptr, len)` — 零拷贝引用外部内存（不拥有所有权）
- `buf->writableData()` / `buf->append(n)` — 向 tailroom 写入数据
- `buf->data()` / `buf->length()` — 访问有效数据区
- `buf->headroom()` / `buf->tailroom()` — 查询前后预留空间大小
- `buf->prepend(n)` — 向 headroom 扩展数据（零拷贝加帧头）
- `buf->prependChain(other)` — 将另一个 IOBuf chain 拼接到当前 chain
- `buf->clone()` — 写时复制克隆
- `IOBufQueue::append(buf)` — 零拷贝追加到队列链尾
- `IOBufQueue::split(n)` — 从链头切出 n 字节

## 运行

```bash
cd build
make ch07_iobuf
./chapter_07_iobuf/ch07_iobuf
```

## 关键收获

- headroom / data / tailroom 三分区是 IOBuf 的核心抽象，理解四个指针（`buf_`、`data_`、`tail_`、`buf_end_`）是使用 IOBuf 的前提
- `prepend()` 是协议栈"加帧头"的正确方式，移动指针而非 memcpy，O(1) 且零拷贝
- `clone()` 不拷贝数据，只增加引用计数；修改克隆体才触发真正的内存分配，适合多路分发同一份数据
- `IOBufQueue::split()` 是解帧的惯用模式，配合 `chainLength()` 检查是否已收到完整消息
- `wrapBuffer()` 可引用 mmap 或栈上内存，通过自定义 `freeFn` 管理生命周期，避免不必要的堆分配
