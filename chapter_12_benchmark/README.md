# Chapter 12 — Benchmark

与 Folly 生态深度集成的微基准框架，精确测量 Folly 数据结构的真实性能。

## 为什么需要它？

Google Benchmark 和 Criterion（Rust）都是成熟的微基准工具，但它们与 Folly 生态
相互独立。Folly Benchmark 的核心优势在于 `folly::doNotOptimizeAway()` 能够阻止
编译器对 `fbstring`、`IOBuf` 等 Folly 数据结构做特殊的优化消除，确保测量结果
反映真实代码路径而非"空循环"。

`BENCHMARK` 宏可直接嵌入任意 `.cpp` 文件，一行 `runBenchmarks()` 即可触发全部
已注册的基准，无需额外测试 runner 或构建配置。`BENCHMARK_RELATIVE` 在同组基准间
输出相对吞吐量百分比（>100% 表示比基准更快），便于直观对比优化前后的差距。

Meta 使用 Folly Benchmark 跟踪 `AtomicHashMap`、`MPMCQueue`、`FBString` 等核心
原语的性能回归。CI 在每次 PR 合入前运行基准对比，表格输出同时兼顾人类可读与
机器可解析，可直接输入趋势分析脚本绘制性能曲线。

## 示例内容

- `benchmark_vector_reserve()` — 对比预分配与不预分配 vector 的 push_back 开销
- `benchmark_string_concat()` — 对比 `sformat` 与 `+=` 拼接字符串的吞吐量
- `benchmark_string_piece_find()` — 对比 `StringPiece::find` 与 `std::string::find` 的性能

## 核心 API

`BENCHMARK(name, n)` — 注册基准，框架自动选择 n 使测量具有统计意义  
`BENCHMARK_RELATIVE(name, n)` — 与前一个 BENCHMARK 对比，输出相对吞吐量百分比  
`folly::doNotOptimizeAway(x)` — 阻止编译器消除未使用的计算结果，确保测量有效  
`folly::runBenchmarks()` — 触发所有已注册基准并输出结果表格  

## 运行

```bash
cd build
make ch12_benchmark
./chapter_12_benchmark/ch12_benchmark
```

## 关键收获

- `vector` 预先 `reserve` 比不预分配快约 1.68x，避免多次扩容与搬移是 hot path 必备优化
- `folly::sformat` 比 `+=` 字符串拼接慢约 7.7x，格式化适合可读性优先场景，热路径应用 `+=`
- `StringPiece::find` 与 `std::string::find` 性能相当，视图操作本身不引入额外开销
- `doNotOptimizeAway` 是微基准的正确性保障，缺失时编译器可能删除整个循环体使结果失真
- `BENCHMARK_RELATIVE` 将对比结论内联在输出表格中，无需手工计算百分比
