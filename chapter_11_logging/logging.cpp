// =============================================================================
// chapter_11_logging/logging.cpp
// 主题：folly::XLOG — 分层日志类别与运行时级别控制
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  glog 的局限：粗粒度的全局开关                                           │
// └─────────────────────────────────────────────────────────────────────────┘
//
// Google glog 提供了 LOG(INFO) / LOG(WARNING) / LOG(ERROR) 等宏，以及通过
// VLOG(n) 实现的详细级别控制。但 glog 的级别控制是全局的：你要么打开所有模块
// 的 VLOG(2)，要么全部关掉。在一个大型代码库里，想只看 "网络模块的 DEBUG 日志
// 但屏蔽存储模块的 DEBUG 日志" 几乎做不到，只能通过手动过滤 stderr 输出。
// 这在定位跨模块 bug 时极为低效。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  XLOG：以文件路径为天然类别的层次化日志                                  │
// └─────────────────────────────────────────────────────────────────────────┘
//
// folly 的 XLOG 宏以 __FILE__ 为类别名，自动形成与目录结构对应的层次树。
// 例如 src/network/tcp.cpp 中的 XLOG 属于类别 "src.network.tcp"。你可以在
// 运行时通过 folly::LoggerDB 对任意前缀设置独立级别：
//   LoggerDB::get().setLevel("src.network", LogLevel::DBG0);   // 只开网络
//   LoggerDB::get().setLevel("src.storage", LogLevel::WARN);   // 存储只报警
// 级别从根到叶继承，子类别未单独设置时使用最近父类别的级别。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  XLOG 的宏族                                                             │
// └─────────────────────────────────────────────────────────────────────────┘
//
// XLOG(INFO/WARN/ERR/CRITICAL) — 对应 glog 的 LOG(INFO/WARNING/ERROR/FATAL)
// XLOG(DBG0)..XLOG(DBG9)       — 十个细粒度 DEBUG 级别，DBG0 最详细
// XLOG_IF(level, cond)          — 条件日志，仅 cond 为真时输出
// XLOG_EVERY_N(level, n)        — 每 n 次调用输出一次，用于高频路径限流
// XLOGF(level, fmt, args...)    — folly::format 风格的格式化日志
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  Facebook 的生产实践                                                     │
// └─────────────────────────────────────────────────────────────────────────┘
//
// 在 Meta 内部，XLOG 调用量可达每秒数百万次。folly 为此提供了异步写日志后端
// (AsyncFileWriter)，写操作在后台线程完成，不阻塞业务线程的热路径。结构化日志
// 字段可以通过 LogMessage 附加 key-value 对，方便下游的日志聚合系统（如
// Scuba）进行查询和告警。本文件聚焦 XLOG 宏的基础用法，不涉及后端配置。
// =============================================================================

#include <folly/logging/LoggerDB.h>
#include <folly/logging/xlog.h>
#include <glog/logging.h>

#include <iostream>
#include <string>

// -----------------------------------------------------------------------------
// 示例 1：XLOG 基础用法
// XLOG 输出到 stderr，格式为：级别 文件名:行号] 消息
// 与 glog 的 LOG(INFO) 格式兼容，切换成本极低。
// -----------------------------------------------------------------------------
void example_xlog_basic() {
    std::cout << "\n=== 示例 1: XLOG 基础级别 ===\n";

    int request_count = 42;
    std::string user = "alice";

    // INFO 级别：常规业务流程节点，始终可见
    XLOG(INFO) << "请求处理开始，用户: " << user
               << "，请求数: " << request_count;

    // WARN 级别：可恢复的异常情况，需要关注但不中断服务
    XLOG(WARN) << "响应延迟超过阈值，当前延迟: 320ms，阈值: 200ms";

    // ERR 级别：错误发生，操作失败，但进程可以继续运行
    XLOG(ERR) << "数据库查询失败，user=" << user << "，将使用缓存降级";

    // DBG0 是最详细的 DEBUG 级别（DBG0 > DBG9，数字越小越详细）
    // 默认情况下 DBG 级别不输出，需要显式调低类别阈值
    XLOG(DBG0) << "连接池状态: active=5, idle=3, pending=1";
    XLOG(DBG5) << "TCP 包头解析完成，seq=" << 1001;
    XLOG(DBG9) << "字节级跟踪：读取 4 字节 magic number";

    std::cout << "  （DBG 级别默认被过滤，见示例末尾的 setLevel 演示）\n";
}

