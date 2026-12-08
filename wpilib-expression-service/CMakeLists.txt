cmake_minimum_required(VERSION 3.21)
project(wpilib_expression_service LANGUAGES CXX)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

if(NOT TARGET wpilib::expression)
    find_package(wpilib-expression CONFIG REQUIRED)
endif()
if(NOT TARGET choreo::expression_lsp)
    find_package(expression-lsp CONFIG REQUIRED)
endif()
add_library(wpilib_expression_service src/service.cpp)
add_library(wpilib::expression_service ALIAS wpilib_expression_service)
target_compile_features(wpilib_expression_service PUBLIC cxx_std_23)
target_include_directories(
    wpilib_expression_service
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(
    wpilib_expression_service
    PUBLIC wpilib::expression choreo::expression_lsp
)
set_target_properties(
    wpilib_expression_service
    PROPERTIES EXPORT_NAME expression_service
)

add_executable(wpilib_expression_server src/stdio_main.cpp)
include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CopyRuntimeDlls.cmake")
choreo_copy_runtime_dlls(wpilib_expression_server)
target_link_libraries(
    wpilib_expression_server
    PRIVATE wpilib::expression_service
)
if(WIN32)
    target_compile_definitions(wpilib_expression_server PRIVATE NOMINMAX)
endif()

option(
    WPILIB_EXPRESSION_SERVICE_BUILD_TESTS
    "Build expression service tests"
    ${PROJECT_IS_TOP_LEVEL}
)
if(WPILIB_EXPRESSION_SERVICE_BUILD_TESTS)
    enable_testing()
    add_executable(wpilib_expression_service_test tests/service_test.cpp)
    choreo_copy_runtime_dlls(wpilib_expression_service_test)
    target_link_libraries(
        wpilib_expression_service_test
        PRIVATE wpilib::expression_service
    )
    if(WIN32)
        target_compile_definitions(
            wpilib_expression_service_test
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
            NAME wpilib_expression_service.${case}
            COMMAND wpilib_expression_service_test ${case}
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
            NAME wpilib_expression_service.constructor-overloads-${constructor}
            COMMAND
                wpilib_expression_service_test
                constructor-overloads-${constructor}
        )
    endforeach()
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(
            NAME wpilib_expression_service.stdio
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/stdio_test.py"
                "$<TARGET_FILE:wpilib_expression_server>"
        )
        add_test(
            NAME wpilib_expression_service.stdio-invalid-frame
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/stdio_test.py"
                "$<TARGET_FILE:wpilib_expression_server>" invalid-frame
        )
        add_test(
            NAME wpilib_expression_service.stdio-invalid-json
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/stdio_test.py"
                "$<TARGET_FILE:wpilib_expression_server>" invalid-json
        )
    endif()
endif()

install(
    TARGETS wpilib_expression_service
    EXPORT wpilib-expression-service-targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(
    TARGETS wpilib_expression_server
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(
    EXPORT wpilib-expression-service-targets
    FILE wpilib-expression-service-targets.cmake
    NAMESPACE wpilib::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/wpilib-expression-service
)
configure_package_config_file(
    cmake/wpilib-expression-service-config.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/wpilib-expression-service-config.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/wpilib-expression-service
)
install(
    FILES ${CMAKE_CURRENT_BINARY_DIR}/wpilib-expression-service-config.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/wpilib-expression-service
)
