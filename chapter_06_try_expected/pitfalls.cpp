// =============================================================================
// chapter_06_try_expected/pitfalls.cpp
// 主题：Try / Expected 三个高频陷阱
// =============================================================================

#include <folly/Expected.h>
#include <folly/Try.h>
#include <folly/executors/CPUThreadPoolExecutor.h>
#include <folly/futures/Future.h>
#include <glog/logging.h>

#include <iostream>
#include <string>

// =============================================================================
// 陷阱 1：忘记检查 Try 状态直接取值
// =============================================================================
//
// 问题描述：
//   folly::Try<T>::value() 在 Try 持有异常时会重新抛出该异常。
//   这和 std::optional::value() 在空时抛出 std::bad_optional_access 类似。
//   不同的是 Try 抛出的是原始异常，可能是任意类型，调用者如果没有对应
//   catch 块，异常会继续向上传播，可能在完全意想不到的地方终止程序。
//
//   最危险的场景是：在析构函数或线程池 callback 里调用 value()，
//   此时抛出的异常无法被外层捕获，直接导致 terminate()。

void pitfall1_unchecked_value() {
    std::cout << "\n=== 陷阱 1: 不检查 Try 直接取值 ===\n";

    auto try_parse = [](const std::string& s) -> folly::Try<int> {
        return folly::makeTryWith([&]() -> int {
            return std::stoi(s);
        });
    };

    // ❌ 错误：不检查直接取值，失败时抛异常
    auto result = try_parse("not_a_number");
    try {
        int v = result.value();  // 抛出 std::invalid_argument
        (void)v;
    } catch (const std::exception& e) {
        std::cout << "  直接 value() 抛出: " << e.what() << "\n";
    }

    // ✅ 正确做法 1：先检查 hasValue()
    if (result.hasValue()) {
        std::cout << "  值: " << result.value() << "\n";
    } else {
        std::cout << "  解析失败: " << result.exception().what() << "\n";
    }

    // ✅ 正确做法 2：value_or（需自己实现，Try 没有内置 value_or）
    auto value_or = [](folly::Try<int>& t, int fallback) {
        return t.hasValue() ? t.value() : fallback;
    };
    std::cout << "  value_or(-1): " << value_or(result, -1) << "\n";

    // ✅ 正确做法 3：捕获具体异常类型
    auto result2 = try_parse("abc");
    try {
        int v = result2.value();
        std::cout << "  值: " << v << "\n";
    } catch (const std::invalid_argument& e) {
        std::cout << "  invalid_argument: " << e.what() << "\n";
    } catch (const std::out_of_range& e) {
        std::cout << "  out_of_range: " << e.what() << "\n";
    }
}

// =============================================================================
// 陷阱 2：Expected 的 Error 类型设计不当
// =============================================================================
//
// 问题描述：
//   Expected<T, E> 的 E 类型选择很重要。常见的错误设计：
//
//   1. E = std::string：字符串错误消息在错误处理中无法 switch/match，
//      调用方必须字符串比较，脆弱且无法穷举检查。
//
//   2. E = int / E = bool：太过粗粒度，调用方无法区分不同错误原因，
//      只能知道"失败了"，无法做针对性恢复。
//
//   3. 错误码不穷举（没有 default 分支）：如果 enum 新增了错误码，
//      编译器能警告未处理的 case（-Wswitch-enum），这是 enum 的优势，
//      但实际中很多人用 default: break 放弃了这个保护。
//
// 正确的 E 类型设计原则：
//   - 用 enum class 而不是 int/string
//   - 每个错误码代表一种可恢复/处理的失败原因
//   - 不要用 enum 值来传递详细信息（详细信息放日志，不放错误类型）
//   - 如果错误类型真的无法预知，用 Try<T> 而不是 Expected<T, E>

enum class DbError { NotFound, Timeout, ConnectionFailed, PermissionDenied };
enum class AppError { InvalidInput, NotFound, Unavailable };

// 业务层将底层 DbError 转换为 AppError：信息向上传递时抽象化
AppError to_app_error(DbError db_err) {
    switch (db_err) {
        case DbError::NotFound:         return AppError::NotFound;
        case DbError::Timeout:          return AppError::Unavailable;
        case DbError::ConnectionFailed: return AppError::Unavailable;
        case DbError::PermissionDenied: return AppError::InvalidInput;
    }
    return AppError::Unavailable;
}

