# benchmark 需要额外链接 follybenchmark（runBenchmarks / BENCHMARK 宏的实现）
add_folly_executable(ch12_benchmark benchmark.cpp)
target_link_libraries(ch12_benchmark PRIVATE Folly::follybenchmark)
