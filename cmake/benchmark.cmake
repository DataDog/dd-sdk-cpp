# tools/benchmark runs the benchmarks in benchmarks/. When the CMake build is configured
# with DD_BUILD_BENCHMARKS enabled, this file is included, and it defines:
#
# > cmake --build build-bench --target run-benchmarks
#     Builds the benchmarks and runs every suite (tools/benchmark/main.py run), writing a
#     results file to build-bench/benchmark-results/.

include("${DD_SDK_ROOT_DIR}/cmake/python.cmake")

add_custom_target(run-benchmarks
    COMMAND ${DD_SYSTEM_PYTHON} ${DD_SDK_ROOT_DIR}/tools/benchmark/main.py run
            --build ${CMAKE_BINARY_DIR} --config $<CONFIG>
    COMMENT "Running: tools/benchmark/main.py run"
    USES_TERMINAL
    VERBATIM
)
add_dependencies(run-benchmarks micro scenarios)
