cmake_minimum_required(VERSION 3.21)
project(choreo_expression LANGUAGES CXX)

include(FetchContent)
include(GNUInstallDirs)
find_package(Git REQUIRED)
set(UNITS_ENABLE_TESTS OFF CACHE BOOL "Disable LLNL units tests")
set(UNITS_INSTALL ON CACHE BOOL "Enable LLNL units install/export targets")
set(UNITS_BUILD_PYTHON_LIBRARY
    OFF
    CACHE BOOL
    "Disable LLNL units Python library"
)
FetchContent_Declare(
    choreo_chaiscript
    GIT_REPOSITORY https://github.com/ChaiScript/ChaiScript.git
    GIT_TAG f635b51e3f8e95868210edfc66fdbd8e475710f5
    SOURCE_SUBDIR include
    SYSTEM
)
FetchContent_MakeAvailable(choreo_chaiscript)

set(CHAISCRIPT_FORK_DIR "${CMAKE_CURRENT_BINARY_DIR}/chaiscript")
file(
    GLOB_RECURSE CHAISCRIPT_HEADERS
    RELATIVE "${choreo_chaiscript_SOURCE_DIR}"
    "${choreo_chaiscript_SOURCE_DIR}/include/chaiscript/*.hpp"
)
foreach(header IN LISTS CHAISCRIPT_HEADERS)
    configure_file(
        "${choreo_chaiscript_SOURCE_DIR}/${header}"
        "${CHAISCRIPT_FORK_DIR}/${header}"
        COPYONLY
    )
