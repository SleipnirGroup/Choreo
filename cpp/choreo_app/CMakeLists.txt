cmake_minimum_required(VERSION 3.21)
project(choreo_app LANGUAGES CXX)

include(CTest)
include(FetchContent)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/CopyRuntimeDlls.cmake")

option(
    CHOREO_APP_USE_INSTALLED_DEPENDENCIES
    "Use installed document and expression packages"
    OFF
)
if(CHOREO_APP_USE_INSTALLED_DEPENDENCIES)
    if(NOT TARGET choreo::document_core)
        find_package(choreo-document-core CONFIG REQUIRED)
    endif()
    if(NOT TARGET choreo::expression_evaluation)
        find_package(choreo-expression-evaluation CONFIG REQUIRED)
    endif()
else()
    if(NOT TARGET choreo::expression_evaluation)
        set(CHOREO_EXPRESSION_EVALUATION_BUILD_TESTS
            OFF
            CACHE BOOL
            "Build expression tests"
        )
        add_subdirectory(
            "${CMAKE_CURRENT_SOURCE_DIR}/../../expression/evaluation"
            choreo-expression-evaluation
        )
    endif()

    find_package(wpinet CONFIG QUIET)
    if(NOT TARGET choreo::document_core)
        add_subdirectory(
            "${CMAKE_CURRENT_SOURCE_DIR}/../../document/cpp"
            choreo-document
        )
    endif()
endif()

if(TARGET wpinet::wpinet AND NOT TARGET wpinet)
    add_library(wpinet ALIAS wpinet::wpinet)
endif()

FetchContent_Declare(
    immer
    GIT_REPOSITORY https://github.com/arximboldi/immer.git
    GIT_TAG 5875f7739a6c642ad58cbedadb509c86d421217e
    SOURCE_SUBDIR unused
    UPDATE_DISCONNECTED TRUE
)
FetchContent_MakeAvailable(immer)

if(NOT TARGET choreo::utils)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../choreo_utils" choreo-utils)
endif()
if(NOT TARGET choreo::codegen)
    add_subdirectory(
        "${CMAKE_CURRENT_SOURCE_DIR}/../choreo_codegen"
        choreo-codegen
    )
endif()

