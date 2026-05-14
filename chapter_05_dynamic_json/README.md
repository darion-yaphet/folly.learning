# Chapter 05 — folly::dynamic 与 JSON

`folly::dynamic` 是一个类型安全的动态类型容器，用于在 C++ 中处理任意结构的 JSON 数据，无需预先定义 schema。

## 为什么需要它？

C++ 是强静态类型语言，在处理动态结构化数据（JSON、配置、跨服务协议）时十分笨拙。传统方案要么手写 struct 加序列化代码（每次字段变更都要同步修改），要么直接拼接字符串（类型错误只在运行时暴露）。在协议频繁变更的场景（A/B 实验、功能开关）中，这两种方式维护成本都极高。

`folly::dynamic` 提供了第三条路：一个可持有 bool、int、double、string、array、object 中任意一种的容器，并支持运行时类型检查与安全转换。它与 `folly::parseJson` / `folly::toJson` 直接对接，成为 Facebook 内部处理 JSON 的标准工具。

`folly::dynamic` 的便利性有代价——类型错误从编译期推迟到了运行时。Facebook 内部的最佳实践是：对外部数据（网络、文件）使用防御性检查（`isInt()`、`isNull()` 等），对自己构造的内部数据可以直接取值以获得更好性能。核心模式是在 JSON 边界做类型检查，然后映射到强类型 C++ 结构体，内部保持编译期安全。

## 文件说明

| 文件 | 内容摘要 |
|------|---------|
| `basic.cpp` | 构造各种类型的 dynamic 值；JSON 字符串与 dynamic 的相互解析和序列化；object/array 的增删改查 |
| `advanced.cpp` | `isType()` 防御性类型检查；`try/catch folly::TypeError` 错误处理；dynamic 到 C++ 结构体的映射模式 |
| `pitfalls.cpp` | 三个高频陷阱：类型不匹配抛 TypeError、null 未检查崩溃、大 JSON 反复序列化的性能问题 |

## 核心 API

- `folly::dynamic::object(k, v, ...)` — 构造 object 类型的 dynamic
- `folly::dynamic::array(v, ...)` — 构造 array 类型的 dynamic
- `folly::parseJson(str)` — JSON 字符串解析为 dynamic 对象树
- `folly::toJson(dyn)` — dynamic 对象树序列化为 JSON 字符串
- `dyn.isNull() / isInt() / isString() / isObject() / isArray()` — 运行时类型判断
- `dyn.getInt() / getString() / getBool()` — 取值（类型不匹配抛 folly::TypeError）
- `dyn.getDefault(key, defaultVal)` — 安全取值，键不存在时返回默认值
- `dyn[key] / dyn.find(key)` — object 字段访问

## 运行

```bash
cd build
make ch05_basic ch05_advanced ch05_pitfalls
./chapter_05_dynamic_json/ch05_basic
./chapter_05_dynamic_json/ch05_advanced
./chapter_05_dynamic_json/ch05_pitfalls
```

## 关键收获

- `folly::dynamic` 的 6 种内部类型与 JSON 的 6 种类型一一对应，天然适合做 JSON 的内存表示
- 对外部数据必须先用 `isNull()` / `isType()` 检查，API 返回 null 字段调用 `getString()` 会直接抛异常而非返回空字符串
- `getDefault()` 是处理可选字段的惯用写法，比先 `find` 再取值更简洁
- 边界处做类型检查、内部保持强类型结构体的"dynamic → struct"模式是生产代码的核心范式
- 不要在热路径上反复调用 `toJson()`，序列化开销不可忽视；应缓存序列化结果或只在输出时序列化一次
