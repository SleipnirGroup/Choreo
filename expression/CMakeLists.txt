cmake_minimum_required(VERSION 3.21)
project(choreo_expression_infrastructure LANGUAGES CXX)

option(
    CHOREO_EXPRESSION_BUILD_TESTS
    "Build expression core tests"
    ${PROJECT_IS_TOP_LEVEL}
)
option(
    CHOREO_EXPRESSION_EVALUATION_BUILD_TESTS
    "Build expression evaluation tests"
    ${PROJECT_IS_TOP_LEVEL}
)
option(
    EXPRESSION_LSP_BUILD_TESTS
    "Build expression language server tests"
    ${PROJECT_IS_TOP_LEVEL}
)
option(
    CHOREO_EXPRESSION_SERVICE_BUILD_TESTS
    "Build expression service tests"
    ${PROJECT_IS_TOP_LEVEL}
)

if(
    CHOREO_EXPRESSION_BUILD_TESTS
    OR CHOREO_EXPRESSION_EVALUATION_BUILD_TESTS
    OR EXPRESSION_LSP_BUILD_TESTS
    OR CHOREO_EXPRESSION_SERVICE_BUILD_TESTS
)
    enable_testing()
endif()
if(CHOREO_EXPRESSION_SERVICE_BUILD_TESTS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
endif()

set(CHOREO_EXPRESSION_RUN_INSTALLED_CONSUMER ${PROJECT_IS_TOP_LEVEL})
add_subdirectory(core)
add_subdirectory(evaluation)
add_subdirectory(lsp/cpp)
add_subdirectory(service)
