# Crashpad is part of the Chromium project, and it uses a Google-specific toolchain
# (depot_tools, gclient, gn, ninja) rather than supporting CMake. We have a script in
# tools/bootstrap-crashpad/ that streamlines the process of cloning and building
# crashpad with its natively-supported tools, and we use the ExternalProject module to
# integrate that build process into our CMake build.
include(ExternalProject)

# We'll write Crashpad build files and artifacts to a dedicated directory within the
# current CMake build directory
set(CRASHPAD_BUILD_DIR ${CMAKE_BINARY_DIR}/_deps/crashpad-build)

# The crash_reporting module will need to link against the crashpad_client static lib
# once it's built. To ensure binary compatibility, we need to resolve the relevant
# details of our CMake build configuration, so that we can produce a GN build with the
# compatible set of options.
get_target_property(DD_COMPILE_OPTIONS ddsdkcpp_crash_reporting COMPILE_OPTIONS)
get_target_property(DD_LINK_OPTIONS ddsdkcpp_crash_reporting LINK_OPTIONS)

# Convert lists to pipe-separated strings to avoid shell parsing issues (CMake lists use
# semicolons, which would be expanded to separate arguments). We use pipe '|' as a
# delimiter since it won't appear in compiler flags.
if(DD_COMPILE_OPTIONS)
    string(REPLACE ";" "|" DD_COMPILE_OPTIONS_ENCODED "${DD_COMPILE_OPTIONS}")
else()
    set(DD_COMPILE_OPTIONS_ENCODED "")
endif()
if(DD_LINK_OPTIONS)
    string(REPLACE ";" "|" DD_LINK_OPTIONS_ENCODED "${DD_LINK_OPTIONS}")
else()
    set(DD_LINK_OPTIONS_ENCODED "")
endif()

# For macOS universal builds, the bootstrap script builds Crashpad once per architecture
# and merges the results with lipo. Encode the list the same way.
string(REPLACE ";" "|" CRASHPAD_OSX_ARCHITECTURES_ENCODED "${CMAKE_OSX_ARCHITECTURES}")

# Our bootstrap script requires Python3: any interpreter version will do, since we don't
# require any pip packages, and since the crashpad build itself will use the python
# interpreter bundled with depot_tools
find_package(Python3 REQUIRED COMPONENTS Interpreter)

# Under normal circumstances, just build Crashpad without running its test suite, but
# allow tests to be run (in CI etc.) by supplying DD_RUN_CRASHPAD_TESTS=ON
option(DD_RUN_CRASHPAD_TESTS "Run Crashpad tests during build" OFF)
if(DD_RUN_CRASHPAD_TESTS)
    set(CRASHPAD_NO_TEST_ARG "")
else()
    set(CRASHPAD_NO_TEST_ARG "--no-test")
endif()

# When set, build Crashpad from this local clone (set up via `dev init`) instead of
# fetching and building the pinned revision via depot_tools. Intended for SDK developers
# who are iterating on Crashpad changes; see tools/bootstrap-crashpad/main.py for details.
set(DD_CRASHPAD_LOCAL_CLONE "" CACHE PATH
    "Path to a local crashpad clone to build from instead of fetching via depot_tools")
if(DD_CRASHPAD_LOCAL_CLONE)
    get_filename_component(DD_CRASHPAD_LOCAL_CLONE "${DD_CRASHPAD_LOCAL_CLONE}" ABSOLUTE)
endif()
if(DD_CRASHPAD_LOCAL_CLONE)
    # Local-clone mode: the clone is managed by the developer via `dev init`; nothing to
    # fetch. Build using `dev build`, which sources from the local clone directly.
    set(CRASHPAD_SOURCE_DIR_ARG SOURCE_DIR ${DD_CRASHPAD_LOCAL_CLONE})
    set(CRASHPAD_DOWNLOAD_COMMAND_ARG "")
    set(CRASHPAD_BUILD_SUBCOMMAND dev build ${DD_CRASHPAD_LOCAL_CLONE})