// -----------------------------------------------------------------------------
// 示例 2：条件日志与频率限制
// XLOG_IF 避免在业务逻辑中手写 if-else 包裹日志。
// XLOG_EVERY_N 是高频路径的必备工具：每处理 N 条消息才打一条日志，
// 既保留可观测性，又不让日志本身成为性能瓶颈。
// -----------------------------------------------------------------------------
void example_xlog_conditional() {
    std::cout << "\n=== 示例 2: 条件日志与频率限制 ===\n";

    int error_count = 5;
    bool is_slow = (error_count > 3);

    // XLOG_IF：条件为真才输出，语义比手写 if 更清晰
    XLOG_IF(WARN, is_slow) << "检测到慢请求，error_count=" << error_count;
    XLOG_IF(INFO, !is_slow) << "请求正常";  // 这条不会输出

    // XLOG_EVERY_N：模拟高频循环中的限流日志
    // 实际业务中 N 通常是 1000 或更大；这里用 3 方便演示
    std::cout << "  模拟 10 次循环，每 3 次输出一条日志：\n";
    for (int i = 0; i < 10; ++i) {
        // 第 1、4、7、10 次循环会输出（从第 1 次开始计数）
        XLOG_EVERY_N(INFO, 3) << "  [限流日志] 已处理 batch，i=" << i;
    }
}

// -----------------------------------------------------------------------------
// 示例 3：格式化日志 XLOGF 与 glog 风格对比
// XLOGF 使用 folly::format 的 {} 占位符，比 LOG(INFO) << 的流式拼接
// 更接近 Python/Rust 的现代格式化风格，对于多字段日志可读性更高。
// -----------------------------------------------------------------------------
void example_xlog_format() {
    std::cout << "\n=== 示例 3: XLOGF 格式化 vs glog 流式 ===\n";

    std::string service = "user-service";
    int latency_ms      = 47;
    double cpu_pct      = 23.5;

    // XLOGF：{} 占位符，字段位置一目了然
    XLOGF(INFO, "服务={} 延迟={}ms CPU={:.1f}%", service, latency_ms, cpu_pct);

    // 等价的 glog 写法：流式拼接，字段散落在 << 链中，较难一眼对齐
    LOG(INFO) << "服务=" << service
              << " 延迟=" << latency_ms << "ms"
              << " CPU=" << cpu_pct << "%";

    // XLOGF 也支持 WARN/ERR
    std::string op = "write";
    int retries    = 3;
    XLOGF(WARN, "操作 {} 重试 {} 次后仍失败，放弃", op, retries);

    // 演示：动态调整类别日志级别，让 DBG 消息可见
    // "" 代表根类别，影响所有 XLOG 调用
    std::cout << "  调整根类别级别为 DBG0，DBG 消息将可见：\n";
    folly::LoggerDB::get().setLevel("", folly::LogLevel::DBG0);

    XLOG(DBG0) << "DBG0 现在可见：连接池 active=5";
    XLOG(DBG5) << "DBG5 现在可见：包头解析完成";

    // 恢复到 INFO 级别，避免影响后续输出
    folly::LoggerDB::get().setLevel("", folly::LogLevel::INFO);
    XLOG(DBG0) << "这条 DBG0 在恢复后不会出现";
    XLOG(INFO) << "级别已恢复为 INFO";
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "==========================================\n";
    std::cout << "  Chapter 11: Folly XLOG 分层日志系统    \n";
    std::cout << "==========================================\n";

    example_xlog_basic();
    example_xlog_conditional();
    example_xlog_format();

    std::cout << "\n完成。XLOG 输出在 stderr，INFO+ 级别默认可见。\n";
    return 0;
}
