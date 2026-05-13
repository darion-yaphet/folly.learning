// =============================================================================
// chapter_05_dynamic_json/pitfalls.cpp
// 主题：dynamic / JSON 三个高频陷阱
// =============================================================================

#include <folly/dynamic.h>
#include <folly/json.h>
#include <glog/logging.h>

#include <chrono>
#include <iostream>
#include <string>

// =============================================================================
// 陷阱 1：类型不匹配直接抛 TypeError，null 未检查导致崩溃
// =============================================================================
//
// 问题描述：
//   getInt() / getString() 等方法在类型不匹配时会抛出 folly::TypeError。
//   更危险的是 null 检查：如果一个字段可能是 null（JSON 中合法），
//   你调用 getString() 时会立即崩溃，而不是得到空字符串。
//
//   这在处理外部 API 返回的 JSON 时极易出错，因为很多 API 对可选字段
//   返回 null 而不是省略该字段。
//
// 修复方法：
//   对外部数据，在取值前始终检查 isNull() / isType()，或使用 getDefault()。

void pitfall1_type_mismatch() {
    std::cout << "\n=== 陷阱 1: 类型不匹配 / null 未检查 ===\n";

    // ❌ 危险：直接 getInt()，实际是 string
    folly::dynamic bad = folly::dynamic::object("count", "42");  // 注意："42" 是字符串
    try {
        int n = bad["count"].getInt();  // TypeError！
        (void)n;
    } catch (const folly::TypeError& e) {
        std::cout << "  TypeError: " << e.what() << "\n";
    }

    // ❌ 更危险：API 返回 null，直接 getString()
    folly::dynamic api_resp = folly::dynamic::object
        ("user_name", nullptr)  // 用户未登录，name 为 null
        ("score",     100);
    try {
        std::string name = api_resp["user_name"].getString();  // TypeError on null!
        (void)name;
    } catch (const folly::TypeError& e) {
        std::cout << "  null getString TypeError: " << e.what() << "\n";
    }

    // ✅ 正确做法：isNull() + isString() 双重检查
    auto safe_get_string = [](const folly::dynamic& d,
                               const std::string& key,
                               const std::string& default_val) -> std::string {
        if (!d.count(key)) return default_val;
        const auto& v = d[key];
        if (v.isNull() || !v.isString()) return default_val;
        return v.getString();
    };

    std::string name = safe_get_string(api_resp, "user_name", "(anonymous)");
    std::cout << "  安全取值 user_name: " << name << "\n";

    // ✅ getDefault：保存到局部变量再使用
    auto score_dyn = api_resp.getDefault("score", folly::dynamic(0));
    std::cout << "  score: " << (score_dyn.isInt() ? score_dyn.getInt() : 0) << "\n";
}

// =============================================================================
// 陷阱 2：访问不存在的 key 时行为
// =============================================================================
//
// 问题描述：
//   operator[] 在 key 不存在时的行为取决于上下文：
//   - 对 object 用 [] 读取不存在的 key → 返回 null dynamic（不抛异常！）
//   - 对 array 越界访问 → 抛 std::out_of_range
//
//   这种不一致性是陷阱根源：你以为 obj["missing_key"] 会抛异常，
//   实际它悄悄返回 null，然后你在 null 上调用 getInt() 才崩溃，
//   错误定位变得很困难。
//
// 修复方法：
//   用 count(key) 先检查 key 是否存在，或用 getDefault() 提供回退值。
//   对 array 越界，用 size() 校验索引。

void pitfall2_missing_key() {
    std::cout << "\n=== 陷阱 2: 访问不存在的 key ===\n";

    folly::dynamic obj = folly::dynamic::object("a", 1);

    // ✅ 先用 count() 判断，再访问 key——避免 operator[] 插入 null 值
    if (obj.count("b")) {
        std::cout << "  b = " << obj["b"].getInt() << "\n";
    } else {
        std::cout << "  key 'b' 不存在，跳过\n";
    }

    // ❌ 陷阱：直接 obj["b"] 访问不存在的 key 会在对象里插入 null 值
    //    之后再 count("b") 就返回 1，getInt() 对 null 抛 TypeError
    //    （已注释，演示错误模式）：
    // auto& missing = obj["b"];  // 插入 null
    // obj.count("b");            // 返回 1（已被插入）
    // obj["b"].getInt();         // TypeError: null.getInt()

    // ✅ 演示：对 null 的 getInt() 抛 TypeError
    folly::dynamic null_val = nullptr;
    try {
        int val = null_val.getInt();
        (void)val;
    } catch (const folly::TypeError& e) {
        std::cout << "  null.getInt() TypeError: " << e.what() << "\n";
    }

    // ✅ 正确：getDefault 提供后备值（保存到局部变量再取值）
    auto b_dyn = obj.getDefault("b", folly::dynamic(99));
    std::cout << "  getDefault(\"b\", 99) = " << b_dyn.getInt() << "\n";

    // array 越界
    folly::dynamic arr = folly::dynamic::array(1, 2, 3);
    try {
        auto& v = arr[10];
        (void)v;
    } catch (const std::out_of_range& e) {
        std::cout << "  array 越界: " << e.what() << "\n";
    }
}

