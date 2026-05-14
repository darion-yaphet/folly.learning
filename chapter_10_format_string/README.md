# Chapter 10 — format / sformat / StringPiece / Conv

类型安全的字符串格式化、零拷贝字符串视图与高性能类型转换的完整工具集。

## 为什么需要它？

`printf` 系列函数是类型不安全的——格式占位符与实参类型完全依赖程序员手动对齐，
编译器警告覆盖并不完整。C++20 的 `std::format` 虽然解决了这一问题，但 Folly 的
`folly::format` 早已在 Facebook 生产环境大规模验证，并与 Folly IO 体系紧密集成。

`folly::format` 采用"流式写入"模型：`format()` 返回 Formatter 对象，可直接写入
`std::ostream`、`fbstring`、`folly::IOBuf` 等目标，无需生成中间 `std::string`。
`folly::sformat` 是最常用的封装，直接返回 `std::string`，适合需要字符串结果的场景。

`folly::StringPiece` 是比 `std::string_view`（C++17）更早的只读字符串视图实现，
构造时零拷贝，并额外提供 `subpiece()`、`startsWith()`、`split()` 等丰富操作。
在性能敏感路径上以 `StringPiece` 代替 `std::string` 传参，可完全避免堆分配。
`folly::to<T>()` 和 `tryTo<T>()` 提供类型安全的值转换，内部使用 SIMD 优化的数字
解析，比 `sscanf` 快数倍；`tryTo` 返回 `Expected`，适合无异常的错误处理场景。

## 示例内容

- `example_sformat_basic()` — sformat 的占位符、宽度、精度、进制等基础格式化
- `example_format_stream()` — format() 流式写入 ostream，避免中间字符串分配
- `example_string_piece()` — StringPiece 的构造、subpiece、startsWith/endsWith 操作
- `example_conv_to()` — to<T>() 安全类型转换及异常行为演示
- `example_conv_try_to()` — tryTo<T>() 返回 Expected，无异常错误处理

## 核心 API

`folly::sformat(fmt, args...)` — 类型安全格式化，返回 `std::string`  
`folly::format(fmt, args...)` — 返回 Formatter，可流式写入任意输出目标  
`folly::StringPiece` — 零拷贝只读字符串视图，含 `subpiece` / `split` 等扩展操作  
`folly::to<T>(val)` — 类型安全转换，失败时抛出 `ConversionError`  
`folly::tryTo<T>(val)` — 类型安全转换，返回 `folly::Expected<T, ConversionError>`  

## 运行

```bash
cd build
make ch10_format_string
./chapter_10_format_string/ch10_format_string
```

## 关键收获

- `folly::format` 与 `std::format` 语法相似，但更早标准化并深度集成 Folly IO 体系
- `sformat` 适合日常使用，`format().print(writer)` 适合零拷贝写入 IOBuf 或 socket
- `StringPiece` 在 Folly 内部 API 中无处不在，替代 `const std::string&` 可消除隐式拷贝
- `to<T>()` 比 `atoi` / `stoi` 更安全，比 `sscanf` 更快（SIMD 数字解析）
- `tryTo<T>()` 配合 `Expected` 实现无异常的错误处理，适合高频转换路径
