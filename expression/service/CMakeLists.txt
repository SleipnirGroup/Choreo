cmake_minimum_required(VERSION 3.21)
project(choreo_expression_service LANGUAGES CXX)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

if(NOT TARGET choreo::expression_evaluation)
    find_package(choreo-expression-evaluation CONFIG REQUIRED)
endif()
if(NOT TARGET choreo::expression_lsp)
    find_package(expression-lsp CONFIG REQUIRED)
endif()
add_library(choreo_expression_service src/service.cpp)
add_library(choreo::expression_service ALIAS choreo_expression_service)
target_compile_features(choreo_expression_service PUBLIC cxx_std_23)
target_include_directories(
    choreo_expression_service
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(
    choreo_expression_service
    PUBLIC choreo::expression_evaluation choreo::expression_lsp
)
set_target_properties(
    choreo_expression_service
    PROPERTIES EXPORT_NAME expression_service
)

add_executable(choreo_expression_server src/stdio_main.cpp)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/CopyRuntimeDlls.cmake")
choreo_copy_runtime_dlls(choreo_expression_server)
target_link_libraries(
    choreo_expression_server
    PRIVATE choreo::expression_service
)
if(WIN32)
    target_compile_definitions(choreo_expression_server PRIVATE NOMINMAX)
endif()

option(
    CHOREO_EXPRESSION_SERVICE_BUILD_TESTS
    "Build expression service tests"
    ${PROJECT_IS_TOP_LEVEL}
)
if(CHOREO_EXPRESSION_SERVICE_BUILD_TESTS)
    enable_testing()
    add_executable(choreo_expression_service_test tests/service_test.cpp)
    choreo_copy_runtime_dlls(choreo_expression_service_test)
    target_link_libraries(
        choreo_expression_service_test
        PRIVATE choreo::expression_service
    )
    if(WIN32)
        target_compile_definitions(
            choreo_expression_service_test
            PRIVATE NOMINMAX
        )
    endif()
    foreach(
        case
        geometry-completion
        getter-completion-Rotation
        getter-completion-Translation
        legacy-geometry-names
        unsupported-twist
        declared-variables
        analysis
        constant-collision
        context-isolation
        rpc-analysis
        rpc-variables
        rpc-invalid-variables
        rpc-declarations
        rpc-unknown-dimension
        native-unknown-dimension
        rpc-invalid-params
        rpc-removed-pose-analysis
        rpc-removed-pose-edit
        rpc-geometry-handles
        rpc-regular-polygons
        rpc-stale-geometry-handles
        rpc-locked-circle-representation
        rpc-geometry-offset
        rpc-polygon-insertion
        rpc-polygon-removal
    )
        add_test(
            NAME choreo_expression_service.${case}
            COMMAND choreo_expression_service_test ${case}
        )
    endforeach()
    foreach(
        constructor
        Pose
        Translation
        Rotation
        Transform
        Rectangle
        Ellipse
        Inscribed
        Circumscribed
    )
        add_test(
            NAME choreo_expression_service.constructor-overloads-${constructor}
            COMMAND
                choreo_expression_service_test
                constructor-overloads-${constructor}
        )
    endforeach()
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(
            NAME choreo_expression_service.stdio
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/stdio_test.py"
                "$<TARGET_FILE:choreo_expression_server>"
        )
        add_test(
            NAME choreo_expression_service.stdio-invalid-frame
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/stdio_test.py"
                "$<TARGET_FILE:choreo_expression_server>" invalid-frame
        )
        add_test(
            NAME choreo_expression_service.stdio-invalid-json
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/stdio_test.py"
                "$<TARGET_FILE:choreo_expression_server>" invalid-json
        )
    endif()
endif()

install(
    TARGETS choreo_expression_service
    EXPORT choreo-expression-service-targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(
    TARGETS choreo_expression_server
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(
    EXPORT choreo-expression-service-targets
    FILE choreo-expression-service-targets.cmake
    NAMESPACE choreo::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-expression-service
)
configure_package_config_file(
    cmake/choreo-expression-service-config.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/choreo-expression-service-config.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-expression-service
)
install(
    FILES ${CMAKE_CURRENT_BINARY_DIR}/choreo-expression-service-config.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-expression-service
)
