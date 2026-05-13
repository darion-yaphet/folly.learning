// =============================================================================
// chapter_05_dynamic_json/basic.cpp
// 主题：folly::dynamic 基础用法
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  为什么需要 folly::dynamic？                                              │
// └─────────────────────────────────────────────────────────────────────────┘
//
// C++ 是强静态类型语言，这在大多数场景下是优势，但处理动态结构化数据（JSON、
// 配置、跨服务协议）时却非常笨拙。在没有 folly::dynamic 之前，Facebook 的
// 工程师处理 JSON 数据通常有两种方式：
//
// 1. 手写 struct + 序列化/反序列化代码
//    每新增一个字段就要修改 struct 定义和解析代码，维护成本极高。
//    在协议频繁变更的服务中（A/B 实验、功能开关），这种方式几乎不可行。
//
// 2. 直接用字符串拼接/解析
//    既不安全（类型错误只在运行时暴露），也难以维护，更容易引入安全漏洞。
//
// folly::dynamic 提供了第三条路：一个类型安全的动态类型容器，可以持有
// bool、int、double、string、array、object 中的任意一种，并支持运行时
// 类型检查和类型转换。它是 Facebook 内部 JSON 处理的标准工具。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  folly::dynamic 与 JSON 的关系                                            │
// └─────────────────────────────────────────────────────────────────────────┘
//
// folly::dynamic 是 JSON 的 C++ 内存表示：JSON 的 6 种类型（null、bool、
// number、string、array、object）恰好对应 dynamic 的内部类型。
//
// folly::parseJson(str)  →  将 JSON 字符串解析为 folly::dynamic 对象树
// folly::toJson(dyn)     →  将 folly::dynamic 对象树序列化为 JSON 字符串
//
// 这使得 dynamic 成为处理任意 JSON 结构的理想工具，无需预先定义 schema。
// =============================================================================

#include <folly/dynamic.h>
#include <folly/json.h>
#include <glog/logging.h>

#include <iostream>
#include <string>

// -----------------------------------------------------------------------------
// 示例 1：构造各种类型的 dynamic 值
// -----------------------------------------------------------------------------
void example_construct() {
    std::cout << "\n=== 示例 1: 构造 dynamic 值 ===\n";

    folly::dynamic null_val   = nullptr;
    folly::dynamic bool_val   = true;
    folly::dynamic int_val    = 42;
    folly::dynamic double_val = 3.14;
    folly::dynamic str_val    = "hello folly";

    std::cout << "  null:   " << folly::toJson(null_val)   << "\n";
    std::cout << "  bool:   " << folly::toJson(bool_val)   << "\n";
    std::cout << "  int:    " << folly::toJson(int_val)    << "\n";
    std::cout << "  double: " << folly::toJson(double_val) << "\n";
    std::cout << "  string: " << folly::toJson(str_val)    << "\n";

    // 类型检查
    std::cout << "  int_val.isInt():    " << int_val.isInt()    << "\n";
    std::cout << "  int_val.isString(): " << int_val.isString() << "\n";
}

// -----------------------------------------------------------------------------
// 示例 2：构造 array 和 object
// dynamic::array() 和 dynamic::object() 是构造容器类型的惯用法。
// -----------------------------------------------------------------------------
void example_collections() {
    std::cout << "\n=== 示例 2: array 和 object ===\n";

    // 数组
    folly::dynamic arr = folly::dynamic::array(1, "two", 3.0, true, nullptr);
    std::cout << "  array: " << folly::toJson(arr) << "\n";
    std::cout << "  arr[1]: " << arr[1].getString() << "\n";
    std::cout << "  arr.size(): " << arr.size() << "\n";

    // 对象（类似 JSON object）
    folly::dynamic obj = folly::dynamic::object
        ("name", "Alice")
        ("age",  30)
        ("active", true);

    std::cout << "  object: " << folly::toJson(obj) << "\n";
    std::cout << "  obj[\"name\"]: " << obj["name"].getString() << "\n";
    std::cout << "  obj[\"age\"]:  " << obj["age"].getInt()    << "\n";

    // 嵌套结构
    folly::dynamic nested = folly::dynamic::object
        ("user", folly::dynamic::object
            ("id",   1001)
            ("tags", folly::dynamic::array("admin", "user")));

    std::cout << "  nested: " << folly::toJson(nested) << "\n";
    std::cout << "  user.id: " << nested["user"]["id"].getInt() << "\n";
    std::cout << "  user.tags[0]: " << nested["user"]["tags"][0].getString() << "\n";
}

// -----------------------------------------------------------------------------
// 示例 3：JSON 解析与序列化
// parseJson → dynamic → toJson 是处理外部 JSON 数据的标准流程。
// -----------------------------------------------------------------------------
void example_json_parse() {
    std::cout << "\n=== 示例 3: JSON 解析与序列化 ===\n";

    std::string json_str = R"({
        "service": "recommendation",
        "version": 2,
        "features": ["ranking", "recall", "rerank"],
        "config": {
            "timeout_ms": 100,
            "debug": false
        }
    })";

    // 解析 JSON 字符串
    folly::dynamic config = folly::parseJson(json_str);

    std::cout << "  service: " << config["service"].getString() << "\n";
    std::cout << "  version: " << config["version"].getInt() << "\n";
    std::cout << "  features[0]: " << config["features"][0].getString() << "\n";
    std::cout << "  timeout_ms: " << config["config"]["timeout_ms"].getInt() << "\n";

    // 修改后重新序列化
    config["version"] = 3;
    config["features"].push_back("monitor");

    // toPrettyJson 输出带缩进的格式
    std::cout << "  修改后:\n" << folly::toPrettyJson(config) << "\n";
}

// -----------------------------------------------------------------------------
// 示例 4：遍历 array 和 object
// -----------------------------------------------------------------------------
void example_iterate() {
    std::cout << "\n=== 示例 4: 遍历 array 和 object ===\n";

    folly::dynamic scores = folly::dynamic::object
        ("alice", 95)
        ("bob",   82)
        ("carol", 91);

    std::cout << "  遍历 object（key-value）:\n";
    for (auto& [key, val] : scores.items()) {
        std::cout << "    " << key.getString()
                  << " = " << val.getInt() << "\n";
    }

    folly::dynamic tags = folly::dynamic::array("fast", "safe", "concurrent");
    std::cout << "  遍历 array:\n";
    for (const auto& tag : tags) {
        std::cout << "    - " << tag.getString() << "\n";
    }
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "==========================================\n";
    std::cout << "  Chapter 05: dynamic/JSON — Basic        \n";
    std::cout << "==========================================\n";

    example_construct();
    example_collections();
    example_json_parse();
    example_iterate();

    std::cout << "\n完成。运行 ch05_advanced 查看类型检查和结构体映射。\n";
    return 0;
}
