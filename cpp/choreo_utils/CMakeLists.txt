cmake_minimum_required(VERSION 3.21)
project(choreo_utils LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)
include(FetchContent)
find_package(Threads REQUIRED)

FetchContent_Declare(
    libcoro
    GIT_REPOSITORY https://github.com/jbaldwin/libcoro.git
    GIT_TAG 7a28bb54ac35d7935c3a775e40080210415a6c78 # v0.17.0
    SOURCE_SUBDIR unused
    UPDATE_DISCONNECTED TRUE
)
FetchContent_MakeAvailable(libcoro)

FetchContent_Declare(
    asio
    GIT_REPOSITORY https://github.com/chriskohlhoff/asio.git
    GIT_TAG 12e0ce9e0500bf0f247dbd1ae894272656456079 # asio-1-30-2
    SOURCE_SUBDIR unused
    UPDATE_DISCONNECTED TRUE
)
FetchContent_MakeAvailable(asio)

file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/libcoro-include/coro")
configure_file(
    "${libcoro_SOURCE_DIR}/include/coro/task.hpp"
    "${CMAKE_CURRENT_BINARY_DIR}/libcoro-include/coro/task.hpp"
    COPYONLY
)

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

add_library(choreo_async STATIC src/worker_pool.cpp)
add_library(choreo::async ALIAS choreo_async)
target_compile_features(choreo_async PUBLIC cxx_std_20)
target_link_libraries(choreo_async PUBLIC Threads::Threads)
target_include_directories(
    choreo_async
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/libcoro-include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE ${asio_SOURCE_DIR}/asio/include
)
target_compile_definitions(choreo_async PRIVATE ASIO_STANDALONE)
if(WIN32)
    target_compile_definitions(choreo_async PRIVATE _WIN32_WINNT=0x0601)
endif()
set_target_properties(choreo_async PROPERTIES EXPORT_NAME async)

install(
    TARGETS choreo_utils choreo_async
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
    FILES "${libcoro_SOURCE_DIR}/include/coro/task.hpp"
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/coro
    COMPONENT choreo-utils
)
install(
    FILES "${libcoro_SOURCE_DIR}/LICENSE"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/choreo-utils/libcoro
    COMPONENT choreo-utils
)
install(
    FILES "${asio_SOURCE_DIR}/asio/LICENSE_1_0.txt"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/choreo-utils/asio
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
    add_executable(choreo_worker_pool_test tests/worker_pool_test.cpp)
    target_link_libraries(choreo_worker_pool_test PRIVATE choreo::async)
    add_test(NAME choreo_utils.worker_pool COMMAND choreo_worker_pool_test)
endif()
