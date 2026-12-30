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
    micro/core/storage_benchmark.cpp
    micro/types/attribute_benchmark.cpp
    micro/types/json_benchmark.cpp
    micro/rum/command_benchmark.cpp
    micro/support/alloc_counter.cpp
    micro/support/attributes.cpp
    micro/support/rum_events.cpp
    micro/support/sdk_setup.cpp
)

# Only the in-process crash handler writes a crash context file, and the SDK only
# compiles the code that writes it in that mode
if(DD_CRASH_MODE STREQUAL "inprocess")
    target_sources(micro PRIVATE micro/crash_reporting/crash_context_benchmark.cpp)
endif()

# The timeseries benchmarks only build against an SDK that has the feature. The others
# build either way, so that the two SDKs can be compared.
set(_dd_benchmark_has_timeseries OFF)
if(EXISTS ${DD_SDK_ROOT_DIR}/src/rum/datadog/impl/rum/timeseries/pipeline_factory.hpp)
    set(_dd_benchmark_has_timeseries ON)
    target_sources(micro PRIVATE micro/rum/timeseries_benchmark.cpp)
    target_compile_definitions(micro PRIVATE WITH_BENCHMARK_TIMESERIES=1)
endif()

# The unit tests' support code provides a CoreContext
target_include_directories(micro PRIVATE . ${DD_SDK_ROOT_DIR}/tests)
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

# The features of a typical application, which the `typical` scenario and the
# size_probe_typical executable use. Each is the name of a DD_FEATURE_* option.
set(_dd_benchmark_typical_features LOGGING RUM CRASH_REPORTING)

# Profiling only does real work with the dd-win-prof profiler; elsewhere it's a stub,
# whose cost isn't worth measuring
set(_dd_benchmark_has_profiler OFF)
if(DD_PROFILER_IMPL STREQUAL "dd-win-prof")
    set(_dd_benchmark_has_profiler ON)
endif()

# The scenarios binary runs a workload with and without the SDK, in a fresh process each
# time, and reports the process's resource usage (see scenarios/main.cpp). Unlike micro,
# it uses the SDK the way an application would: datadog_enable() links Datadog::sdk and
# deploys the files the SDK needs at runtime.
#
# A baseline run must not execute SDK code, so every SDK call goes through Sdk
# (scenarios/sdk.cpp), which skips it. To enforce that, the rest of the program is
# compiled as an object library that doesn't link the SDK, so the SDK's headers aren't
# on its include path.
add_library(scenarios_app OBJECT
    scenarios/main.cpp
    scenarios/run.cpp
    scenarios/scenarios.cpp
)

# Each platform reads process statistics with its own APIs
if(WIN32)
    target_sources(scenarios_app PRIVATE scenarios/process_stats_windows.cpp)
elseif(APPLE)
    target_sources(scenarios_app PRIVATE scenarios/process_stats_macos.cpp)
else()
    target_sources(scenarios_app PRIVATE scenarios/process_stats_linux.cpp)
endif()
target_include_directories(scenarios_app PRIVATE .)

# The SDK only sets the C++ standard when it's the top-level project, and this library
# links no SDK target that would carry the requirement, so declare it here
target_compile_features(scenarios_app PRIVATE cxx_std_17)
target_enable_strict_warnings(scenarios_app)
target_enable_parallel_compilation(scenarios_app)

# As for micro, an unoptimized build fails to compile under a multi-config generator
target_compile_definitions(scenarios_app PRIVATE
    $<$<NOT:$<CONFIG:Release,RelWithDebInfo>>:WITH_DATADOG_BENCHMARKS_UNOPTIMIZED=1>
)
foreach(_dd_feature IN LISTS _dd_benchmark_typical_features)
    target_compile_definitions(scenarios_app PRIVATE WITH_BENCHMARK_TYPICAL_${_dd_feature}=1)
endforeach()
if(_dd_benchmark_has_profiler)
    target_compile_definitions(scenarios_app PRIVATE WITH_BENCHMARK_PROFILER=1)
endif()

add_executable(scenarios
    scenarios/sdk.cpp
    $<TARGET_OBJECTS:scenarios_app>
)
target_include_directories(scenarios PRIVATE .)
if(_dd_benchmark_has_timeseries)
    target_compile_definitions(scenarios PRIVATE WITH_BENCHMARK_TIMESERIES=1)
    add_executable(timeseries_probe timeseries_probe.cpp)
    datadog_enable(timeseries_probe)
endif()
target_enable_strict_warnings(scenarios)
target_enable_parallel_compilation(scenarios)
datadog_enable(scenarios)
if(WIN32)
    # CommandLineToArgvW and GetProcessMemoryInfo
    target_link_libraries(scenarios PRIVATE shell32 psapi)
endif()

# Builds of the same minimal program (see size_probe/main.cpp), whose stripped sizes,
# compared with size_probe_baseline's, give the size that the SDK adds to an executable:
# with Core alone, with each feature, and with the typical features
set(_dd_benchmark_size_probes core LOGGING RUM CRASH_REPORTING)
if(_dd_benchmark_has_profiler)
    list(APPEND _dd_benchmark_size_probes PROFILING)
