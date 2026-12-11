# shader_recompiler host x86_64 独立构建（GCN → SPIR-V）
# 基于 divaft-port/shader_build，改为 host x86_64：保留 shadPS4 原版
# flatten_extended_userdata_pass.cpp（xbyak JIT，ARCH_X86_64 自动启用），无需 ARM64 替换。
cmake_minimum_required(VERSION 3.24)
project(divax_shader_recompiler CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Clang 18 + GCC 13 的 libstdc++ 位于 gcc 私有目录，显式补链接路径。
link_directories(/usr/lib/gcc/x86_64-linux-gnu/13)
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -L/usr/lib/gcc/x86_64-linux-gnu/13")

set(SHADPS4 "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/shadps4" CACHE PATH "shadPS4 source")
if(NOT EXISTS "${SHADPS4}/src/shader_recompiler/recompiler.cpp")
  message(FATAL_ERROR "shadPS4 source not found at ${SHADPS4}")
endif()

# ---- externals ----
set(SIRIT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${SHADPS4}/externals/sirit" "${CMAKE_BINARY_DIR}/sirit" EXCLUDE_FROM_ALL)
set(ZYDIS_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory("${SHADPS4}/externals/zydis" "${CMAKE_BINARY_DIR}/zydis" EXCLUDE_FROM_ALL)
set(SPDLOG_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SPDLOG_NO_EXCEPTIONS ON)
if(TARGET fmt::fmt)
  set(SPDLOG_FMT_EXTERNAL ON CACHE BOOL "" FORCE)
endif()
add_subdirectory("${SHADPS4}/externals/spdlog" "${CMAKE_BINARY_DIR}/spdlog" EXCLUDE_FROM_ALL)
if(NOT TARGET fmt::fmt)
  add_subdirectory("${SHADPS4}/externals/fmt" "${CMAKE_BINARY_DIR}/fmt" EXCLUDE_FROM_ALL)
endif()

# ---- shader_recompiler 源 ----
file(GLOB_RECURSE SHADER_SRCS CONFIGURE_DEPENDS "${SHADPS4}/src/shader_recompiler/*.cpp")
# 原版 flatten_extended_userdata_pass.cpp 用 xbyak JIT + 缺页信号处理器读 guest SRT，
# 独立构建无完整信号系统（会导致段错误）；改用参考工程的可移植解释执行版。
list(FILTER SHADER_SRCS EXCLUDE REGEX "flatten_extended_userdata_pass\\.cpp$")

# ---- common / video_core 依赖 ----
set(DEP_SRCS
  "${CMAKE_CURRENT_SOURCE_DIR}/shader_assert.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/shader_stubs.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/flatten_userdata_arm64.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/signals_stub.cpp"
  "${SHADPS4}/src/common/signal_context.cpp"
  "${SHADPS4}/src/common/io_file.cpp"
  "${SHADPS4}/src/common/path_util.cpp"
  "${SHADPS4}/src/common/string_util.cpp"
  "${SHADPS4}/src/common/native_clock.cpp"
  "${SHADPS4}/src/common/rdtsc.cpp"
  "${SHADPS4}/src/common/error.cpp"
  "${SHADPS4}/src/common/decoder.cpp"
  "${SHADPS4}/src/common/logging/log.cpp"
  "${SHADPS4}/src/common/logging/classes.cpp"
  "${SHADPS4}/src/video_core/amdgpu/pixel_format.cpp"
  "${SHADPS4}/src/video_core/amdgpu/regs.cpp"
)

add_library(divax_shader_recompiler STATIC ${SHADER_SRCS} ${DEP_SRCS})
target_include_directories(divax_shader_recompiler PRIVATE
  "${SHADPS4}"
  "${SHADPS4}/src"
  "${SHADPS4}/externals/sirit/include"
  "${SHADPS4}/externals/fmt/include"
  "${SHADPS4}/externals/magic_enum/include"
  "${SHADPS4}/externals/half/include"
  "${SHADPS4}/externals/robin-map/include"
  "${SHADPS4}/externals/ext-boost"
  "${SHADPS4}/externals/gcn/include"
  "${SHADPS4}/externals/vulkan-headers/include"
  "${SHADPS4}/externals/sirit/externals/SPIRV-Headers/include"
  "${SHADPS4}/externals/xxhash"
  "${SHADPS4}/externals/spdlog/include"
  "${SHADPS4}/externals/json/include"
  "${SHADPS4}/externals/xbyak"
)
target_link_libraries(divax_shader_recompiler PRIVATE sirit fmt::fmt Zydis::Zydis spdlog::spdlog)
target_compile_options(divax_shader_recompiler PRIVATE -Wno-everything)

# 最小翻译冒烟测试（手写 GCN 用例）
add_executable(shader_translate_test "${CMAKE_CURRENT_SOURCE_DIR}/translate_test.cpp")
target_link_libraries(shader_translate_test PRIVATE divax_shader_recompiler spdlog::spdlog)
target_include_directories(shader_translate_test PRIVATE
  "${SHADPS4}" "${SHADPS4}/src"
  "${SHADPS4}/externals/sirit/include" "${SHADPS4}/externals/fmt/include"
  "${SHADPS4}/externals/magic_enum/include" "${SHADPS4}/externals/half/include"
  "${SHADPS4}/externals/robin-map/include" "${SHADPS4}/externals/ext-boost"
  "${SHADPS4}/externals/gcn/include" "${SHADPS4}/externals/vulkan-headers/include"
  "${SHADPS4}/externals/sirit/externals/SPIRV-Headers/include"
  "${SHADPS4}/externals/spdlog/include" "${SHADPS4}/externals/json/include"
  "${SHADPS4}/externals/xbyak"
)
target_compile_options(shader_translate_test PRIVATE -Wno-everything)

# 真实游戏 GCN 批量转换（*.gcn.bin → *.spv）
add_executable(sbo_translate_test "${CMAKE_CURRENT_SOURCE_DIR}/sbo_translate_test.cpp")
target_link_libraries(sbo_translate_test PRIVATE divax_shader_recompiler spdlog::spdlog)
target_include_directories(sbo_translate_test PRIVATE
  "${SHADPS4}" "${SHADPS4}/src"
  "${SHADPS4}/externals/sirit/include" "${SHADPS4}/externals/fmt/include"
  "${SHADPS4}/externals/magic_enum/include" "${SHADPS4}/externals/half/include"
  "${SHADPS4}/externals/robin-map/include" "${SHADPS4}/externals/ext-boost"
  "${SHADPS4}/externals/gcn/include" "${SHADPS4}/externals/vulkan-headers/include"
  "${SHADPS4}/externals/sirit/externals/SPIRV-Headers/include"
  "${SHADPS4}/externals/spdlog/include" "${SHADPS4}/externals/json/include"
  "${SHADPS4}/externals/xbyak"
)
target_compile_options(sbo_translate_test PRIVATE -Wno-everything)
