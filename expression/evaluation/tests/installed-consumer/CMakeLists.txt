cmake_minimum_required(VERSION 3.21)
project(choreo_expression_evaluation_installed_consumer LANGUAGES CXX)

find_package(choreo-expression-evaluation CONFIG REQUIRED)
add_executable(installed_consumer main.cpp)
target_link_libraries(installed_consumer PRIVATE choreo::expression_evaluation)
if(TEST_SERVICE)
    find_package(choreo-expression-service CONFIG REQUIRED)
    target_link_libraries(installed_consumer PRIVATE choreo::expression_service)
    target_compile_definitions(installed_consumer PRIVATE TEST_SERVICE)
endif()
if(WIN32)
    add_custom_command(
        TARGET installed_consumer
        POST_BUILD
        COMMAND
            ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_RUNTIME_DLLS:installed_consumer>
            $<TARGET_FILE_DIR:installed_consumer>
        COMMAND_EXPAND_LISTS
    )
endif()

enable_testing()
add_test(NAME installed_consumer COMMAND installed_consumer)
