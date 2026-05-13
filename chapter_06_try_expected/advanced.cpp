// =============================================================================
// chapter_06_try_expected/advanced.cpp
// 主题：folly::Expected<T,E>、错误链传播、与 Future thenError 组合
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  folly::Expected<T, E>：无异常的错误处理                                  │
// └─────────────────────────────────────────────────────────────────────────┘
//
// Try<T> 总是用异常封装错误，这在某些场景下有局限：
//   - 错误路径性能开销（exception_wrapper 比 enum 重）
//   - 错误类型不在签名中体现（调用者不知道有哪些错误类型）
//
// folly::Expected<T, E> 提供了更轻量的替代方案：
//   - T 是成功类型，E 是错误类型（任意类型，通常是 enum 或 error_code）
//   - 成功时持有 T，失败时持有 E
//   - 类似 Rust 的 Result<T, E> 或 C++23 的 std::expected<T, E>
//
// 选择 Try<T> vs Expected<T, E>：
//   - Try<T>：与 Future/异步代码深度集成，错误类型不固定（来自外部）
//   - Expected<T, E>：错误类型固定且已知（业务错误码），不涉及异步，
//     性能敏感路径（避免 exception 开销）
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  Future chain 中的错误传播                                               │
// └─────────────────────────────────────────────────────────────────────────┘
//
// 在 Future chain 里，一旦某个 thenValue 抛出异常，后续所有 thenValue 都
// 会被跳过，直到遇到第一个 thenError。这和同步代码的 try/catch 语义一致，
// 但以异步、流式的方式表达。
// =============================================================================

#include <folly/Expected.h>
#include <folly/Try.h>
#include <folly/executors/CPUThreadPoolExecutor.h>
#include <folly/futures/Future.h>
#include <glog/logging.h>

#include <iostream>
#include <string>

// -----------------------------------------------------------------------------
// 示例 1：folly::Expected<T, E> 基础
// -----------------------------------------------------------------------------
enum class ParseError { EmptyInput, InvalidFormat, Overflow };

std::string to_string(ParseError e) {
    switch (e) {
        case ParseError::EmptyInput:     return "EmptyInput";
        case ParseError::InvalidFormat:  return "InvalidFormat";
        case ParseError::Overflow:       return "Overflow";
    }
    return "Unknown";
}

folly::Expected<int, ParseError> parse_positive_int(const std::string& s) {
    if (s.empty()) return folly::makeUnexpected(ParseError::EmptyInput);
    try {
        size_t pos;
        int val = std::stoi(s, &pos);
        if (pos != s.size()) return folly::makeUnexpected(ParseError::InvalidFormat);
        if (val < 0) return folly::makeUnexpected(ParseError::InvalidFormat);
        return val;
    } catch (const std::out_of_range&) {
        return folly::makeUnexpected(ParseError::Overflow);
    } catch (...) {
        return folly::makeUnexpected(ParseError::InvalidFormat);
    }
}

void example_expected_basic() {
    std::cout << "\n=== 示例 1: Expected<T,E> 基础 ===\n";

    for (const auto& input : {"42", "", "abc", "99999999999", "-5"}) {
        auto result = parse_positive_int(input);
        if (result.hasValue()) {
            std::cout << "  parse(\"" << input << "\") = " << result.value() << "\n";
        } else {
            std::cout << "  parse(\"" << input << "\") 错误: "
                      << to_string(result.error()) << "\n";
        }
    }
}

// -----------------------------------------------------------------------------
// 示例 2：Expected 链式处理（手动 if/else 短路模式）
// folly::Expected::then() 不 flatten 内层 Expected，所以用手动链接更清晰。
// 成功时继续处理，失败时提前返回——类似 Rust 的 ? 运算符语义。
// -----------------------------------------------------------------------------
using IntResult    = folly::Expected<int, ParseError>;
using StringResult = folly::Expected<std::string, ParseError>;

StringResult process(const std::string& input) {
    // 步骤 1：解析
    auto parsed = parse_positive_int(input);
    if (!parsed) return folly::makeUnexpected(parsed.error());  // 短路

    // 步骤 2：检查范围
    int doubled = parsed.value() * 2;
    if (doubled > 1000) return folly::makeUnexpected(ParseError::Overflow);

    // 步骤 3：转字符串
    return "result=" + std::to_string(doubled);
}

