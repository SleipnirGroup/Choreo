include_guard(GLOBAL)

function(choreo_copy_runtime_dlls target)
    if(NOT WIN32)
        return()
    endif()

    set(runtime_script
        "${CMAKE_CURRENT_BINARY_DIR}/${target}-runtime-dlls-$<CONFIG>.cmake"
    )
    string(
        CONCAT runtime_script_content
        "set(runtime_dlls \"$<TARGET_RUNTIME_DLLS:${target}>\")\n"
        "foreach(runtime_dll IN LISTS runtime_dlls)\n"
        "    get_filename_component(runtime_dll_name \"\${runtime_dll}\" NAME)\n"
        "    file(COPY_FILE \"\${runtime_dll}\" \"$<TARGET_FILE_DIR:${target}>/\${runtime_dll_name}\" ONLY_IF_DIFFERENT)\n"
        "endforeach()\n"
    )
    file(
        GENERATE OUTPUT "${runtime_script}"
        CONTENT "${runtime_script_content}"
    )
    add_custom_command(
        TARGET "${target}"
        POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -P "${runtime_script}"
        COMMENT "Staging runtime DLLs for ${target}"
        VERBATIM
    )
endfunction()
