// =============================================================================
// chapter_07_iobuf/iobuf.cpp
// 主题：folly::IOBuf 与 folly::IOBufQueue 零拷贝缓冲区
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  为什么 char* 和 std::vector<byte> 在网络代码中代价昂贵？                  │
// └─────────────────────────────────────────────────────────────────────────┘
//
// 传统的网络缓冲区方案（char 数组、std::vector<uint8_t>、std::string）在简单
// 场景下够用，但一旦进入高吞吐的网络栈，问题就暴露出来：每次"拼接数据帧"都需要
// memcpy，每次"截取消息头"都需要重新分配内存。协议栈的多个层次（TLS、HTTP/2
// framing、应用层序列化）各自持有一份数据副本，内存带宽成为瓶颈。
//
// 更根本的问题是：这些类型不区分"已写入数据"和"预留空间"。向 vector 追加数据
// 需要 push_back 或 insert，vector 自身决定何时扩容；而网络代码通常更想说
// "在这段缓冲区的尾部写入 N 字节，然后告诉我下一段可写空间在哪里"。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  IOBuf 的链式设计：headroom / data / tailroom 三分区                     │
// └─────────────────────────────────────────────────────────────────────────┘
//
// folly::IOBuf 把一块堆内存分成三段，用四个指针描述：
//
//   [ headroom | ←——— data ———→ | tailroom ]
//     ^buf_      ^data_           ^tail_      ^buf_end_
//
//   - headroom：data 之前的预留空间，prepend() 可以向前扩展，不需要 memcpy。
//     协议栈在数据前加帧头（如 TLS record header）时，只需移动 data_ 指针。
//   - data：当前有效数据，data()/length() 访问。
//   - tailroom：data 之后的未使用空间，writableData()/append(n) 向后写入。
//
// 多个 IOBuf 可以组成双向链表（chain），代表一个逻辑连续但物理分散的缓冲区。
// clone() 实现写时复制：克隆出的 IOBuf 与原 IOBuf 共享同一块底层内存（引用计数），
// 修改时才分配新内存，避免不必要的拷贝。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  IOBufQueue：高效的追加与消费                                             │
// └─────────────────────────────────────────────────────────────────────────┘
//
// IOBufQueue 在 IOBuf chain 之上提供了队列语义：
//   - append()：将新的 IOBuf 追加到链尾，O(1)，不做任何拷贝。
//   - split(n)：从链头切出 n 字节，返回一个新的 IOBuf chain，
//     适合"读取并消费消息"的模式（如解帧）。
//   - preallocate()/postallocate()：预留写入空间后再告知实际写入量，
//     适合 scatter/gather IO（如 readv 系统调用返回后告知读了多少字节）。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  Facebook 实战：Thrift 序列化与网络帧缓冲区                               │
// └─────────────────────────────────────────────────────────────────────────┘
//
// 在 Facebook 的基础设施中，IOBuf 几乎无处不在：
//   - Thrift 序列化层直接向 IOBuf 写入编码数据，上层协议（如 Rocket 协议的帧头）
//     通过 prepend() 零拷贝地在数据前插入帧头，无需重新分配缓冲区。
//   - Proxygen（HTTP 服务器）用 IOBuf chain 表示 HTTP body，零拷贝地传递给
//     sendmsg 的 iovec 数组，减少一次从用户态到内核态的拷贝。
//   - 内存池模式下，IOBuf 可以引用外部内存（如 mmap 区域），不拥有内存所有权，
//     通过自定义 freeFn 管理生命周期。
// =============================================================================

#include <folly/io/IOBuf.h>
#include <folly/io/IOBufQueue.h>
#include <glog/logging.h>

#include <iostream>
#include <string>

// -----------------------------------------------------------------------------
// 示例 1：创建 IOBuf，向 tailroom 写入数据，然后读取
// IOBuf::create(capacity) 分配一块容量为 capacity 字节的缓冲区，
// 初始状态下 data 区长度为 0，全部空间都在 tailroom。
// -----------------------------------------------------------------------------
void example_create_and_write() {
    std::cout << "\n=== 示例 1: 创建 IOBuf 并写入数据 ===\n";

    // 分配 64 字节的缓冲区；此时 length() == 0，tailroom() == 64
    auto buf = folly::IOBuf::create(64);
    std::cout << "  初始 capacity: " << buf->capacity() << "\n";
    std::cout << "  初始 length:   " << buf->length()   << "\n";
    std::cout << "  初始 tailroom: " << buf->tailroom() << "\n";

    // writableData() 返回 tail 指针（data 区末尾），可以直接写入
    const std::string msg = "Hello, IOBuf!";
    std::memcpy(buf->writableData(), msg.data(), msg.size());

    // append(n) 将 tail 指针向后移动 n 字节，正式"提交"写入的数据
    buf->append(msg.size());

    std::cout << "  写入后 length: " << buf->length() << "\n";

    // data() 返回 data 区起始指针，length() 是有效字节数
    std::string_view view(reinterpret_cast<const char*>(buf->data()),
                          buf->length());
    std::cout << "  读取内容: " << view << "\n";

    // headroom() 是 data 区前方的预留空间，可用 prepend() 向前写入帧头
    std::cout << "  headroom: " << buf->headroom() << "\n";
}

