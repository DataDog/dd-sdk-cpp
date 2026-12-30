# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
bootstrap-crashpad
Usage: python3 tools/bootstrap-crashpad/main.py

This script is used to pull crashpad into the build, placing its source tree at
chromium/crashpad/crashpad and building it to chromium/crashpad/crashpad/out/Default,
or to the directory specified via --out-dir.

As part of the Chromium project, Crashpad uses `BUILD.gn` files to describe its build
configuration. Those files are fed into GN in order to generate Ninja build files. For
more information, see:

https://chromium.googlesource.com/crashpad/crashpad/+/HEAD/doc/developing.md

Commands:

- `main.py install`: clones depot_tools at its pinned revision (see
    __depot_tools_revision__), runs `gclient sync` for crashpad source
- `main.py gn args --list`: Lists all input args for the generate gn build
- `main.py gn ls`: Lists all targets in the generated gn build
- `main.py gn desc //client:client --format=json`: Inspects gn build config for a target
- `main.py build`: runs install, builds with `gn gen` and `ninja build`, runs tests
    - before building, ensures the source tree is at the pinned revision with the
        current datadog.patch applied; if the SDK has been updated such that either has
        changed, the tree is reset to a pristine checkout (discarding local changes) and
        re-patched
    - add `--out-dir <path>` to specify a build directory
    - add `--no-install` to skip the install steps
    - add `--no-test` to skip running Crashpad's test suite
- `main.py test`: runs crashpad tests
    - for a multi-architecture macOS build, pass the per-architecture build directory
        (e.g. `--out-dir <out-dir>/arch/arm64`)
- `main.py patch update <path>`: generate a fresh datadog.patch from a local crashpad
    clone; update the pinned revision in .gclient/.gclient_entries if the branch has been
    rebased onto a new upstream commit. Defaults to the currently checked-out branch;
    pass `--branch <name>` to use a specific branch. Fails if the working tree has any
    uncommitted changes (staged, unstaged, or untracked-but-added).
- `main.py depot-tools update`: update the pinned depot_tools revision
    (__depot_tools_revision__ in this file) to the latest upstream commit, then check
    out and bootstrap that revision
    - add `--revision <commit>` to pin a specific commit instead
- `main.py dev init <path>`: bootstrap a local crashpad clone for development; creates/
    validates the datadog branch and optionally runs gclient sync
    - add `--no-sync` to skip gclient sync
- `main.py dev build <path>`: build the SDK using the local clone instead of the fetched
    chromium/crashpad/crashpad source tree

When building, relevant CMake options can be specified with `-c`, e.g.:

- `-c CMAKE_CXX_STANDARD=20 -c CMAKE_BUILD_TYPE=Release -c DD_COMPILE_OPTIONS="/W4|/Wx"`

If any CMake options are specified, the script will validate them and attempt to
configure the Crashpad build (via gn args) to produce libraries that are
binary-compatible with the encompassing CMake build. If any CMake options are specified,
the following values MUST be provided:

- CMAKE_CXX_STANDARD
- CMAKE_BUILD_TYPE
- (macOS only): CMAKE_OSX_DEPLOYMENT_TARGET
    - Note that this value must be set in CMakeLists.txt before ANY project()
        directive is processed
- (MSVC only): MSVC_RUNTIME_LIBRARY

