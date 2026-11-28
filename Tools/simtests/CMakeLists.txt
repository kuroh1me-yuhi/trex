# world - engine-independent C++ core build and test entry point (S0 onward).
#
# Usage:
#   cmake -S Tools/simtests -B build/simtests -G Ninja
#   cmake --build build/simtests
#   ctest --test-dir build/simtests --output-on-failure
#   build/simtests/core_tests --bench <name>
#
# core collects Source/<Module>/Core/**/*.cpp recursively. Those files must
# not include any Unreal Engine header (game/12 分阶段执行计划.md section 1 rule 7).

cmake_minimum_required(VERSION 3.25)

project(WorldSimTests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

get_filename_component(WORLD_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

# --- engine-independent core library -----------------------------------------
file(GLOB_RECURSE WORLD_CORE_SOURCES CONFIGURE_DEPENDS
     "${WORLD_ROOT}/Source/*/Core/*.cpp")

if(WORLD_CORE_SOURCES)
    add_library(core STATIC ${WORLD_CORE_SOURCES})
    target_include_directories(core PUBLIC "${WORLD_ROOT}/Source")
    if(MSVC)
        target_compile_options(core PRIVATE /W4)
    else()
        target_compile_options(core PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    # S49b: the stream-power erosion kernel is the numeric hotspot (1024^2 x 150
    # iterations). Build it with -O2 even in Debug, otherwise one macro tile takes ~10x
    # longer and the test suite times out.
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        if(MSVC)
            set_source_files_properties(
                "${WORLD_ROOT}/Source/FactorySim/Core/World/TerrainErosion.cpp"
                PROPERTIES COMPILE_OPTIONS "/O2")
        else()
            set_source_files_properties(
                "${WORLD_ROOT}/Source/FactorySim/Core/World/TerrainErosion.cpp"
                PROPERTIES COMPILE_OPTIONS "-O2")
        endif()
    endif()
    message(STATUS "core: ${WORLD_CORE_SOURCES}")
else()
    # S0 ships no Core sources yet; keep the target so later stages only add files.
    message(STATUS "core: no Core/*.cpp yet (allowed for S0)")
    add_library(core INTERFACE)
    target_include_directories(core INTERFACE "${WORLD_ROOT}/Source")
endif()

# --- test executable ---------------------------------------------------------
file(GLOB WORLD_TEST_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp")

if(NOT WORLD_TEST_SOURCES)
    message(FATAL_ERROR "no test sources in ${CMAKE_CURRENT_SOURCE_DIR}/tests")
endif()

add_executable(core_tests ${WORLD_TEST_SOURCES})
target_link_libraries(core_tests PRIVATE core)
target_include_directories(core_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
if(MSVC)
    target_compile_options(core_tests PRIVATE /W4)
else()
    target_compile_options(core_tests PRIVATE -Wall -Wextra -Wpedantic)
endif()

# --- Z1 world profile tool ---------------------------------------------------
# 只读测量工具：海洋/群系占比、海岸曲折度、POI 密度、河流连通率、采样微秒数。
# 不属于测试（不进 ctest），手动跑：
#   build/simtests-release/z1_profile --seed 1 --size 10240 --out build/z1/v15 --tag v15
# 注意：每个 tools/z1_*.cpp 都是自带 main() 的独立工具，**必须一个文件一个 target**。
# 曾用通配符把多个工具编进同一个 target，结果 multiple definition of `main`（并行线新增
# z1_lake_*.cpp 时直接撞车）。这里改成自动为每个工具文件建一个同名 target。
file(GLOB Z1_TOOL_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/tools/z1_*.cpp")
foreach(Z1_TOOL_SRC ${Z1_TOOL_SOURCES})
    get_filename_component(Z1_TOOL_NAME ${Z1_TOOL_SRC} NAME_WE)
    add_executable(${Z1_TOOL_NAME} ${Z1_TOOL_SRC})
    target_link_libraries(${Z1_TOOL_NAME} PRIVATE core)
    if(MSVC)
        target_compile_options(${Z1_TOOL_NAME} PRIVATE /W4)
    else()
        target_compile_options(${Z1_TOOL_NAME} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()

enable_testing()
add_test(NAME core_tests COMMAND core_tests)
# S49b raised the budget to 900 s for the v6 macro tiles (~1-2 s each). S49d makes the
# eroded world the DEFAULT (WorldGenVersion 8), so every test that samples the default
# terrain now pays macro-tile builds (1024^2 cells, ~1.8 s per tile, process-wide LRU of
# 32 tiles). The suite therefore runs ~20-25 min; 3600 s leaves headroom without hiding
# a real hang. If this becomes painful, the follow-up is to make the seed-coverage tests
# pin a lighter algorithm (see "game/阶段/S49d 去梯田自然坡 完成报告.md" §6).
set_tests_properties(core_tests PROPERTIES TIMEOUT 3600)
