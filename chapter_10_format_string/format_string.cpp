// =============================================================================
// chapter_10_format_string/format_string.cpp
// 主题：folly::format / sformat / StringPiece / Conv
// =============================================================================
//
// printf 是 C 语言遗留下来的格式化工具，但它是类型不安全的：格式占位符与
// 参数类型完全依赖程序员手动对齐，编译器警告也不总是可靠。C++20 引入了
// std::format，终于带来了类型安全的格式化，但 Folly 的 folly::format 早在
// std::format 标准化之前就已在 Facebook 生产环境中大规模使用，并积累了自己
// 的设计哲学与性能取舍。两者语法高度相似（都用 {} 占位符），主要差异在于
// Folly 版本更紧密地集成了 Folly 的 IO 体系，而 std::format 是纯标准库方案。
//
// folly::format 采用"流式写入"模型：format() 返回一个 Formatter 对象，
// 可通过 .print(writer) 写入任意支持的输出目标（std::ostream、fbstring、
// folly::IOBuf 等），避免了中间 string 的额外拷贝。而 folly::sformat 是最
// 常用的便捷封装，直接返回 std::string，适合大多数需要字符串结果的场景。
// 两者都支持宽度、精度、对齐、进制等标准格式化选项。
//
// folly::StringPiece 是 Folly 对"只读字符串视图"的早期实现，功能上与
// C++17 的 std::string_view 高度重叠，但诞生更早（2012 年前后），至今仍广泛
// 出现在 Folly 内部 API 中。StringPiece 不持有数据所有权，构造时零拷贝，
// 提供 subpiece()、startsWith()、endsWith()、split() 等丰富的字符串操作。
// 在性能敏感的代码路径中，用 StringPiece 替代 std::string 传参可以完全避免
// 堆分配，是 Folly 代码库中最常见的优化手法之一。
//
// folly::to<T>() 和 folly::tryTo<T>() 提供类型安全的值转换：to<int>("42")
// 比 atoi/strtol 更安全（会抛异常而非静默返回 0），tryTo<int>("abc") 返回
// folly::Expected<T, ConversionError>，适合需要错误处理而不想捕获异常的场景。
// 内部使用 SIMD 优化的数字解析，在高吞吐场景下比 sscanf 快数倍。
// =============================================================================

#include <folly/Conv.h>
#include <folly/Format.h>
#include <folly/Range.h>
#include <folly/String.h>
#include <glog/logging.h>

#include <iostream>
#include <string>
#include <vector>

// =============================================================================
// 示例 1：folly::sformat 基础用法
// =============================================================================
//
// sformat 是最直接的格式化接口，返回 std::string。
// 支持位置占位符 {}、宽度精度 {:.2f}、对齐 {:<10} / {:>10} / {:^10}。

void example_sformat() {
    std::cout << "\n=== 示例 1: folly::sformat ===\n";

    // 基础：位置占位符，自动类型推导
    std::string s1 = folly::sformat("{} + {} = {}", 1, 2, 3);
    std::cout << "  基础: " << s1 << "\n";  // 1 + 2 = 3

    // 浮点精度控制：{:.2f} 保留两位小数
    std::string s2 = folly::sformat("π ≈ {:.4f}", 3.14159265);
    std::cout << "  精度: " << s2 << "\n";  // π ≈ 3.1416

    // 左对齐：{:<10} 宽度 10，左对齐（不足补空格）
    std::string s3 = folly::sformat("[{:<10}] [{:>10}] [{:^10}]", "left", "right", "center");
    std::cout << "  对齐: " << s3 << "\n";

    // 十六进制与八进制
    std::string s4 = folly::sformat("dec={} hex={:x} HEX={:X} oct={:o}", 255, 255, 255, 255);
    std::cout << "  进制: " << s4 << "\n";

    // 位置索引：{0} {1} 可复用参数
    std::string s5 = folly::sformat("{0} {1} {0}", "hello", "world");
    std::cout << "  索引: " << s5 << "\n";  // hello world hello
}

// =============================================================================
// 示例 2：sformat 批量输出与字符串构建
// =============================================================================
//
// sformat 是 folly::format 的便捷封装，直接返回 std::string，
// 是现代 Folly 代码中推荐的格式化方式（folly::format 本身已标记废弃）。

void example_format_writer() {
    std::cout << "\n=== 示例 2: sformat 字符串构建 ===\n";

    std::string key = "latency_p99";
    double val = 12.345;

    // sformat 返回 string，直接输出到 cout
    std::cout << "  " << folly::sformat("key={} val={:.2f} ms", key, val) << "\n";

    // 字符串拼接：用 sformat 构建再 +=
    std::string buf;
    buf += folly::sformat("({}, {})", 100, 200);
    std::cout << "  拼接结果: " << buf << "\n";

    // 批量格式化：模拟指标输出
    std::cout << "  批量指标:\n";
    std::vector<std::pair<std::string, int>> metrics = {
        {"qps", 12345},
        {"errors", 7},
        {"threads", 32},
    };
    for (auto& [name, value] : metrics) {
        std::cout << "    "
                  << folly::sformat("metric={:<12} value={:>8}", name, value)
                  << "\n";
    }
}

