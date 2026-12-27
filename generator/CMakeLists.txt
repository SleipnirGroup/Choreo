cmake_minimum_required(VERSION 3.26)
project(choreo_generator LANGUAGES CXX)

include(FetchContent)
include(CTest)
include("${CMAKE_CURRENT_LIST_DIR}/../cmake/CopyRuntimeDlls.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../cmake/InstallNativeRuntime.cmake")

set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build using shared libraries")
set(CHOREO_WPILIB_WITH_WPINET ON)

FetchContent_Declare(
    TCLAP
    GIT_REPOSITORY https://github.com/mirror/tclap.git
    GIT_TAG v1.2.5
    GIT_SHALLOW ON
    SOURCE_SUBDIR no-cmake-project
)
FetchContent_MakeAvailable(TCLAP)

add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../trajoptlib" trajoptlib)
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../document/cpp" document)
if(NOT TARGET wpinet::wpinet)
    message(FATAL_ERROR "The generator requires a WPINet CMake target")
endif()

add_executable(
    choreo_generator
    src/main.cpp
    src/cli_parser.cpp
    src/split_to_segments.cpp
    src/progress_update_sender/client.cpp
)
target_compile_features(choreo_generator PRIVATE cxx_std_23)
target_include_directories(
    choreo_generator
    PRIVATE include "${tclap_SOURCE_DIR}/include"
)
target_link_libraries(
    choreo_generator
    PRIVATE TrajoptLib choreo::document_core wpinet::wpinet
)
choreo_copy_runtime_dlls(choreo_generator)
choreo_install_native_runtime(choreo_generator)

if(BUILD_TESTING)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_executable(choreo_point_at_test tests/point_at_test.cpp)
    target_compile_features(choreo_point_at_test PRIVATE cxx_std_23)
    target_link_libraries(choreo_point_at_test PRIVATE TrajoptLib)
    choreo_copy_runtime_dlls(choreo_point_at_test)
    add_test(NAME choreo_generator.point_at COMMAND choreo_point_at_test)
    add_test(
        NAME choreo_generator.worker
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/worker_test.py"
            "$<TARGET_FILE:choreo_generator>"
            "$<TARGET_FILE:choreo_document_shared_test>"
    )
endif()
