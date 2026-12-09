cmake_minimum_required(VERSION 3.21)

# CMake 3.24+ warns when a URL download doesn't specify DOWNLOAD_EXTRACT_TIMESTAMP. Opt
# in to the new behavior (extracted files are timestamped at extraction time, so that
# changing a URL triggers a rebuild of dependent targets) where the policy exists.
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

# When building dd-sdk-cpp from source, you should generally ensure that your top-level
# build defines these standard properties, either in your project's CMakeLists.txt or in
# the cmake configure command for your build.
#
# On all platforms:
#
# - CMAKE_BUILD_TYPE (e.g. 'RelWithDebInfo'): setting this for your project ensures that
#   the SDK will be compiled with the same level of optimization and debug symbol
#   visibility as the rest of your project.
#
# On Windows:
#
# - CMAKE_MSVC_RUNTIME_LIBRARY (e.g. 'MultiThreadedDLL'): controls the CRT version that
#   your application links against; the SDK should link against the same CRT for ABI
#   compatibility. If unset, CMake's default applies ('MultiThreadedDebugDLL' for Debug
#   builds; 'MultiThreadedDLL' otherwise). When Crashpad is enabled, an empty value is
#   rejected, and policy CMP0091 must be NEW when your top-level project enables MSVC.
#
# On macOS:
#
# - CMAKE_OSX_DEPLOYMENT_TARGET (e.g. '11.0'): determines the minimum supported macOS
#   version for your application; the SDK should match.
#
# - CMAKE_OSX_ARCHITECTURES (e.g. 'arm64;x86_64' for universal binaries): determines the
#   target architecture(s) for the build.

project(ddsdkcpp VERSION 0.11.0 LANGUAGES C CXX)

# Run builds with -DDD_DEVELOPMENT=ON to enable all required options for internal
# development of the SDK implementation
option(DD_DEVELOPMENT "Enable development mode (examples, tests, analysis, asserts)" OFF)
option(DD_DEVELOPMENT_ALLOW_AUTO_INSTALL "If enabled, required development tools (e.g. clang-format) may be automatically downloaded and installed to llvm-tools/" OFF)

# If building the SDK as the top-level project and not using a multi-config generator,
# ensure that CMAKE_BUILD_TYPE is set to a reasonable default. Note that when the SDK is
# included in another project as a dependency, that project owns CMAKE_BUILD_TYPE and
# must set it explicitly.
if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    # Use debug if running a local development build to actively work on the SDK;
    # otherwise produce an optimized release build with symbols.
    if(DD_DEVELOPMENT)
        set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Build type" FORCE)
    else()
        set(CMAKE_BUILD_TYPE "RelWithDebInfo" CACHE STRING "Build type" FORCE)
    endif()
endif()

# Top-level options for the build
option(DD_BUILD_SHARED "Build Datadog SDK as shared library" ${BUILD_SHARED_LIBS})
# Crash handlers to compile in, additively: noop (no-op handler only), inprocess (adds
# the in-process handler), or crashpad (adds the Crashpad handler too). Which compiled-in
# handler runs is chosen at runtime, from those the application enables.
set(DD_CRASH_MODE "inprocess" CACHE STRING "Crash handlers to compile in: noop, inprocess, or crashpad (additive)")
set_property(CACHE DD_CRASH_MODE PROPERTY STRINGS "noop" "inprocess" "crashpad")

# Features to build into the SDK's library. Each feature is implemented by the module of
# the same name (see cmake/modules.cmake); leaving a feature out of the build removes
# that module along with its public headers. The modules that features are built on are
# included as needed: types and core are always built, and crash_processing is built
# when RUM or the Crashpad handler needs it.
option(DD_FEATURE_LOGGING "Build the Logging feature" ON)
option(DD_FEATURE_RUM "Build the RUM feature" ON)
option(DD_FEATURE_CRASH_REPORTING "Build the Crash Reporting feature" ON)
option(DD_FEATURE_PROFILING "Build the Profiling feature" ON)