// -----------------------------------------------------------------------------
// 示例 2：链式 IOBuf
// prependChain() 将另一个 IOBuf（或 chain）挂接到当前 IOBuf 之前，
// 形成双向循环链表。computeChainDataLength() 统计整条链的有效数据长度。
// 迭代链时需要用 cursor 或手动遍历 next()。
// -----------------------------------------------------------------------------
void example_chain() {
    std::cout << "\n=== 示例 2: 链式 IOBuf ===\n";

    // 创建第一个 IOBuf，写入 "Hello, "
    auto buf1 = folly::IOBuf::create(32);
    const std::string part1 = "Hello, ";
    std::memcpy(buf1->writableData(), part1.data(), part1.size());
    buf1->append(part1.size());

    // 创建第二个 IOBuf，写入 "World!"
    auto buf2 = folly::IOBuf::create(32);
    const std::string part2 = "World!";
    std::memcpy(buf2->writableData(), part2.data(), part2.size());
    buf2->append(part2.size());

    // prependChain() 把 buf2 挂接到 buf1 之后（buf1 → buf2 → buf1 循环链表）
    // 注意：prependChain 接收 unique_ptr，调用后 buf2 所有权转移给链
    buf1->prependChain(std::move(buf2));

    // 统计整条链的有效数据长度
    std::cout << "  链总长度: " << buf1->computeChainDataLength() << "\n";

    // 遍历链：countChainElements() 返回链中节点数
    std::cout << "  链节点数: " << buf1->countChainElements() << "\n";

    // 手动遍历：每个节点通过 next() 访问下一个节点
    // IOBuf chain 是循环链表，遍历时以回到 head 为终止条件
    const folly::IOBuf* cur = buf1.get();
    int idx = 0;
    do {
        std::string_view seg(reinterpret_cast<const char*>(cur->data()),
                             cur->length());
        std::cout << "  段 " << idx++ << ": [" << seg << "]\n";
        cur = cur->next();
    } while (cur != buf1.get());
}

// -----------------------------------------------------------------------------
// 示例 3：clone() 写时复制语义
// clone() 返回一个新的 IOBuf，与原 IOBuf 共享底层内存（引用计数 +1）。
// 共享期间任何一方都不应该修改数据；如果需要修改，应调用 unshare() 解除共享。
// 这是网络栈中"零拷贝广播"的基础：同一份数据发给多个连接，不需要复制。
// -----------------------------------------------------------------------------
void example_clone() {
    std::cout << "\n=== 示例 3: clone() 写时复制 ===\n";

    // 原始 IOBuf
    auto original = folly::IOBuf::create(64);
    const std::string data = "shared payload";
    std::memcpy(original->writableData(), data.data(), data.size());
    original->append(data.size());

    // clone() 出一份克隆；克隆和原始共享同一块底层内存
    auto cloned = original->clone();

    std::cout << "  原始数据地址: " << static_cast<const void*>(original->data()) << "\n";
    std::cout << "  克隆数据地址: " << static_cast<const void*>(cloned->data())   << "\n";
    // 两个地址相同，说明没有发生拷贝
    std::cout << "  共享同一块内存: "
              << (original->data() == cloned->data() ? "是" : "否") << "\n";

    // isShared() 返回 true 表示底层内存还被其他 IOBuf 引用
    std::cout << "  original->isShared(): " << original->isShared() << "\n";

    // 读取克隆的内容——与原始完全相同，无需拷贝
    std::string_view view(reinterpret_cast<const char*>(cloned->data()),
                          cloned->length());
    std::cout << "  克隆内容: " << view << "\n";

    // 如果需要修改克隆，先 unshare()（此时才真正分配新内存并拷贝数据）
    cloned->unshare();
    std::cout << "  unshare 后 original->isShared(): " << original->isShared() << "\n";
    std::cout << "  unshare 后数据地址不同: "
              << (original->data() != cloned->data() ? "是" : "否") << "\n";
}

// -----------------------------------------------------------------------------
// 示例 4：IOBufQueue — 追加与消费
// IOBufQueue 持有一条 IOBuf chain，提供高层的追加/消费接口，
// 是协议解帧（framing）场景的标准工具：不断 append 收到的数据，
// 当积累到足够字节时用 split() 切出一个完整消息。
// -----------------------------------------------------------------------------
void example_iobuf_queue() {
    std::cout << "\n=== 示例 4: IOBufQueue 追加与消费 ===\n";

    // 创建队列，Options::cacheChainLength() 让 chainLength() 为 O(1)
    folly::IOBufQueue queue(folly::IOBufQueue::cacheChainLength());

    // 模拟三次 recv()：每次收到一段数据，append 到队列
    auto append_segment = [&](const std::string& seg) {
        auto buf = folly::IOBuf::create(seg.size());
        std::memcpy(buf->writableData(), seg.data(), seg.size());
        buf->append(seg.size());
        std::cout << "  append 段: [" << seg << "]\n";
        queue.append(std::move(buf));
    };

    append_segment("GET /index");
    append_segment(" HTTP/1.1\r");
    append_segment("\nHost: example.com\r\n");

    std::cout << "  队列总长度: " << queue.chainLength() << "\n";

    // split(n) 从队头切出 n 字节，返回新的 IOBuf chain
    // 这里切出 10 字节，模拟"解析请求行前 10 个字符"
    auto head = queue.split(10);
    std::cout << "  split(10) 后队列长度: " << queue.chainLength() << "\n";

    // 读取切出的数据（可能是 chain，需要 coalesce 合并或逐段读取）
    head->coalesce();  // 合并 chain 为单个 IOBuf，方便直接访问
    std::string_view sv(reinterpret_cast<const char*>(head->data()),
                        head->length());
    std::cout << "  切出内容: [" << sv << "]\n";

    // 剩余数据仍在队列中
    std::cout << "  队列剩余字节: " << queue.chainLength() << "\n";
}

// =============================================================================
// main
// =============================================================================
int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "==========================================\n";
    std::cout << "  Chapter 07: IOBuf & IOBufQueue          \n";
    std::cout << "==========================================\n";

    example_create_and_write();
    example_chain();
    example_clone();
    example_iobuf_queue();

    std::cout << "\n完成。\n";
    return 0;
}