else()
    # Normal mode: fetch (or sync) the pinned crashpad revision via depot_tools, then
    # build. Each build ensures the source tree matches the pinned revision and the
    # current datadog.patch, restoring and re-patching it if the SDK has been updated.
    set(CRASHPAD_SOURCE_DIR_ARG "")
    set(CRASHPAD_DOWNLOAD_COMMAND_ARG DOWNLOAD_COMMAND
        ${Python3_EXECUTABLE} ${DD_SDK_ROOT_DIR}/tools/bootstrap-crashpad/main.py install)
    set(CRASHPAD_BUILD_SUBCOMMAND build --no-install)
endif()

# On Windows, Crashpad must be built against the same CRT as the SDK. Pass through the
# value that CMake uses for SDK targets: CMAKE_MSVC_RUNTIME_LIBRARY if set, otherwise
# CMake's documented default. This value may contain generator expressions, which are
# evaluated per-configuration when the build command runs, so the bootstrap script
# always receives a plain value such as 'MultiThreadedDLL'. Configurations in which the
# SDK's CRT can't be determined reliably are rejected.
if(MSVC)
    # If a parent project enabled MSVC with policy CMP0091 set to OLD, CMake ignores
    # CMAKE_MSVC_RUNTIME_LIBRARY. CMake records the effective policy by leaving this
    # (internal) variable empty; cmake_policy(GET) would only report our own setting.
    if(NOT CMAKE_MSVC_RUNTIME_LIBRARY_DEFAULT)
        message(FATAL_ERROR
            "Crashpad support requires policy CMP0091 to be NEW in your top-level "
            "project: use cmake_minimum_required(VERSION 3.15) or later.")
    endif()

    # An empty CMAKE_MSVC_RUNTIME_LIBRARY is distinct from an unset one: CMake passes no
    # CRT flag at all, leaving the choice to the compiler or native build system. We
    # can't reliably build Crashpad to match that, so we reject it.
    if(NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
        set(CRASHPAD_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    elseif(CMAKE_MSVC_RUNTIME_LIBRARY STREQUAL "")
        message(FATAL_ERROR
            "CMAKE_MSVC_RUNTIME_LIBRARY is set to an empty value, which is unsupported "
            "when Crashpad is enabled: the SDK and Crashpad must be built against the "
            "same CRT. Set it to an explicit value (e.g. 'MultiThreadedDLL'), or unset "
            "it to use CMake's default.")
    else()
        set(CRASHPAD_MSVC_RUNTIME_LIBRARY "${CMAKE_MSVC_RUNTIME_LIBRARY}")
    endif()
else()
    set(CRASHPAD_MSVC_RUNTIME_LIBRARY "")
endif()

# On Linux, a toolchain that sets CMAKE_SYSROOT (such as ci/linux/unreal-toolchain.cmake)
# builds against a sysroot rather than the host system. Crashpad's GN build uses its
# own compiler settings, so we pass the toolchain's compiler, sysroot, and flags through
# to the bootstrap script, which builds Crashpad with them. Such a sysroot may not
# contain zlib, so Crashpad builds its embedded copy of zlib instead of linking the
# system's. This is cached so that tools/check-package can tell which zlib the package
# was built with. Crashpad's HTTP transport also includes curl's headers, which the
# sysroot may not contain either: we use the include directories of the curl that the
# SDK's build resolved (see src/core/CMakeLists.txt), or if the SDK doesn't use curl,
# find its headers (e.g. via CMAKE_PREFIX_PATH). The directories are passed as a
# pipe-separated list, and any generator expressions in them are evaluated when the
# build command runs.
set(CRASHPAD_CURL_INCLUDE_DIRS_ENCODED "")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSROOT)
    set(CRASHPAD_ZLIB_SOURCE "embedded" CACHE INTERNAL "")
    get_property(CRASHPAD_CURL_INCLUDE_DIRS GLOBAL PROPERTY DD_CURL_INCLUDE_DIRS)
    if(NOT CRASHPAD_CURL_INCLUDE_DIRS)
        find_path(CRASHPAD_CURL_INCLUDE_DIR curl/curl.h REQUIRED)
        set(CRASHPAD_CURL_INCLUDE_DIRS ${CRASHPAD_CURL_INCLUDE_DIR})
    endif()
    string(REPLACE ";" "|" CRASHPAD_CURL_INCLUDE_DIRS_ENCODED
        "${CRASHPAD_CURL_INCLUDE_DIRS}")
else()
    set(CRASHPAD_ZLIB_SOURCE "" CACHE INTERNAL "")
endif()

# The Crashpad handler process compiles dd-sdk-cpp's types and crash_processing modules
# into itself (see handler/BUILD.gn in datadog.patch). To keep that build in sync with
# ours, list the sources and include dirs of those modules in a GN scope file, which the
# handler's BUILD.gn reads via read_file(..., "scope").
set(CRASHPAD_SDK_SOURCES "")
set(CRASHPAD_SDK_INCLUDE_DIRS
    ${DD_SDK_ROOT_DIR}/include-cpp
    ${DD_SDK_ROOT_DIR}/include-c
    ${EXTERNAL_INCLUDE}
)
foreach(module_target ddsdkcpp_types ddsdkcpp_crash_processing)
    get_target_property(module_dir ${module_target} SOURCE_DIR)
    get_target_property(module_sources ${module_target} SOURCES)
    foreach(source IN LISTS module_sources)
        if(NOT IS_ABSOLUTE "${source}")
            set(source "${module_dir}/${source}")
        endif()
        list(APPEND CRASHPAD_SDK_SOURCES "${source}")
    endforeach()
    list(APPEND CRASHPAD_SDK_INCLUDE_DIRS ${module_dir})
endforeach()

# Formats a CMake list of paths as the body of a GN list of strings, escaping the
# characters that are special in GN strings
function(_crashpad_gn_string_list out_var)
    set(body "")
    foreach(item IN LISTS ARGN)
        string(REPLACE "\\" "\\\\" item "${item}")
        string(REPLACE "\"" "\\\"" item "${item}")
        string(REPLACE "$" "\\$" item "${item}")
        string(APPEND body "  \"${item}\",\n")
    endforeach()
    set(${out_var} "${body}" PARENT_SCOPE)
endfunction()
_crashpad_gn_string_list(CRASHPAD_SDK_SOURCES_GN ${CRASHPAD_SDK_SOURCES})
_crashpad_gn_string_list(CRASHPAD_SDK_INCLUDE_DIRS_GN ${CRASHPAD_SDK_INCLUDE_DIRS})
set(CRASHPAD_SDK_SOURCES_FILE ${CMAKE_BINARY_DIR}/_deps/crashpad-dd-sdk-cpp-sources.gn)
file(GENERATE OUTPUT ${CRASHPAD_SDK_SOURCES_FILE} CONTENT
"# Generated by dd-sdk-cpp's CMake build (cmake/crashpad.cmake): the sources and include
# dirs of dd-sdk-cpp's types and crash_processing modules, for the Crashpad handler.
sources = [
${CRASHPAD_SDK_SOURCES_GN}]
include_dirs = [
${CRASHPAD_SDK_INCLUDE_DIRS_GN}]
")

# Declare an ExternalProject target, which we can build in order to bootstrap the
# crashpad repo with all required tools and then build the static library. Note that
# crashpad_external only encapsulates the commands required to download and build
# crashpad; it doesn't tell CMake anything about that build's artifacts or dependencies
ExternalProject_Add(crashpad_external
    ${CRASHPAD_SOURCE_DIR_ARG}
    ${CRASHPAD_DOWNLOAD_COMMAND_ARG}
    CONFIGURE_COMMAND ""
    BUILD_COMMAND ${Python3_EXECUTABLE} -u ${DD_SDK_ROOT_DIR}/tools/bootstrap-crashpad/main.py ${CRASHPAD_BUILD_SUBCOMMAND}
        --out-dir ${CRASHPAD_BUILD_DIR}
        ${CRASHPAD_NO_TEST_ARG}
        -c CMAKE_CXX_STANDARD=${CMAKE_CXX_STANDARD}
        -c CMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
        -c CMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}
        -c CMAKE_OSX_ARCHITECTURES=${CRASHPAD_OSX_ARCHITECTURES_ENCODED}
        -c MSVC_RUNTIME_LIBRARY=${CRASHPAD_MSVC_RUNTIME_LIBRARY}
        -c DD_COMPILE_OPTIONS=${DD_COMPILE_OPTIONS_ENCODED}
        -c DD_LINK_OPTIONS=${DD_LINK_OPTIONS_ENCODED}
        -c DD_SDK_CPP_SOURCES_FILE=${CRASHPAD_SDK_SOURCES_FILE}
        -c CMAKE_SYSROOT=${CMAKE_SYSROOT}
        -c CMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
        -c CMAKE_CXX_COMPILER_TARGET=${CMAKE_CXX_COMPILER_TARGET}
        -c "CMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}"
        -c "CMAKE_EXE_LINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
        -c "CMAKE_CXX_STANDARD_LIBRARIES=${CMAKE_CXX_STANDARD_LIBRARIES}"
        -c CRASHPAD_ZLIB_SOURCE=${CRASHPAD_ZLIB_SOURCE}
        -c "CURL_INCLUDE_DIRS=${CRASHPAD_CURL_INCLUDE_DIRS_ENCODED}"
    INSTALL_COMMAND ""
    USES_TERMINAL_DOWNLOAD TRUE
    USES_TERMINAL_BUILD TRUE
    BUILD_ALWAYS TRUE
)

# Given the path to a file that's produced from the crashpad build, creates a custom
# target to represent that file and establishes a dependency so that CMake recognizes
# that the file can be produced by building the crashpad_external target
function(register_crashpad_artifact custom_target_name path)
    add_custom_command(OUTPUT ${path} DEPENDS crashpad_external)
    add_custom_target(${custom_target_name} DEPENDS ${path})
endfunction()

# Resolve the expected path to crashpad build artifacts that we'll need to consume later
# in the build
set(CRASHPAD_ARTIFACTS_PATH ${CRASHPAD_BUILD_DIR}/obj)
function(set_crashpad_lib_path OUT_VAR relpath name)
  if(WIN32)
    set(${OUT_VAR} "${CRASHPAD_ARTIFACTS_PATH}/${relpath}/${name}.lib" PARENT_SCOPE)
  else()
    set(${OUT_VAR} "${CRASHPAD_ARTIFACTS_PATH}/${relpath}/lib${name}.a" PARENT_SCOPE)
  endif()
endfunction()
function(set_crashpad_exe_path OUT_VAR name)
  if(WIN32)
    set(${OUT_VAR} "${CRASHPAD_BUILD_DIR}/${name}.exe" PARENT_SCOPE)
  else()
    set(${OUT_VAR} "${CRASHPAD_BUILD_DIR}/${name}" PARENT_SCOPE)
  endif()
endfunction()

# The 'crashpad_handler' binary must ultimately be deployed alongside final executable
# for any application that integrates the Datadog SDK with Crashpad support: this is a
# separate executable, launched via the Crashpad client, that receives IPC notifications
# from the client when a crash is detected, and that handles processing and uploading
# crash reports
set_crashpad_exe_path(CRASHPAD_HANDLER_EXE_PATH crashpad_handler)
register_crashpad_artifact(crashpad_handler_exe_file ${CRASHPAD_HANDLER_EXE_PATH})

# 'client' is the static lib that we'll link the SDK against in order to get
# crashpad::CrashpadClient et al. into our build. CRASHPAD_CLIENT_LINK_LIBRARIES will
# represent all of the additional linker dependencies required by the client.
set_crashpad_lib_path(CRASHPAD_CLIENT_LIB_PATH client client)
register_crashpad_artifact(crashpad_client_lib_file ${CRASHPAD_CLIENT_LIB_PATH})
set(CRASHPAD_CLIENT_LINK_LIBRARIES "")

# 'common' contains shared client functionality including CrashReportDatabase, Settings,
# and Annotation implementations that are used by both the client and handler
set_crashpad_lib_path(CRASHPAD_COMMON_LIB_PATH client common)
register_crashpad_artifact(crashpad_common_lib_file ${CRASHPAD_COMMON_LIB_PATH})
list(APPEND CRASHPAD_CLIENT_LINK_LIBRARIES ${CRASHPAD_COMMON_LIB_PATH})

# 'util' is a foundational support library required by client: it provides low-level,
# platform-specific utilities used by client et al. On macOS, util depends on
# 'mig_output', which contains code generated by MIG (Mach Interface Generator).
set_crashpad_lib_path(CRASHPAD_UTIL_LIB_PATH util util)
register_crashpad_artifact(crashpad_util_lib_file ${CRASHPAD_UTIL_LIB_PATH})
list(APPEND CRASHPAD_CLIENT_LINK_LIBRARIES ${CRASHPAD_UTIL_LIB_PATH})
if(APPLE)
    set_crashpad_lib_path(CRASHPAD_MIG_OUTPUT_LIB_PATH util mig_output)
    register_crashpad_artifact(crashpad_mig_output_lib_file ${CRASHPAD_MIG_OUTPUT_LIB_PATH})
    list(APPEND CRASHPAD_CLIENT_LINK_LIBRARIES ${CRASHPAD_MIG_OUTPUT_LIB_PATH})
endif()

# 'base' (from mini_chromium) provides platform abstractions and low-level utilities and
# is required by the crashpad client
set_crashpad_lib_path(CRASHPAD_BASE_LIB_PATH third_party/mini_chromium/mini_chromium/base base)
register_crashpad_artifact(crashpad_base_lib_file ${CRASHPAD_BASE_LIB_PATH})
list(APPEND CRASHPAD_CLIENT_LINK_LIBRARIES ${CRASHPAD_BASE_LIB_PATH})

# When Crashpad builds its embedded copy of zlib (see CRASHPAD_ZLIB_SOURCE above), 'util'
# depends on it
if(CRASHPAD_ZLIB_SOURCE STREQUAL "embedded")
    set_crashpad_lib_path(CRASHPAD_ZLIB_LIB_PATH third_party/zlib zlib)
    register_crashpad_artifact(crashpad_zlib_lib_file ${CRASHPAD_ZLIB_LIB_PATH})
    list(APPEND CRASHPAD_CLIENT_LINK_LIBRARIES ${CRASHPAD_ZLIB_LIB_PATH})
endif()

# On macOS, Crashpad requires additional system frameworks
if(APPLE)
    list(APPEND CRASHPAD_CLIENT_LINK_LIBRARIES "-framework CoreFoundation")
    list(APPEND CRASHPAD_CLIENT_LINK_LIBRARIES "-framework CoreGraphics")
    list(APPEND CRASHPAD_CLIENT_LINK_LIBRARIES "-framework CoreText")
    list(APPEND CRASHPAD_CLIENT_LINK_LIBRARIES "-framework IOKit")
    list(APPEND CRASHPAD_CLIENT_LINK_LIBRARIES "-framework Foundation")
    list(APPEND CRASHPAD_CLIENT_LINK_LIBRARIES "-lbsm")
endif()

# Record the client library and the static libraries it depends on, so that a static
# build of the SDK can merge them into its own library when installed (see
# src/CMakeLists.txt)
set_property(GLOBAL PROPERTY CRASHPAD_STATIC_LIBRARIES
    ${CRASHPAD_CLIENT_LIB_PATH}
    ${CRASHPAD_COMMON_LIB_PATH}
    ${CRASHPAD_UTIL_LIB_PATH}
    ${CRASHPAD_MIG_OUTPUT_LIB_PATH}
    ${CRASHPAD_BASE_LIB_PATH}
    ${CRASHPAD_ZLIB_LIB_PATH}
)

# Create an IMPORTED CMake target for the client library: depending on crashpad::client
# via target_link_libraries will ensure that the target links against libclient.a and
# all its linker dependencies
add_library(crashpad::client STATIC IMPORTED GLOBAL)
set_target_properties(crashpad::client PROPERTIES
    IMPORTED_LOCATION ${CRASHPAD_CLIENT_LIB_PATH}
    INTERFACE_LINK_LIBRARIES "${CRASHPAD_CLIENT_LINK_LIBRARIES}"
)
add_dependencies(crashpad::client crashpad_client_lib_file)

# Create an IMPORTED CMake target for the handler executable: we'll use this later in
# order to ensure that the handler is bundled with the application executable
add_executable(crashpad::handler IMPORTED GLOBAL)
set_target_properties(crashpad::handler PROPERTIES
    IMPORTED_LOCATION ${CRASHPAD_HANDLER_EXE_PATH}
)
add_dependencies(crashpad::handler crashpad_handler_exe_file)

# Update the crash_reporting module to link against the crashpad client
if(DD_CRASHPAD_LOCAL_CLONE)
    set(CRASHPAD_SOURCE_ROOT ${DD_CRASHPAD_LOCAL_CLONE})
else()
    set(CRASHPAD_SOURCE_ROOT ${DD_SDK_ROOT_DIR}/chromium/crashpad/crashpad)
endif()
target_include_directories(ddsdkcpp_crash_reporting SYSTEM PRIVATE
    ${CRASHPAD_SOURCE_ROOT}
    ${CRASHPAD_SOURCE_ROOT}/third_party/mini_chromium/mini_chromium
)
target_link_libraries(ddsdkcpp_crash_reporting PRIVATE crashpad::client)

# Establish a direct dependency between the crash_reporting module and
# `crashpad_external`: this ensures that CMake will download and build the crashpad
# source before attempting to compile that module
add_dependencies(ddsdkcpp_crash_reporting crashpad_external)

# When generating an installed build of the SDK, include headers, artifacts, and CMake
# scripts for Crashpad as well
if(DD_BUILD_INSTALL)
    # Crashpad headers don't need to be distributed in include/, as they're only used
    # internally within the implementation layer of the SDK

    # The Crashpad handler executable should be distributed in bin/, along with its
    # debug info (see debug-info.cmake). On Windows, the linker names the handler's PDB
    # after the executable.
    install(PROGRAMS ${CRASHPAD_HANDLER_EXE_PATH} DESTINATION bin)
    include(${DD_SDK_ROOT_DIR}/cmake/debug-info.cmake)
    install_binary_debug_info(${CRASHPAD_HANDLER_EXE_PATH}
        ${CRASHPAD_BUILD_DIR}/crashpad_handler.pdb
        bin
    )

    # Distribute license texts for Crashpad and the third-party code it builds in:
    # mini_chromium everywhere, lss on Linux, and on Windows, an embedded zlib and getopt
    # (used by crashpad_handler). Other platforms use the system zlib, unless
    # CRASHPAD_ZLIB_SOURCE selects the embedded copy.
    install(FILES
        ${DD_SDK_ROOT_DIR}/licenses/crashpad.txt
        ${DD_SDK_ROOT_DIR}/licenses/mini_chromium.txt
        DESTINATION licenses
    )
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        install(FILES ${DD_SDK_ROOT_DIR}/licenses/lss.txt DESTINATION licenses)
    endif()
    if(WIN32)
        install(FILES
            ${DD_SDK_ROOT_DIR}/licenses/zlib.txt
            ${DD_SDK_ROOT_DIR}/licenses/getopt.txt
            DESTINATION licenses
        )
    elseif(CRASHPAD_ZLIB_SOURCE STREQUAL "embedded")
        install(FILES ${DD_SDK_ROOT_DIR}/licenses/zlib.txt DESTINATION licenses)
    endif()

    # CrashpadConfig.cmake should be generated from the .cmake.in template and
    # distributed alongside DatadogConfig.cmake so that the relative include path
    # in DatadogConfig.cmake resolves correctly regardless of CMAKE_INSTALL_LIBDIR
    set(CRASHPAD_CONFIG_INSTALL_DIR ${CMAKE_INSTALL_LIBDIR}/cmake/Crashpad)
    configure_file(
        ${CMAKE_SOURCE_DIR}/cmake/CrashpadConfig.cmake.in
        ${CMAKE_BINARY_DIR}/CrashpadConfig.cmake
        @ONLY
    )
    install(FILES ${CMAKE_BINARY_DIR}/CrashpadConfig.cmake
        DESTINATION ${CRASHPAD_CONFIG_INSTALL_DIR}
    )
endif()
