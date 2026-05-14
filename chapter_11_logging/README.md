# Chapter 11 — XLOG

以文件路径为天然类别的层次化日志系统，支持运行时按模块独立控制日志级别。

## 为什么需要它？

Google glog 的级别控制是全局粒度的：`VLOG(n)` 要么对整个进程生效，要么全部关闭。
在大型代码库里，想只开启"网络模块的 DEBUG 日志"同时屏蔽"存储模块的 DEBUG 日志"
几乎无法做到，只能事后过滤 stderr 输出，排查跨模块 bug 效率极低。

Folly 的 `XLOG` 宏以 `__FILE__` 作为日志类别名，自动与目录结构形成对应的层次树。
例如 `src/network/tcp.cpp` 中的日志属于类别 `src.network.tcp`。可在运行时通过
`LoggerDB` 对任意前缀设置独立级别，子类别未单独设置时向上继承最近父类别的级别。

Meta 内部 XLOG 调用量可达每秒数百万次，为此提供了 `AsyncFileWriter` 后端，
日志写操作在后台线程完成，不阻塞业务线程热路径。XLOG 还支持附加结构化 key-value
字段，方便下游日志聚合系统（如 Scuba）进行查询和告警。

## 示例内容

- `example_xlog_basic()` — XLOG(INFO/WARN/ERR) 的基础用法与输出格式
- `example_xlog_debug_levels()` — DBG0-DBG9 十个细粒度 DEBUG 级别演示
- `example_xlog_runtime_level()` — 通过 LoggerDB 运行时动态调整类别级别
- `example_xlog_conditional()` — XLOG_IF 条件日志与 XLOG_EVERY_N 限流日志
- `example_xlogf()` — XLOGF 使用 folly::format 风格格式化日志消息

## 核心 API

`XLOG(level)` — 基础日志宏，级别含 INFO / WARN / ERR / CRITICAL / DBG0..DBG9  
`XLOG_IF(level, cond)` — 仅 cond 为真时输出，避免无谓的字符串拼接  
`XLOG_EVERY_N(level, n)` — 高频路径限流，每 n 次调用实际输出一次  
`XLOGF(level, fmt, args...)` — folly::format 风格的格式化日志  
`folly::LoggerDB::get().setLevel(category, level)` — 运行时按类别前缀设置级别  

## 运行

```bash
cd build
make ch11_logging
./chapter_11_logging/ch11_logging
```

## 关键收获

- XLOG 类别以 `__FILE__` 路径自动命名，无需手动注册，与目录结构天然对齐
- 层次继承机制：对 `src.network` 设级别，其下所有子类别自动继承，无需逐一配置
- `XLOG_EVERY_N` 是高频日志路径的必备工具，防止日志洪流压垮 IO 性能
- DBG0-DBG9 十级粒度远比 glog 的单一 VLOG 灵活，可精细控制调试信息密度
- `AsyncFileWriter` 后端将写盘操作移出业务线程，在百万级调用场景下保护热路径性能
