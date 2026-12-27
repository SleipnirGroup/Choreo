cmake_minimum_required(VERSION 3.26)
project(choreo_document_service LANGUAGES CXX)

include(CTest)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/CopyRuntimeDlls.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/InstallNativeRuntime.cmake")

if(NOT TARGET choreo::expression_service)
    option(CHOREO_EXPRESSION_BUILD_TESTS "Build expression core tests" OFF)
    option(
        CHOREO_EXPRESSION_EVALUATION_BUILD_TESTS
        "Build expression evaluation tests"
        OFF
    )
    option(
        CHOREO_EXPRESSION_SERVICE_BUILD_TESTS
        "Build expression service tests"
        OFF
    )
    add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../expression" expression)
endif()
if(NOT TARGET choreo::document_core)
    add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../cpp" document)
endif()

add_library(choreo_document_service src/service.cpp)
target_compile_features(choreo_document_service PUBLIC cxx_std_23)
target_include_directories(choreo_document_service PUBLIC include)
target_link_libraries(
    choreo_document_service
    PUBLIC choreo::document_core choreo::expression_service
)

add_executable(choreo_document_server src/stdio_main.cpp)
target_link_libraries(choreo_document_server PRIVATE choreo_document_service)
choreo_copy_runtime_dlls(choreo_document_server)
choreo_install_native_runtime(choreo_document_server)

if(BUILD_TESTING)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_executable(choreo_document_service_test tests/service_test.cpp)
    target_compile_features(choreo_document_service_test PRIVATE cxx_std_23)
    target_link_libraries(
        choreo_document_service_test
        PRIVATE choreo_document_service
    )
    choreo_copy_runtime_dlls(choreo_document_service_test)
    add_test(
        NAME choreo_document_service.config
        COMMAND choreo_document_service_test
    )
    foreach(mode round-trip invalid-frame invalid-json)
        add_test(
            NAME choreo_document_service.stdio-${mode}
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_LIST_DIR}/../../expression/service/tests/stdio_test.py"
                "$<TARGET_FILE:choreo_document_server>" "${mode}"
        )
    endforeach()
endif()