option(DD_BUILD_EXAMPLES "Build examples" ${DD_DEVELOPMENT})
option(DD_BUILD_TESTING "Build tests" ${DD_DEVELOPMENT})
option(DD_BUILD_TOOLS "Build optional utilities from C++ source within tools/" ${DD_DEVELOPMENT})
option(DD_BUILD_BENCHMARKS "Build the benchmarks in benchmarks/ (requires an optimized build of a static SDK with every feature and a crash handler, without sanitizers, asserts, coverage, or link-time optimization)" OFF)
option(DD_BUILD_INSTALL "Enable install targets" ${PROJECT_IS_TOP_LEVEL})
option(DD_BUILD_PACKAGE "Enable package targets and build required tools" ${PROJECT_IS_TOP_LEVEL})
option(DD_ENABLE_GIT_REVISION_INFO "Stamp the build with the git branch name, commit sha, and blob hash of src/ (incl. pending changes) computed at configure-time" OFF)
option(DD_ENABLE_EVENT_VALIDATION "Include targets for validating JSON event payloads against rum-events-format schemas (requires Python)" ${DD_DEVELOPMENT})
option(DD_ENABLE_INTEGRATION_TEST "Include targets for running integration tests (requires Python and DD_BUILD_EXAMPLES)" "${DD_DEVELOPMENT}")
option(DD_ENABLE_CLANG_FORMAT "Enable clang-format for format validation and automatic formatting" ${DD_DEVELOPMENT})
option(DD_ENABLE_CLANG_TIDY "Enable clang-tidy for static analysis" ${DD_DEVELOPMENT})
option(DD_ENABLE_COVERAGE "Enable code coverage reporting" ${DD_DEVELOPMENT})
if(DD_DEVELOPMENT AND NOT DEFINED DD_ENABLE_SANITIZERS)
    set(DD_ENABLE_SANITIZERS "ASan,UBSan")
endif()
set(DD_ENABLE_SANITIZERS "${DD_ENABLE_SANITIZERS}" CACHE STRING "Comma-separated list of sanitizers to enable, e.g. 'ASan,UBSan', 'MSan,UBSan', 'TSan'")
option(DD_ENABLE_ASSERTS "Enable assertions in Datadog SDK implementation" ${DD_DEVELOPMENT})
option(DD_ENABLE_MSVC_PARALLEL_BUILD "Enable parallel compilation within each MSVC target (/MP)" ON)
option(DD_ENABLE_TEST_ALLOCATION_TRACKING "Enable allocation tracking (via instrumented new/delete) in test binaries" ON)
option(DD_ENABLE_PROFILING "Build the dd-win-prof Windows profiler and link it into the SDK (Windows x64 only)" OFF)

# The examples (including the repl used by the integration tests) call every feature's
# API, the unit tests exercise interactions between modules, and the benchmarks include
# a scenario for each feature, so they can only be built along with every feature
foreach(_dd_feature LOGGING RUM CRASH_REPORTING PROFILING)
    if(DD_BUILD_EXAMPLES AND NOT DD_FEATURE_${_dd_feature})
        message(FATAL_ERROR "DD_BUILD_EXAMPLES requires every feature, but DD_FEATURE_${_dd_feature} is OFF: disable DD_BUILD_EXAMPLES (and DD_ENABLE_INTEGRATION_TEST)")
    endif()
    if(DD_BUILD_TESTING AND NOT DD_FEATURE_${_dd_feature})
        message(FATAL_ERROR "DD_BUILD_TESTING requires every feature, but DD_FEATURE_${_dd_feature} is OFF: disable DD_BUILD_TESTING")
    endif()
    if(DD_BUILD_BENCHMARKS AND NOT DD_FEATURE_${_dd_feature})
        message(FATAL_ERROR "DD_BUILD_BENCHMARKS requires every feature, but DD_FEATURE_${_dd_feature} is OFF: disable DD_BUILD_BENCHMARKS")
    endif()
endforeach()

