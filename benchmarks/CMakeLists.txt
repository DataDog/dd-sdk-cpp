include(${DD_SDK_ROOT_DIR}/cmake/deps/google-benchmark.cmake)

# Microbenchmarks of SDK operations. Like the unit tests, this binary links each
# module's object library directly, which compiles the SDK's code into it even when
# Datadog::sdk is a shared library. Allocations made inside a Windows DLL wouldn't go
# through the binary's replacement operator new (see
# micro/support/alloc_counter.hpp), and benchmarks of internal operations can call
# functions that a shared library doesn't export.
add_executable(micro
    micro/main.cpp
    micro/core/start_stop_benchmark.cpp
    micro/support/alloc_counter.cpp
    micro/support/sdk_setup.cpp
)

target_include_directories(micro PRIVATE .)
target_include_external_deps(micro)
target_enable_strict_warnings(micro)
target_enable_parallel_compilation(micro)

# With a multi-config generator, the top-level CMakeLists.txt can't check the build type
# at configure time, so an unoptimized build of the benchmarks fails to compile instead
target_compile_definitions(micro PRIVATE
    $<$<NOT:$<CONFIG:Release,RelWithDebInfo>>:WITH_DATADOG_BENCHMARKS_UNOPTIMIZED=1>
)

dd_get_module_targets(_dd_module_targets)
target_link_libraries(micro
    PRIVATE
    ${_dd_module_targets}
    benchmark::benchmark
)
unset(_dd_module_targets)

# If the SDK was built with profiling support, ensure that dd-win-prof.dll is present
# alongside the benchmark binary post-build
if(DD_PROFILER_IMPL STREQUAL "dd-win-prof")
    target_link_libraries(micro PRIVATE dd-win-prof)

    add_custom_command(TARGET micro POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:dd-win-prof>"
                "$<TARGET_FILE_DIR:micro>"
        VERBATIM
        COMMENT "Copying dd-win-prof.dll to $<TARGET_FILE_DIR:micro>"
    )
endif()