endforeach()
set(CHAISCRIPT_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/patches/chaiscript.patch")
set_property(
    DIRECTORY
    APPEND
    PROPERTY CMAKE_CONFIGURE_DEPENDS "${CHAISCRIPT_PATCH}"
)
execute_process(
    COMMAND
        "${GIT_EXECUTABLE}" apply --check --ignore-space-change
        "${CHAISCRIPT_PATCH}"
    WORKING_DIRECTORY "${CHAISCRIPT_FORK_DIR}"
    RESULT_VARIABLE patch_check_result
    ERROR_VARIABLE patch_check_error
)
if(NOT patch_check_result EQUAL 0)
    message(FATAL_ERROR "ChaiScript patch does not apply: ${patch_check_error}")
endif()
execute_process(
    COMMAND
        "${GIT_EXECUTABLE}" apply --ignore-space-change "${CHAISCRIPT_PATCH}"
    WORKING_DIRECTORY "${CHAISCRIPT_FORK_DIR}"
    RESULT_VARIABLE patch_result
    ERROR_VARIABLE patch_error
)
if(NOT patch_result EQUAL 0)
    message(FATAL_ERROR "Could not apply ChaiScript patch: ${patch_error}")
endif()

add_library(choreo_expression_chaiscript INTERFACE)
add_library(choreo::expression_chaiscript ALIAS choreo_expression_chaiscript)
target_compile_features(choreo_expression_chaiscript INTERFACE cxx_std_20)
target_include_directories(
    choreo_expression_chaiscript
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_include_directories(
    choreo_expression_chaiscript
    SYSTEM
    INTERFACE "${CHAISCRIPT_FORK_DIR}/include"
)

add_library(
    choreo_expression_completion
    STATIC
    src/choreo/expression/completion/completion.cpp
    src/choreo/expression/completion/candidates.cpp
    src/choreo/expression/completion/context.cpp
    src/choreo/expression/completion/format.cpp
    src/choreo/expression/completion/types.cpp
    src/choreo/expression/completion/utf.cpp
)
add_library(choreo::expression_completion ALIAS choreo_expression_completion)
target_link_libraries(
    choreo_expression_completion
    PRIVATE $<BUILD_INTERFACE:choreo::expression_chaiscript>
)
target_compile_features(choreo_expression_completion PUBLIC cxx_std_20)
target_include_directories(
    choreo_expression_completion
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
set_target_properties(
    choreo_expression_completion
    PROPERTIES EXPORT_NAME expression_completion
)
install(
    TARGETS choreo_expression_completion
    EXPORT choreo-expression-completion-targets
    ARCHIVE
        DESTINATION ${CMAKE_INSTALL_LIBDIR}
        COMPONENT choreo-expression-completion
)
install(
    FILES include/choreo/expression/completion/completion.hpp
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/choreo/expression/completion
    COMPONENT choreo-expression-completion
)
install(
    EXPORT choreo-expression-completion-targets
    FILE choreo-expression-completion-config.cmake
    NAMESPACE choreo::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-expression-completion
    COMPONENT choreo-expression-completion
)
if(WIN32)
    target_compile_definitions(choreo_expression_completion PRIVATE NOMINMAX)
endif()

FetchContent_Declare(
    chaiscript_extras
    GIT_REPOSITORY https://github.com/ChaiScript/ChaiScript_Extras.git
    GIT_TAG dd116d732159e38a70214b8dc9eefd243bab17e5
    SOURCE_SUBDIR include
    SYSTEM
)
FetchContent_MakeAvailable(chaiscript_extras)
FetchContent_Declare(
    llnl_units
    GIT_REPOSITORY https://github.com/LLNL/units.git
    GIT_TAG v0.13.1
    SYSTEM
)
FetchContent_MakeAvailable(llnl_units)

add_library(
    choreo_expression_quantity_objects
    OBJECT
    src/choreo/expression/quantity_bindings.cpp
    src/choreo/expression/units.cpp
)
set_target_properties(
    choreo_expression_quantity_objects
    PROPERTIES POSITION_INDEPENDENT_CODE ON
)
if(WIN32)
    target_compile_definitions(
        choreo_expression_quantity_objects
        PRIVATE NOMINMAX
    )
endif()
target_link_libraries(
    choreo_expression_quantity_objects
    PRIVATE choreo_expression_chaiscript units::units
)
target_include_directories(
    choreo_expression_quantity_objects
    SYSTEM
    PRIVATE "${chaiscript_extras_SOURCE_DIR}/include"
)
add_library(
    choreo_expression
    STATIC
    $<TARGET_OBJECTS:choreo_expression_quantity_objects>
)
add_library(choreo::expression ALIAS choreo_expression)
target_link_libraries(
    choreo_expression
    PUBLIC choreo_expression_chaiscript units::units
)

option(
    CHOREO_EXPRESSION_BUILD_TESTS
    "Build expression fork tests"
    ${PROJECT_IS_TOP_LEVEL}
)
if(CHOREO_EXPRESSION_BUILD_TESTS)
    enable_testing()
    add_executable(choreo_expression_fork_test test/src/syntax/fork_test.cpp)
    add_executable(
        choreo_expression_completion_test
        tests/choreo/expression/completion/completion_test.cpp
    )
    target_link_libraries(
        choreo_expression_completion_test
        PRIVATE choreo::expression_completion
    )
    if(WIN32)
        target_compile_definitions(
            choreo_expression_completion_test
            PRIVATE NOMINMAX
        )
    endif()
    foreach(
        completion_case
        IN
        ITEMS
            static-chain
            quantity-members
            overload-arguments
            unit-dimension
            dimension-diagnostic
            division-precedence
            unit-callable-distinction
            identifier-edit
            namespace-edit
            numeric-signatures
            literal-context
            utf16-edit
            invalid-cursor
            signed-unit-dimension
            sentinel-collision
            adjacent-unit-edit
            adjacent-unit-numbers
            member-exact-collision
            member-incompatible-exact
            expected-alias-unit-dimension
            unknown-unit-dimension
            dimension-overflow
            constructor-completion
            constructor-colliding-labels
            constructor-missing-names
            constructor-duplicate-signatures
            candidate-constructor-order
            existing-call-edit
    )
        add_test(
            NAME choreo_expression.completion_${completion_case}
            COMMAND choreo_expression_completion_test ${completion_case}
        )
    endforeach()
    target_link_libraries(
        choreo_expression_fork_test
        PRIVATE choreo::expression_chaiscript
    )
    add_executable(
        choreo_expression_quantity_test
        test/src/quantity/quantity_test.cpp
    )
    target_link_libraries(
        choreo_expression_quantity_test
        PRIVATE choreo::expression
    )
    if(WIN32)
        target_compile_definitions(choreo_expression_fork_test PRIVATE NOMINMAX)
        target_compile_definitions(
            choreo_expression_quantity_test
            PRIVATE NOMINMAX
        )
    endif()
    if(MSVC)
        target_compile_options(choreo_expression_fork_test PRIVATE /bigobj)
        target_compile_options(choreo_expression_quantity_test PRIVATE /bigobj)
    endif()
    add_test(
        NAME choreo_expression.quantity_unit_arithmetic
        COMMAND choreo_expression_quantity_test unit-arithmetic
    )
    add_test(
        NAME choreo_expression.quantity_pi_angle
        COMMAND choreo_expression_quantity_test pi-angle
    )
    add_test(
        NAME choreo_expression.quantity_dimension_error
        COMMAND choreo_expression_quantity_test dimension-error
    )
    add_test(
        NAME choreo_expression.quantity_unit_power
        COMMAND choreo_expression_quantity_test unit-power
    )
    add_test(
        NAME choreo_expression.quantity_remquo_binding
        COMMAND choreo_expression_quantity_test remquo-binding
    )
    add_test(
        NAME choreo_expression.fork_evaluation
        COMMAND choreo_expression_fork_test evaluation
    )
    add_test(
        NAME choreo_expression.fork_invalid_syntax
        COMMAND choreo_expression_fork_test invalid-syntax
    )
    add_test(
        NAME choreo_expression.parentheses_ast
        COMMAND choreo_expression_fork_test parentheses-ast
    )
    add_test(
        NAME choreo_expression.parentheses_evaluation
        COMMAND choreo_expression_fork_test parentheses-evaluation
    )
    add_test(
        NAME choreo_expression.parentheses_incomplete
        COMMAND choreo_expression_fork_test parentheses-incomplete
    )
    add_test(
        NAME choreo_expression.power_ast
        COMMAND choreo_expression_fork_test power-ast
    )
    add_test(
        NAME choreo_expression.power_evaluation
        COMMAND choreo_expression_fork_test power-evaluation
    )
    add_test(
        NAME choreo_expression.power_incomplete
        COMMAND choreo_expression_fork_test power-incomplete
    )
    add_test(
        NAME choreo_expression.upstream_xor
        COMMAND choreo_expression_fork_test upstream-xor
    )
    add_test(
        NAME choreo_expression.implicit_ast
        COMMAND choreo_expression_fork_test implicit-ast
    )
    add_test(
        NAME choreo_expression.implicit_precedence
        COMMAND choreo_expression_fork_test implicit-precedence
    )
    add_test(
        NAME choreo_expression.implicit_grouping
        COMMAND choreo_expression_fork_test implicit-grouping
    )
    add_test(
        NAME choreo_expression.implicit_invalid
        COMMAND choreo_expression_fork_test implicit-invalid
    )
    add_test(
        NAME choreo_expression.numeric_suffixes
        COMMAND choreo_expression_fork_test numeric-suffixes
    )
    add_test(
        NAME choreo_expression.unit_callable_distinction
        COMMAND choreo_expression_fork_test unit-callable-distinction
    )
    add_test(
        NAME choreo_expression.tree_round_trip
        COMMAND choreo_expression_fork_test tree-round-trip
    )
    add_test(
        NAME choreo_expression.tree_round_trip_native_syntax
        COMMAND choreo_expression_fork_test tree-round-trip-native-syntax
    )
    add_test(
        NAME choreo_expression.tree_replacement
        COMMAND choreo_expression_fork_test tree-replacement
    )
    add_test(
        NAME choreo_expression.prefix_source_span
        COMMAND choreo_expression_fork_test prefix-source-span
    )
    add_test(
        NAME choreo_expression.tree_invalid_replacement
        COMMAND choreo_expression_fork_test tree-invalid-replacement
    )
    add_test(
        NAME choreo_expression.tree_incomplete_replacement
        COMMAND choreo_expression_fork_test tree-incomplete-replacement
    )
    add_test(
        NAME choreo_expression.tree_multiple_expression_replacement
        COMMAND choreo_expression_fork_test tree-multiple-expression-replacement
    )
    add_test(
        NAME choreo_expression.tree_file_node_replacement
        COMMAND choreo_expression_fork_test tree-file-node-replacement
    )
    add_test(
        NAME choreo_expression.tree_arg_list_replacement
        COMMAND choreo_expression_fork_test tree-arg-list-replacement
    )
    add_test(
        NAME choreo_expression.tree_replacement_retains_parse_options
        COMMAND
            choreo_expression_fork_test tree-replacement-retains-parse-options
    )
    add_test(
        NAME choreo_expression.parse_diagnostic
        COMMAND choreo_expression_fork_test parse-diagnostic
    )
    add_test(
        NAME choreo_expression.parse_diagnostic_multiline_offset
        COMMAND choreo_expression_fork_test parse-diagnostic-multiline-offset
    )
    foreach(
        comment_case
        IN
        ITEMS
            reject-line-comments
            reject-block-comments
            reject-annotation-comments
            quoted-comment-markers
    )
        add_test(
            NAME choreo_expression.${comment_case}
            COMMAND choreo_expression_fork_test ${comment_case}
        )
    endforeach()
endif()