# Benchmark results are only meaningful for the code that ships, so the benchmarks can't
# be built with instrumentation that changes how the SDK runs, or without optimization.
# With a multi-config generator, the build type is chosen at build time, so
# benchmarks/CMakeLists.txt makes an unoptimized build of them fail to compile instead.
if(DD_BUILD_BENCHMARKS)
    if(NOT DD_ENABLE_SANITIZERS STREQUAL "")
        message(FATAL_ERROR "DD_BUILD_BENCHMARKS can't be combined with sanitizers (DD_ENABLE_SANITIZERS='${DD_ENABLE_SANITIZERS}'): configure with -DDD_ENABLE_SANITIZERS=")
    endif()
    if(DD_ENABLE_ASSERTS)
        message(FATAL_ERROR "DD_BUILD_BENCHMARKS can't be combined with DD_ENABLE_ASSERTS")
    endif()
    if(DD_ENABLE_COVERAGE)
        message(FATAL_ERROR "DD_BUILD_BENCHMARKS can't be combined with DD_ENABLE_COVERAGE")
    endif()

    # With link-time optimization (LTO), the linker removes the SDK functions that a size
    # probe doesn't call, so the probe would no longer measure every function in the SDK
    # object files it links. LTO also changes the code that the other benchmarks run.
    foreach(_dd_ipo_variable IN ITEMS
        CMAKE_INTERPROCEDURAL_OPTIMIZATION
        CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE
        CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO
    )
        if(${_dd_ipo_variable})
            message(FATAL_ERROR "DD_BUILD_BENCHMARKS can't be combined with link-time optimization (${_dd_ipo_variable} is ON)")
        endif()
    endforeach()
    unset(_dd_ipo_variable)

    # With DD_CRASH_MODE=noop, crash reporting registers but installs no handler, so its
    # scenario would measure a feature that does nothing
    if(DD_CRASH_MODE STREQUAL "noop")
        message(FATAL_ERROR "DD_BUILD_BENCHMARKS can't be combined with DD_CRASH_MODE=noop")
    endif()

    # A shared library's size doesn't depend on which features a program uses, and
    # loading it adds costs that a static SDK doesn't have, so the benchmarks measure a
    # static SDK only
    if(DD_BUILD_SHARED)
        message(FATAL_ERROR "DD_BUILD_BENCHMARKS can't be combined with DD_BUILD_SHARED")
    endif()

    # tools/benchmark measures each size probe after stripping symbols and debug info from
    # a copy of it, with the strip tool that CMake finds. MSVC keeps debug info in separate
    # PDB files, so its executables are measured as they are, with no strip tool.
    if(NOT MSVC AND NOT CMAKE_STRIP)
        message(FATAL_ERROR "DD_BUILD_BENCHMARKS requires a strip tool, but CMake didn't find one: configure with -DCMAKE_STRIP=<path to strip>")
    endif()

    if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo)$")
        message(FATAL_ERROR "DD_BUILD_BENCHMARKS requires CMAKE_BUILD_TYPE to be Release or RelWithDebInfo (got '${CMAKE_BUILD_TYPE}')")
    endif()
endif()

# DD_PROFILER_IMPL (internal) is the profiler implementation in use: "dd-win-prof" or
# "none". Profiling only exists on Windows x64, so on other platforms the
# DD_ENABLE_PROFILING option is ignored rather than failing the build. It is likewise
# ignored when the Profiling feature is left out of the build. It is an internal
# cache variable so that it is also visible to a parent project that includes the SDK
# via FetchContent or add_subdirectory (e.g. when calling datadog_enable()).
set(DD_PROFILER_IMPL none CACHE INTERNAL "Profiler implementation in use")
if(DD_ENABLE_PROFILING)
    if(NOT DD_FEATURE_PROFILING)
        message(STATUS "DD_ENABLE_PROFILING has no effect when DD_FEATURE_PROFILING is OFF; ignoring it")
    elseif(NOT WIN32)
        message(STATUS "DD_ENABLE_PROFILING is only supported on Windows; ignoring it")
    elseif(NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
        message(FATAL_ERROR "DD_ENABLE_PROFILING requires a Windows x64 build (target architecture: '${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}')")
    else()
        set(DD_PROFILER_IMPL dd-win-prof CACHE INTERNAL "Profiler implementation in use")
    endif()
endif()

# C API targets C99; C++ API targets C++17
if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_C_STANDARD 99)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

    # Crashpad requires C++20, so building the SDK with crashpad support requires
    # targeting C++20
    if(DD_FEATURE_CRASH_REPORTING AND DD_CRASH_MODE STREQUAL "crashpad")
        set(CMAKE_CXX_STANDARD 20)
    endif()
