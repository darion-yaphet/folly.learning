// =============================================================================
// chapter_12_benchmark/benchmark.cpp
// 主题：folly::Benchmark — 与 Folly 深度集成的微基准框架
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  为什么不用 Google Benchmark？                                           │
// └─────────────────────────────────────────────────────────────────────────┘
//
// Google Benchmark 和 Criterion（Rust）都是优秀的微基准框架，但它们与 Folly
// 生态是独立的。Folly Benchmark 的优势在于与 Folly 测试基础设施无缝集成：
// folly::doNotOptimizeAway() 可以阻止编译器对 Folly 数据结构（如 fbstring、
// IOBuf）做特殊优化消除，基准结果更真实；同时 BENCHMARK 宏可以直接出现在
// 任何 .cpp 文件里，配合 runBenchmarks() 一行触发，无需额外测试 runner。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  核心 API 设计                                                           │
// └─────────────────────────────────────────────────────────────────────────┘
//
// BENCHMARK(name, n) { for (auto i = 0u; i < n; ++i) { ... } }
//   注册一个基准，框架自动选择 n 的大小使测量时间具有统计意义。n 由框架
//   传入，不要在函数体内硬编码迭代次数。
//
// BENCHMARK_RELATIVE(name, n)
//   与前一个 BENCHMARK 对比，输出列会额外显示相对吞吐量百分比（>100% 表示
//   比基准快）。同一组对比的基准应紧邻排列，BENCHMARK_RELATIVE 紧跟其后。
//
// folly::doNotOptimizeAway(x)
//   阻止编译器将计算结果优化掉。如果不调用它，编译器可能检测到结果未被使用
//   而直接删除整个循环体，导致基准测量的是"空循环"而非目标代码。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  Facebook 的使用场景                                                     │
// └─────────────────────────────────────────────────────────────────────────┘
//
// Meta 用 Folly Benchmark 跟踪 Folly 核心原语（如 AtomicHashMap、MPMCQueue、
// FBString）的性能回归。每次 PR 合入前，CI 会运行基准对比，防止因无意的实现
// 改动引入吞吐量下降。runBenchmarks() 的输出格式设计为人类可读和机器可解析
// 两用：表格列包含函数名、迭代次数、每次迭代耗时（ns）和相对百分比，可直接
// 输入到趋势分析脚本中绘制性能曲线。
// =============================================================================

#include <folly/Benchmark.h>
#include <folly/Format.h>
#include <folly/Range.h>
#include <glog/logging.h>

#include <iostream>
#include <string>
#include <vector>

// =============================================================================
// 基准组 1：字符串拼接 — std::string += vs folly::sformat
// 展示两种字符串构建方式的相对吞吐量。
// BENCHMARK_RELATIVE 的输出会显示 folly_sformat 相对于 baseline 的百分比。
// =============================================================================

// 基准基线：std::string 的 += 原地追加
// 这是最常见的字符串拼接写法，编译器对此有较好的优化。
BENCHMARK(baseline_string_concat, n) {
    for (auto i = 0u; i < n; ++i) {
        std::string result;
        result += "hello";
        result += "-";
        result += "world";
        result += "-";
        result += "42";
        // doNotOptimizeAway 防止编译器发现 result 未被使用后整体删除循环
        folly::doNotOptimizeAway(result);
    }
}

// 对比：folly::sformat — 格式化字符串构建
// sformat 每次调用都会分配新字符串，格式解析也有开销，
// 预期比纯 += 慢，但代码更清晰。实际差距取决于字符串长度和格式复杂度。
BENCHMARK_RELATIVE(folly_sformat, n) {
    for (auto i = 0u; i < n; ++i) {
        // folly::sformat 类似 Python str.format，返回 std::string
        std::string result = folly::sformat("{}-{}-{}", "hello", "world", 42);
        folly::doNotOptimizeAway(result);
    }
}

// =============================================================================
// 基准组 2：vector push_back — 不预分配 vs 预分配
// 经典的 reserve() 优化示例：避免多次重新分配和拷贝元素。
// 在元素数量可预知的场景，reserve() 是零成本的显式优化。
// =============================================================================

// 基准基线：不预分配，让 vector 自动扩容
// vector 扩容策略通常是容量翻倍，因此 1024 个元素大约触发 log2(1024)=10 次
// 重新分配，每次涉及内存申请、元素移动、旧内存释放。
BENCHMARK(vector_push_back, n) {
    for (auto i = 0u; i < n; ++i) {
        std::vector<int> v;
        // 插入 1024 个元素，观察不预分配时的扩容开销
        for (int j = 0; j < 1024; ++j) {
            v.push_back(j);
        }
        folly::doNotOptimizeAway(v);
    }
}

// 对比：先 reserve 再 push_back，避免所有中间扩容
// 预期显著快于 baseline，因为只有一次内存分配，
// 后续 1024 次 push_back 都是原地写入，无任何内存移动。
BENCHMARK_RELATIVE(vector_reserve_push_back, n) {
    for (auto i = 0u; i < n; ++i) {
        std::vector<int> v;
        v.reserve(1024);  // 一次性分配足够容量
        for (int j = 0; j < 1024; ++j) {
            v.push_back(j);
        }
        folly::doNotOptimizeAway(v);
    }
}

// =============================================================================
// 基准组 3：字符串查找 — std::string::find vs 手动比较
// 展示标准库实现与简单手写实现的对比。
// 说明：标准库有高度优化，手写版本通常不会更快；这里主要演示 API 用法。
// =============================================================================

// 基准基线：std::string::find 标准库实现
BENCHMARK(string_find_std, n) {
    const std::string haystack = "the quick brown fox jumps over the lazy dog";
    const std::string needle   = "fox";
    for (auto i = 0u; i < n; ++i) {
        auto pos = haystack.find(needle);
        folly::doNotOptimizeAway(pos);
    }
}

// 对比：folly::StringPiece（零拷贝字符串视图）上的 find
// StringPiece 不持有字符串所有权，find 语义相同但避免了 std::string 的构造开销。
// 在接受字符串参数的函数签名中，用 StringPiece 替代 const std::string& 可以
// 减少不必要的临时对象构造。
BENCHMARK_RELATIVE(string_find_stringpiece, n) {
    const folly::StringPiece haystack =
        "the quick brown fox jumps over the lazy dog";
    const folly::StringPiece needle = "fox";
    for (auto i = 0u; i < n; ++i) {
        auto pos = haystack.find(needle);
        folly::doNotOptimizeAway(pos);
    }
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    // remove_flags=true 让 gflags 消费自己的 flag，Benchmark 的 --benchmark_*
    // flags 也由 gflags 管理，所以这里传 true 是正确的
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "==========================================\n";
    std::cout << "  Chapter 12: Folly Benchmark 微基准测量 \n";
    std::cout << "==========================================\n";
    std::cout << "\n基准说明：\n";
    std::cout << "  ns/iter  — 每次迭代的纳秒数（越小越快）\n";
    std::cout << "  iters/s  — 每秒迭代次数（越大越快）\n";
    std::cout << "  relative — 相对前一个 BENCHMARK 的吞吐量百分比\n";
    std::cout << "             >100% 表示更快，<100% 表示更慢\n\n";

    // runBenchmarks() 运行所有已注册的 BENCHMARK 和 BENCHMARK_RELATIVE，
    // 并将结果以对齐表格形式打印到 stdout。
    // 支持 --benchmark_filter=<regex> 只运行匹配的基准。
    folly::runBenchmarks();

    LOG(INFO) << "基准运行完成";
    return 0;
}
