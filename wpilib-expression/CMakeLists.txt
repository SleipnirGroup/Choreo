cmake_minimum_required(VERSION 3.21)
project(wpilib-expression VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(FetchContent)
include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CopyRuntimeDlls.cmake")

set(UNITS_ENABLE_TESTS OFF CACHE BOOL "Disable LLNL units tests")
set(UNITS_INSTALL
    ON
    CACHE BOOL
    "Enable LLNL units install/export targets"
    FORCE
)
set(UNITS_BUILD_PYTHON_LIBRARY
    OFF
    CACHE BOOL
    "Disable LLNL units Python library"
)

include("${CMAKE_CURRENT_LIST_DIR}/../cmake/FetchWPILib.cmake")
fetch_wpilib()

if(NOT TARGET choreo::expression_chaiscript)
    add_subdirectory(
        "${CMAKE_CURRENT_SOURCE_DIR}/../expression"
        choreo-expression
    )
endif()
get_target_property(
    CHAISCRIPT_INCLUDE_DIR
    choreo::expression_chaiscript
    INTERFACE_INCLUDE_DIRECTORIES
)

if(TARGET wpiutil AND NOT TARGET wpiutil::wpiutil)
    add_library(wpiutil::wpiutil ALIAS wpiutil)
endif()

if(NOT TARGET wpi::extras)
    add_subdirectory(
        "${CMAKE_CURRENT_SOURCE_DIR}/../wpilib-extras"
        "${CMAKE_CURRENT_BINARY_DIR}/wpilib-extras"
    )
endif()

add_library(
    wpilib_expression
    src/expression.cpp
    src/expression_engine.cpp
    src/geometry_editing.cpp
    src/geometry_bindings.cpp
    src/quantity.cpp
    $<TARGET_OBJECTS:choreo_expression_quantity_objects>
)
add_library(wpilib::expression ALIAS wpilib_expression)
target_compile_features(wpilib_expression PUBLIC cxx_std_23)
target_include_directories(
    wpilib_expression
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../expression/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE ${CHAISCRIPT_INCLUDE_DIR}
)
if(MSVC AND DEFINED ENV{INCLUDE})
    target_include_directories(wpilib_expression SYSTEM PRIVATE $ENV{INCLUDE})
endif()
target_link_libraries(
    wpilib_expression
    PUBLIC wpimath::wpimath units::units wpi::extras
)
set_target_properties(wpilib_expression PROPERTIES EXPORT_NAME expression)

option(WPILIB_EXPRESSION_BUILD_TESTS "Build expression library tests" ON)
if(WPILIB_EXPRESSION_BUILD_TESTS)
    enable_testing()
    add_executable(wpilib_extras_test ../wpilib-extras/tests/Polygon2dTest.cpp)
    choreo_copy_runtime_dlls(wpilib_extras_test)
    target_link_libraries(wpilib_extras_test PRIVATE wpi::extras)
    add_test(NAME wpilib_extras.Polygon2d COMMAND wpilib_extras_test)

    add_executable(wpilib_expression_test tests/expression_test.cpp)
    choreo_copy_runtime_dlls(wpilib_expression_test)
    target_link_libraries(wpilib_expression_test PRIVATE wpilib::expression)
    if(WIN32)
        target_compile_definitions(wpilib_expression_test PRIVATE NOMINMAX)
    endif()
    foreach(
        test_case
        IN
        ITEMS
            namespace_values_evaluate
            namespace_mutations_rejected
            namespace_definitions_reject_invalid_paths
            namespace_snapshots_are_isolated
            namespace_geometry_type_is_stable
            variable_definition_dependency_order
            method_argument_dependencies
            method_argument_rename
            literal_waypoint_pose_edits
            variable_waypoint_pose_edit_rejected
            waypoint_pose_edit_preserves_variable
            waypoint_pose_edit_preserves_other_components
            invalid_waypoint_pose_edit_rejected
            rectangle_geometry_edit_preserves_variable
            geometry_offset_variable_plus_literal
            geometry_offset_literal_plus_variable
            geometry_offset_variable_minus_literal
            geometry_offset_literal_minus_variable
            geometry_edit_avoids_added_parentheses
            geometry_edit_preserves_existing_parentheses
            geometry_offset_negative_avoids_added_parentheses
            geometry_offset_operator_changes_across_zero
            geometry_offset_units_and_namespaces
            geometry_offset_ambiguous_locked
            circle_radius_geometry_edit
            flat_rectangle_constructor_edits
            flat_ellipse_constructor_edits
            regular_polygon_inscribed_circle
            regular_polygon_maximum_vertices
            regular_polygon_circumscribed_circle
            regular_polygon_geometry_edits
            flat_regular_polygon_constructor_edits
            regular_polygon_invalid_parameters
            locked_circle_retains_representation
            rectangle_corner_geometry_edit
            polygon_geometry_edit_preserves_vertices
            polygon_batch_mixed_edits_preserve_source
            polygon_batch_offsets_retain_dependencies
            polygon_batch_rejects_locked_component
            polygon_insert_first_edge
            polygon_insert_closing_edge
            polygon_insert_invalid
            polygon_remove_preserves_source
            polygon_remove_invalid
            polar_translation_geometry_locked
            geometry_constructor_parameter_names
            nested_pose_geometry_heading_edit
            planar_angle_only_constructors
            planar_rotation_only_constructors
            planar_length_pair_constructors
            planar_translation_only_constructors
            planar_translation_angle_constructors
            planar_explicit_rotation_constructors
            planar_constructor_invalid_dimensions
            planar_shorthand_constructor_metadata
            planar_heading_shorthand_geometry_edits
            planar_translation_shorthand_geometry_edits
            planar_translation_angle_geometry_edit
            twist_geometry_edit
            invalid_geometry_edits_rejected
            draft_analysis_value_dependencies
            draft_analysis_incomplete
            draft_analysis_rejects_mutation
            expression_metadata_registered_overloads
            builtin_pi_variable_definition
            project_variable_cannot_override_builtin_pi
            namespace_cannot_override_builtin_pi
            namespace_roots_reject_language_globals
            nested_namespaces_allow_reserved_names
            expression_metadata_readable_geometry_types
            expression_metadata_aliased_overloads
            draft_analysis_geometry
            draft_analysis_boolean
            draft_analysis_invalid_syntax
            draft_analysis_dimension_error
            draft_analysis_incomplete_call
            draft_analysis_incomplete_array
            setup_variable_expression_kinds
            namespaced_geometry_definitions
            variable_definition_replacement_is_atomic
            quantity_dimension_is_preserved
            variable_dependency_cycles_are_rejected
            unsupported_variable_values_are_rejected
            variable_initializers_are_read_only
            reserved_variable_names_are_rejected
            geometry_method_names_cannot_be_variables
            variable_set_replacement_removes_old_variables
            unordered_setup
            variable_reference_rename_preserves_source
            variable_rename_rejects_incomplete
            qualified_variable_rename_rejects_incomplete
            variable_rename_rejects_invalid_syntax
            variable_reference_rename_rejects_invalid_names
            setup_variable_dependency_graph_tracks_updates
            setup_variable_rename_preserves_dependents
            setup_variable_rename_rejects_collisions
            setup_variables_reject_cycles
            setup_variables_reject_unknown_references
            setup_variables_reject_reserved_names
            setup_variables_reject_unsupported_values
            setup_variables_reject_duplicate_ids
            setup_variables_reject_duplicate_names
            setup_variable_dimension_error_identifies_expression
            empty_setup_clears_context_copy
            variable_references_and_rename
            variable_dependency_graph_refreshes
            quantity_dimension_persists
            geometry_variable_type_persists
            setup_replacement_many_expressions
            arithmetic_and_variables
            read_only_expressions
            error_messages
            context_copies
            unit_expressions
            implicit_multiplication
            implicit_multiplication_precedence
            implicit_multiplication_units
            implicit_multiplication_rename
            identifiers
            measurement_math
            geometry_constructors
            nonfinite_planar_geometry_rejected
            nonfinite_shapes_rejected
            typed_geometry_evaluation_rejects_overflow
            nonfinite_geometry_definition_rejected
            geometry_operations
            shapes
    )
        add_test(
            NAME wpilib_expression.${test_case}
            COMMAND wpilib_expression_test ${test_case}
        )
    endforeach()
endif()

option(
    WPILIB_EXPRESSION_BUILD_BENCHMARKS
    "Build expression library benchmarks"
    OFF
)
if(WPILIB_EXPRESSION_BUILD_BENCHMARKS)
    add_executable(
        wpilib_expression_setup_replacement_benchmark
        benchmarks/setup_replacement_benchmark.cpp
    )
    choreo_copy_runtime_dlls(wpilib_expression_setup_replacement_benchmark)
    target_link_libraries(
        wpilib_expression_setup_replacement_benchmark
        PRIVATE wpilib::expression
    )
endif()

install(
    TARGETS wpilib_expression
    EXPORT wpilib-expression-targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(
    FILES ../expression/include/choreo/expression/quantity.hpp
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/choreo/expression
)
install(
    EXPORT wpilib-expression-targets
    FILE wpilib-expression-targets.cmake
    NAMESPACE wpilib::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/wpilib-expression
)

configure_package_config_file(
    cmake/wpilib-expression-config.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/wpilib-expression-config.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/wpilib-expression
)
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/wpilib-expression-config-version.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(
    FILES
        ${CMAKE_CURRENT_BINARY_DIR}/wpilib-expression-config.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/wpilib-expression-config-version.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/wpilib-expression
)