// =============================================================================
// 示例 3：folly::StringPiece 零拷贝字符串视图
// =============================================================================
//
// StringPiece 持有 (ptr, size) 对，不分配内存。
// 适合作为函数参数类型，同时接受 const char*、std::string、字面量，无拷贝。

void example_string_piece() {
    std::cout << "\n=== 示例 3: folly::StringPiece 零拷贝操作 ===\n";

    // 从字面量构造：零拷贝，StringPiece 直接指向常量区
    folly::StringPiece literal("Hello, Folly World!");
    std::cout << "  原始: " << literal << "\n";
    std::cout << "  长度: " << literal.size() << "\n";

    // subpiece：零拷贝子串（start, length）
    folly::StringPiece sub = literal.subpiece(7, 5);  // "Folly"
    std::cout << "  subpiece(7,5): " << sub << "\n";

    // startsWith / endsWith：前缀后缀检测
    std::cout << "  startsWith(\"Hello\"): " << std::boolalpha
              << literal.startsWith("Hello") << "\n";
    std::cout << "  endsWith(\"World!\"): " << literal.endsWith("World!") << "\n";

    // 从 std::string 构造：同样零拷贝，StringPiece 指向 string 内部缓冲区
    std::string s = "one,two,three,four";
    folly::StringPiece sp(s);

    // split：按分隔符拆分，结果为 StringPiece vector（零拷贝）
    std::vector<folly::StringPiece> parts;
    folly::split(',', sp, parts);
    std::cout << "  split(',') 结果:\n";
    for (auto& part : parts) {
        std::cout << "    [" << part << "]\n";
    }

    // 注意：StringPiece 不持有所有权，source string 必须比 StringPiece 活得更长
    std::cout << "  （StringPiece 不拷贝数据，source 必须保持有效）\n";
}

// =============================================================================
// 示例 4：folly::to<T> 和 tryTo<T> 类型转换
// =============================================================================
//
// to<T> 在转换失败时抛出 folly::ConversionError（派生自 std::range_error）。
// tryTo<T> 返回 Expected<T, ConversionError>，适合无异常路径。

void example_conv() {
    std::cout << "\n=== 示例 4: folly::to / tryTo 类型转换 ===\n";

    // 字符串 → 整数
    int i = folly::to<int>("42");
    std::cout << "  to<int>(\"42\") = " << i << "\n";

    // 整数 → 字符串（比 std::to_string 更快）
    std::string si = folly::to<std::string>(12345);
    std::cout << "  to<string>(12345) = \"" << si << "\"\n";

    // 浮点 → 字符串
    std::string sf = folly::to<std::string>(3.14);
    std::cout << "  to<string>(3.14) = \"" << sf << "\"\n";

    // 布尔转换
    std::string sb = folly::to<std::string>(true);
    std::cout << "  to<string>(true) = \"" << sb << "\"\n";

    // tryTo：安全转换，返回 Expected，不抛异常
    auto result_ok = folly::tryTo<int>("123");
    if (result_ok.hasValue()) {
        std::cout << "  tryTo<int>(\"123\") = " << result_ok.value() << "\n";
    }

    // tryTo 处理无效输入：返回 ConversionCode enum，不抛异常
    auto result_bad = folly::tryTo<int>("abc");
    if (result_bad.hasError()) {
        // error() 返回 folly::ConversionCode（enum），不是异常对象
        std::cout << "  tryTo<int>(\"abc\") → 转换失败（error code="
                  << static_cast<int>(result_bad.error()) << "，安全，无异常）\n";
    }

    // to<T> 转换失败会抛出异常：用 try/catch 捕获
    try {
        folly::to<int>("not_a_number");
    } catch (const std::exception& e) {
        std::cout << "  to<int>(\"not_a_number\") 抛出: " << e.what() << "\n";
    }

    // 整数边界检测：to<int8_t> 对溢出值抛异常
    try {
        folly::to<int8_t>("999");  // 超出 [-128, 127]
    } catch (const std::exception& e) {
        std::cout << "  to<int8_t>(\"999\") 溢出检测: " << e.what() << "\n";
    }
}

// =============================================================================
// main
// =============================================================================

int main(int argc, char* argv[]) {
    gflags::ParseCommandLineFlags(&argc, &argv, true);
    google::InitGoogleLogging(argv[0]);

    std::cout << "========================================\n";
    std::cout << "  Folly Format / StringPiece / Conv 示例\n";
    std::cout << "========================================\n";

    example_sformat();
    example_format_writer();
    example_string_piece();
    example_conv();

    std::cout << "\n所有示例完成。\n";
    return 0;
}
