# cmake/folly_helpers.cmake
# 统一的 Folly 可执行 target 配置宏
# 用法: add_folly_executable(<target_name> <source_file>)

macro(add_folly_executable target source)
    add_executable(${target} ${source})
    target_link_libraries(${target}
        PRIVATE
            Folly::folly
            glog::glog
            gflags
            Threads::Threads
    )
    target_compile_options(${target}
        PRIVATE
            -Wall
            -Wextra
            -Wno-unused-parameter
    )
    target_include_directories(${target}
        PRIVATE
            ${CMAKE_SOURCE_DIR}
    )
endmacro()
