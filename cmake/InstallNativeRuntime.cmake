include_guard(GLOBAL)

function(choreo_install_native_runtime target)
    if(APPLE)
        set_target_properties(
            ${target}
            PROPERTIES INSTALL_RPATH "@loader_path;@loader_path/../Frameworks"
        )
    elseif(UNIX)
        set_target_properties(${target} PROPERTIES INSTALL_RPATH "$ORIGIN")
    endif()

    install(
        TARGETS ${target}
        RUNTIME DESTINATION . COMPONENT ChoreoNativeRuntime
    )
    foreach(
        library
        wpiutil
        telemetry
        tunables
        wpimath
        wpinet
    )
        if(TARGET ${library}::${library})
            install(
                FILES "$<TARGET_FILE:${library}::${library}>"
                DESTINATION .
                COMPONENT ChoreoNativeRuntime
            )
        endif()
    endforeach()
endfunction()