// =============================================================================
// 陷阱 3：大 JSON 的内存开销
// =============================================================================
//
// 问题描述：
//   folly::dynamic 为了支持动态类型，每个节点都需要存储类型标签和 union。
//   在解析包含数十万元素的大型 JSON 时（如批量数据导出、推荐系统的物料池），
//   dynamic 的内存占用可能是原始 JSON 字符串的 5-10 倍。
//
//   具体来说：
//   - 每个 dynamic 对象约 32 字节（类型标签 + union + 对齐）
//   - 每个 string 额外分配堆内存
//   - object 内部用 std::map/std::unordered_map，有额外指针开销
//
//   100MB 的 JSON 解析后可能占用 500MB-1GB 内存，在内存受限的容器里
//   直接 OOM。
//
// 修复方法：
//   1. 流式解析：只解析需要的字段，不构建完整的 dynamic 树
//   2. 批量处理：分批次处理大型 JSON 数组
//   3. 结构体映射后立即丢弃 dynamic：parse → struct → dynamic.reset()
//   4. 对性能敏感路径考虑 simdjson 或其他高效 JSON 库

void pitfall3_large_json_memory() {
    std::cout << "\n=== 陷阱 3: 大 JSON 内存开销 ===\n";

    // 构造一个中等大小的 JSON（5000 个对象）用于演示
    auto build_large_json = [](int n) {
        auto arr = folly::dynamic::array();
        for (int i = 0; i < n; ++i) {
            arr.push_back(folly::dynamic::object
                ("id",    i)
                ("name",  "item_" + std::to_string(i))
                ("score", static_cast<double>(i) * 0.1)
                ("tags",  folly::dynamic::array("a", "b", "c")));
        }
        return folly::toJson(arr);
    };

    constexpr int kItems = 5000;
    std::string json_str = build_large_json(kItems);
    std::cout << "  JSON 字符串大小: " << json_str.size() / 1024 << " KB\n";

    // ❌ 反模式：解析整个大 JSON，只使用其中一小部分
    {
        auto start = std::chrono::steady_clock::now();
        folly::dynamic all = folly::parseJson(json_str);
        auto parse_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count();

        // 只用第一个元素的 id
        int first_id = all[0]["id"].getInt();
        std::cout << "  解析全量（" << kItems << " 项）耗时: " << parse_ms
                  << "ms，但只用了 id=" << first_id << "\n";
    }

    // ✅ 正确做法：parse → 立即提取需要的数据 → dynamic 自动析构
    {
        auto start = std::chrono::steady_clock::now();
        folly::dynamic all = folly::parseJson(json_str);

        // 立即提取所有需要的字段到 native 结构体
        struct Item { int id; double score; };
        std::vector<Item> items;
        items.reserve(all.size());
        for (const auto& elem : all) {
            // asDouble() 比 getDouble() 更宽松：int64 也能转为 double
            // getDouble() 要求严格类型匹配，JSON 的 0.0 可能被解析为 int64(0)
            items.push_back({
                static_cast<int>(elem["id"].getInt()),
                elem["score"].asDouble()
            });
        }
        // all 在这里析构，内存立即释放

        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count();
        std::cout << "  parse → 提取 → 释放 dynamic 耗时: " << ms << "ms\n";
        std::cout << "  提取到 " << items.size() << " 个 Item，内存是 "
                  << items.size() * sizeof(Item) << " bytes（远小于 dynamic）\n";
    }
}

int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "==========================================\n";
    std::cout << "  Chapter 05: dynamic/JSON — Pitfalls    \n";
    std::cout << "==========================================\n";

    pitfall1_type_mismatch();
    pitfall2_missing_key();
    pitfall3_large_json_memory();

    std::cout << "\n完成。已覆盖 dynamic/JSON 三个核心陷阱。\n";
    std::cout << "下一章：运行 chapter_06_try_expected 学习错误处理。\n";
    return 0;
}
