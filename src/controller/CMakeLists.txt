# Copyright Advanced Micro Devices, Inc.
# SPDX-License-Identifier: MIT


set(TARGET_NAME roc-optiq-controller)

cmake_minimum_required(VERSION 3.12)
project(${TARGET_NAME} VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)

set(rocprofvis_controller_source_files)
list(APPEND rocprofvis_controller_source_files
    src/rocprofvis_controller_arguments.cpp
    src/rocprofvis_controller_array.cpp
    src/rocprofvis_controller_data.cpp
    src/rocprofvis_controller_future.cpp    
    src/rocprofvis_controller_handle.cpp    
    src/rocprofvis_controller_string_table.cpp    
    src/rocprofvis_controller_trace.cpp    
    src/rocprofvis_controller_table.cpp    
    src/rocprofvis_controller.cpp
    src/rocprofvis_controller_job_system.cpp
	src/rocprofvis_controller_analysis.cpp
    src/system/rocprofvis_controller_event.cpp
    src/system/rocprofvis_controller_graph.cpp
    src/system/rocprofvis_controller_sample.cpp
    src/system/rocprofvis_controller_sample_lod.cpp
    src/system/rocprofvis_controller_segment.cpp
    src/system/rocprofvis_controller_timeline.cpp
    src/system/rocprofvis_controller_trace_system.cpp
    src/system/rocprofvis_controller_track.cpp
    src/system/rocprofvis_controller_table_system.cpp
    src/system/rocprofvis_controller_table_system_search.cpp
    src/system/rocprofvis_controller_flow_control.cpp
    src/system/rocprofvis_controller_call_stack.cpp
    src/system/rocprofvis_controller_ext_data.cpp
    src/system/rocprofvis_controller_mem_mgmt.cpp
    src/system/rocprofvis_controller_summary_metrics.cpp
    src/system/rocprofvis_controller_topology.cpp
    src/compute/rocprofvis_controller_trace_compute.cpp
    src/compute/rocprofvis_controller_workload.cpp
    src/compute/rocprofvis_controller_kernel.cpp
    src/compute/rocprofvis_controller_pc_sampling.cpp
    src/compute/rocprofvis_controller_metrics_container.cpp
    src/compute/rocprofvis_controller_roofline.cpp
    src/compute/rocprofvis_controller_table_compute_pivot.cpp
)

if(ROCPROFVIS_ENABLE_SCRIPTING)
list(APPEND rocprofvis_controller_source_files
    src/rocprofvis_controller_script.cpp
    src/python/rocprofvis_controller_python.cpp
)
endif()

# TEMPORARY (agentic profiling): the C ABI of Ask Optiq. Its engine is a target
# of its own, below. Remove this guard when the assistant graduates.
if(ROCPROFVIS_ENABLE_AGENTIC_PROFILING)
list(APPEND rocprofvis_controller_source_files
    src/rocprofvis_controller_assistant.cpp
)
endif()

# TEMPORARY (profiler launch): local profiler orchestration sources. Remove
# this guard when the profiler feature graduates.
if(ROCPROFVIS_ENABLE_PROFILER)
list(APPEND rocprofvis_controller_source_files
    src/profiler/rocprofvis_controller_profiler_process.cpp
    src/profiler/rocprofvis_controller_profiler_cmdline.cpp
    src/profiler/rocprofvis_controller_profiler_tool.cpp
    src/profiler/rocprofvis_controller_profiler_scrape.cpp
    src/profiler/rocprofvis_controller_profiler_scrape_rules.cpp
    src/profiler/rocprofvis_controller_profiler_stage.cpp
    src/profiler/rocprofvis_profiler.cpp
)
endif(ROCPROFVIS_ENABLE_PROFILER)

# TEMPORARY (remote/SSH): remote connection + SSH client sources. Remove this
# guard when the remote feature graduates.
if(ROCPROFVIS_ENABLE_REMOTE)
list(APPEND rocprofvis_controller_source_files
    src/remote/rocprofvis_controller_remote.cpp
    src/remote/rocprofvis_controller_ssh_bridge.cpp
    src/remote/rocprofvis_controller_ssh_client.cpp
    src/remote/rocprofvis_controller_ssh_known_hosts.cpp
)
endif(ROCPROFVIS_ENABLE_REMOTE)