endif()
list(APPEND _dd_benchmark_size_probes typical)

# As for micro, an unoptimized build fails to compile under a multi-config generator
set(_dd_size_probe_unoptimized
    $<$<NOT:$<CONFIG:Release,RelWithDebInfo>>:WITH_DATADOG_BENCHMARKS_UNOPTIMIZED=1>
)

add_executable(size_probe_baseline size_probe/main.cpp)
target_enable_strict_warnings(size_probe_baseline)
target_compile_definitions(size_probe_baseline PRIVATE ${_dd_size_probe_unoptimized})

# DD_BENCHMARK_SIZE_PROBES lists the name of each size probe other than the baseline,
# with its target named size_probe_<name>
set(DD_BENCHMARK_SIZE_PROBES)
foreach(_dd_size_probe IN LISTS _dd_benchmark_size_probes)
    if(_dd_size_probe STREQUAL "core")
        set(_dd_size_probe_features)
    elseif(_dd_size_probe STREQUAL "typical")
        set(_dd_size_probe_features ${_dd_benchmark_typical_features})
    else()
        set(_dd_size_probe_features ${_dd_size_probe})
    endif()

    string(TOLOWER "${_dd_size_probe}" _dd_size_probe_name)
    set(_dd_size_probe_target size_probe_${_dd_size_probe_name})
    add_executable(${_dd_size_probe_target} size_probe/main.cpp)
    target_enable_strict_warnings(${_dd_size_probe_target})
    target_link_libraries(${_dd_size_probe_target} PRIVATE Datadog::sdk)
    target_compile_definitions(${_dd_size_probe_target} PRIVATE
        WITH_SIZE_PROBE_CORE=1
        ${_dd_size_probe_unoptimized}
    )
    foreach(_dd_feature IN LISTS _dd_size_probe_features)
        target_compile_definitions(${_dd_size_probe_target} PRIVATE WITH_SIZE_PROBE_${_dd_feature}=1)
    endforeach()
    list(APPEND DD_BENCHMARK_SIZE_PROBES ${_dd_size_probe_name})
endforeach()
unset(_dd_size_probe)
unset(_dd_size_probe_name)
unset(_dd_size_probe_target)
unset(_dd_size_probe_features)
unset(_dd_size_probe_unoptimized)
unset(_dd_benchmark_size_probes)

# By default, MSVC's linker removes unreferenced functions (/OPT:REF) and folds identical
# ones (/OPT:ICF) in a Release build, where /O2 puts each function in its own section
# (/Gy). It also links a RelWithDebInfo build incrementally, which pads the executable
# by an amount that depends on earlier builds. Turn all three off for the size probes,
# so that, as with the GNU and Apple linkers' defaults, each probe keeps every function
# in the SDK object files it links, and its size doesn't depend on build history.
if(MSVC)
    foreach(_dd_size_probe IN LISTS DD_BENCHMARK_SIZE_PROBES ITEMS baseline)
        target_link_options(size_probe_${_dd_size_probe} PRIVATE
            /INCREMENTAL:NO /OPT:NOREF /OPT:NOICF
        )
    endforeach()
    unset(_dd_size_probe)
endif()

# Describe this build for tools/benchmark: where each benchmark binary is, and the
# details that results are tagged with. With a multi-config generator, each
# configuration gets its own manifest.
set(_dd_size_probes_json "\"baseline\": \"$<TARGET_FILE:size_probe_baseline>\"")
foreach(_dd_size_probe IN LISTS DD_BENCHMARK_SIZE_PROBES)
    string(APPEND _dd_size_probes_json
        ", \"${_dd_size_probe}\": \"$<TARGET_FILE:size_probe_${_dd_size_probe}>\"")
endforeach()

# Record no strip tool, rather than CMake's "-NOTFOUND" value, when there's none to use
# (only under MSVC, which the top-level CMakeLists.txt allows to have none)
set(_dd_benchmark_strip "")
if(CMAKE_STRIP)
    set(_dd_benchmark_strip "${CMAKE_STRIP}")
endif()
file(GENERATE
    OUTPUT "${CMAKE_BINARY_DIR}/benchmarks/manifest-$<CONFIG>.json"
    CONTENT "{
  \"format\": 1,
  \"sdk_version\": \"${ddsdkcpp_VERSION}\",
  \"build_config\": \"$<CONFIG>\",
  \"source_dir\": \"${DD_SDK_ROOT_DIR}\",
  \"system\": \"${CMAKE_SYSTEM_NAME}\",
  \"processor\": \"${CMAKE_SYSTEM_PROCESSOR}\",
  \"compiler\": \"${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}\",
  \"strip\": \"${_dd_benchmark_strip}\",
  \"micro\": \"$<TARGET_FILE:micro>\",
  \"scenarios\": \"$<TARGET_FILE:scenarios>\",
  \"size_probes\": {${_dd_size_probes_json}}
}
"
)
unset(_dd_size_probe)
unset(_dd_size_probes_json)
unset(_dd_benchmark_strip)

include(${DD_SDK_ROOT_DIR}/cmake/benchmark.cmake)