void pitfall2_error_type_design() {
    std::cout << "\n=== 陷阱 2: Expected Error 类型设计 ===\n";

    // ❌ 糟糕的设计：E = std::string
    using BadResult = folly::Expected<int, std::string>;
    auto bad_find = [](int key) -> BadResult {
        if (key < 0) return folly::makeUnexpected(std::string("not found"));
        return key * 2;
    };
    auto r = bad_find(-1);
    // 只能字符串比较，无法 switch，无法穷举
    if (!r && r.error() == "not found") {
        std::cout << "  ❌ 字符串错误码：脆弱，无法穷举\n";
    }

    // ✅ 好的设计：E = enum class，分层抽象
    using DbResult  = folly::Expected<std::string, DbError>;
    using AppResult = folly::Expected<std::string, AppError>;

    auto db_query = [](const std::string& key) -> DbResult {
        if (key.empty()) return folly::makeUnexpected(DbError::NotFound);
        return "value_of_" + key;
    };

    auto app_get = [&db_query](const std::string& key) -> AppResult {
        auto db_res = db_query(key);
        if (!db_res) {
            return folly::makeUnexpected(to_app_error(db_res.error()));
        }
        return db_res.value();
    };

    auto ok  = app_get("user_123");
    auto err = app_get("");

    std::cout << "  app_get(\"user_123\"): "
              << (ok ? ok.value() : "error") << "\n";
    std::cout << "  app_get(\"\"): error=";
    if (!err) {
        switch (err.error()) {
            case AppError::NotFound:    std::cout << "NotFound\n"; break;
            case AppError::Unavailable: std::cout << "Unavailable\n"; break;
            case AppError::InvalidInput:std::cout << "InvalidInput\n"; break;
        }
    }
}

// =============================================================================
// 陷阱 3：thenError 位置影响错误传播范围
// =============================================================================
//
// 问题描述：
//   在 Future chain 里，thenError 的位置决定了它能捕获哪些步骤的异常。
//   thenError 只能捕获它"之前"的步骤抛出的异常，它"之后"的步骤异常
//   不在其捕获范围内。
//
//   这和 try/catch 块的作用域规则完全一致，但在链式写法中容易产生误解：
//   有人以为末尾的 thenError 能捕获整条链上的所有异常，实则不然。
//
// 另一个常见错误：thenError 里忘记处理或重新抛出异常，导致错误被静默吞掉，
// chain 看起来成功了，但结果是错误的默认值。

void pitfall3_then_error_position() {
    std::cout << "\n=== 陷阱 3: thenError 位置与作用域 ===\n";

    auto executor = std::make_shared<folly::CPUThreadPoolExecutor>(2);

    // ❌ 错误：thenError 放在末尾，却以为能捕获前面所有异常
    // 这里演示：step1 正常，step2 抛异常，step3 的 thenError 可以捕获到
    auto result1 = folly::makeFuture(1)
        .via(executor.get())
        .thenValue([](int x) {
            std::cout << "  step1 ok\n";
            return x + 1;
        })
        .thenValue([](int x) -> int {
            std::cout << "  step2 throws\n";
            throw std::runtime_error("step2 失败");
            return x;
        })
        .thenValue([](int x) -> int {
            std::cout << "  step3 不会执行\n";
            return x;
        })
        .thenError(
            folly::tag_t<std::runtime_error>{},
            [](const std::runtime_error& e) -> int {
                std::cout << "  末尾 thenError 捕获: " << e.what() << "\n";
                return -1;
            }
        )
        .get();
    std::cout << "  result1 = " << result1 << "\n";

    // ✅ 关键：thenError 后面的步骤如果抛异常，不会被前面的 thenError 捕获
    auto result2 = folly::makeFuture(1)
        .via(executor.get())
        .thenValue([](int x) -> int {
            throw std::runtime_error("step1 失败");
            return x;
        })
        .thenError(
            folly::tag_t<std::runtime_error>{},
            [](const std::runtime_error& e) -> int {
                std::cout << "  中间 thenError 恢复: " << e.what() << "\n";
                return 0;  // 恢复值
            }
        )
        .thenValue([](int x) -> int {
            // 这里在 thenError 之后，不受上面 thenError 保护
            // 如果这里抛异常，会继续向上传播
            std::cout << "  thenError 之后继续执行，x=" << x << "\n";
            return x + 100;
        })
        .get();
    std::cout << "  result2 = " << result2 << "\n";

    executor->join();
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "==========================================\n";
    std::cout << "  Chapter 06: Try/Expected — Pitfalls    \n";
    std::cout << "==========================================\n";

    pitfall1_unchecked_value();
    pitfall2_error_type_design();
    pitfall3_then_error_position();

    std::cout << "\n完成。已覆盖 Try/Expected 三个核心陷阱。\n";
    std::cout << "下一步：运行 app/ 目录下的综合应用。\n";
    return 0;
}
