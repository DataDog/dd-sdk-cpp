# Contributing

First of all, thanks for contributing!

This document provides some basic guidelines for contributing to this repository. To propose improvements, feel free to [submit a PR](https://github.com/DataDog/dd-sdk-cpp/pulls) or [open an Issue](https://github.com/DataDog/dd-sdk-cpp/issues).

**Note:** Datadog requires that all commits within this repository must be signed, including those within external contribution PRs. Please ensure you have followed GitHub's [Signing Commits](https://docs.github.com/en/authentication/managing-commit-signature-verification/signing-commits) guide before proposing a contribution. PRs lacking signed commits will not be processed and may be rejected.

## Found a bug?

For any urgent matters (such as outages) or issues concerning the Datadog service or UI, contact our support team via https://docs.datadoghq.com/help/ for direct, faster assistance.

You may submit a bug report concerning the Datadog C++ SDK by [opening a GitHub Issue](https://github.com/DataDog/dd-sdk-cpp/issues). Use the appropriate template and provide all listed details to help us resolve the issue.

## Development instructions

### Prerequisite tools

To build the Datadog C++ SDK, you'll need [CMake](https://cmake.org/) 3.21 or newer, along with a supported C++ compiler toolchain for your operating system. We test our builds against the following compiler versions:

- On **macOS:** Apple Clang 15, installed with Xcode 15.3
- On **Linux:** Clang 15, Clang 20, GCC 11, and GCC 13, all with libstdc++
- On **Windows:** Microsoft Visual C++ 17.14 (vc143), installed with Visual Studio 2022

On Linux, the SDK requires glibc 2.25 or newer, which provides `getrandom()` for UUID generation.

### Optional tools

We use [**clang-format**](https://clang.llvm.org/docs/ClangFormat.html) for automatic source code formatting, and we use [**clang-tidy**](https://clang.llvm.org/extra/clang-tidy/) for static analysis. These tools are not strictly required in order to build the SDK, but you should use them if you intend to submit a PR.

Regardless of the compiler toolchain used to build the SDK, all **clang-format** and **clang-tidy** checks are done using [**version 20.1.8**](https://github.com/llvm/llvm-project/releases/tag/llvmorg-20.1.8) of these tools.

If you enable either tool in your CMake configuration (via `DD_ENABLE_CLANG_TIDY` and `DD_ENABLE_CLANG_FORMAT`), the required versions must be resolvable: either present in your `PATH`, or already installed under `llvm-tools/` (e.g. from a prior auto-install). If you set `-DDD_DEVELOPMENT_ALLOW_AUTO_INSTALL=ON`, CMake will download them to `llvm-tools/` automatically.

Alternatively, you can install the appropriate LLVM/Clang release and ensure that its `bin/` directory is in your PATH.

### Configuring your CMake build

If you want to make changes to SDK's source, you can configure your CMake build using the `DD_DEVELOPMENT` option:

```
cmake -DDD_DEVELOPMENT=ON -S . -B build
```

`DD_DEVELOPMENT=ON` is a convenience flag that enables the options you typically want while working on the SDK itself: it builds the examples, tests, and developer tools; enables asserts; and turns on clang-format, clang-tidy, coverage instrumentation, and sanitizers (ASan + UBSan by default). You can override any of these individually with the options listed below.

Other important options include:

- `-DCMAKE_BUILD_TYPE=Debug` (or `Release`, or `RelWithDbgInfo`)
- `-DBUILD_SHARED_LIBS=ON` will build the SDK as a shared library; use `OFF` for a static library build
- `-DDD_FEATURE_<NAME>=OFF` (e.g. `-DDD_FEATURE_RUM=OFF`) will leave a feature (`LOGGING`, `RUM`, `CRASH_REPORTING`, or `PROFILING`) out of the build, along with its public headers; the modules that features are built on are included as needed, and the examples and tests require every feature. Options that select an implementation within a feature, such as `DD_CRASH_MODE` or `DD_ENABLE_PROFILING`, have no effect when that feature is left out
- `-DDD_CRASH_MODE=noop`, `inprocess`, or `crashpad` selects which crash handlers to compile in; modes are additive, so `crashpad` also includes the in-process handler. The default is `inprocess`. `crashpad` builds Crashpad from source (on macOS, also pass `-DCMAKE_OSX_DEPLOYMENT_TARGET`) and compiles the SDK as C++20
- `-DDD_HTTP_CLIENT=winhttp`, `libcurl`, or `none` selects the HTTP client implementation; the default is `winhttp` on Windows and `libcurl` elsewhere
- `-DDD_HTTP_USE_SYSTEM_LIBCURL=ON` will link the SDK dynamically against the version of libcurl installed on your system; use `OFF` to download libcurl, build it from source, and link it into the `dd-sdk-cpp` binary (this applies only when `DD_HTTP_CLIENT=libcurl`)
- `-DDD_DEVELOPMENT_ALLOW_AUTO_INSTALL=ON` will permit the CMake configuration process to download **clang-format** and **clang-tidy** if not already present on your system
- `-DDD_ENABLE_CLANG_FORMAT=OFF` and `-DDD_ENABLE_CLANG_TIDY=OFF` will omit those tools from the build
- `-DDD_ENABLE_COVERAGE=OFF` will disable `llvm-cov` instrumentation in environments where it's unsupported or undesirable
- `-DDD_ENABLE_SANITIZERS=` will disable sanitizers (useful for testing crash behavior etc.); default is `ASan,UBSan`; `TSan` and/or `MSan` can also be used as alternatives

For a complete list of configuration options, see [`CMakeLists.txt`](./CMakeLists.txt).

### Building the SDK

To run the build once you've configured a CMake `build` directory, you can use CMake to start a build:

```
cmake --build build
```

Note that when using Visual Studio, the build configuration must be passed at build-time:

```
cmake --build build --config Debug
```

### Running tests

Unit tests are written using [Catch2](https://github.com/catchorg/Catch2). If you configure with `DD_DEVELOPMENT` (or `DD_BUILD_TESTING`), the build will produce a Catch2 binary at `./build/tests/tests`. You may run that binary directly, or use CTest, to invoke the test suite:

```
ctest --test-dir build
```

### Running benchmarks

The benchmarks measure what the SDK and each of its features cost an application. They only give meaningful results in an optimized build of a static SDK, with every feature and without sanitizers, asserts, coverage, or link-time optimization, so they use a build directory of their own, configured with `DD_BUILD_BENCHMARKS` (which can't be combined with `DD_DEVELOPMENT` or `DD_BUILD_SHARED`):

```
cmake -DCMAKE_BUILD_TYPE=Release -DDD_BUILD_BENCHMARKS=ON -S . -B build-bench
cmake --build build-bench
```

This builds three kinds of benchmark into `build-bench/benchmarks/`:

- `micro` runs [Google Benchmark](https://github.com/google/benchmark) microbenchmarks of SDK operations. Besides timings, it counts the calls to `operator new` and the bytes allocated per iteration, and the peak heap usage, on every thread.
- `scenarios` is a small app with one scenario per feature (`logging`, `rum`, `crash_reporting`, and `profiling` in builds with the dd-win-prof profiler), plus `typical`, which uses the typical set of features together. It runs one scenario per process, either instrumented, with only that scenario's features registered, or with `--baseline`, which runs the same code without initializing the SDK or calling it. The difference between the two runs' CPU time, resident memory, and thread count is the features' cost. CPU time is reported for the whole run, and separately for each phase: starting the SDK, using it, and stopping it. Resident memory is reported at the end of starting and of using the SDK, along with its peak. Each run keeps going for 5 seconds after its workload (`idle_ms`), so that the SDK's background work is included. Uploads are left for the SDK's `Stop()`, so a run fails if its workload and idle period together last more than 9 seconds, after which the SDK could have started uploading.
- `size_probe_*` are builds of one minimal program: `size_probe_baseline` without the SDK, `size_probe_core` with Core alone, and one with each feature and with the typical features. The difference between each one's stripped size and the baseline's is the size that those features add to an executable.

`tools/benchmark/main.py` runs them and writes the results to a JSON file, under `build-bench/benchmark-results/` by default. It only needs a stock Python 3.12+:

```
python3 tools/benchmark/main.py micro       # microbenchmarks
python3 tools/benchmark/main.py scenarios   # scenario benchmarks, against a local stub intake
python3 tools/benchmark/main.py size        # binary size
python3 tools/benchmark/main.py run         # all of the above, into one file
```

`cmake --build build-bench --target run-benchmarks` builds the benchmarks and runs `run`.

The `scenarios` subcommand alternates baseline and instrumented runs, 5 of each by default (`--reps`), and reports the median of each side and the difference between them, with a 95% confidence interval. `--scenario NAME` runs a single scenario, and `--param SCENARIO.KEY=VALUE` changes its workload, e.g. `--param logging.count=5000`; `build-bench/benchmarks/scenarios --list` lists the scenarios.

On Linux, `--callgrind` counts instructions under [Callgrind](https://valgrind.org/docs/manual/cl-manual.html), on every thread, instead of measuring natively: per iteration for each microbenchmark, and per phase for each scenario run. Instruction counts vary far less between runs than timings do, which makes them suitable for detecting regressions. Valgrind distorts every other measurement, so a Callgrind run records only instruction counts, in a results file of its own, with `"mode": "callgrind"` in its `env`. Valgrind also slows the process down many times over, so each scenario runs a smaller workload with no idle period (its Callgrind defaults, which `--param` still overrides), and once on each side by default, since its counts barely vary. It requires `valgrind` on the `PATH`, and the Valgrind headers at build time.

To check a change for regressions, run the same subcommand on both revisions, then compare the results. To compare instruction counts too, run it with `--callgrind` on both revisions as well, and pass those results with `--callgrind-base` and `--callgrind-head`:

```
python3 tools/benchmark/main.py compare --base base.json --head head.json \
    --callgrind-base base-callgrind.json --callgrind-head head-callgrind.json --threshold 0.03
```

`compare` prints the change in every metric. It exits with a nonzero status if either revision's results record a failed run, or if a gated metric increased by more than the threshold: by default, instruction and allocation counts and binary size, since timings vary too much between runs to gate on. A microbenchmark or size probe is gated on its result, and a scenario on its overhead, since its baseline run executes no SDK code. A benchmark present in only one of the files is reported, not treated as a failure, and so is a scenario that ran with different parameters in each, since it did different work. `compare` refuses to compare a native results file with a Callgrind one, and each Callgrind file must come from the same commit, build configuration, compiler, and platform as its native counterpart.

`upload` submits results to Datadog as `cpp.perf.*` metrics. For a scenario, it submits only the overhead (the difference between the instrumented and baseline medians). CPU time for the whole run is `cpp.perf.scenario.cpu_time`, and for each phase is `cpp.perf.scenario.phase_cpu_time`, tagged with the phase (`startup`, `usage`, or `shutdown`). Every metric is tagged with the benchmark, scenario, or size probe, and the platform, architecture, build configuration, SDK version, and branch. A scenario's metrics are also tagged with its parameters, such as `param_count:1000`, so that runs with different parameters land in separate series. It requires the dependencies that `cmake --build build-bench --target benchmark-venv` installs, and an API key for the destination org in `DD_API_KEY`. `--dry-run` prints the metrics instead. `upload` takes the results of a native run, and optionally, with `--callgrind`, the results of a Callgrind run, whose instruction counts it submits too. The two must come from the same commit, build configuration, compiler, and platform, and `upload` refuses either if it records a failed run:

```
DD_API_KEY=... tools/benchmark/.venv/bin/python tools/benchmark/main.py upload build-bench/benchmark-results/run-<time>.json --callgrind build-bench/benchmark-results/run-callgrind-<time>.json
```

### Developing benchmarks

`benchmarks/` has two kinds of benchmark, which answer different questions:

- **Microbenchmarks**, in `benchmarks/micro/`, measure the cost of a specific operation, public or internal, such as a single `Logger::Log()` call. Each one is a [Google Benchmark](https://github.com/google/benchmark) function that repeats the operation many times in one process, so it measures the SDK's warm, steady-state cost per operation. Their allocation and instruction counts are stable enough to compare between revisions. Add a microbenchmark to find out what an operation costs, or to detect regressions in it.
- **Scenarios**, in `benchmarks/scenarios/`, measure what each SDK feature costs a whole process. Each scenario registers one feature, or the typical set of features listed in `benchmarks/CMakeLists.txt`, and runs a fixed workload that uses it. Each run is a fresh process, either with the SDK or without it, and the difference in CPU time, resident memory, and thread count is the SDK's cost, measured separately for starting the SDK, using it, and stopping it. These totals vary from run to run, so they describe what a feature costs an application rather than detect small regressions. Keep scenarios few and coarse: one per feature, not one per API.

To add a microbenchmark, define it with `BENCHMARK` in a source file under `benchmarks/micro/`, and add that file to the `micro` target in `benchmarks/CMakeLists.txt`. `micro/core/start_stop_benchmark.cpp` is an example.

To change what a scenario does, edit its workload function in `benchmarks/scenarios/scenarios.cpp`, and give each parameter it reads a default in `AllScenarios()`. Scenarios make every SDK call through `Sdk` (see `scenarios/sdk.hpp`), which skips the call in a baseline run, so that a baseline run never executes SDK code. Only `scenarios/sdk.cpp` can include the SDK's headers, so the build fails if any other scenario code uses SDK types. If `Sdk` doesn't wrap a call you need yet, add a method for it that takes plain values.

The benchmarks require a static SDK (`DD_BUILD_SHARED=OFF`).

### Formatting and linting your code

Before opening a PR, format and lint your changes. CI runs the equivalent of these commands and will fail on any diff.

First-time setup — configures the build and, if clang-format / clang-tidy 20.1.8 are not already installed, downloads them into `llvm-tools/`. `DD_DEVELOPMENT=ON` already implies `DD_ENABLE_CLANG_FORMAT=ON` and `DD_ENABLE_CLANG_TIDY=ON`; they are passed explicitly below so this command also fixes an existing `build/` that was previously configured with them disabled:

```
cmake -DDD_DEVELOPMENT=ON \
      -DDD_ENABLE_CLANG_FORMAT=ON \
      -DDD_ENABLE_CLANG_TIDY=ON \
      -DDD_DEVELOPMENT_ALLOW_AUTO_INSTALL=ON \
      -S . -B build
```

Note: the auto-install downloads the full LLVM release tarball (~1 GB on Linux, ~1.4 GB on macOS), so the first configure can take several minutes.

Format all SDK sources in-place:

```
cmake --build build --target format
```

Verify formatting without modifying files (what CI runs):

```
cmake --build build --target check-format
```

Verify formatting, build the tests (which runs clang-tidy at compile time via `CXX_CLANG_TIDY`), run CTest, and then run the integration tests in `tools/integration-test/`, all in a single command:

```
cmake --build build --target check-all
```

On Windows, the formatting targets do not require a `--config` flag (they are configuration-agnostic custom targets).

#### Troubleshooting

- **`No rule to make target 'format'`** — you are on an older checkout or the build was configured with `DD_ENABLE_CLANG_FORMAT=OFF`. Reconfigure using the command above.
- **`The 'format' target is not available in this build`** — clang-format support is disabled or could not be resolved. Follow the hint in the error message, or reconfigure as above.
- **Hash mismatch during LLVM download** — delete `llvm-tools/` and reconfigure; the auto-installer retries once automatically but will give up after a second failure.
- **Want to skip these tools entirely?** — configure with `-DDD_ENABLE_CLANG_FORMAT=OFF -DDD_ENABLE_CLANG_TIDY=OFF`. Your PR will then need to pass these checks in CI; if you are an external contributor, it is safer to run them locally first.

### Updating depot_tools

Builds with `DD_CRASH_MODE=crashpad` fetch and build Crashpad with Chromium's [depot_tools](https://chromium.googlesource.com/chromium/tools/depot_tools), which [`tools/bootstrap-crashpad`](./tools/bootstrap-crashpad/main.py) clones to `chromium/depot_tools`. Because depot_tools runs during release builds, it's pinned to a reviewed commit, `__depot_tools_revision__` in that script. depot_tools' self-update is disabled, and each build checks out the pinned commit, so a build never runs a newer depot_tools than the pin.

To update the pin to the latest upstream commit:

```
python3 tools/bootstrap-crashpad/main.py depot-tools update
```

To pin a specific commit instead, pass `--revision <commit>`. The command rewrites `__depot_tools_revision__`, checks out and bootstraps the new revision, and prints a `git log` command to review the upstream changes since the previous pin. Then:

1. Review the upstream changes.
2. Build with `-DDD_CRASH_MODE=crashpad` and run the tests, as described in [Building the SDK](#building-the-sdk) and [Running tests](#running-tests).
3. Commit the updated script in its own PR, so that CI verifies the new revision on every platform before it's used for a release.

## Repository overview

The SDK is built from modules, each with its own directory under [`src/`][src]: [`types`][types], [`core`][core], [`crash_processing`][crash-processing], and one module per feature. Each module's `CMakeLists.txt` declares the modules it depends on, and a module can only include the headers of those modules and its own (see [`cmake/modules.cmake`][modules-cmake]). Each module compiles as an object library, and static and shared builds alike produce a single library (`libddsdkcpp`, linked as `Datadog::sdk`) containing every module in the build.

Within a module's directory, `datadog/c/` and `datadog/cpp/` implement that module's part of the C and C++ APIs, and `datadog/impl/<module>/` holds its implementation. Every module has the same layout, so include paths such as `datadog/impl/rum/rum.hpp` don't change when code moves between modules.

- [`include-c/`][include-c] contains public headers for the C API.
- [`include-cpp/`][include-cpp] contains public headers for the C++ API.
- [`src/types/`][types] implements essential data types and related routines used across modules, with no dependency on any other module. The Crashpad handler process compiles this module, along with `crash_processing`, when built with `DD_CRASH_MODE=crashpad`. Its implementation includes:
    - [`attribute/`][types-attribute]: Copy-on-Write implementation and other utilities used in conjunction with API-layer `datadog::Attribute` type
    - [`json/`][types-json]: Minimal JSON serialization routines for encoding event data and attribute values
    - [`events/`][types-events]: Utilities used to build JSON-serializable struct types for event payloads
    - [`tracing/`][types-tracing]: Trace and span IDs, and the deterministic sampler used to make sampling decisions from IDs
    - [`diagnostics.hpp`][types-diagnostics]: Internal code used when the SDK needs to log local-only diagnostic messages
    - [`logging.hpp`][types-logging]: Logging-related data structures used across module boundaries
    - [`rum.hpp`][types-rum]: RUM-related data structures, including RUM events adhering to [rum-events-format]
    - [`crash_reporting.hpp`][types-crash-reporting]: CrashReporting-related data structures used across modules
- [`src/crash_processing/`][crash-processing] defines common logic used to produce new and/or updated RUM events in response to a crash that's been detected by the SDK: this code is used within the [`rum`][rum] module, but it's also shared with the modified Crashpad handler process when built with `DD_CRASH_MODE=crashpad`
- [`src/core/`][core] implements the primary business logic of the SDK, including:
    - [`util/`][core-util]: Internal utility code for commonly-used functionality
    - [`storage/`][core-storage]: Code used to access the filesystem, prepare the SDK's `.datadog/` storage directory, and write and migrate event data
    - [`platform/`][core-platform]: Implementations of platform-specific functionality like system info, HTTP client, and access to the system clock
    - [`core.hpp`][core-hpp]: Internal core of the SDK, which handles initialization, feature registration, and which runs the storage and upload threads.
    - [`context.hpp`][context-hpp]: Common types like `CoreContext`, which provides all features with a snapshot of the SDK's essential state.
    - [`feature.hpp`][feature-hpp]: Interfaces used to implement specific features, allowing a feature implementation to register itself with the core, define how it generates events for storage and processes them for upload, and implement its user-facing API.
    - [`feature_scope.hpp`][feature-scope-hpp]: Definition of `FeatureScope`, the interface that gives each feature to access to Core functionality required to access and update context, generate events, etc.
    - [`context_thread.hpp`][context-thread-hpp]: The context thread, where work initiated by API calls is enqueued to be processed in the background (so as not to block the calling thread), ultimately modifying `CoreContext` and/or sending events to the storage thread.
    - [`storage_thread.hpp`][storage-thread-hpp]: The storage thread, which asynchronously writes event payloads to disk, batched into TLV-formatted binary files, as those events are generated by feature implementations.
    - [`upload_thread.hpp`][upload-thread-hpp]: The upload thread, which periodically reads batches of events from storage, passes them to the appropriate feature implementation for processing, then sends them to intake over HTTP.
    - [`messaging_thread.hpp`][messaging-thread-hpp]: The messaging thread, where messages are routed and handled, allowing features to respond to state changes that have occurred in the Core or in other features.
- [`src/logging/`][logging] allows an application to create loggers which will send messages to Datadog.
- [`src/rum/`][rum] allows an application to keep track of application state and user interactions via Views, Actions, Resources, etc., sending RUM events to Datadog.
- [`src/crash_reporting/`][crash-reporting] automatically detects application crashes and sends crash reports to Datadog as RUM Errors.
    - Crash handlers are compiled in additively per `DD_CRASH_MODE` (`noop` < `inprocess` < `crashpad`), and the application enables the ones it can use at runtime; [`crash_handler_init.cpp`][crash-handler-init] picks one of those when the feature is registered.
- [`src/profiling/`][profiling] configures and starts the dd-win-prof Windows profiler when the SDK starts, and stops it when the SDK stops. dd-win-prof hands each profile it produces to the feature, which stores it, with metadata describing it, for the Core to upload. Only available when building for Windows x64 with `DD_ENABLE_PROFILING=ON`; in all other builds the feature is a no-op.
- [`tests/`][tests]: Unit tests for code in `src/`, along with test-only support code.
- [`benchmarks/`][benchmarks]: Microbenchmarks of SDK operations, and scenario benchmarks that measure the SDK's cost to a whole process (see [Running benchmarks](#running-benchmarks)).
- [`examples/`][examples] demonstrates usage of both C and C++ APIs.

[include-c]: ./include-c/
[include-cpp]: ./include-cpp/
[src]: ./src/
[modules-cmake]: ./cmake/modules.cmake
[types]: ./src/types/
[types-attribute]: ./src/types/datadog/impl/types/attribute/
[types-json]: ./src/types/datadog/impl/types/json/
[types-events]: ./src/types/datadog/impl/types/events/
[types-tracing]: ./src/types/datadog/impl/types/tracing/
[types-diagnostics]: ./src/types/datadog/impl/types/diagnostics.hpp
[types-logging]: ./src/types/datadog/impl/types/logging.hpp
[types-rum]: ./src/types/datadog/impl/types/rum.hpp
[types-crash-reporting]: ./src/types/datadog/impl/types/crash_reporting.hpp
[crash-processing]: ./src/crash_processing/
[core]: ./src/core/
[core-util]: ./src/core/datadog/impl/core/util/
[core-storage]: ./src/core/datadog/impl/core/storage/
[core-platform]: ./src/core/datadog/impl/core/platform/
[core-hpp]: ./src/core/datadog/impl/core/core.hpp
[context-hpp]: ./src/core/datadog/impl/core/context.hpp
[feature-hpp]: ./src/core/datadog/impl/core/feature.hpp
[feature-scope-hpp]: ./src/core/datadog/impl/core/feature_scope.hpp
[context-thread-hpp]: ./src/core/datadog/impl/core/context_thread.hpp
[storage-thread-hpp]: ./src/core/datadog/impl/core/storage_thread.hpp
[upload-thread-hpp]: ./src/core/datadog/impl/core/upload_thread.hpp
[messaging-thread-hpp]: ./src/core/datadog/impl/core/messaging_thread.hpp
[logging]: ./src/logging/
[rum]: ./src/rum/
[crash-reporting]: ./src/crash_reporting/
[crash-handler-init]: ./src/crash_reporting/datadog/impl/crash_reporting/crash_handler_init.cpp
[profiling]: ./src/profiling/
[tests]: ./tests/
[benchmarks]: ./benchmarks/
[examples]: ./examples/

## CI

Our CI pipeline runs on GitLab, and jobs are not publicly visible.

If you have [Docker](https://www.docker.com/) installed, you can use [`docker-ci.sh`](./docker-ci.sh) to run containers that replicate the Linux build environment used in our CI pipeline.

For example, to run a development build with Clang 20 and then run the test suite:

```
./docker-ci.sh run unit-test --exit
```

Or to produce precompiled binaries using GCC 11:

```
./docker-ci.sh --toolchain gcc11 run package --clean --exit
```

Run the script with no arguments for usage information.

### Release artifacts

Each release publishes precompiled libraries, built by the `package-*` jobs in [`ci/package.yml`](./ci/package.yml).

On Windows, the `package-windows` job uses the `vs2022` image from [`ci/windows/`](./ci/windows/Dockerfile):

- **`windows-x64-msvc143-md-shared-release`** and **`windows-x64-msvc143-md-static-release`** are built on Windows Server Core ltsc2022 with Visual Studio 2022 Build Tools 17.14 (MSVC v143) and Windows SDK 10.0.26100. Both link the dynamic CRT (`/MD`).

On macOS, the `package-macos` job runs on a macOS 14 (Sonoma) VM image with Xcode 15.3 (Apple Clang 15.0.0):

- **`macos-universal-clang-libc++-shared-release`** and **`macos-universal-clang-libc++-static-release`** are universal binaries for `arm64` and `x86_64`, against Apple's libc++, with a deployment target of macOS 14.0.

On Linux, the `package-linux` job uses images from [`ci/linux/Dockerfile`](./ci/linux/Dockerfile):

- **`linux-x64-clang-libstdc++-shared-release`** and **`linux-x64-clang-libstdc++-static-release`** are built in the `clang20` image: Clang 20 on Ubuntu 24.04, against GNU libstdc++, glibc 2.39, and Ubuntu's libcurl.
- **`linux-x64-clang-libc++-static-release`** is built in the `ue-clang20` image, with the toolchain that Unreal Engine 5.7 and 5.8 use for Linux (`v26_clang-20.1.8-rockylinux8`): Clang 20.1.8, against LLVM libc++ and a Rocky Linux 8 sysroot with glibc 2.28. It compiles against libcurl 8.12.1 headers. [`tools/check-package`](./tools/check-package/main.py) fails the build if this library references any libstdc++ symbols or any glibc symbol versions newer than 2.28.