# TEMPORARY (remote profiling): the SSH profiler executor needs both the
# profiler orchestration and the SSH stack.
if(ROCPROFVIS_ENABLE_PROFILER AND ROCPROFVIS_ENABLE_REMOTE)
list(APPEND rocprofvis_controller_source_files
    src/profiler/rocprofvis_controller_ssh_profiler_executor.cpp
)
endif()



# TEMPORARY (remote/SSH): crypto backend selection only matters when the SSH
# stack is built. Remove this guard when the remote feature graduates.
if(ROCPROFVIS_ENABLE_REMOTE)
if (CRYPTO_BACKEND STREQUAL "mbedTLS")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DCRYPTO_BACKEND=mbedTLS")
endif()

if (CRYPTO_BACKEND STREQUAL "OpenSSL")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DCRYPTO_BACKEND=OpenSSL")
endif()
endif(ROCPROFVIS_ENABLE_REMOTE)

add_library(${TARGET_NAME} ${rocprofvis_controller_source_files})

file(GLOB COMMON_SRC CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

target_include_directories(${TARGET_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../thirdparty/jsoncpp)
target_link_libraries(${TARGET_NAME} PRIVATE json)

# TEMPORARY (remote/SSH): only link the SSH/crypto stack when remote is built.
# Remove this guard when the remote feature graduates.
if(ROCPROFVIS_ENABLE_REMOTE)
if (CRYPTO_BACKEND STREQUAL "mbedTLS")
target_include_directories(${TARGET_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../thirdparty/mbedtls)
endif()

target_include_directories(${TARGET_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../thirdparty/libssh2)
target_link_libraries(${TARGET_NAME} PUBLIC libssh2)
if (CRYPTO_BACKEND STREQUAL "mbedTLS")
target_link_libraries(${TARGET_NAME} PUBLIC mbedtls)
endif()
endif(ROCPROFVIS_ENABLE_REMOTE)

target_link_libraries(${TARGET_NAME} PUBLIC roc-optiq-core)
target_link_libraries(${TARGET_NAME} PUBLIC datamodel)
target_link_libraries(${TARGET_NAME} PUBLIC spdlog)
target_include_directories(${TARGET_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../model/inc)
target_include_directories(${TARGET_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../core/inc)
target_include_directories(${TARGET_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_include_directories(${TARGET_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

if(ROCPROFVIS_ENABLE_SCRIPTING)
    target_link_libraries(${TARGET_NAME} PRIVATE roc-optiq-python)
    target_include_directories(${TARGET_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../python/inc)
endif()

# TEMPORARY (agentic profiling): the Ask Optiq engine. An object library so that
# it ships inside the controller but is compiled apart from it: src/ is not on
# its include path, so it cannot come to depend on the controller's internals.
# rocprofvis_controller_assistant.cpp is the one file that joins the two. Remove
# this guard when the assistant graduates.
if(ROCPROFVIS_ENABLE_AGENTIC_PROFILING)
    set(ASSISTANT_NAME ${PROJECT_NAME}-assistant)
    add_library(${ASSISTANT_NAME} OBJECT
        src/assistant/rocprofvis_controller_assistant_client.cpp
        src/assistant/rocprofvis_controller_assistant_client.h
        src/assistant/rocprofvis_controller_assistant_prompts.cpp
        src/assistant/rocprofvis_controller_assistant_prompts.h
        src/assistant/rocprofvis_controller_assistant_session.cpp
        src/assistant/rocprofvis_controller_assistant_session.h
        src/assistant/rocprofvis_controller_assistant_tool_schema.cpp
        src/assistant/rocprofvis_controller_assistant_tool_schema.h
    )
    target_include_directories(${ASSISTANT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../core/inc)
    target_link_libraries(${ASSISTANT_NAME} PRIVATE cpp-httplib json spdlog)
    # httplib.h is one 21k-line header, which overruns the default section limit.
    if(MSVC)
        set_source_files_properties(
            src/assistant/rocprofvis_controller_assistant_client.cpp PROPERTIES
            COMPILE_OPTIONS "/bigobj"
        )
    endif()
    target_sources(${TARGET_NAME} PRIVATE $<TARGET_OBJECTS:${ASSISTANT_NAME}>)
    # For the TLS and socket libraries the engine's objects call into.
    target_link_libraries(${TARGET_NAME} PRIVATE cpp-httplib)
endif()

if(BUILD_TESTING)
	set(SYSTEM_TEST_NAME ${PROJECT_NAME}-system-tests)
	set(COMPUTE_TEST_NAME ${PROJECT_NAME}-compute-tests)
    add_executable(${SYSTEM_TEST_NAME}
        tests/rocprofvis_controller_system_tests.cpp
        tests/rocprofvis_controller_summary_tests.cpp)
    target_compile_definitions(${SYSTEM_TEST_NAME} PRIVATE ROCPROFVIS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_include_directories(${SYSTEM_TEST_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(${SYSTEM_TEST_NAME} PRIVATE ${PROJECT_NAME})
    target_link_libraries(${SYSTEM_TEST_NAME} PRIVATE Catch2::Catch2WithMain)
    add_test(NAME ${SYSTEM_TEST_NAME}-RPD COMMAND ${SYSTEM_TEST_NAME} --input_file "${CMAKE_SOURCE_DIR}/sample/trace_70b_1024_32.rpd")
    set_tests_properties(${SYSTEM_TEST_NAME}-RPD PROPERTIES RUN_SERIAL ON)
    set_tests_properties(${SYSTEM_TEST_NAME}-RPD PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_test(NAME ${SYSTEM_TEST_NAME}-DB COMMAND ${SYSTEM_TEST_NAME} --input_file "${CMAKE_SOURCE_DIR}/sample/rocpd-transpose.db")
    set_tests_properties(${SYSTEM_TEST_NAME}-DB PROPERTIES RUN_SERIAL ON)
    set_tests_properties(${SYSTEM_TEST_NAME}-DB PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
	add_executable(${COMPUTE_TEST_NAME}
        tests/rocprofvis_controller_compute_tests.cpp
        tests/rocprofvis_controller_pc_sampling_tests.cpp)
	target_compile_definitions(${COMPUTE_TEST_NAME} PRIVATE ROCPROFVIS_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_include_directories(${COMPUTE_TEST_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
	target_link_libraries(${COMPUTE_TEST_NAME} PRIVATE ${PROJECT_NAME})
    target_link_libraries(${COMPUTE_TEST_NAME} PRIVATE Catch2::Catch2WithMain)
    target_link_libraries(${COMPUTE_TEST_NAME} PRIVATE sqlite3)
    add_test(NAME ${COMPUTE_TEST_NAME} COMMAND ${COMPUTE_TEST_NAME} --input_file "${CMAKE_SOURCE_DIR}/sample/rocprof_compute_23ed6f36.db")
    set_tests_properties(${COMPUTE_TEST_NAME} PROPERTIES RUN_SERIAL ON)
    set_tests_properties(${COMPUTE_TEST_NAME} PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    # TEMPORARY (profiler launch): remove this guard when the profiler feature
    # graduates.
    if(ROCPROFVIS_ENABLE_PROFILER)
        set(PROFILER_TEST_NAME ${PROJECT_NAME}-profiler-tests)
        # rocprofvis_controller_profiler_pipeline_tests.cpp is deliberately not
        # here yet: it drives the stage C ABI, which does not exist until
        # Phase 2. The loop it would exercise is covered meanwhile by
        # rocprofvis_controller_profiler_pipeline_loop_tests.cpp, which uses the
        # controller's C++ classes directly.
        add_executable(${PROFILER_TEST_NAME}
            tests/rocprofvis_controller_profiler_tests.cpp
            tests/rocprofvis_controller_profiler_scrape_tests.cpp
            tests/rocprofvis_controller_profiler_pipeline_loop_tests.cpp)
        target_include_directories(${PROFILER_TEST_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(${PROFILER_TEST_NAME} PRIVATE ${PROJECT_NAME})
        target_link_libraries(${PROFILER_TEST_NAME} PRIVATE Catch2::Catch2WithMain)
        add_test(NAME ${PROFILER_TEST_NAME} COMMAND ${PROFILER_TEST_NAME})
        set_tests_properties(${PROFILER_TEST_NAME} PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    endif(ROCPROFVIS_ENABLE_PROFILER)

    # TEMPORARY (remote/SSH): remove this guard when the remote feature
    # graduates. These tests need no SSH server.
    if(ROCPROFVIS_ENABLE_REMOTE)
        set(REMOTE_TEST_NAME ${PROJECT_NAME}-remote-tests)
        add_executable(${REMOTE_TEST_NAME}
            tests/rocprofvis_controller_remote_tests.cpp)
        target_include_directories(${REMOTE_TEST_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(${REMOTE_TEST_NAME} PRIVATE ${PROJECT_NAME})
        target_link_libraries(${REMOTE_TEST_NAME} PRIVATE Catch2::Catch2WithMain)
        add_test(NAME ${REMOTE_TEST_NAME} COMMAND ${REMOTE_TEST_NAME})
    endif(ROCPROFVIS_ENABLE_REMOTE)

    # TEMPORARY (agentic profiling): the Ask Optiq engine against an HTTP server
    # on loopback, with no View in the build: the endpoint client, then whole
    # turns through the C ABI. Remove this guard when the assistant graduates.
    if(ROCPROFVIS_ENABLE_AGENTIC_PROFILING)
        set(ASSISTANT_TEST_NAME ${PROJECT_NAME}-assistant-tests)
        add_executable(${ASSISTANT_TEST_NAME}
            tests/rocprofvis_controller_assistant_client_tests.cpp
            tests/rocprofvis_controller_assistant_tests.cpp)
        target_include_directories(${ASSISTANT_TEST_NAME} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src/assistant)
        target_link_libraries(${ASSISTANT_TEST_NAME} PRIVATE
            ${PROJECT_NAME} cpp-httplib json Catch2::Catch2WithMain)
        if(MSVC)
            target_compile_options(${ASSISTANT_TEST_NAME} PRIVATE /bigobj)
        endif()
        add_test(NAME ${ASSISTANT_TEST_NAME} COMMAND ${ASSISTANT_TEST_NAME})
    endif()

    if(ROCPROFVIS_ENABLE_SCRIPTING)
        set(SCRIPT_TEST_NAME ${PROJECT_NAME}-script-tests)
        add_executable(${SCRIPT_TEST_NAME} tests/rocprofvis_controller_script_tests.cpp)
        target_link_libraries(${SCRIPT_TEST_NAME} PRIVATE ${PROJECT_NAME})
        target_link_libraries(${SCRIPT_TEST_NAME} PRIVATE Catch2::Catch2)
        target_link_libraries(${SCRIPT_TEST_NAME} PRIVATE roc-optiq-python)
        add_test(NAME ${SCRIPT_TEST_NAME} COMMAND ${SCRIPT_TEST_NAME}
            --input_file "${CMAKE_SOURCE_DIR}/sample/trace_70b_1024_32.rpd")
        set_tests_properties(${SCRIPT_TEST_NAME} PROPERTIES RUN_SERIAL ON)
        set_tests_properties(${SCRIPT_TEST_NAME} PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
        # Windows loads python3xx.dll from the exe directory or PATH. CTest's
        # ENVIRONMENT property is a CMake list split on ';', so a PATH= value
        # cannot carry a Windows PATH. Stage every runtime DLL of this exe,
        # including python3xx.dll, the same way the app stages
        # $<TARGET_RUNTIME_DLLS>.
        if(WIN32)
            add_custom_command(
                TARGET ${SCRIPT_TEST_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E
                    $<IF:$<BOOL:$<TARGET_RUNTIME_DLLS:${SCRIPT_TEST_NAME}>>,copy_if_different,true>
                    $<TARGET_RUNTIME_DLLS:${SCRIPT_TEST_NAME}>
                    $<$<BOOL:$<TARGET_RUNTIME_DLLS:${SCRIPT_TEST_NAME}>>:$<TARGET_FILE_DIR:${SCRIPT_TEST_NAME}>>
                COMMAND_EXPAND_LISTS
                COMMENT "Copying runtime DLLs next to the script tests"
            )
        endif()
        # The tests find the standard library the way the app does, beside
        # the executable.
        if(ROCPROFVIS_ENABLE_VENDOR_PYTHON)
            rocprofvis_python_vendor_deploy(${SCRIPT_TEST_NAME})
        endif()
    endif()
endif()
