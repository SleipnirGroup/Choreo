cmake_minimum_required(VERSION 3.21)
project(choreo_api LANGUAGES CXX)

include(CTest)
include(FetchContent)
option(
    CHOREO_WPILIB_SOURCE_BUILD
    "Build native server networking dependencies"
    ON
)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/FetchWPILib.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/CopyRuntimeDlls.cmake")
if(PROJECT_IS_TOP_LEVEL)
    fetch_wpilib()
endif()

if(NOT TARGET wpinet)
    message(FATAL_ERROR "choreo_api_server requires the wpinet target")
endif()

if(NOT TARGET choreo::wpilib_executor)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../cpp/choreo_wpilib" choreo-wpilib)
endif()

add_library(choreo_api_server STATIC src/server.cpp)
add_library(choreo::api_server ALIAS choreo_api_server)
target_compile_features(choreo_api_server PUBLIC cxx_std_23)
target_include_directories(choreo_api_server PUBLIC include)
target_link_libraries(choreo_api_server PUBLIC wpinet choreo::wpilib_executor)

if(BUILD_TESTING)
    add_executable(choreo_api_server_test tests/server_test.cpp)
    choreo_copy_runtime_dlls(choreo_api_server_test)
    target_link_libraries(choreo_api_server_test PRIVATE choreo::api_server)
    if(WIN32)
        target_link_libraries(choreo_api_server_test PRIVATE ws2_32)
    endif()
    add_test(NAME choreo_api_server.loopback COMMAND choreo_api_server_test)
endif()