endif()

# For static-library builds with MSVC, pass /Z7 to embed debug info into object files
# rather than producing a separate .pdb. Consumers of the .lib will always have debug
# info available at link-time, rather than needing to have a .pdb alongside the .lib,
# without which they'd get LNK4099 warnings and no symbols for SDK code.
#
# How the debug info format is selected depends on policy CMP0141, as set when the
# top-level project first enables C/C++ (our own cmake_minimum_required doesn't affect
# it when we're included as a subproject). If OLD or unavailable (CMake < 3.25), /Zi is
# baked into the per-config flag variables, so we rewrite it. If NEW, those variables
# contain no /Zi, and the format is instead selected via
# CMAKE_MSVC_DEBUG_INFORMATION_FORMAT. Each mechanism is ignored under the other policy
# setting, so we apply both. Either way, the change applies to all targets subsequently
# defined in this directory tree, including in-tree dependencies like libcurl (but not
# Crashpad, which is built separately).
if(MSVC AND NOT DD_BUILD_SHARED)
    foreach(lang C CXX)
        foreach(config DEBUG RELWITHDEBINFO)
            string(REPLACE "/Zi" "/Z7"
                CMAKE_${lang}_FLAGS_${config} "${CMAKE_${lang}_FLAGS_${config}}")
        endforeach()
    endforeach()

    # Start from the parent project's chosen format (or CMake's default if none is set,
    # as documented for CMP0141), and switch ProgramDatabase (/Zi) to Embedded (/Z7).
    # This preserves the parent's choices for each config, including an explicitly empty
    # value (i.e. no debug info), and works whether the value is a plain format name or
    # a generator expression.
    if(NOT DEFINED CMAKE_MSVC_DEBUG_INFORMATION_FORMAT)
        set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT
            "$<$<CONFIG:Debug,RelWithDebInfo>:ProgramDatabase>")
    endif()
    string(REPLACE "ProgramDatabase" "Embedded"
        CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "${CMAKE_MSVC_DEBUG_INFORMATION_FORMAT}")
endif()