void example_expected_chain() {
    std::cout << "\n=== 示例 2: Expected 链式处理（手动短路模式）===\n";

    for (const auto& [input, desc] : std::vector<std::pair<std::string,std::string>>{
        {"21",  "正常"},
        {"abc", "解析失败"},
        {"999", "溢出"},
    }) {
        auto r = process(input);
        if (r) {
            std::cout << "  " << desc << "(\"" << input << "\"): " << r.value() << "\n";
        } else {
            std::cout << "  " << desc << "(\"" << input << "\"): 错误="
                      << to_string(r.error()) << "\n";
        }
    }
}

// -----------------------------------------------------------------------------
// 示例 3：Future chain 中的 thenError — 异常拦截与恢复
// thenError 相当于 chain 中的 catch，可以恢复或重新传播错误。
// -----------------------------------------------------------------------------
void example_future_then_error() {
    std::cout << "\n=== 示例 3: Future chain 中的 thenError ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);

    // 场景：读取配置 → 解析 → 验证，任一步失败都走降级逻辑
    auto result = folly::makeFuture(std::string("invalid_json{"))
        .via(executor.get())
        .thenValue([](std::string raw) -> std::string {
            std::cout << "  [step1] 接收到原始数据\n";
            // 模拟解析失败
            throw std::runtime_error("JSON 解析失败: 格式错误");
            return raw;
        })
        .thenValue([](std::string parsed) -> std::string {
            // 这里被跳过，因为上一步抛了异常
            std::cout << "  [step2] 这行不会执行\n";
            return parsed + "_validated";
        })
        .thenError(
            folly::tag_t<std::runtime_error>{},
            [](const std::runtime_error& e) -> std::string {
                std::cout << "  [thenError] 捕获: " << e.what() << "\n";
                std::cout << "  [thenError] 使用默认配置降级\n";
                return "default_config";  // 恢复：返回降级值
            }
        )
        .thenValue([](std::string cfg) -> std::string {
            // thenError 恢复后，chain 继续执行
            std::cout << "  [step3] 使用配置: " << cfg << "\n";
            return cfg + "_applied";
        })
        .get();

    std::cout << "  最终结果: " << result << "\n";
    executor->join();
}

// -----------------------------------------------------------------------------
// 示例 4：Try → Expected 互转
// 有时需要在两种错误处理风格之间转换。
// -----------------------------------------------------------------------------
void example_try_expected_interop() {
    std::cout << "\n=== 示例 4: Try 与 Expected 互转 ===\n";

    // Try → Expected：把任意异常转为已知错误码
    auto try_to_expected = [](folly::Try<int> t) -> folly::Expected<int, ParseError> {
        if (t.hasValue()) return t.value();
        // 根据异常类型映射到错误码
        try {
            t.exception().throw_exception();
        } catch (const std::out_of_range&) {
            return folly::makeUnexpected(ParseError::Overflow);
        } catch (...) {
            return folly::makeUnexpected(ParseError::InvalidFormat);
        }
        return folly::makeUnexpected(ParseError::InvalidFormat);
    };

    folly::Try<int> failed_try{
        folly::make_exception_wrapper<std::out_of_range>("数值太大")
    };

    auto expected = try_to_expected(failed_try);
    std::cout << "  Try(out_of_range) → Expected error: "
              << to_string(expected.error()) << "\n";

    // Expected → Try：把错误码包装成异常
    auto expected_to_try = [](folly::Expected<int, ParseError> e) -> folly::Try<int> {
        if (e.hasValue()) return folly::Try<int>(e.value());
        return folly::Try<int>(
            folly::make_exception_wrapper<std::runtime_error>(
                "ParseError: " + to_string(e.error())
            )
        );
    };

    auto bad_expected = folly::makeUnexpected(ParseError::EmptyInput);
    auto try_result = expected_to_try(
        folly::Expected<int, ParseError>(bad_expected)
    );
    std::cout << "  Expected(EmptyInput) → Try exception: "
              << try_result.exception().what() << "\n";
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "==========================================\n";
    std::cout << "  Chapter 06: Try/Expected — Advanced     \n";
    std::cout << "==========================================\n";

    example_expected_basic();
    example_expected_chain();
    example_future_then_error();
    example_try_expected_interop();

    std::cout << "\n完成。运行 ch06_pitfalls 了解常见错误处理陷阱。\n";
    return 0;
}
