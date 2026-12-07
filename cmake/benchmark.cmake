# tools/benchmark runs the benchmarks in benchmarks/ and compares and uploads their
# results. When the CMake build is configured with DD_BUILD_BENCHMARKS enabled, this
# file is included, and it defines:
#
# > cmake --build build-bench --target run-benchmarks
#     Builds the benchmarks and runs every suite (tools/benchmark/main.py run), writing a
#     results file to build-bench/benchmark-results/.
#
# > cmake --build build-bench --target benchmark-venv
#     Creates tools/benchmark/.venv with the dependencies of `main.py upload`. The other
#     subcommands only need a stock Python.

include("${DD_SDK_ROOT_DIR}/cmake/python.cmake")

set(BENCHMARK_VENV_DIR "${DD_SDK_ROOT_DIR}/tools/benchmark/.venv")
if(WIN32)
    set(BENCHMARK_VENV_PYTHON "${BENCHMARK_VENV_DIR}/Scripts/python.exe")
else()
    set(BENCHMARK_VENV_PYTHON "${BENCHMARK_VENV_DIR}/bin/python")
endif()

add_custom_command(
    OUTPUT ${BENCHMARK_VENV_PYTHON}
    COMMAND ${DD_SYSTEM_PYTHON} -m venv ${BENCHMARK_VENV_DIR}
    COMMENT "Creating Python virtual environment at ${BENCHMARK_VENV_DIR}"
)

# Install the dependencies into the .venv, recording success in a stamp file, so that pip
# only runs again if the .venv is recreated or pyproject.toml changes
set(BENCHMARK_VENV_STAMP "${BENCHMARK_VENV_DIR}/.deps-installed.stamp")
add_custom_command(
    OUTPUT ${BENCHMARK_VENV_STAMP}
    COMMAND ${BENCHMARK_VENV_PYTHON} -m pip install -e "${DD_SDK_ROOT_DIR}[benchmark]"
    COMMAND ${CMAKE_COMMAND} -E touch ${BENCHMARK_VENV_STAMP}
    DEPENDS ${BENCHMARK_VENV_PYTHON} ${DD_SDK_ROOT_DIR}/pyproject.toml
    COMMENT "Installing Python dependencies for tools/benchmark"
)
add_custom_target(benchmark-venv DEPENDS ${BENCHMARK_VENV_STAMP})

add_custom_target(run-benchmarks
    COMMAND ${DD_SYSTEM_PYTHON} ${DD_SDK_ROOT_DIR}/tools/benchmark/main.py run
            --build ${CMAKE_BINARY_DIR} --config $<CONFIG>
    COMMENT "Running: tools/benchmark/main.py run"
    USES_TERMINAL
    VERBATIM
)
add_dependencies(run-benchmarks micro scenarios size_probe_baseline)
foreach(_dd_size_probe IN LISTS DD_BENCHMARK_SIZE_PROBES)
    add_dependencies(run-benchmarks size_probe_${_dd_size_probe})
endforeach()
unset(_dd_size_probe)
