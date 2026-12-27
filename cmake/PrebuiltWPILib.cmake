include_guard(GLOBAL)
include(FetchContent)

function(choreo_fetch_prebuilt_wpilib)
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    if(TARGET wpimath::wpimath)
        return()
    endif()

    set(libraries wpiutil telemetry tunables wpimath)
    if(CHOREO_WPILIB_WITH_WPINET)
        list(APPEND libraries wpinet)
    endif()
    foreach(library IN LISTS libraries)
        if(TARGET ${library}::${library} OR TARGET ${library})
            message(
                FATAL_ERROR
                "Cannot combine prebuilt WPILib with an existing ${library} target. "
                "Provide a matching wpimath package or use CHOREO_WPILIB_SOURCE_BUILD."
            )
        endif()
    endforeach()

    set(version 2027.1-1.0-beta)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/PrebuiltWPILibHashes.cmake")

    if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        foreach(architecture IN LISTS CMAKE_OSX_ARCHITECTURES)
            if(NOT architecture MATCHES "^(x86_64|arm64)$")
                message(
                    FATAL_ERROR
                    "No prebuilt WPILib binaries for macOS ${architecture}"
                )
            endif()
        endforeach()
        set(platform osxuniversal)
        set(binary_dir osx/universal/shared)
    else()
        if(MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID)
            set(architecture "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}")
        elseif(CMAKE_GENERATOR_PLATFORM)
            set(architecture "${CMAKE_GENERATOR_PLATFORM}")
        else()
            set(architecture "${CMAKE_SYSTEM_PROCESSOR}")
        endif()
        string(TOLOWER "${architecture}" architecture)
        if(architecture MATCHES "^(x86_64|amd64|x64)$")
            set(architecture x86-64)
        elseif(architecture MATCHES "^(aarch64|arm64)$")
            set(architecture arm64)
        else()
            message(
                FATAL_ERROR
                "No prebuilt WPILib binaries for ${CMAKE_SYSTEM_NAME} ${architecture}. "
                "Use CHOREO_WPILIB_SOURCE_BUILD or provide an installed WPILib package."
            )
        endif()
        if(WIN32 AND MSVC)
            set(os windows)
        elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            set(os linux)
        else()
            message(
                FATAL_ERROR
                "No prebuilt WPILib binaries for ${CMAKE_SYSTEM_NAME} with this toolchain. "
                "Use CHOREO_WPILIB_SOURCE_BUILD or provide an installed WPILib package."
            )
        endif()
        set(platform "${os}${architecture}")
        set(binary_dir "${os}/${architecture}/shared")
    endif()

    get_property(multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    string(TOUPPER "${CMAKE_BUILD_TYPE}" build_type)
    if(multi_config)
        set(configurations RELEASE DEBUG)
    elseif(build_type STREQUAL "DEBUG")
        set(configurations DEBUG)
    else()
        set(configurations RELEASE)
    endif()

    foreach(library IN LISTS libraries)
        set(classifiers headers)
        foreach(config IN LISTS configurations)
            if(config STREQUAL "DEBUG")
                list(APPEND classifiers "${platform}debug")
            else()
                list(APPEND classifiers "${platform}")
            endif()
        endforeach()

        foreach(classifier IN LISTS classifiers)
            set(content "wp_${library}_${classifier}")
            set(hash "${wpilib_hash_${library}_${classifier}}")
            if(NOT hash)
                message(
                    FATAL_ERROR
                    "No checksum for WPILib ${library} ${classifier}"
                )
            endif()
            FetchContent_Declare(
                ${content}
                URL
                    "https://frcmaven.wpi.edu/artifactory/api/download/release/org/wpilib/${library}/${library}-cpp/${version}/${library}-cpp-${version}-${classifier}.zip"
                URL_HASH "SHA256=${hash}"
                SOURCE_SUBDIR no-cmake-project
            )
            FetchContent_MakeAvailable(${content})
            set("${library}_${classifier}_dir" "${${content}_SOURCE_DIR}")
        endforeach()

        add_library(${library}::${library} SHARED IMPORTED GLOBAL)
        set_target_properties(
            ${library}::${library}
            PROPERTIES
                INTERFACE_INCLUDE_DIRECTORIES "${${library}_headers_dir}"
                INTERFACE_COMPILE_FEATURES cxx_std_23
                MAP_IMPORTED_CONFIG_RELWITHDEBINFO RELEASE
                MAP_IMPORTED_CONFIG_MINSIZEREL RELEASE
        )
        if(MSVC)
            target_compile_options(
                ${library}::${library}
                INTERFACE /utf-8 /bigobj
            )
        endif()
        foreach(config IN LISTS configurations)
            if(config STREQUAL "DEBUG")
                set(classifier "${platform}debug")
                set(suffix d)
            else()
                set(classifier "${platform}")
                set(suffix "")
            endif()
            set(source_dir "${${library}_${classifier}_dir}/${binary_dir}")
            # WPILib's shared libraries locate their dependencies beside themselves.
            set(runtime_dir
                "${CMAKE_BINARY_DIR}/_deps/wpilib-prebuilt-${version}/${platform}/${config}"
            )
            file(MAKE_DIRECTORY "${runtime_dir}")
            if(WIN32)
                set(runtime_file "${library}${suffix}.dll")
                set(import_file "${library}${suffix}.lib")
                configure_file(
                    "${source_dir}/${import_file}"
                    "${runtime_dir}/${import_file}"
                    COPYONLY
                )
                set_property(
                    TARGET ${library}::${library}
                    PROPERTY
                        "IMPORTED_IMPLIB_${config}"
                            "${runtime_dir}/${import_file}"
                )
            elseif(APPLE)
                set(runtime_file "lib${library}${suffix}.dylib")
            else()
                set(runtime_file "lib${library}${suffix}.so")
            endif()
            configure_file(
                "${source_dir}/${runtime_file}"
                "${runtime_dir}/${runtime_file}"
                COPYONLY
            )
            set_property(
                TARGET ${library}::${library}
                APPEND
                PROPERTY IMPORTED_CONFIGURATIONS "${config}"
            )
            set_property(
                TARGET ${library}::${library}
                PROPERTY
                    "IMPORTED_LOCATION_${config}"
                        "${runtime_dir}/${runtime_file}"
            )
        endforeach()
    endforeach()

    set_property(
        TARGET telemetry::telemetry
        PROPERTY INTERFACE_LINK_LIBRARIES wpiutil::wpiutil
    )
    set_property(
        TARGET tunables::tunables
        PROPERTY INTERFACE_LINK_LIBRARIES wpiutil::wpiutil
    )
    set_property(
        TARGET wpimath::wpimath
        PROPERTY
            INTERFACE_LINK_LIBRARIES
                "telemetry::telemetry;tunables::tunables;wpiutil::wpiutil"
    )
    if(TARGET wpinet::wpinet)
        set_property(
            TARGET wpinet::wpinet
            PROPERTY INTERFACE_LINK_LIBRARIES wpiutil::wpiutil
        )
    endif()
    set_property(TARGET wpimath::wpimath PROPERTY CHOREO_PREBUILT_WPILIB TRUE)
endfunction()
