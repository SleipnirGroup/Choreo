function(run_checked)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE result)
    if(NOT "${result}" STREQUAL "0")
        message(FATAL_ERROR "Command failed (${result}): ${ARGN}")
    endif()
endfunction()

set(prefix "${TEST_BINARY_DIR}/prefix")
set(consumer_build "${TEST_BINARY_DIR}/consumer")
run_checked("${CMAKE_COMMAND}" --install "${BUILD_DIR}" --config "${CONFIG}" --prefix "${prefix}")

set(generator_args -G "${GENERATOR}")
if(GENERATOR_PLATFORM)
    list(APPEND generator_args -A "${GENERATOR_PLATFORM}")
endif()
if(GENERATOR_TOOLSET)
    list(APPEND generator_args -T "${GENERATOR_TOOLSET}")
endif()
run_checked(
    "${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${consumer_build}"
    ${generator_args}
    "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}"
    "-DCMAKE_BUILD_TYPE=${CONFIG}"
    "-DCMAKE_PREFIX_PATH=${prefix}"
    "-DFETCHCONTENT_BASE_DIR=${FETCHCONTENT_BASE_DIR}"
    "-DTEST_SERVICE=${TEST_SERVICE}"
)
run_checked("${CMAKE_COMMAND}" --build "${consumer_build}" --config "${CONFIG}")
run_checked("${CTEST_COMMAND}" --test-dir "${consumer_build}" -C "${CONFIG}" --output-on-failure)