On macOS, CMAKE_OSX_ARCHITECTURES (pipe-separated, e.g. `arm64|x86_64`) may also be
provided; if it's empty or omitted, Crashpad is built for the host architecture. When
it names a single architecture, Crashpad is built for that architecture in the output
directory. When it names several, Crashpad is built once per architecture, in
`<out-dir>/arch/<gn-cpu>`, and the artifacts that the SDK consumes are merged into
universal binaries (via `lipo`) at their usual paths within the output directory.
"""
import os
import sys
import json
import hashlib
import re
import platform
import pathlib
import subprocess
import argparse
import shlex
import tempfile
from dataclasses import dataclass, field, replace
from typing import Dict, List, Optional, Set

__repo_root__ = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
__chromium_root__ = os.path.join(__repo_root__, 'chromium')
__depot_tools_root__ = os.path.join(__chromium_root__, 'depot_tools')
__depot_tools_url__ = 'https://chromium.googlesource.com/chromium/tools/depot_tools.git'

# depot_tools provides the programs that fetch and build Crashpad (fetch, gclient, and
# the gn and ninja wrappers), along with the CIPD client and Python runtime that it
# bootstraps, so every build uses this reviewed revision rather than upstream main. To
# update it, choose a newer commit from __depot_tools_url__, set it here, and verify
# that Crashpad still builds on every platform.
__depot_tools_revision__ = '4f03b64de807e57fa0c1168cb3e272237bc21511'
__crashpad_build_root__ = os.path.join(__chromium_root__, 'crashpad')
__crashpad_repo_root__ = os.path.join(__crashpad_build_root__, 'crashpad')
__crashpad_test_binaries__ = [
    'crashpad_client_test',
    'crashpad_handler_test',
    'crashpad_minidump_test',
    'crashpad_snapshot_test',
    'crashpad_test_test',
    'crashpad_util_test',
]
__default_crashpad_out_dir__ = os.path.join(__crashpad_repo_root__, 'out', 'Default')
__sdk_crashpad_out_dir__ = os.path.join(__repo_root__, 'build', '_deps', 'crashpad-build')

__patch_file__ = os.path.join(
    __repo_root__,
    'src', 'crash_reporting', 'datadog', 'impl', 'crash_reporting', 'handlers', 'crashpad',
    'datadog.patch'
)
__gclient_file__         = os.path.join(__crashpad_build_root__, '.gclient')
__gclient_entries_file__ = os.path.join(__crashpad_build_root__, '.gclient_entries')
__datadog_branch__       = 'datadog'

# Maps each architecture that may appear in CMAKE_OSX_ARCHITECTURES to its GN target_cpu
__apple_arch_to_gn_cpu__ = {
    'arm64': 'arm64',
    'x86_64': 'x64',
}

# The Crashpad artifacts consumed by cmake/crashpad.cmake, relative to the output
# directory: for multi-architecture macOS builds, each of these is merged into a
# universal binary. Keep in sync with the paths registered in cmake/crashpad.cmake.
__apple_universal_artifacts__ = [
    'crashpad_handler',
    'obj/client/libclient.a',
    'obj/client/libcommon.a',
    'obj/util/libutil.a',
    'obj/util/libmig_output.a',
    'obj/third_party/mini_chromium/mini_chromium/base/libbase.a',
]

# The GN targets that produce the Crashpad artifacts consumed by cmake/crashpad.cmake.
# When Crashpad's tests won't be run, ninja builds only these (and their dependencies),
# rather than every target, which includes the memory-intensive googletest and
# googlemock test suites. Keep in sync with the paths registered in
# cmake/crashpad.cmake.
__crashpad_sdk_targets__ = [
    'handler:crashpad_handler',
    'client:client',
    'client:common',
    'util:util',
    'third_party/mini_chromium/mini_chromium/base:base',
]
if sys.platform == 'darwin':
    __crashpad_sdk_targets__.append('util:mig_output')


def _crashpad_sdk_targets(gn_args: 'GnArgs') -> List[str]:
    """Returns the GN targets that the SDK consumes from a build with `gn_args`."""
    targets = list(__crashpad_sdk_targets__)
    if gn_args.crashpad_zlib_source == 'embedded':
        # util depends on zlib, which the SDK's static library must then include
        targets.append('third_party/zlib:zlib')
    return targets


def _default_parallel_job_count() -> int:
    # For CMake builds in CI, we pass '--parallel ${NUM_PARALLEL_BUILD_JOBS}' to ensure
    # that builds don't overutilize resources, but this script is invoked from the
    # BUILD_COMMAND of a CMake ExternalProject target, which does not have access to the
    # CMAKE_BUILD_PARALLEL_LEVEL var, because the command is finalized at
    # configure-time. Therefore, in CI we can't explicitly control --parallel and must
    # instead check NUM_PARALLEL_BUILD_JOBS directly.
    num_parallel_build_jobs = os.environ.get('NUM_PARALLEL_BUILD_JOBS', '')
    if num_parallel_build_jobs:
        try:
            return int(num_parallel_build_jobs)
        except ValueError:
            pass

    # Inferring from CPU count works fine for local builds, but in CI this reflects the
    # CPU count of the host without respecting KUBERNETES_CPU_REQUEST etc.
    return os.cpu_count() - 1


def _gn_default_target_cpu():
    machine = platform.machine().lower()
    if machine in ("x86_64", "amd64"):
        return "x64"
    if machine in ("i386", "i686", "x86"):
        return "x86"
    if machine in ("aarch64", "arm64"):
        return "arm64"
    if machine.startswith("arm"):
        return "arm"
    raise RuntimeError(f"Unsupported architecture: {machine}")


def resolve_target_cpus(vars: Dict[str, str]) -> List[str]:
    """Return the GN target_cpu values that Crashpad should be built for.

    On macOS, each entry of CMAKE_OSX_ARCHITECTURES (pipe-separated, as encoded by
    cmake/crashpad.cmake) maps to one GN target_cpu. Elsewhere, or if no architectures
    are given, Crashpad is built for the host architecture.
    """
    if sys.platform != 'darwin':
        return [_gn_default_target_cpu()]

    archs_encoded = vars.get('CMAKE_OSX_ARCHITECTURES', '')
    archs = [x.strip() for x in archs_encoded.split('|') if x.strip()]
    if not archs:
        return [_gn_default_target_cpu()]

    target_cpus: List[str] = []
    for arch in archs:
        target_cpu = __apple_arch_to_gn_cpu__.get(arch)
        if not target_cpu:
            raise ValueError(
                f"Unsupported architecture in CMAKE_OSX_ARCHITECTURES: '{arch}' (supported: "
                f"{', '.join(__apple_arch_to_gn_cpu__)})")
        if target_cpu not in target_cpus:
            target_cpus.append(target_cpu)
    return target_cpus


def _reject_unsupported_cmake_option(opt: str, var_name: str) -> None:
    """Raise if `opt`, from the CMake list `var_name`, can't be passed to the GN build.

    CMake stores target options verbatim and only evaluates its own syntax (generator
    expressions, `SHELL:` groups) when generating build commands for its own targets,
    so options reach us exactly as they were written. GN receives each extra_* value as
    a single space-separated string that's spliced unquoted into shell commands, so an
    option containing whitespace would be split into multiple arguments. We don't
    attempt to evaluate or re-quote any of these forms: instead, we fail with an error
    that identifies the offending option.
    """
    if '$<' in opt:
        raise ValueError(
            f"Generator expressions in {var_name} are not supported for Crashpad builds: "
            f"'{opt}'")
    if opt.startswith('SHELL:') or opt.startswith('LINKER:SHELL:'):
        raise ValueError(
            f"SHELL: options in {var_name} are not supported for Crashpad builds: "
            f"'{opt}'")
    if any(c.isspace() for c in opt):
        raise ValueError(
            f"Options containing whitespace in {var_name} are not supported for Crashpad "
            f"builds: '{opt}'")


def _translate_cmake_link_option(opt: str) -> List[str]:
    """Translate one entry of a CMake target's LINK_OPTIONS into GN link flag(s).

    CMake only expands its own `LINKER:` syntax when generating link commands for its
    own targets, so `LINKER:` entries reach us untranslated. `LINKER:a,b` means "pass
    `a` and `b` to the linker". On macOS and Linux, Crashpad links via a GCC-style
    compiler driver, so these must be wrapped as `-Wl,a,b`: since CMake treats commas
    as delimiters, no individual argument can contain one, and the driver's splitting
    on commas yields the same arguments. On Windows, Crashpad's GN toolchain invokes
    the linker directly, so the arguments are passed as-is.

    Options without a `LINKER:` prefix are returned unchanged. Options must first be
    validated with `_reject_unsupported_cmake_option`.
    """
    prefix = 'LINKER:'
    if not opt.startswith(prefix):
        return [opt]

    linker_args = [x for x in opt[len(prefix):].split(',') if x]
    if not linker_args:
        raise ValueError(f"Empty LINKER: option in DD_LINK_OPTIONS: '{opt}'")

    if sys.platform == 'win32':
        return linker_args
    return ['-Wl,' + ','.join(linker_args)]


@dataclass
class GnArgs:
    """The GN args for a Crashpad build.

    Each extra_* list holds flags in the order they're passed to the compiler, linker,
    or archiver, so that a flag and its operand (e.g. `-isystem <dir>`) stay together.
    """
    is_debug: bool = False
    target_cpu: str = _gn_default_target_cpu()
    mac_deployment_target: str = ''
    extra_cflags: List[str] = field(default_factory=list)
    extra_cflags_c: List[str] = field(default_factory=list)
    extra_cflags_cc: List[str] = field(default_factory=list)
    extra_cflags_objc: List[str] = field(default_factory=list)
    extra_cflags_objcc: List[str] = field(default_factory=list)
    extra_ldflags: List[str] = field(default_factory=list)
    extra_arflags: List[str] = field(default_factory=list)
    clang_path: str = ''
    target_sysroot: str = ''
    crashpad_zlib_source: str = ''
    dd_sdk_cpp_sources_file: str = ""

    def __str__(self) -> str:
        args = [
            f'is_debug={json.dumps(self.is_debug)}',
            f'target_cpu={json.dumps(self.target_cpu)}'
        ]
        if self.mac_deployment_target:
            args += [f'mac_deployment_target={json.dumps(self.mac_deployment_target)}']
        args += [
            f'extra_cflags={json.dumps(" ".join(self.extra_cflags))}',
            f'extra_cflags_c={json.dumps(" ".join(self.extra_cflags_c))}',
            f'extra_cflags_cc={json.dumps(" ".join(self.extra_cflags_cc))}',
            f'extra_cflags_objc={json.dumps(" ".join(self.extra_cflags_objc))}',
            f'extra_cflags_objcc={json.dumps(" ".join(self.extra_cflags_objcc))}',
            f'extra_ldflags={json.dumps(" ".join(self.extra_ldflags))}',
            f'extra_arflags={json.dumps(" ".join(self.extra_arflags))}',
        ]
        if self.clang_path:
            args += [f'clang_path={json.dumps(self.clang_path)}']
        if self.target_sysroot:
            args += [f'target_sysroot={json.dumps(self.target_sysroot)}']
        if self.crashpad_zlib_source:
            args += [f'crashpad_zlib_source={json.dumps(self.crashpad_zlib_source)}']
        if self.dd_sdk_cpp_sources_file:
            args += [f'dd_sdk_cpp_sources_file={json.dumps(self.dd_sdk_cpp_sources_file)}']
        return ' '.join(args)

    @classmethod
    def from_cmake(cls, vars: Dict[str, str]) -> 'GnArgs':
        args = GnArgs()

        # crashpad requires C++20; validate CMAKE_CXX_STANDARD for compatibility
        cmake_cxx_standard = vars.get('CMAKE_CXX_STANDARD', '')
        if cmake_cxx_standard and cmake_cxx_standard != '20':
            raise ValueError(f"Unsupported CMAKE_CXX_STANDARD: '{cmake_cxx_standard}'")

        # is_debug: Initialize from CMAKE_BUILD_TYPE (required)
        cmake_build_type = vars.get('CMAKE_BUILD_TYPE', '')
        if cmake_build_type == 'Debug':
            args.is_debug = True
        elif cmake_build_type in ('Release', 'RelWithDebInfo', 'MinSizeRel'):
            args.is_debug = False
        else:
            raise ValueError(f"Unsupported CMAKE_BUILD_TYPE: '{cmake_build_type}'")

        # Crashpad's GN build compiles with debug info in all configurations on Windows,
        # but only in debug builds elsewhere: also compile with debug info for
        # RelWithDebInfo, so that the SDK's install can ship the handler's debug info
        # (see cmake/debug-info.cmake)
        if cmake_build_type == 'RelWithDebInfo' and sys.platform != 'win32':
            args.extra_cflags.append('-g')

        # On Linux, embed a build ID in each binary, so that debug info split from the
        # handler can be matched to it reliably (as for the SDK; see cmake/compile.cmake)
        if sys.platform.startswith('linux'):
            args.extra_ldflags.append('-Wl,--build-id')

        # target_cpu: Default to the host arch; callers that build for other
        # architectures (see resolve_target_cpus) override this per build
        args.target_cpu = _gn_default_target_cpu()

        # mac_deployment_target: Initialize from CMAKE_OSX_DEPLOYMENT_TARGET
        if sys.platform == 'darwin':
            cmake_osx_deployment_target = vars.get('CMAKE_OSX_DEPLOYMENT_TARGET', '')
            if not cmake_osx_deployment_target:
                raise ValueError('CMAKE_OSX_DEPLOYMENT_TARGET must be specified for macOS builds')
            args.mac_deployment_target = cmake_osx_deployment_target

        # extra_cflags, extra_cflags_cc: Parse from DD_COMPILE_OPTIONS (pipe-separated).
        # crashpad's GN build uses its own compiler (from depot_tools), so we need to:
        # - drop any flags that aren't strictly necessary to ensure ABI compatibility
        # - preserve any flags that _do_ affect binary compatibility
        # - translate any foreign options (e.g. from MSVC) to natively-supported flags
        dd_compile_options_encoded = vars.get('DD_COMPILE_OPTIONS', '')
        dd_compile_options = [x.strip() for x in dd_compile_options_encoded.split('|') if x.strip()]
        for opt in dd_compile_options:
            _reject_unsupported_cmake_option(opt, 'DD_COMPILE_OPTIONS')

            # Strip any clang/GCC warning flags
            if opt.startswith('-W'):
                continue

            # Strip MSVC warning flags, including configuration for which includes are
            # treated as external and therefore exempt from strict warnings
            if opt.startswith('/W') or opt.startswith('/external:'):
                continue

            # /MP tells MSBuild to compile multiple source files in parallel within a
            # single cl.exe invocation. It has no meaning in a GN/ninja build, where
            # parallelism is managed by ninja -j. clang-cl (used by Crashpad's depot_tools
            # compiler) treats it as an unused argument and fails with -Werror, so drop it.
            if opt == '/MP':
                continue

            # The depot_tools compiler supports sanitizers, but it's not guaranteed to
            # use the same ABI version of ASan, TSan, etc.: strip these flags to ensure
            # that our crashpad build doesn't reference sanitizer symbols that are
            # incompatible with our SDK's build's sanitizer versions.
            if opt.startswith('-fsanitize') or opt.startswith('-fno-sanitize'):
                continue

            # All remaining flags are carried into the GN build directly: this is
            # brittle, but it ensures that we explicitly deal with all compiler flags
            args.extra_cflags.append(opt)
            args.extra_cflags_cc.append(opt)

        # extra_ldflags: Parse from DD_LINK_OPTIONS (pipe-separated)
        dd_link_options_encoded = vars.get('DD_LINK_OPTIONS', '')
        dd_link_options = [x.strip() for x in dd_link_options_encoded.split('|') if x.strip()]
        for opt in dd_link_options:
            _reject_unsupported_cmake_option(opt, 'DD_LINK_OPTIONS')

            # Strip sanitizer flags for the same reasons noted above
            if opt.startswith('-fsanitize') or opt.startswith('-fno-sanitize'):
                continue
            args.extra_ldflags.extend(_translate_cmake_link_option(opt))

        # On Linux, a CMake toolchain that sets CMAKE_SYSROOT (such as
        # ci/linux/unreal-toolchain.cmake) builds against a sysroot, often with its own
        # compiler and C++ standard library. Build Crashpad the same way, so that its
        # libraries are compatible with the SDK's and the handler runs on the systems
        # that the sysroot targets.
        cmake_sysroot = vars.get('CMAKE_SYSROOT', '')
        if sys.platform.startswith('linux') and cmake_sysroot:
            _apply_cmake_sysroot_toolchain(args, vars)

        # crashpad_zlib_source: "embedded" builds Crashpad's own copy of zlib, for a
        # sysroot that has none; if empty, Crashpad uses its default for the platform
        args.crashpad_zlib_source = vars.get('CRASHPAD_ZLIB_SOURCE', '')

        # On Windows, require a non-empty MSVC_RUNTIME_LIBRARY and ensure that we're
        # building crashpad with the appropriate CRT binary. CMake may pass an empty value
        # if CMAKE_MSVC_RUNTIME_LIBRARY is a generator expression that evaluates to an
        # empty string for the current configuration, in which case CMake passes no CRT
        # flag to the SDK build, and we can't reliably match it.
        if sys.platform == 'win32':
            # Map CMake options to the corresponding switches provided to cl.exe
            crt_flags = {
                'MultiThreaded': '/MT',
                'MultiThreadedDLL': '/MD',
                'MultiThreadedDebug': '/MTd',
                'MultiThreadedDebugDLL': '/MDd',
            }

            # Identify the CRT flag that we should be passing to the compiler
            msvc_runtime_library = vars.get('MSVC_RUNTIME_LIBRARY', '')
            if not msvc_runtime_library:
                raise ValueError(
                    'MSVC_RUNTIME_LIBRARY resolved to an empty value for this build '
                    'configuration; an explicit CRT is required so that Crashpad matches '
                    'the SDK')
            crt_flag = crt_flags.get(msvc_runtime_library)
            if not crt_flag:
                raise ValueError(f"Unsupported MSVC_RUNTIME_LIBRARY: '{msvc_runtime_library}'")

            # Discard any CRT flags that were previously set via DD_COMPILE_OPTIONS, to
            # ensure that we provide a single, unambiguous value
            args.extra_cflags = [x for x in args.extra_cflags
                                 if x not in crt_flags.values()]
            args.extra_cflags_cc = [x for x in args.extra_cflags_cc
                                    if x not in crt_flags.values()]
            
            # Supply the appropriate CRT flag (/MT, /MD, etc.) to cl.exe to ensure that
            # crashpad binaries will be compatible with artifacts from the CMake build
            args.extra_cflags.append(crt_flag)
            args.extra_cflags_cc.append(crt_flag)

        # The Crashpad build will resolve the appropriate toolchain based on platform
        # (e.g. "gcc_like_toolchain" on macOS/Linux; "msvc_toolchain_x64" on Windows),
        # following the rules defined for that toolchain in:
        #
        # - chromium/crashpad/crashpad/third_party/mini_chromium/build/config/BUILD.gn
        #
        # It's not strictly guaranteed that this will end up being the same compiler and
        # linker used by the CMake build. For better compatibility guarantees, we may
        # want to add some additional validation/configuration here.

        # dd_sdk_cpp_sources_file: when set, the handler BUILD.gn compiles the dd-sdk-cpp
        # sources listed in that file (generated by cmake/crashpad.cmake) directly into
        # handler:common
        dd_sdk_cpp_sources_file = vars.get('DD_SDK_CPP_SOURCES_FILE', '')
        if dd_sdk_cpp_sources_file:
            args.dd_sdk_cpp_sources_file = dd_sdk_cpp_sources_file

        return args


def _split_cmake_flags(var_name: str, value: str) -> List[str]:
    """Split a CMake flags string, e.g. CMAKE_CXX_FLAGS, into individual flags."""
    flags = shlex.split(value)
    for flag in flags:
        _reject_unsupported_cmake_option(flag, var_name)
    return flags


def _apply_cmake_sysroot_toolchain(args: GnArgs, vars: Dict[str, str]) -> None:
    """Configure `args` to build with a CMake toolchain that targets a sysroot.

    Crashpad's GN build on Linux runs `<clang_path>/bin/clang`, `clang++`, and
    `llvm-ar`, and compiles with `--sysroot=<target_sysroot>`. We point these at the
    toolchain's compiler and sysroot, and carry over the flags that select its target
    and C++ standard library: e.g. for Unreal Engine's toolchain, `-stdlib=libc++` to
    compile, and when linking the handler, `-nostdlib++` followed by the paths to
    libc++.a and libc++abi.a.
    """
    cmake_sysroot = vars['CMAKE_SYSROOT']
    if not os.path.isdir(cmake_sysroot):
        raise ValueError(f"CMAKE_SYSROOT is not a directory: '{cmake_sysroot}'")
    args.target_sysroot = cmake_sysroot

    # The GN build requires a clang toolchain laid out as <clang_path>/bin/clang etc.
    cmake_cxx_compiler = vars.get('CMAKE_CXX_COMPILER', '')
    clang_path = os.path.dirname(os.path.dirname(cmake_cxx_compiler))
    for tool in ('clang', 'clang++', 'llvm-ar'):
        if not os.path.isfile(os.path.join(clang_path, 'bin', tool)):
            raise ValueError(
                f"Crashpad builds with a sysroot require a clang toolchain that "
                f"contains bin/{tool}, alongside CMAKE_CXX_COMPILER "
                f"('{cmake_cxx_compiler}')")
    args.clang_path = clang_path

    # Compile and link for the same target as the CMake build
    target = vars.get('CMAKE_CXX_COMPILER_TARGET', '')
    if target:
        args.extra_cflags.append(f'--target={target}')
        args.extra_ldflags.append(f'--target={target}')

    # Carry over the toolchain's C++ flags, except warning and sanitizer flags, for the
    # same reasons as DD_COMPILE_OPTIONS. The C++ standard library that they select
    # must also be selected when linking the handler.
    for flag in _split_cmake_flags('CMAKE_CXX_FLAGS', vars.get('CMAKE_CXX_FLAGS', '')):
        if flag.startswith(('-W', '-fsanitize', '-fno-sanitize')):
            continue
        args.extra_cflags_cc.append(flag)
        if flag.startswith('-stdlib='):
            args.extra_ldflags.append(flag)

    # On Linux, Crashpad's HTTP transport includes curl's headers (and loads libcurl at
    # runtime), which a sysroot may not contain: use the directories that CMake found
    # (pipe-separated). GN splices flags into shell commands unquoted, so quote each.
    curl_include_dirs = vars.get('CURL_INCLUDE_DIRS', '')
    for curl_include_dir in (x for x in curl_include_dirs.split('|') if x):
        args.extra_cflags.append(f'-isystem{shlex.quote(curl_include_dir)}')

    # Carry over the flags and libraries used to link executables. GN passes
    # extra_ldflags before the objects being linked: this works for the libraries in
    # CMAKE_CXX_STANDARD_LIBRARIES with lld, which resolves symbols from an archive
    # regardless of its position on the command line, but GNU ld would not pull in
    # their members.
    for var_name in ('CMAKE_EXE_LINKER_FLAGS', 'CMAKE_CXX_STANDARD_LIBRARIES'):
        args.extra_ldflags.extend(_split_cmake_flags(var_name, vars.get(var_name, '')))


def _depot_tools_env() -> Dict[str, str]:
    env = os.environ.copy()
    env['PATH'] = __depot_tools_root__ + os.pathsep + env['PATH']
    # depot_tools' fetch and gclient wrappers otherwise update depot_tools to the latest
    # upstream commit before running, replacing the pinned revision
    env['DEPOT_TOOLS_UPDATE'] = '0'
    return env


def _run_depot_tool(args: List[str], cwd: str) -> int:
    if sys.platform == 'win32':
        args[0] = os.path.join(__depot_tools_root__, args[0] + '.bat')
    return subprocess.check_call(args, env=_depot_tools_env(), cwd=cwd)


def read_pinned_revision() -> str:
    """Read the crashpad commit hash pinned in chromium/crashpad/.gclient_entries."""
    if not os.path.isfile(__gclient_entries_file__):
        raise RuntimeError(
            f'.gclient_entries not found at {__gclient_entries_file__}. '
            'Run `main.py install` first.'
        )
    with open(__gclient_entries_file__, 'r') as f:
        content = f.read()
    namespace: Dict[str, object] = {}
    exec(content, namespace)  # noqa: S102 — trusted content from our own repo
    entries = namespace.get('entries')
    if not isinstance(entries, dict):
        raise RuntimeError(
            f'Could not parse entries dict from {__gclient_entries_file__}'
        )
    crashpad_url = entries.get('crashpad', '')
    if '@' not in crashpad_url:
        raise RuntimeError(
            f'Unexpected crashpad entry in .gclient_entries (no @HASH): {crashpad_url!r}'
        )
    return crashpad_url.rsplit('@', 1)[1]


def write_pinned_revision(new_hash: str) -> None:
    """Atomically update the crashpad pin in both .gclient and .gclient_entries."""
    old_hash = read_pinned_revision()
    for path in (__gclient_file__, __gclient_entries_file__):
        with open(path, 'r') as f:
            content = f.read()
        count = content.count(old_hash)
        if count != 1:
            raise RuntimeError(
                f'Expected exactly one occurrence of {old_hash!r} in {path}, '
                f'found {count}'
            )
        new_content = content.replace(old_hash, new_hash, 1)
        # Write atomically: temp file alongside, then rename
        dir_ = os.path.dirname(path)
        fd, tmp_path = tempfile.mkstemp(dir=dir_)
        try:
            with os.fdopen(fd, 'w') as f:
                f.write(new_content)
            os.replace(tmp_path, path)
        except Exception:
            try:
                os.unlink(tmp_path)
            except OSError:
                pass
            raise
    print(f'Updated pin: {old_hash} → {new_hash}')


def apply_patch(repo_root: str) -> None:
    """Idempotently apply datadog.patch to the git repo at repo_root.

    Used by `dev init` against a developer's local clone, so this never discards local
    changes. SDK builds use ensure_patched_source() instead, which can recover a fetched
    source tree that has a stale version of the patch applied.
    """
    # If the patch file is absent or empty there is nothing to do
    if not os.path.isfile(__patch_file__) or os.path.getsize(__patch_file__) == 0:
        print('No patch to apply.')
        return

    # Check that the repo HEAD matches the pinned revision before attempting to apply.
    # A mismatch means the source tree is out of date and the patch may not apply cleanly.
    pinned = read_pinned_revision()
    result = subprocess.run(
        ['git', 'rev-parse', 'HEAD'],
        cwd=repo_root, capture_output=True, text=True
    )
    if result.returncode == 0:
        actual = result.stdout.strip()
        if actual != pinned:
            raise RuntimeError(
                f'Source tree HEAD is {actual!r} but datadog.patch was generated '
                f'against {pinned!r}. Run `gclient sync` to update the source tree '
                f'before applying the patch.'
            )

    # Try to apply the patch cleanly. --ignore-whitespace ensures that line-ending
    # differences (e.g. LF patch applied to a CRLF checkout on Windows) don't cause
    # spurious context mismatches.
    check_result = subprocess.run(
        ['git', 'apply', '--ignore-whitespace', '--check', __patch_file__],
        cwd=repo_root, capture_output=True, text=True
    )
    if check_result.returncode == 0:
        # Patch applies cleanly — go ahead and apply it
        subprocess.check_call(['git', 'apply', '--ignore-whitespace', __patch_file__], cwd=repo_root)
        print('Patch applied successfully.')
        return

    # Forward apply failed. Check whether the patch is already applied by trying the
    # reverse: this disambiguates "already applied" from other failures (corrupt patch,
    # wrong base, etc.)
    reverse_result = subprocess.run(
        ['git', 'apply', '--ignore-whitespace', '--check', '--reverse', __patch_file__],
        cwd=repo_root, capture_output=True, text=True
    )
    if reverse_result.returncode == 0:
        print('Patch already applied — skipping.')
        return

    # Neither forward nor reverse apply succeeded: the repo is in an unexpected state.
    status_result = subprocess.run(
        ['git', 'status'], cwd=repo_root, capture_output=True, text=True
    )
    diff_result = subprocess.run(
        ['git', 'diff', '--stat', 'HEAD'], cwd=repo_root, capture_output=True, text=True
    )
    raise RuntimeError(
        f'datadog.patch could not be applied to the repo at {repo_root!r} and does not '
        f'appear to be already applied. The repo may be in an unexpected state.\n\n'
        f'git apply --check stderr:\n{check_result.stderr}\n'
        f'git status:\n{status_result.stdout}\n'
        f'git diff --stat HEAD:\n{diff_result.stdout}'
    )


def ensure_depot_tools():
    """Ensure that depot_tools is cloned to chromium/depot_tools, checked out at
    __depot_tools_revision__, and bootstrapped.

    Since _depot_tools_env() disables depot_tools' self-update, which is also what
    installs its CIPD packages and Python runtime, we run those bootstrap steps from the
    pinned checkout ourselves. A stamp file records the revision that was last
    bootstrapped, so that this only happens once per revision. Raises if the pinned
    revision can't be checked out or bootstrapped.
    """
    os.makedirs(__chromium_root__, exist_ok=True)
    root = __depot_tools_root__
    pinned = __depot_tools_revision__
    if not os.path.isdir(root):
        print('Cloning depot_tools...')
        subprocess.check_call(
            ['git', 'clone', '--no-checkout', __depot_tools_url__, root])

    def head() -> str:
        return subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=root,
                                       text=True).strip()

    def has_commit() -> bool:
        result = subprocess.run(['git', 'cat-file', '-e', f'{pinned}^{{commit}}'],
                                cwd=root, capture_output=True)
        return result.returncode == 0

    # An existing clone may predate the pin. A fresh clone has no files checked out,
    # even when its HEAD is already the pinned revision, and an interrupted checkout or
    # local edits can leave the files out of sync with HEAD: check out the pin in
    # either case.
    current = subprocess.run(['git', 'rev-parse', '--verify', '-q', 'HEAD'], cwd=root,
                             capture_output=True, text=True).stdout.strip()
    files_match_head = subprocess.run(['git', 'diff', '--quiet', 'HEAD'], cwd=root,
                                      capture_output=True).returncode == 0
    if current != pinned or not files_match_head:
        if not has_commit():
            print(f'depot_tools revision {pinned} not present locally; fetching...')
            subprocess.check_call(['git', 'fetch', 'origin'], cwd=root)
            if not has_commit():
                raise RuntimeError(
                    f'Pinned depot_tools revision {pinned!r} could not be found after '
                    f'fetching from origin.'
                )
                # Pin refers to a commit that doesn't exist upstream; can't check out
        print(f'Checking out depot_tools at {pinned}...')
        subprocess.check_call(['git', 'checkout', '--force', '--detach', pinned],
                              cwd=root)
        if head() != pinned:
            raise RuntimeError(f'depot_tools HEAD is not at pinned revision {pinned!r}')
            # Checkout didn't take effect; refuse to run unpinned tools

    # Install depot_tools' CIPD packages and Python runtime, as update_depot_tools would
    stamp_path = os.path.join(root, '.datadog-bootstrap-stamp')
    try:
        with open(stamp_path, 'r') as f:
            bootstrapped = f.read().strip()
    except OSError:
        bootstrapped = ''
    if bootstrapped != pinned:
        print('Bootstrapping depot_tools...')
        if sys.platform == 'win32':
            subprocess.check_call(['cmd', '/c', 'cipd_bin_setup.bat'], cwd=root)
            win_tools = os.path.join('bootstrap', 'win_tools.bat')
            subprocess.check_call(['cmd', '/c', win_tools], cwd=root)
        else:
            subprocess.check_call(
                ['bash', '-c', 'source ./cipd_bin_setup.sh && cipd_bin_setup && '
                               'source ./bootstrap_python3 && bootstrap_python3'],
                cwd=root)
        with open(stamp_path, 'w') as f:
            f.write(pinned)
    print(f'depot_tools present at: {root} ({pinned})')


def fetch_crashpad():
    # If crashpad is not present, use chromium/depot_tools/fetch to clone it: note that
    # chromium/crashpad is the root directory for the build (containing metadata files
    # like `.gclient`) while chromium/crashpad/crashpad is the root of the repo
    if not os.path.isfile(os.path.join(__crashpad_build_root__, '.gclient')):
        print('Fetching crashpad...')
        os.makedirs(__crashpad_build_root__, exist_ok=True)
        _run_depot_tool(['fetch', 'crashpad'], __crashpad_build_root__)
        assert os.path.isdir(__crashpad_repo_root__)
    else:
        print('Syncing crashpad...')
        _run_depot_tool(['gclient', 'sync'], __crashpad_build_root__)
    print(f'Crashpad is present at: {__crashpad_repo_root__}')


def _patch_stamp_path(repo_root: str) -> str:
    git_dir = subprocess.check_output(
        ['git', 'rev-parse', '--absolute-git-dir'], cwd=repo_root, text=True
    ).strip()
    return os.path.join(git_dir, 'datadog-patch-stamp')


def _read_patch_stamp(stamp_path: str) -> Optional[Dict[str, str]]:
    try:
        with open(stamp_path, 'r') as f:
            stamp = json.load(f)
    except (OSError, ValueError):
        return None
    return stamp if isinstance(stamp, dict) else None


def _write_patch_stamp(stamp_path: str, stamp: Dict[str, str]) -> None:
    fd, tmp_path = tempfile.mkstemp(dir=os.path.dirname(stamp_path))
    try:
        with os.fdopen(fd, 'w') as f:
            json.dump(stamp, f)
        os.replace(tmp_path, stamp_path)
    except Exception:
        try:
            os.unlink(tmp_path)
        except OSError:
            pass
        raise


def _compute_patch_sha256() -> str:
    # A missing patch file is treated as an empty patch: the tree should be pristine
    if not os.path.isfile(__patch_file__):
        return hashlib.sha256(b'').hexdigest()
    with open(__patch_file__, 'rb') as f:
        return hashlib.sha256(f.read()).hexdigest()


def _is_patch_applied(repo_root: str) -> bool:
    # A missing or empty patch file is trivially applied
    if not os.path.isfile(__patch_file__) or os.path.getsize(__patch_file__) == 0:
        return True

    # If the patch can be cleanly reversed, every change it makes is present in the
    # worktree; --check ensures that no files are modified
    result = subprocess.run(
        ['git', 'apply', '--ignore-whitespace', '--check', '--reverse', __patch_file__],
        cwd=repo_root, capture_output=True
    )
    return result.returncode == 0


def _restore_pristine_source(repo_root: str, pinned: str) -> None:
    """Reset the crashpad repo to the pinned revision and sync its dependencies.

    Discards all changes to tracked files and removes untracked files (but not ignored
    files, which include dependency checkouts under third_party/ and build output), then
    runs `gclient sync` so that dependencies match the DEPS file at the pinned revision.
    Raises on failure, leaving the tree in an indeterminate state.
    """
    def has_commit() -> bool:
        result = subprocess.run(
            ['git', 'cat-file', '-e', f'{pinned}^{{commit}}'],
            cwd=repo_root, capture_output=True
        )
        return result.returncode == 0

    # If the pin has been bumped, the new revision may not have been fetched yet
    if not has_commit():
        print(f'Pinned revision {pinned} not present locally; fetching...')
        subprocess.check_call(['git', 'fetch', 'origin'], cwd=repo_root)
        if not has_commit():
            raise RuntimeError(
                f'Pinned crashpad revision {pinned!r} could not be found after fetching '
                f'from origin.'
            )
            # Pin refers to a commit that doesn't exist upstream; unable to restore

    # Check out the pinned commit with a detached HEAD so that no branch is moved, then
    # remove any files that a previous version of datadog.patch may have added
    subprocess.check_call(['git', 'checkout', '--force', '--detach', pinned], cwd=repo_root)
    subprocess.check_call(['git', 'clean', '-fd'], cwd=repo_root)

    # .gclient declares crashpad as an unmanaged solution, so gclient sync leaves the
    # crashpad checkout itself alone and only updates its dependencies. This runs on
    # every restore (not just when the pin changes) so that a previously interrupted
    # restore can't leave dependencies out of sync with the checked-out revision.
    ensure_depot_tools()
    print('Syncing crashpad dependencies...')
    _run_depot_tool(['gclient', 'sync'], __crashpad_build_root__)


def ensure_patched_source() -> None:
    """Ensure the fetched crashpad source is at the pinned revision with datadog.patch.

    The crashpad source tree at chromium/crashpad/crashpad is untracked by the SDK repo,
    so it persists when the SDK is updated to a new version, which may pin a different
    crashpad revision or ship a different datadog.patch. To detect this, we record the
    pinned revision and the SHA-256 of the patch in a stamp file inside the crashpad
    repo's .git directory once the patch has been applied. If the stamp matches, HEAD is
    at the pinned revision, and the patch's changes are still present in the worktree,
    the tree is up to date and is left untouched, so that incremental builds don't
    recompile anything. Otherwise, the tree is restored to a
    pristine checkout of the pinned revision and the current patch is applied.

    The stamp is deleted before the tree is modified and written only once the patch
    has been applied, so if this process is interrupted, the next build will restore
    the tree again. Raises if the tree can't be restored or the patch doesn't apply.
    """
    repo_root = __crashpad_repo_root__
    if not os.path.isdir(repo_root):
        raise RuntimeError(
            f'Crashpad source not found at {repo_root!r}. Run `main.py install` first.'
        )
        # Source was never fetched; nothing to patch

    pinned = read_pinned_revision()
    expected_stamp = {'pinned_revision': pinned, 'patch_sha256': _compute_patch_sha256()}
    stamp_path = _patch_stamp_path(repo_root)
    stamp = _read_patch_stamp(stamp_path)
    head = subprocess.check_output(
        ['git', 'rev-parse', 'HEAD'], cwd=repo_root, text=True
    ).strip()

    # The stamp alone isn't sufficient: it lives in .git, so it survives operations like
    # `git reset --hard` that would discard the patched changes from the worktree
    is_current = stamp == expected_stamp and head == pinned
    if is_current and _is_patch_applied(repo_root):
        print('Crashpad source is up to date with datadog.patch.')
        return

    if stamp is None:
        reason = 'no record of a previously-applied patch'
    elif stamp.get('pinned_revision') != pinned:
        reason = f'pinned revision changed from {stamp.get("pinned_revision")!r}'
    elif stamp.get('patch_sha256') != expected_stamp['patch_sha256']:
        reason = 'datadog.patch has changed'
    elif head != pinned:
        reason = f'HEAD is {head!r} rather than the pinned revision'
    else:
        reason = 'datadog.patch is no longer applied to the worktree'
    print(f'Restoring crashpad source to pinned revision {pinned} ({reason})...')

    try:
        os.remove(stamp_path)
    except FileNotFoundError:
        pass
    _restore_pristine_source(repo_root, pinned)

    # git apply is atomic: on failure, the tree is left as a pristine checkout
    if os.path.isfile(__patch_file__) and os.path.getsize(__patch_file__) > 0:
        apply_result = subprocess.run(
            ['git', 'apply', '--ignore-whitespace', __patch_file__],
            cwd=repo_root, capture_output=True, text=True
        )
        if apply_result.returncode != 0:
            raise RuntimeError(
                f'datadog.patch does not apply to crashpad revision {pinned!r}. The patch '
                f'must be regenerated against the pinned revision.\n\n'
                f'git apply stderr:\n{apply_result.stderr}'
            )
            # Patch is inconsistent with the pinned revision; unable to build
        print('Patch applied successfully.')
    else:
        print('No patch to apply.')

    _write_patch_stamp(stamp_path, expected_stamp)


def build_crashpad(out_dir: str, gn_args: GnArgs, num_parallel_jobs: int,
                   source_root: str = None, targets: List[str] = None):
    """Build Crashpad into `out_dir`: only `targets` (GN labels) if given, else all."""
    if source_root is None:
        source_root = __crashpad_repo_root__

    # depot_tools must be at its pinned revision, and the crashpad source present
    ensure_depot_tools()
    assert os.path.isdir(source_root)

    # Use gn gen to create Ninja build files
    print('Invoking GN to generate Ninja build files for crashpad...')
    _run_depot_tool(['gn', 'gen', out_dir, f'--args={str(gn_args)}'], source_root)
    print('Invoking Ninja to build crashpad...')
    ninja_args = ['ninja', '-C', out_dir, '-j', str(num_parallel_jobs)]
    _run_depot_tool(ninja_args + (targets or []), source_root)


def _is_up_to_date(output_path: str, input_paths: List[str]) -> bool:
    if not os.path.isfile(output_path):
        return False
    output_mtime = os.path.getmtime(output_path)
    return all(os.path.getmtime(x) <= output_mtime for x in input_paths)


def _lipo_archs(path: str) -> Set[str]:
    """Returns the architectures in a Mach-O binary or archive, e.g. {'arm64'}."""
    return set(subprocess.check_output(['lipo', '-archs', path], text=True).split())


def merge_universal_artifacts(out_dir: str, cpu_out_dirs: Dict[str, str]):
    """Merge each per-architecture artifact into a universal binary under `out_dir`.

    `cpu_out_dirs` maps each GN target_cpu to its build directory. An artifact is only
    rewritten when one of its inputs has changed, or when it doesn't contain exactly the
    architectures being merged, so that rebuilding an unchanged Crashpad doesn't cause
    the SDK to be relinked.
    """
    gn_cpu_to_apple_arch = {cpu: arch for arch, cpu in __apple_arch_to_gn_cpu__.items()}
    expected_archs = {gn_cpu_to_apple_arch[cpu] for cpu in cpu_out_dirs}
    for relpath in __apple_universal_artifacts__:
        input_paths = [os.path.join(x, relpath) for x in cpu_out_dirs.values()]
        for input_path in input_paths:
            if not os.path.isfile(input_path):
                raise RuntimeError(f'Expected Crashpad build artifact not found: {input_path}')
                # Per-architecture build is incomplete; unable to merge

        # This script runs on every SDK build: rewriting an unchanged artifact would
        # update its mtime and cause CMake to relink the SDK. A single-architecture
        # build in the same directory writes thin artifacts to these paths, which can be
        # newer than the per-architecture inputs, so also check the architectures.
        output_path = os.path.join(out_dir, relpath)
        if (_is_up_to_date(output_path, input_paths)
                and _lipo_archs(output_path) == expected_archs):
            continue

        os.makedirs(os.path.dirname(output_path), exist_ok=True)
        subprocess.check_call(['lipo', '-create', *input_paths, '-output', output_path])
    print(f'Merged universal Crashpad artifacts into {out_dir}.')


def build_crashpad_for_cpus(out_dir: str, gn_args: GnArgs, target_cpus: List[str],
                            num_parallel_jobs: int, source_root: str = None,
                            targets: List[str] = None) -> Dict[str, str]:
    """Build Crashpad for each of `target_cpus`, returning each cpu's build directory.

    `targets` is passed through to build_crashpad.

    A single-architecture build uses `out_dir` directly. A multi-architecture (macOS
    universal) build uses `<out_dir>/arch/<cpu>` for each architecture, then merges
    the artifacts that the SDK consumes into `out_dir`.
    """
    if len(target_cpus) == 1:
        build_crashpad(out_dir, replace(gn_args, target_cpu=target_cpus[0]),
                       num_parallel_jobs, source_root, targets)
        return {target_cpus[0]: out_dir}

    cpu_out_dirs: Dict[str, str] = {}
    for target_cpu in target_cpus:
        cpu_out_dir = os.path.join(out_dir, 'arch', target_cpu)
        print(f'Building crashpad for target_cpu={target_cpu}...')
        build_crashpad(cpu_out_dir, replace(gn_args, target_cpu=target_cpu),
                       num_parallel_jobs, source_root, targets)
        cpu_out_dirs[target_cpu] = cpu_out_dir
    merge_universal_artifacts(out_dir, cpu_out_dirs)
    return cpu_out_dirs


def run_crashpad_tests_for_host(cpu_out_dirs: Dict[str, str], source_root: str = None):
    """Run Crashpad tests from the build whose architecture matches the host."""
    host_cpu = _gn_default_target_cpu()
    host_out_dir = cpu_out_dirs.get(host_cpu)
    if host_out_dir is None:
        print(f'Skipping crashpad tests: no build for the host architecture ({host_cpu}).')
        return
        # Test binaries for other architectures can't run natively on this host
    run_crashpad_tests(host_out_dir, source_root=source_root)


def run_crashpad_tests(out_dir: str, source_root: str = None):
    if source_root is None:
        source_root = __crashpad_repo_root__
    env = os.environ.copy()

    # Some Crashpad tests need to resolve files from crashpad/test/ (within the source
    # tree): by default, these tests assume they've been built to `out/{Debug,Release}`
    # and search in `../..` to resolve the root crashpad source directory. Since we may
    # build Crashpad in a different directory altogether (out_dir), we need to
    # explicitly point the tests to the crashpad source dir so they can locate the
    # necessary test data files.
    env['CRASHPAD_TEST_DATA_ROOT'] = source_root

    # We run the Crashpad test suite in CI as a best-effort to ensure that we've
    # produced a working build, but we need to skip a handful of problematic tests
    excluded_tests: List[str] = []
    if sys.platform == 'linux':
        # On Linux/Clang, when built in Debug mode, a subset of 16
        # StartHandlerForSelfTest.StartHandlerInChild tests fail: these are cases where
        # `crash_non_main_thread = true` and `crash_type = kInfiniteRecursion`. (These
        # tests pass in Release builds, but they behave differently in Debug builds.)
        excluded_tests.append('*/StartHandlerForSelfTest.StartHandlerInChild/*')
    if sys.platform == 'win32':
        # Windows Docker containers don't have timezone info
        excluded_tests.append('SystemSnapshotWinTest.TimeZone')

        # These tests pass, but as a side effect they print output containing the
        # substring 'error:', which MSBuild interprets as build failure
        excluded_tests.append('WinMultiprocessChildFails.*')

        # Cross-process thread introspection via NtSuspendProcess is unreliable
        # inside a Windows Docker container and causes this test to fail
        excluded_tests.append('ProcessReaderWin.ChildThreadSuspendCounts')
    if excluded_tests:
        env['GTEST_FILTER'] = '-' + ':'.join(excluded_tests)

    for binary_name in __crashpad_test_binaries__:
        binary_path = os.path.join(out_dir, binary_name)
        if sys.platform == 'win32':
            binary_path += '.exe'
        assert os.path.isfile(binary_path)
        print(f'Running {binary_name}...')
        subprocess.check_call([binary_path], env=env)
    print('All crashpad tests passed.')


def install_main(args: argparse.Namespace):
    ensure_depot_tools()
    fetch_crashpad()


def gn_main(args: argparse.Namespace):
    _run_depot_tool(['gn', args.command, args.out_dir] + args.command_args, __crashpad_repo_root__)


def build_main(args: argparse.Namespace):
    # Seamlessly install tools and sync the crashpad repo unless instructed not to
    if not args.no_install:
        ensure_depot_tools()
        fetch_crashpad()

    # Parse '-c FOO=ON -c BAR=bar' into {'FOO': 'ON', 'BAR': 'bar'}
    cmake_vars: Dict[str, str] = {}
    for s in args.cmake_vars:
        if '=' not in s:
            raise ValueError(f"Unexpected format for CMake var: '{s}'")
        k, v = s.split('=', 1)
        cmake_vars[k] = v

    # If we've been provided with any CMake args, resolve the corresponding set of gn
    # args to ensure that our crashpad build is binary-compatible with our CMake build
    gn_args = GnArgs()
    if cmake_vars:
        gn_args = GnArgs.from_cmake(cmake_vars)

    # Ensure the checked-out crashpad source is at the pinned revision with the current
    # datadog.patch applied, recovering from any previously-applied version of the patch
    ensure_patched_source()

    # Use gn and ninja to produce a build of crashpad for each target architecture
    target_cpus = resolve_target_cpus(cmake_vars)
    # Build only the artifacts the SDK consumes, unless Crashpad's tests will be run
    targets = _crashpad_sdk_targets(gn_args) if args.no_test else None
    cpu_out_dirs = build_crashpad_for_cpus(args.out_dir, gn_args, target_cpus,
                                           args.parallel, targets=targets)

    # Run crashpad tests to validate the build, unless instructed not to
    if not args.no_test:
        run_crashpad_tests_for_host(cpu_out_dirs)


def test_main(args: argparse.Namespace):
    local_clone = os.path.abspath(args.local_clone) if args.local_clone else None
    if args.out_dir is not None:
        out_dir = args.out_dir
    elif local_clone is not None:
        out_dir = __sdk_crashpad_out_dir__
    else:
        out_dir = __default_crashpad_out_dir__
    run_crashpad_tests(out_dir, source_root=local_clone)


def depot_tools_update_main(args: argparse.Namespace):
    """Update __depot_tools_revision__ in this file to a new depot_tools commit.

    Resolves `args.revision` (default: upstream main) to a full commit hash after
    fetching from origin, rewrites the pin in this file, then checks out and bootstraps
    that revision via ensure_depot_tools(). The pin is a reviewed change like any other:
    commit the updated file once Crashpad builds with the new revision.
    """
    global __depot_tools_revision__
    ensure_depot_tools()
    root = __depot_tools_root__
    print('Fetching depot_tools from origin...')
    subprocess.check_call(['git', 'fetch', 'origin'], cwd=root)

    revision = args.revision or 'origin/main'
    result = subprocess.run(
        ['git', 'rev-parse', '--verify', '-q', f'{revision}^{{commit}}'],
        cwd=root, capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(f'Could not resolve depot_tools revision {revision!r}')
        # Not a commit in depot_tools; nothing to pin
    new_revision = result.stdout.strip()

    old_revision = __depot_tools_revision__
    if new_revision == old_revision:
        print(f'depot_tools is already pinned to {new_revision}.')
        return

    # Rewrite the pin in this file, requiring exactly one match so that we never write
    # an ambiguous or partial edit
    script_path = os.path.abspath(__file__)
    with open(script_path, 'r', newline='') as f:
        script = f.read()
    # The file is read without translating line endings, so that writing it back
    # preserves them: allow for a CRLF line ending, as in a Windows checkout
    pattern = re.compile(r"^(__depot_tools_revision__ = ')([0-9a-f]{40})('\r?)$",
                         re.MULTILINE)
    script, count = pattern.subn(rf'\g<1>{new_revision}\g<3>', script)
    if count != 1:
        raise RuntimeError(f'Expected one __depot_tools_revision__ in {script_path}, '
                           f'found {count}')
        # The pin's format has changed; unable to update it safely
    with open(script_path, 'w', newline='') as f:
        f.write(script)

    __depot_tools_revision__ = new_revision
    ensure_depot_tools()

    is_newer = subprocess.run(
        ['git', 'merge-base', '--is-ancestor', old_revision, new_revision],
        cwd=root).returncode == 0
    if is_newer:
        count = subprocess.check_output(
            ['git', 'rev-list', '--count', f'{old_revision}..{new_revision}'],
            cwd=root, text=True).strip()
        detail = f'{count} newer commits'
    else:
        detail = 'not a descendant of the previous pin'
    print(f'Updated the depot_tools pin from {old_revision} to {new_revision} '
          f'({detail}).')
    print('Review the upstream changes with:')
    print(f'  git -C {root} log {old_revision}..{new_revision}')


def patch_update_main(args: argparse.Namespace):
    local_clone = os.path.abspath(args.local_clone)

    # Verify the local clone is a git repository
    if subprocess.run(['git', 'rev-parse', '--git-dir'], cwd=local_clone,
                      capture_output=True).returncode != 0:
        raise RuntimeError(f'{local_clone!r} is not a git repository')

    # Resolve the branch to diff: explicit --branch flag, or the currently checked-out branch.
    if args.branch:
        branch = args.branch
    else:
        head_result = subprocess.run(
            ['git', 'symbolic-ref', '--short', 'HEAD'],
            cwd=local_clone, capture_output=True, text=True
        )
        if head_result.returncode != 0:
            raise RuntimeError(
                f'{local_clone!r} is in a detached HEAD state. '
                'Check out the branch you want to diff, or pass --branch explicitly.'
            )
        branch = head_result.stdout.strip()
    print(f'Generating patch from branch: {branch!r}')

    # Fail if the working tree has any uncommitted changes (staged, unstaged, or
    # untracked-but-added). Uncommitted changes won't be included in the patch, so
    # allowing them would produce a patch that doesn't match the working tree.
    status_result = subprocess.run(
        ['git', 'status', '--porcelain'],
        cwd=local_clone, capture_output=True, text=True, check=True
    )
    if status_result.stdout.strip():
        raise RuntimeError(
            f'{local_clone!r} has uncommitted changes. Commit or stash them before '
            f'regenerating the patch:\n\n{status_result.stdout}'
        )

    # Verify the branch exists
    if subprocess.run(['git', 'rev-parse', '--verify', branch],
                      cwd=local_clone, capture_output=True).returncode != 0:
        raise RuntimeError(
            f'Branch {branch!r} does not exist in {local_clone!r}.'
        )

    base_hash = read_pinned_revision()
    print(f'Current pinned revision: {base_hash}')

    # Find the fork point: the upstream commit that the branch is directly based on.
    # We use merge-base(branch, origin/main) rather than merge-base(branch, base_hash),
    # because the latter always returns base_hash (it's always an ancestor of the branch),
    # and therefore can't detect that the developer has rebased onto a newer upstream commit.
    # origin/main must be up to date — remind the user to `git fetch` if it's stale.
    fork_point_result = subprocess.run(
        ['git', 'merge-base', branch, 'origin/main'],
        cwd=local_clone, capture_output=True, text=True
    )
    if fork_point_result.returncode != 0:
        raise RuntimeError(
            f'Could not determine fork point of {branch!r} and origin/main '
            f'in {local_clone!r}. Ensure origin/main is up to date (run `git fetch origin`).'
        )
    fork_point = fork_point_result.stdout.strip()

    # Sanity check: the fork point must be a descendant-or-equal of the current pin.
    # If it isn't, the branch has been rebased onto something that doesn't descend
    # from our known-good base — most likely origin/main is stale or the clone is wrong.
    if subprocess.run(
        ['git', 'merge-base', '--is-ancestor', base_hash, fork_point],
        cwd=local_clone, capture_output=True
    ).returncode != 0:
        raise RuntimeError(
            f'The fork point of {branch!r} and origin/main ({fork_point}) is not '
            f'a descendant of the current pin ({base_hash}).\n'
            f'Ensure origin/main is up to date (`git fetch origin`) and that the '
            f'{branch!r} branch is rebased onto a commit that descends from the pin.'
        )

    # Produce the diff and write datadog.patch
    diff_result = subprocess.run(
        ['git', 'diff', fork_point, branch],
        cwd=local_clone, capture_output=True, text=True, check=True
    )
    diff_content = diff_result.stdout
    if not diff_content:
        print(f'Warning: no differences between fork point and {branch!r} — writing empty patch.')
    with open(__patch_file__, 'w') as f:
        f.write(diff_content)
    print(f'Wrote {__patch_file__}')

    # The new pin is the fork point: when the developer hasn't rebased, this equals
    # base_hash and the pin is unchanged. When they've rebased onto a newer upstream
    # commit, this is that newer commit and the pin advances accordingly.
    new_base_hash = fork_point

    # Update pin files if the base has advanced
    if new_base_hash != base_hash:
        write_pinned_revision(new_base_hash)

    line_count = len(diff_content.splitlines()) if diff_content else 0
    files_changed = len([l for l in diff_content.splitlines() if l.startswith('diff --git')])
    print(f'Patch summary: {line_count} lines, {files_changed} file(s) changed')
    print(f'Pin: {new_base_hash}')

    # Remind the user what to commit
    print()
    print('Remember to commit the following files together:')
    print(f'  {__patch_file__}')
    if new_base_hash != base_hash:
        print(f'  {__gclient_file__}')
        print(f'  {__gclient_entries_file__}')


def dev_init_main(args: argparse.Namespace):
    local_clone = os.path.abspath(args.local_clone)

    # Pre-validate local_clone before doing any network work
    if not os.path.isdir(local_clone) or not os.listdir(local_clone):
        raise RuntimeError(
            f'{local_clone!r} does not exist or is empty.\n'
            'Please clone chromium/crashpad there first:\n'
            f'  git clone git@github.com:chromium/crashpad.git {local_clone}'
        )
    remote_result = subprocess.run(
        ['git', 'remote', 'get-url', 'origin'],
        cwd=local_clone, capture_output=True, text=True
    )
    _valid_remotes = ('chromium/crashpad', 'chromium.googlesource.com/crashpad/crashpad')
    if remote_result.returncode != 0 or not any(r in remote_result.stdout for r in _valid_remotes):
        raise RuntimeError(
            f'{local_clone!r} does not appear to be a clone of chromium/crashpad.\n'
            f'  origin URL: {remote_result.stdout.strip()!r}'
        )

    # Ensure depot_tools is available
    ensure_depot_tools()

    base_hash = read_pinned_revision()
    print(f'Pinned revision: {base_hash}')

    # Ensure base_hash is present in the clone; fetch if not
    def _has_commit(hash_: str) -> bool:
        return subprocess.run(
            ['git', 'cat-file', '-e', f'{hash_}^{{commit}}'],
            cwd=local_clone, capture_output=True
        ).returncode == 0

    if not _has_commit(base_hash):
        print(f'{base_hash} not found locally — fetching origin...')
        subprocess.check_call(['git', 'fetch', 'origin'], cwd=local_clone)
        if not _has_commit(base_hash):
            raise RuntimeError(
                f'Commit {base_hash} is not present in {local_clone!r} even after '
                f'fetching. Check that this clone tracks the correct remote.'
            )

    # Create or validate the datadog branch
    branch_exists = subprocess.run(
        ['git', 'rev-parse', '--verify', __datadog_branch__],
        cwd=local_clone, capture_output=True
    ).returncode == 0

    if not branch_exists:
        print(f'Creating branch {__datadog_branch__!r} at {base_hash}...')
        subprocess.check_call(
            ['git', 'checkout', '-b', __datadog_branch__, base_hash],
            cwd=local_clone
        )
    else:
        branch_tip = subprocess.run(
            ['git', 'rev-parse', __datadog_branch__],
            cwd=local_clone, capture_output=True, text=True, check=True
        ).stdout.strip()
        if branch_tip == base_hash:
            print(f'Branch {__datadog_branch__!r} already at correct base — checking out.')
            subprocess.check_call(['git', 'checkout', __datadog_branch__], cwd=local_clone)
        else:
            raise RuntimeError(
                f'Branch {__datadog_branch__!r} exists but points to {branch_tip!r}, '
                f'not the pinned revision {base_hash!r}.\n'
                f'Either delete the branch (`git branch -D {__datadog_branch__}`) or '
                f'rebase it onto {base_hash}, then re-run dev init.'
            )

    # Optionally run gclient sync to populate third_party/ and buildtools/
    if not args.no_sync:
        parent_dir = os.path.dirname(local_clone)
        gclient_path = os.path.join(parent_dir, '.gclient')
        abs_clone = os.path.abspath(local_clone)
        clone_uri = pathlib.Path(abs_clone).as_uri()
        gclient_content = (
            'solutions = [\n'
            '  {\n'
            f'    "name": "{os.path.basename(local_clone)}",\n'
            f'    "url": "{clone_uri}@{base_hash}",\n'
            '    "managed": False,\n'
            '  },\n'
            ']\n'
        )
        if os.path.exists(gclient_path):
            with open(gclient_path) as f:
                existing = f.read()
            if existing == gclient_content:
                print(f'{gclient_path} already up to date.')
            else:
                raise RuntimeError(
                    f'{gclient_path} already exists with different content.\n'
                    f'Remove it or move it aside, then re-run dev init.\n'
                    f'Expected:\n{gclient_content}'
                )
        else:
            with open(gclient_path, 'w') as f:
                f.write(gclient_content)
            print(f'Wrote {gclient_path}')
        print('Running gclient sync (this may take a few minutes on first run)...')
        _run_depot_tool(['gclient', 'sync'], parent_dir)

    # Apply the patch if non-empty
    apply_patch(local_clone)

    print()
    print('dev init complete.')
    print(f'  Local clone : {local_clone}')
    print(f'  Branch      : {__datadog_branch__}')
    print(f'  Base commit : {base_hash}')


def dev_build_main(args: argparse.Namespace):
    local_clone = os.path.abspath(args.local_clone)

    # depot_tools is required for gn/ninja regardless of source origin
    ensure_depot_tools()

    # Parse '-c FOO=ON -c BAR=bar' into {'FOO': 'ON', 'BAR': 'bar'}
    cmake_vars: Dict[str, str] = {}
    for s in args.cmake_vars:
        if '=' not in s:
            raise ValueError(f"Unexpected format for CMake var: '{s}'")
        k, v = s.split('=', 1)
        cmake_vars[k] = v

    gn_args = GnArgs()
    if cmake_vars:
        gn_args = GnArgs.from_cmake(cmake_vars)

    # Build from the local clone; the datadog branch already carries the changes,
    # so there is no need to apply the patch here
    target_cpus = resolve_target_cpus(cmake_vars)
    targets = _crashpad_sdk_targets(gn_args) if args.no_test else None
    cpu_out_dirs = build_crashpad_for_cpus(args.out_dir, gn_args, target_cpus, args.parallel,
                                           source_root=local_clone, targets=targets)

    if not args.no_test:
        run_crashpad_tests_for_host(cpu_out_dirs, source_root=local_clone)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    subparsers = parser.add_subparsers(dest='command', required=True)

    install_parser = subparsers.add_parser('install')
    install_parser.set_defaults(func=install_main)

    gn_parser = subparsers.add_parser('gn')
    gn_parser.set_defaults(func=gn_main)
    gn_parser.add_argument('command', default='args', help='gn subcommand to invoke, e.g. args, ls, desc')
    gn_parser.add_argument('--out-dir', '-o', default=__default_crashpad_out_dir__, help='Output directory whose gn configuration should be inspected')
    gn_parser.add_argument('command_args', nargs=argparse.REMAINDER, help='Additional args to pass to the gn subcommand')

    build_parser = subparsers.add_parser('build')
    build_parser.add_argument('--out-dir', '-o', default=__default_crashpad_out_dir__, help='Output directory for crashpad build files and artifacts')
    build_parser.add_argument('--no-install', '-I', action='store_true', help='If set, skip install/sync of crashpad and depot_tools')
    build_parser.add_argument('--no-test', '-T', action='store_true', help='If set, skip running crashpad tests post-build')
    build_parser.add_argument('--cmake-var', '-c', action='append', dest='cmake_vars', default=[], help='CMake var in KEY=VALUE format; used to configure GN build')
    build_parser.add_argument('--parallel', '-j', type=int, default=_default_parallel_job_count(), help='Number of parallel build jobs to use when invoking ninja')
    build_parser.set_defaults(func=build_main)

    test_parser = subparsers.add_parser('test')
    test_parser.add_argument('local_clone', nargs='?', default=None, help='Path to a local crashpad clone set up via dev init; when supplied, defaults --out-dir to the SDK build output')
    test_parser.add_argument('--out-dir', '-o', default=None, help='Output directory where crashpad test binaries are located')
    test_parser.set_defaults(func=test_main)

    # patch <subcommand>
    patch_parser = subparsers.add_parser('patch')
    patch_subparsers = patch_parser.add_subparsers(dest='patch_command', required=True)

    patch_update_parser = patch_subparsers.add_parser('update')
    patch_update_parser.add_argument('local_clone', help='Path to a local chromium/crashpad git clone')
    patch_update_parser.add_argument('--branch', '-b', default=None, help='Branch to diff against origin/main; defaults to the currently checked-out branch')
    patch_update_parser.set_defaults(func=patch_update_main)

    # depot-tools <subcommand>
    depot_tools_parser = subparsers.add_parser('depot-tools')
    depot_tools_subparsers = depot_tools_parser.add_subparsers(
        dest='depot_tools_command', required=True)

    depot_tools_update_parser = depot_tools_subparsers.add_parser('update')
    depot_tools_update_parser.add_argument(
        '--revision', '-r', default=None,
        help='depot_tools commit to pin; defaults to the latest upstream main commit')
    depot_tools_update_parser.set_defaults(func=depot_tools_update_main)

    # dev <subcommand>
    dev_parser = subparsers.add_parser('dev')
    dev_subparsers = dev_parser.add_subparsers(dest='dev_command', required=True)

    dev_init_parser = dev_subparsers.add_parser('init')
    dev_init_parser.add_argument('local_clone', help='Path to an existing local chromium/crashpad git clone')
    dev_init_parser.add_argument('--no-sync', action='store_true', help='Skip gclient sync')
    dev_init_parser.set_defaults(func=dev_init_main)

    dev_build_parser = dev_subparsers.add_parser('build')
    dev_build_parser.add_argument('local_clone', help='Path to a local chromium/crashpad git clone set up via dev init')
    dev_build_parser.add_argument('--out-dir', '-o', default=__default_crashpad_out_dir__, help='Output directory for crashpad build files and artifacts')
    dev_build_parser.add_argument('--no-test', '-T', action='store_true', help='If set, skip running crashpad tests post-build')
    dev_build_parser.add_argument('--cmake-var', '-c', action='append', dest='cmake_vars', default=[], help='CMake var in KEY=VALUE format; used to configure GN build')
    dev_build_parser.add_argument('--parallel', '-j', type=int, default=_default_parallel_job_count(), help='Number of parallel build jobs to use when invoking ninja')
    dev_build_parser.set_defaults(func=dev_build_main)

    args = parser.parse_args()
    args.func(args)
