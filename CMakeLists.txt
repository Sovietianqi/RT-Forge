cmake_minimum_required(VERSION 3.16)
project(rt-forge VERSION 3.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# ============================================================================
# 构建选项
# ============================================================================
option(ENABLE_SANITIZERS "Build with AddressSanitizer + UndefinedBehaviorSanitizer" OFF)
option(ENABLE_FUZZING  "Build libFuzzer fuzz targets (requires clang)" OFF)
option(ENABLE_WERROR   "Treat compiler warnings as errors" OFF)
option(ENABLE_TESTING  "Build and register unit/integration tests" ON)

# 查找依赖
find_package(CURL REQUIRED)
find_package(SQLite3 REQUIRED)

# cJSON
find_path(CJSON_INCLUDE_DIR cjson/cJSON.h)
find_library(CJSON_LIBRARY cjson)
if(NOT CJSON_INCLUDE_DIR OR NOT CJSON_LIBRARY)
    message(FATAL_ERROR "cJSON not found (apt install libcjson-dev)")
endif()

# ============================================================================
# 源文件
# ============================================================================
set(SOURCES
    src/main.c
    src/Agent/AgentLoop.c
    src/Agent/Session.c
    src/Agent/PromptBuilder.c
    src/Agent/ApiClient.c
    src/Agent/ModelRouter.c
    src/Executor/Sandbox.c
    src/Executor/Subprocess.c
    src/Executor/Pty.c
    src/FS/Cow.c
    src/FS/AtomicApply.c
    src/FS/FileOps.c
    src/UI/CliRender.c
    src/UI/InputHandler.c
    src/DB/StateStore.c
    src/Config/Config.c
    src/Util/StrBuf.c
    src/Util/Arena.c
    src/Util/JsonHelper.c
    src/ToolRegistry.c
)

# 核心库（不含 main.c），供测试与 fuzz 复用
set(CORE_SOURCES ${SOURCES})
list(REMOVE_ITEM CORE_SOURCES src/main.c)

# ============================================================================
# 编译选项
# ============================================================================
add_compile_options(
    -Wall -Wextra -Wpedantic
    -Wformat=2 -Wimplicit-fallthrough -Wstrict-prototypes
    -Wshadow -Wpointer-arith -Wcast-qual
    -fstack-protector-strong
    -fno-common
)
if(CMAKE_BUILD_TYPE STREQUAL "Release")
    add_compile_options(-O2 -D_FORTIFY_SOURCE=2)
endif()

if(ENABLE_WERROR)
    add_compile_options(-Werror)
    # format-truncation 为 GCC 已知噪音警告（PATH_MAX 缓冲拼接的理论边界），
    # 其余警告（-Wall -Wextra -Wformat=2 等）全部保持为错误
    add_compile_options(-Wno-error=format-truncation)
endif()

if(ENABLE_SANITIZERS)
    message(STATUS "Sanitizers enabled: ASan + UBSan")
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -O1 -g)
    add_link_options(-fsanitize=address,undefined)
endif()

add_definitions(-D_GNU_SOURCE)

# ============================================================================
# 可执行文件
# ============================================================================
add_executable(rt-forge ${SOURCES})

target_include_directories(rt-forge PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/src
    ${CJSON_INCLUDE_DIR}
)

target_link_libraries(rt-forge PRIVATE
    CURL::libcurl
    SQLite::SQLite3
    ${CJSON_LIBRARY}
    pthread
)

target_link_options(rt-forge PRIVATE
    -Wl,-z,relro -Wl,-z,now
    -Wl,-z,noexecstack
)

# ============================================================================
# 核心静态库（无 main）
# ============================================================================
add_library(rtforge_core STATIC ${CORE_SOURCES})
target_include_directories(rtforge_core PUBLIC
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/src
    ${CJSON_INCLUDE_DIR}
)
target_link_libraries(rtforge_core PUBLIC
    CURL::libcurl
    SQLite::SQLite3
    ${CJSON_LIBRARY}
    pthread
)

# ============================================================================
# 测试
# ============================================================================
if(ENABLE_TESTING)
    enable_testing()
endif()
# tests 子目录同时承载单元测试与 fuzz 目标
if(ENABLE_TESTING OR ENABLE_FUZZING)
    add_subdirectory(tests)
endif()

# ============================================================================
# 安装
# ============================================================================
install(TARGETS rt-forge DESTINATION bin)
