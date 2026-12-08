cmake_minimum_required(VERSION 3.21)
project(expression_lsp LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

if(NOT TARGET choreo::expression_completion)
    find_package(choreo-expression-completion CONFIG REQUIRED)
endif()
if(NOT TARGET wpiutil::wpiutil)
    find_package(wpiutil CONFIG REQUIRED)
endif()

add_library(expression_lsp src/language_server.cpp)
add_library(choreo::expression_lsp ALIAS expression_lsp)
target_compile_features(expression_lsp PUBLIC cxx_std_23)
target_include_directories(
    expression_lsp
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(
    expression_lsp
    PUBLIC choreo::expression_completion wpiutil::wpiutil
)
set_target_properties(expression_lsp PROPERTIES EXPORT_NAME expression_lsp)

option(
    EXPRESSION_LSP_BUILD_TESTS
    "Build expression language server tests"
    ${PROJECT_IS_TOP_LEVEL}
)
if(EXPRESSION_LSP_BUILD_TESTS)
    enable_testing()
    add_executable(expression_lsp_test test/src/lsp/language_server_test.cpp)
    include("${CMAKE_CURRENT_SOURCE_DIR}/../../../cmake/CopyRuntimeDlls.cmake")
    choreo_copy_runtime_dlls(expression_lsp_test)
    target_link_libraries(expression_lsp_test PRIVATE choreo::expression_lsp)
    if(WIN32)
        target_compile_definitions(expression_lsp_test PRIVATE NOMINMAX)
    endif()
    foreach(
        lsp_case
        IN
        ITEMS
            initialization
            not-initialized
            completion-edits
            signature-ranges
            document-version
            close-document
            unknown-method
            shutdown
            unicode-snippet
            plain-constructor-completion
            ignored-notification
            invalid-request
            versioned-diagnostics
            automatic-completion
            completion-trigger-context
            completion-sort-order
            variadic-signature
            completion-incomplete-trigger
            completion-invalid-trigger
            invalid-configuration-preserves-context
            unknown-dimension
    )
        add_test(
            NAME choreo_expression.lsp_${lsp_case}
            COMMAND expression_lsp_test ${lsp_case}
        )
    endforeach()
endif()

install(
    TARGETS expression_lsp
    EXPORT expression-lsp-targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(
    EXPORT expression-lsp-targets
    FILE expression-lsp-targets.cmake
    NAMESPACE choreo::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/expression-lsp
)
configure_package_config_file(
    cmake/expression-lsp-config.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/expression-lsp-config.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/expression-lsp
)
install(
    FILES ${CMAKE_CURRENT_BINARY_DIR}/expression-lsp-config.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/expression-lsp
)
