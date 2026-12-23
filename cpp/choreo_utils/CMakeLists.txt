cmake_minimum_required(VERSION 3.21)
project(choreo_utils LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)

add_library(choreo_utils STATIC src/atomic_file.cpp)
add_library(choreo::utils ALIAS choreo_utils)
target_compile_features(choreo_utils PUBLIC cxx_std_20)
target_include_directories(
    choreo_utils
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
set_target_properties(choreo_utils PROPERTIES EXPORT_NAME utils)

install(
    TARGETS choreo_utils
    EXPORT choreo-utils-targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT choreo-utils
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT choreo-utils
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT choreo-utils
)
install(
    DIRECTORY include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    COMPONENT choreo-utils
)
install(
    EXPORT choreo-utils-targets
    FILE choreo-utils-targets.cmake
    NAMESPACE choreo::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-utils
    COMPONENT choreo-utils
)
configure_package_config_file(
    cmake/choreo-utils-config.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/choreo-utils-config.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-utils
)
install(
    FILES ${CMAKE_CURRENT_BINARY_DIR}/choreo-utils-config.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-utils
    COMPONENT choreo-utils
)

if(BUILD_TESTING)
    add_executable(choreo_atomic_file_test tests/atomic_file_test.cpp)
    target_link_libraries(choreo_atomic_file_test PRIVATE choreo::utils)
    add_test(NAME choreo_utils.atomic_file COMMAND choreo_atomic_file_test)
endif()
