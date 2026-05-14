cmake_minimum_required(VERSION 3.16)

# macOS: 明确使用与当前系统匹配的 SDK，避免 SDK 版本混用导致头文件冲突
# MacOSX.sdk 可能软链接到更新版本的 SDK，而 C++ 标准库头文件路径不匹配
if(APPLE AND NOT CMAKE_OSX_SYSROOT)
    execute_process(
        COMMAND xcrun --sdk macosx14.5 --show-sdk-path
        OUTPUT_VARIABLE _sdk_path
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
    if(_sdk_path)
        set(CMAKE_OSX_SYSROOT "${_sdk_path}" CACHE PATH "macOS SDK path" FORCE)
        message(STATUS "Using macOS SDK: ${_sdk_path}")
    endif()
endif()

project(folly_learning CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(folly REQUIRED)
find_package(gflags REQUIRED)
find_package(glog REQUIRED)
find_package(Threads REQUIRED)

include(cmake/folly_helpers.cmake)

# 注册各 chapter（逐步取消注释）
add_subdirectory(chapter_01_future_promise)
add_subdirectory(chapter_02_executor)
add_subdirectory(chapter_03_synchronized)
add_subdirectory(chapter_04_concurrent_containers)
add_subdirectory(chapter_05_dynamic_json)
add_subdirectory(chapter_06_try_expected)
add_subdirectory(app)
add_subdirectory(chapter_07_iobuf)
add_subdirectory(chapter_08_eventbase)
add_subdirectory(chapter_09_fibers)
add_subdirectory(chapter_10_format_string)
add_subdirectory(chapter_11_logging)
add_subdirectory(chapter_12_benchmark)