add_library(
    choreo_document_app
    STATIC
    src/codegen/codegen.cpp
    src/codegen/document_adapter.cpp
    src/codegen/java/document_adapter.cpp
    src/application/document_coordinator.cpp
    src/application/service_operations.cpp
    src/evaluation/config_evaluation.cpp
    src/evaluation/document_evaluation.cpp
    src/evaluation/robot_metrics.cpp
    src/evaluation/trajectory_values.cpp
    src/evaluation/variable_dependencies.cpp
    src/history/history.cpp
    src/persistence/document_files.cpp
    src/persistence/persistence_service.cpp
    src/session/document_store.cpp
    src/session/detail/generated_trajectory_validation.cpp
    src/queries/generation_eligibility.cpp
    src/workspace/document_workspace.cpp
    src/workspace/filesystem_queue.cpp
)
add_library(choreo::document_app ALIAS choreo_document_app)
target_compile_features(choreo_document_app PUBLIC cxx_std_23)
target_include_directories(
    choreo_document_app
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${immer_SOURCE_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(
    choreo_document_app
    PUBLIC
        choreo::document_core choreo::expression_evaluation choreo::codegen
        choreo::utils choreo::async
)
set_target_properties(choreo_document_app PROPERTIES EXPORT_NAME document_app)

if(TARGET wpinet OR TARGET wpinet::wpinet)
    if(NOT TARGET choreo::api_server)
        add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../api/cpp" choreo-api)
    endif()

    add_library(choreo_application_runtime STATIC src/application/runtime.cpp)
    add_library(choreo::application_runtime ALIAS choreo_application_runtime)
    target_compile_features(choreo_application_runtime PUBLIC cxx_std_23)
    target_include_directories(
        choreo_application_runtime
        PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    )
    target_link_libraries(
        choreo_application_runtime
        PUBLIC choreo::document_app choreo::api_server
    )
endif()

if(
    (TARGET wpinet OR TARGET wpinet::wpinet)
    AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/application_api.cpp"
)
    add_library(choreo_generation_process STATIC src/generation_process.cpp)
    add_library(choreo::generation_process ALIAS choreo_generation_process)
    target_compile_features(choreo_generation_process PUBLIC cxx_std_23)
    target_link_libraries(
        choreo_generation_process
        PUBLIC choreo::document_app
        PRIVATE wpinet
    )

    add_library(choreo_document_api STATIC src/application_api.cpp)
    add_library(choreo::document_api ALIAS choreo_document_api)
    target_compile_features(choreo_document_api PUBLIC cxx_std_23)
    target_include_directories(
        choreo_document_api
        PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    )
    target_link_libraries(
        choreo_document_api
        PUBLIC choreo::api_server
        PRIVATE choreo::document_app choreo::generation_process
    )

    add_executable(choreo_server src/server_main.cpp)
    target_compile_features(choreo_server PRIVATE cxx_std_23)
    target_link_libraries(choreo_server PRIVATE choreo::document_api)
    choreo_copy_runtime_dlls(choreo_server)
    if(WIN32)
        target_link_libraries(choreo_server PRIVATE shell32 comdlg32)
    endif()
    install(
        TARGETS choreo_server
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT choreo-server
    )
endif()

install(
    TARGETS choreo_document_app
    EXPORT choreo-document-app-targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT choreo-document-app
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT choreo-document-app
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT choreo-document-app
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
install(
    DIRECTORY include/choreo/document
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/choreo
    COMPONENT choreo-document-app
    PATTERN "generation_process.hpp" EXCLUDE
)
install(
    DIRECTORY "${immer_SOURCE_DIR}/immer"
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    COMPONENT choreo-document-app
)
install(
    EXPORT choreo-document-app-targets
    FILE choreo-document-app-targets.cmake
    NAMESPACE choreo::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-document-app
    COMPONENT choreo-document-app
)
configure_package_config_file(
    cmake/choreo-document-app-config.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/choreo-document-app-config.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-document-app
)
install(
    FILES ${CMAKE_CURRENT_BINARY_DIR}/choreo-document-app-config.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/choreo-document-app
    COMPONENT choreo-document-app
)

if(BUILD_TESTING)
    add_executable(
        choreo_multilanguage_codegen_test
        tests/multilanguage_codegen_test.cpp
    )
    target_link_libraries(
        choreo_multilanguage_codegen_test
        PRIVATE choreo::document_app
    )
    add_test(
        NAME choreo_multilanguage_codegen
        COMMAND choreo_multilanguage_codegen_test
    )
    choreo_copy_runtime_dlls(choreo_multilanguage_codegen_test)
    add_executable(choreo_document_app_test tests/document_test.cpp)
    target_link_libraries(choreo_document_app_test PRIVATE choreo::document_app)
    choreo_copy_runtime_dlls(choreo_document_app_test)
    add_test(
        NAME choreo_document_app.snapshots
        COMMAND choreo_document_app_test "${CMAKE_CURRENT_BINARY_DIR}"
    )
    add_executable(
        choreo_document_coordinator_test
        tests/document_coordinator_test.cpp
    )
    target_link_libraries(
        choreo_document_coordinator_test
        PRIVATE choreo::document_app
    )
    choreo_copy_runtime_dlls(choreo_document_coordinator_test)
    add_test(
        NAME choreo_document_app.coordinator
        COMMAND choreo_document_coordinator_test
    )
    if(TARGET choreo::application_runtime)
        add_executable(
            choreo_application_runtime_test
            tests/application_runtime_test.cpp
        )
        target_link_libraries(
            choreo_application_runtime_test
            PRIVATE choreo::application_runtime
        )
        choreo_copy_runtime_dlls(choreo_application_runtime_test)
        add_test(
            NAME choreo_document_app.runtime
            COMMAND choreo_application_runtime_test
        )
    endif()
    add_test(
        NAME choreo_document_app.incremental
        COMMAND choreo_document_app_test --incremental
    )
    add_executable(choreo_document_save_test tests/document_save_test.cpp)
    target_link_libraries(
        choreo_document_save_test
        PRIVATE choreo::document_app
    )
    choreo_copy_runtime_dlls(choreo_document_save_test)
    add_test(
        NAME choreo_document_app.save
        COMMAND choreo_document_save_test "${CMAKE_CURRENT_BINARY_DIR}"
    )
    add_executable(
        choreo_generated_trajectory_validation_test
        tests/generated_trajectory_validation_test.cpp
    )
    target_link_libraries(
        choreo_generated_trajectory_validation_test
        PRIVATE choreo::document_app
    )
    choreo_copy_runtime_dlls(choreo_generated_trajectory_validation_test)
    add_test(
        NAME choreo_generated_trajectory_validation
        COMMAND choreo_generated_trajectory_validation_test
    )
    if(TARGET choreo_document_api)
        add_test(NAME choreo_server.help COMMAND choreo_server --help)
        add_test(
            NAME choreo_server.no_browser_help
            COMMAND choreo_server --no-browser --help
        )
        add_test(
            NAME choreo_server.invalid_argument
            COMMAND choreo_server --unknown
        )
        set_tests_properties(
            choreo_server.invalid_argument
            PROPERTIES WILL_FAIL TRUE
        )
        add_test(
            NAME choreo_server.invalid_project
            COMMAND
                choreo_server --project
                "${CMAKE_CURRENT_BINARY_DIR}/missing-project.chor"
        )
        set_tests_properties(
            choreo_server.invalid_project
            PROPERTIES WILL_FAIL TRUE
        )
        add_executable(
            choreo_generation_process_test
            tests/generation_process_test.cpp
        )
        target_link_libraries(
            choreo_generation_process_test
            PRIVATE choreo::generation_process
        )
        add_test(
            NAME choreo_generation_process.handoff
            COMMAND choreo_generation_process_test --handoff
        )
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
            add_test(
                NAME choreo_generator.project_cli
                COMMAND
                    "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/../../generator/tests/project_cli_test.py"
                    "$<TARGET_FILE:choreo_generation_process_test>"
            )
            set_tests_properties(
                choreo_generator.project_cli
                PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600
            )
        endif()
        foreach(
            case
            unrelated
            dependent
            transitive
            parameters
            event-command
        )
            add_test(
                NAME choreo_generation_process.inputs_${case}
                COMMAND choreo_generation_process_test --inputs-${case}
            )
        endforeach()
        foreach(
            case
            differential
            swerve
            split
            acceleration
            stop
            point
            point_flip
            target-interval
        )
            add_test(
                NAME choreo_generation_process.real_${case}
                COMMAND choreo_generation_process_test --real-${case}
            )
            set_tests_properties(
                choreo_generation_process.real_${case}
                PROPERTIES SKIP_RETURN_CODE 77
            )
        endforeach()
        add_executable(
            choreo_application_api_test
            tests/application_api_test.cpp
        )
        target_link_libraries(
            choreo_application_api_test
            PRIVATE choreo::document_api choreo::document_app
        )
        if(WIN32)
            target_link_libraries(choreo_application_api_test PRIVATE ws2_32)
        endif()
        add_test(
            NAME choreo_application_api.integration
            COMMAND choreo_application_api_test
        )
        add_test(
            NAME choreo_application_api.java_codegen
            COMMAND
                choreo_application_api_test --test
                "java codegen uses current session"
        )
    endif()
endif()
