cmake_minimum_required(VERSION 3.21)
project(choreo_codegen LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/CopyRuntimeDlls.cmake")

if(NOT TARGET wpi::extras)
    find_package(wpilib-extras CONFIG REQUIRED)
endif()
if(NOT TARGET choreo::utils)
    find_package(choreo-utils CONFIG REQUIRED)
endif()
if(NOT TARGET choreo::document_core)
    find_package(choreo-document-core CONFIG REQUIRED)
endif()
if(NOT TARGET choreo::expression_evaluation)
    find_package(choreo-expression-evaluation CONFIG REQUIRED)
endif()

add_library(
    choreo_codegen
    STATIC
    src/code_generator.cpp
    src/common.cpp
    src/document_adapter.cpp
    src/dispatch.cpp
    src/typed_renderers.cpp
    src/files.cpp
    src/cpp/files.cpp
    src/cpp/renderer.cpp
    src/java/files.cpp
    src/java/renderer.cpp
    src/python/files.cpp
    src/python/renderer.cpp
)
add_library(choreo::codegen ALIAS choreo_codegen)
target_compile_features(choreo_codegen PUBLIC cxx_std_23)
target_include_directories(
    choreo_codegen
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(
    choreo_codegen
    PUBLIC choreo::document_core choreo::expression_evaluation
    PRIVATE choreo::utils
)
set_target_properties(choreo_codegen PROPERTIES EXPORT_NAME codegen)

install(
    TARGETS choreo_codegen
    EXPORT choreo-codegen-targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT choreo-codegen
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT choreo-codegen
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT choreo-codegen
)
install(
    DIRECTORY include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    COMPONENT choreo-codegen
)
install(
    EXPORT choreo-codegen-targets
    FILE choreo-codegen-targets.cmake
    NAMESPACE choreo::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-codegen
    COMPONENT choreo-codegen
)
configure_package_config_file(
    cmake/choreo-codegen-config.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/choreo-codegen-config.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-codegen
)
install(
    FILES ${CMAKE_CURRENT_BINARY_DIR}/choreo-codegen-config.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-codegen
    COMPONENT choreo-codegen
)

if(BUILD_TESTING)
    foreach(language java cpp python)
        add_executable(
            choreo_${language}_codegen_test
            tests/${language}_codegen_test.cpp
        )
        target_link_libraries(
            choreo_${language}_codegen_test
            PRIVATE choreo::codegen
        )
        choreo_copy_runtime_dlls(choreo_${language}_codegen_test)
        add_test(
            NAME choreo_${language}_codegen
            COMMAND choreo_${language}_codegen_test
        )
    endforeach()
endif()
