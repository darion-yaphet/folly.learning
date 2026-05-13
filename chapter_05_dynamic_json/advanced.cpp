// =============================================================================
// chapter_05_dynamic_json/advanced.cpp
// 主题：类型检查、结构体映射、大 JSON 性能
// =============================================================================
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  动态类型的代价：运行时类型错误                                            │
// └─────────────────────────────────────────────────────────────────────────┘
//
// folly::dynamic 的便利性是有代价的：类型错误从编译期推迟到了运行时。
// 当你调用 getInt() 但实际存储的是 string，会抛出 folly::TypeError 异常。
//
// 正确处理方式有两种：
// 1. 防御性检查：在取值前调用 isInt() / isString() 等判断
// 2. try/catch：捕获 folly::TypeError，给出友好错误信息
//
// Facebook 内部的最佳实践是：对外部数据（网络、文件）使用防御性检查；
// 对内部数据（自己构造的 dynamic）可以直接取值（性能更优）。
//
// ┌─────────────────────────────────────────────────────────────────────────┐
// │  dynamic → 结构体：类型安全的数据提取模式                                 │
// └─────────────────────────────────────────────────────────────────────────┘
//
// 在实际系统中，解析 JSON 后通常要将数据映射到 C++ 结构体，以获得编译期
// 类型安全和更好的代码可读性。这个"dynamic → struct"的转换层是 Folly
// JSON 使用的核心模式。
//
// 关键原则：只在边界（parse 函数）做类型检查，结构体内部保持强类型。
// =============================================================================

#include <folly/dynamic.h>
#include <folly/json.h>
#include <glog/logging.h>

#include <iostream>
#include <string>
#include <vector>

// -----------------------------------------------------------------------------
// 示例 1：安全类型检查与访问
// isType() 系列方法用于在取值前验证类型。
// -----------------------------------------------------------------------------
void example_type_check() {
    std::cout << "\n=== 示例 1: 类型检查与安全访问 ===\n";

    folly::dynamic mixed = folly::dynamic::array(
        42, "hello", 3.14, true, nullptr,
        folly::dynamic::array(1, 2, 3)
    );

    for (size_t i = 0; i < mixed.size(); ++i) {
        const auto& v = mixed[i];
        std::cout << "  [" << i << "] type=";
        if (v.isNull())   std::cout << "null\n";
        else if (v.isBool())   std::cout << "bool   val=" << v.getBool() << "\n";
        else if (v.isInt())    std::cout << "int    val=" << v.getInt()  << "\n";
        else if (v.isDouble()) std::cout << "double val=" << v.getDouble() << "\n";
        else if (v.isString()) std::cout << "string val=" << v.getString() << "\n";
        else if (v.isArray())  std::cout << "array  size=" << v.size() << "\n";
        else if (v.isObject()) std::cout << "object size=" << v.size() << "\n";
    }

    // getDefault：key 不存在时返回默认值，避免异常
    folly::dynamic obj = folly::dynamic::object("port", 8080);
    auto port_dyn    = obj.getDefault("port",    folly::dynamic(9090));
    auto timeout_dyn = obj.getDefault("timeout", folly::dynamic(1000));
    int port    = port_dyn.getInt();
    int timeout = timeout_dyn.getInt();
    std::cout << "  port=" << port << " timeout=" << timeout << "（默认值）\n";
}

// -----------------------------------------------------------------------------
// 示例 2：dynamic → 结构体映射
// 将 JSON 解析结果转换为强类型 C++ 结构体，集中做类型检查。
// -----------------------------------------------------------------------------
struct ServiceConfig {
    std::string name;
    int port;
    int timeout_ms;
    bool debug;
    std::vector<std::string> features;
};

ServiceConfig parse_config(const folly::dynamic& d) {
    ServiceConfig cfg;
    cfg.name       = d["name"].getString();
    cfg.port       = d["port"].getInt();
    auto timeout_dyn = d.getDefault("timeout_ms", folly::dynamic(1000));
    auto debug_dyn   = d.getDefault("debug", folly::dynamic(false));
    cfg.timeout_ms = timeout_dyn.getInt();
    cfg.debug      = debug_dyn.getBool();

    if (d.count("features")) {
        for (const auto& f : d["features"]) {
            cfg.features.push_back(f.getString());
        }
    }
    return cfg;
}

void example_struct_mapping() {
    std::cout << "\n=== 示例 2: dynamic → 结构体映射 ===\n";

    std::string json = R"({
        "name": "ranking-service",
        "port": 9090,
        "timeout_ms": 200,
        "debug": true,
        "features": ["recall", "ranking", "rerank"]
    })";

    folly::dynamic d = folly::parseJson(json);
    ServiceConfig cfg = parse_config(d);

    std::cout << "  name:       " << cfg.name       << "\n";
    std::cout << "  port:       " << cfg.port       << "\n";
    std::cout << "  timeout_ms: " << cfg.timeout_ms << "\n";
    std::cout << "  debug:      " << cfg.debug      << "\n";
    std::cout << "  features:   ";
    for (const auto& f : cfg.features) std::cout << f << " ";
    std::cout << "\n";
}

// -----------------------------------------------------------------------------
// 示例 3：结构体 → dynamic（序列化）
// 将结构体转换回 dynamic 以便序列化输出，常用于日志和 API 响应构造。
// -----------------------------------------------------------------------------
folly::dynamic to_dynamic(const ServiceConfig& cfg) {
    auto features = folly::dynamic::array();
    for (const auto& f : cfg.features) {
        features.push_back(f);
    }
    return folly::dynamic::object
        ("name",       cfg.name)
        ("port",       cfg.port)
        ("timeout_ms", cfg.timeout_ms)
        ("debug",      cfg.debug)
        ("features",   std::move(features));
}

void example_serialize() {
    std::cout << "\n=== 示例 3: 结构体 → dynamic → JSON ===\n";

    ServiceConfig cfg{
        "search-service", 8080, 500, false,
        {"query-parse", "recall", "ranking"}
    };

    folly::dynamic d = to_dynamic(cfg);
    std::cout << folly::toPrettyJson(d) << "\n";
}

// -----------------------------------------------------------------------------
// 示例 4：修改 dynamic 对象
// dynamic 支持就地修改，包括插入、更新、删除字段。
// -----------------------------------------------------------------------------
void example_mutate() {
    std::cout << "\n=== 示例 4: 修改 dynamic 对象 ===\n";

    folly::dynamic config = folly::parseJson(R"({"version":1,"flags":[]})");

    // 更新字段
    config["version"] = 2;

    // 向数组追加
    config["flags"].push_back("feature_a");
    config["flags"].push_back("feature_b");

    // 新增字段
    config["updated_at"] = "2026-05-13";

    // 删除字段
    config.erase("updated_at");

    std::cout << "  修改后: " << folly::toJson(config) << "\n";
    std::cout << "  flags 数量: " << config["flags"].size() << "\n";
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "==========================================\n";
    std::cout << "  Chapter 05: dynamic/JSON — Advanced     \n";
    std::cout << "==========================================\n";

    example_type_check();
    example_struct_mapping();
    example_serialize();
    example_mutate();

    std::cout << "\n完成。运行 ch05_pitfalls 了解 dynamic 常见陷阱。\n";
    return 0;
}
