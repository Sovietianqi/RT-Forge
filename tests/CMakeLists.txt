# RT-Forge 测试构建

# ============================================================================
# 单元测试
# ============================================================================
if(ENABLE_TESTING)
    set(UNIT_TESTS
        test_sandbox
        test_fs
        test_state_store
        test_core
        test_tools
    )

    foreach(t ${UNIT_TESTS})
        add_executable(${t} unit/${t}.c)
        target_link_libraries(${t} PRIVATE rtforge_core)
        target_include_directories(${t} PRIVATE ${CMAKE_SOURCE_DIR}/tests)
        add_test(NAME ${t} COMMAND ${t})
    endforeach()
endif()

# ============================================================================
# Fuzz 目标（libFuzzer，需 clang）
# ============================================================================
if(ENABLE_FUZZING AND CMAKE_C_COMPILER_ID MATCHES "Clang")
    set(FUZZ_TARGETS
        fuzz_sandbox
        fuzz_json_helper
    )
    foreach(f ${FUZZ_TARGETS})
        add_executable(${f} fuzz/${f}.c)
        target_link_libraries(${f} PRIVATE rtforge_core)
        target_include_directories(${f} PRIVATE ${CMAKE_SOURCE_DIR}/tests)
        target_compile_options(${f} PRIVATE -fsanitize=fuzzer,address,undefined -g)
        target_link_options(${f} PRIVATE -fsanitize=fuzzer,address,undefined)
        # libFuzzer 运行时依赖 C++ 标准库（clang 链接器需要找到 gcc 的 libstdc++）
        find_library(RTF_STDCXX_LIB NAMES stdc++ PATHS /usr/lib/gcc/*/ NO_DEFAULT_PATH)
        if(RTF_STDCXX_LIB)
            target_link_options(${f} PRIVATE -L${CMAKE_CURRENT_LIST_DIR}/../../${RTF_STDCXX_LIB})
            get_filename_component(RTF_GCC_LIBDIR ${RTF_STDCXX_LIB} DIRECTORY)
            target_link_options(${f} PRIVATE -L${RTF_GCC_LIBDIR})
        endif()
    endforeach()
endif()

# ============================================================================
# 集成测试（Bash 脚本，端到端 CLI 流程）
# ============================================================================
add_test(
    NAME integration_cli
    COMMAND ${CMAKE_COMMAND} -E env
            RT_FORGE_BIN=$<TARGET_FILE:rt-forge>
            bash ${CMAKE_CURRENT_SOURCE_DIR}/integration/run_integration.sh
)
set_tests_properties(integration_cli PROPERTIES TIMEOUT 300)

# ============================================================================
# 端到端 Agent 流程（mock HTTP SSE 服务器）
# ============================================================================
add_test(
    NAME integration_agent_mock_api
    COMMAND ${CMAKE_COMMAND} -E env
            RT_FORGE_BIN=$<TARGET_FILE:rt-forge>
            bash ${CMAKE_CURRENT_SOURCE_DIR}/integration/run_mock_api_test.sh
)
set_tests_properties(integration_agent_mock_api PROPERTIES TIMEOUT 300)
