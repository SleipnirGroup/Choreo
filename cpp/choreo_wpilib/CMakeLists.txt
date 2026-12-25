cmake_minimum_required(VERSION 3.21)
project(choreo_wpilib LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

if(NOT TARGET wpinet)
    message(FATAL_ERROR "choreo_wpilib_executor requires the wpinet target")
endif()
if(NOT TARGET choreo::async)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../choreo_utils" choreo-utils)
endif()

add_library(choreo_wpilib_executor STATIC src/loop_executor.cpp)
add_library(choreo::wpilib_executor ALIAS choreo_wpilib_executor)
target_compile_features(choreo_wpilib_executor PUBLIC cxx_std_23)
target_include_directories(
    choreo_wpilib_executor
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(
    choreo_wpilib_executor
    PUBLIC $<BUILD_INTERFACE:wpinet> $<INSTALL_INTERFACE:wpinet::wpinet>
           choreo::async
)
set_target_properties(choreo_wpilib_executor PROPERTIES EXPORT_NAME wpilib_executor)

install(
    TARGETS choreo_wpilib_executor
    EXPORT choreo-wpilib-targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT choreo-wpilib
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT choreo-wpilib
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT choreo-wpilib
)
install(
    DIRECTORY include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    COMPONENT choreo-wpilib
)
install(
    EXPORT choreo-wpilib-targets
    FILE choreo-wpilib-targets.cmake
    NAMESPACE choreo::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-wpilib
    COMPONENT choreo-wpilib
)
configure_package_config_file(
    cmake/choreo-wpilib-config.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/choreo-wpilib-config.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-wpilib
)
install(
    FILES ${CMAKE_CURRENT_BINARY_DIR}/choreo-wpilib-config.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-wpilib
    COMPONENT choreo-wpilib
)