# Set the root directory for the project: this is build/ when building the library;
# build/_deps/datadog-build (or something similar) when included in another project via
# FetchContent
set(DD_SDK_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

# Install opt-in convenience helpers, allowing typical applications to just call
# datadog_enable(primary_executable_target) in their CMake builds
include("${DD_SDK_ROOT_DIR}/cmake/DatadogConvenience.cmake")
if(DD_BUILD_INSTALL)
    include(GNUInstallDirs)
    install(FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/DatadogConvenience.cmake"
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Datadog
    )
endif()

# Modules for project build configuration
include(${DD_SDK_ROOT_DIR}/cmake/llvm-tools.cmake)
include(${DD_SDK_ROOT_DIR}/cmake/clang-format.cmake)
include(${DD_SDK_ROOT_DIR}/cmake/clang-tidy.cmake)
include(${DD_SDK_ROOT_DIR}/cmake/compile.cmake)
include(${DD_SDK_ROOT_DIR}/cmake/coverage.cmake)
include(${DD_SDK_ROOT_DIR}/cmake/sanitizers.cmake)
include(${DD_SDK_ROOT_DIR}/cmake/external.cmake)
include(${DD_SDK_ROOT_DIR}/cmake/modules.cmake)

# If we want to stamp the build git revision info, compute those details and save them
# to variables at configure time
if(DD_ENABLE_GIT_REVISION_INFO)
    include(${DD_SDK_ROOT_DIR}/cmake/git-revision-info.cmake)
endif()

# If JSON event validation is enabled, require Python and add targets
if(DD_ENABLE_EVENT_VALIDATION)
    include(${DD_SDK_ROOT_DIR}/cmake/event-validation.cmake)
endif()

# If integration tests are enabled, require Python and add targets
if(DD_ENABLE_INTEGRATION_TEST)
    include(${DD_SDK_ROOT_DIR}/cmake/integration-test.cmake)
endif()

# Include the library itself
add_subdirectory(src)
add_library(Datadog::sdk ALIAS ddsdkcpp)

# If configured to build examples, include examples/ in the build
if(DD_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

# If configured to build tests, include tests/ and set up ctest
if(DD_BUILD_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()

# If configured to build benchmarks, include benchmarks/ in the build
if(DD_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()

# 'check-all' is a convenience target that runs every local check that a change to SDK
# source should pass: formatting, a full test build (which triggers clang-tidy via the
# CXX_CLANG_TIDY target property), the unit tests, and, if DD_ENABLE_INTEGRATION_TEST is
# enabled, the integration tests.
#
# The commands run in order, so the integration tests only run once the unit tests have
# passed. The checks that precede them are dependencies, which may build in parallel.
#
# Gated on PROJECT_IS_TOP_LEVEL so the generic 'check-all' name does not leak into
# parent projects that consume this SDK via FetchContent or add_subdirectory.
if(PROJECT_IS_TOP_LEVEL AND TARGET check-format AND DD_BUILD_TESTING)
    set(CHECK_ALL_COMMANDS
        COMMAND ${CMAKE_CTEST_COMMAND} --test-dir ${CMAKE_BINARY_DIR} --output-on-failure
    )
    # Building the `tests` target forces a full compile of the SDK and test suite,
    # which is where clang-tidy runs via CXX_CLANG_TIDY / C_CLANG_TIDY.
    set(CHECK_ALL_DEPENDENCIES check-format tests)
    if(DD_ENABLE_INTEGRATION_TEST)
        list(APPEND CHECK_ALL_COMMANDS COMMAND ${INTEGRATION_TEST_COMMAND})
        list(APPEND CHECK_ALL_DEPENDENCIES repl integration-test-venv)
        set(CHECK_ALL_COMMENT "Running local checks: clang-format, build (with clang-tidy), unit tests, and integration tests")
    else()
        message(STATUS "check-all will not run integration tests, since DD_ENABLE_INTEGRATION_TEST is disabled")
        set(CHECK_ALL_COMMENT "Running local checks: clang-format, build (with clang-tidy), and unit tests")
    endif()
    add_custom_target(check-all
        ${CHECK_ALL_COMMANDS}
        COMMENT "${CHECK_ALL_COMMENT}"
        VERBATIM
    )
    add_dependencies(check-all ${CHECK_ALL_DEPENDENCIES})
endif()

# If configured to build developer tools, include the CMake targets defined in tools/
# for utilities written in C++
if(DD_BUILD_TOOLS)
    add_subdirectory(tools/print-system-info)
endif()

# Only install when DD_BUILD_INSTALL is enabled
if(DD_BUILD_INSTALL)
    # Public headers are installed per module (see cmake/modules.cmake), along with the
    # generated umbrella headers (see src/CMakeLists.txt), so that an install contains
    # only the headers of modules in the build

    # Install the SDK's own license and notice at the root of the install tree, and the
    # license text for each third-party component that's built into the SDK to
    # licenses/. Components that are only built in for some configurations (Crashpad and
    # its dependencies, vendored libcurl) install their license texts alongside their
    # binaries, so that licenses/ lists exactly the third-party code in each build.
    install(FILES LICENSE.md NOTICE DESTINATION .)
    install(FILES licenses/date.txt DESTINATION licenses)
    if(WIN32)
        # Windows builds embed a timezone mapping table generated from Unicode CLDR data
        # (see src/core/datadog/impl/core/platform/windows_timezone_mapping.hpp)
        install(FILES licenses/unicode-cldr.txt DESTINATION licenses)
    endif()

    # Install export targets and generate CMake config files
    install(EXPORT DatadogTargets
        FILE DatadogTargets.cmake
        NAMESPACE Datadog::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Datadog
    )

    include(CMakePackageConfigHelpers)
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/DatadogConfigVersion.cmake"
        VERSION "${PROJECT_VERSION}"
        COMPATIBILITY AnyNewerVersion
    )

    configure_package_config_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/DatadogConfig.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/DatadogConfig.cmake"
        INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Datadog
    )

    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/DatadogConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/DatadogConfigVersion.cmake"
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Datadog
    )
endif()

# If including package commands, build the required utilities and define package targets
if (DD_BUILD_INSTALL AND DD_BUILD_PACKAGE)
    include(${DD_SDK_ROOT_DIR}/cmake/package.cmake)
endif()
