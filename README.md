# Datadog C++ SDK

## Overview

The Datadog C++ SDK provides client-side monitoring functionality for your C or C++ applications.

By integrating the SDK into your application and using features like Logging and [Real User Monitoring (RUM)](https://docs.datadoghq.com/real_user_monitoring/), you can visualize and analyze the real-time performance and user journeys of your application's individual users.

In addition to adding SDK functionality to native applications, the Datadog C++ SDK also makes it possible to create Foreign Function Interface (FFI) bindings to other languages [through its C API](#using-the-c-api-1).

## Building and Installation

To add the Datadog C++ SDK into your existing CMake project, you can use `FetchContent` to direct CMake to this repository, using the commit hash of your chosen release:

```cmake
include(FetchContent)
FetchContent_Declare(
    Datadog
    GIT_REPOSITORY https://github.com/DataDog/dd-sdk-cpp.git
    GIT_TAG        0000000000000000000000000000000000000000  # v0.0.0
)
FetchContent_MakeAvailable(Datadog)
```

This pulls the SDK into your CMake build tree and builds it from source. In your own CMake configuration, you can configure the SDK's build using any of the options defined in [`CMakeLists.txt`](./CMakeLists.txt).

For example, to build as a static library, with `libcurl` built from source and linked into the `dd-sdk-cpp` library:

```cmake
set(DD_BUILD_SHARED OFF)
set(DD_HTTP_USE_SYSTEM_LIBCURL OFF)
```

To use the SDK within your own projects, add `Datadog::sdk` as a dependency for the relevant targets:

```
target_link_libraries(your_library_or_program Datadog::sdk)
```

## Using the C++ API

The Datadog C++ SDK provides an idiomatic C++ API which is suitable for use in any codebase targeting C++17 or newer.

You can peruse the public C++ headers [here](./include-cpp/datadog/).

```cpp
#include "datadog.hpp"

void your_application_code() {
  // Initialize SDK configuration, specifying the path to a directory where your
  // application can store transient files: the SDK will create .datadog/ there
  auto config = datadog::CoreConfig("<your-client-id>", "<your-service>", "<your-env>");
  config.SetApplicationStoragePath("<your-storage-directory>");

  // Create the core with initial tracking consent
  auto core = datadog::Core::Create(config, datadog::TrackingConsent::Pending);

  // Register features and call feature-specific APIs
  auto logging = datadog::Logging::Register(core);
  auto logger = logging->CreateLogger();

  // Update the core's tracking consent once the user has confirmed their consent
  core->SetTrackingConsent(datadog::TrackingConsent::Granted);

  // Start the SDK, use features while running, and stop when done
  core->Start();
  logger->Info("This message will be sent to Datadog");
  core->Stop();
}
```

For more detailed usage examples, see [the C++ example program](./examples/cpp/main.cpp).

## Using the C API

The SDK also provides a C99-compliant API for use in C codebases, and for interoperability with languages and runtimes that expect an FFI with C linkage.

You can peruse the public C headers [here](./include-c/datadog/).

```c
#include "datadog.h"

void your_application_code() {
  // Initialize SDK configuration, specifying the path to a directory where your
  // application can store transient files: the SDK will create .datadog/ there
  dd_core_config_t* config =
      dd_core_config_create("<your-client-id>", "<your-service>", "<your-env>");
  dd_core_config_set_application_storage_path(config, "<your-storage-directory>");

  // Create the core with initial tracking consent; the core keeps its own copy of the
  // config, so the config can be destroyed right away
  dd_core_t* core = dd_core_create(config, DD_TRACKING_CONSENT_PENDING);
  dd_core_config_destroy(config);

  // Register features and call feature-specific APIs
  dd_logging_t* logging = dd_logging_init(core);
  dd_logger_t* logger = dd_logger_create(logging, NULL);

  // Update the core's tracking consent once the user has confirmed their consent
  dd_core_set_tracking_consent(core, DD_TRACKING_CONSENT_GRANTED);

  // Start the SDK, use features while running, and stop when done
  dd_core_start(&core);
  dd_logger_info(logger, "This message will be sent to Datadog", NULL, NULL);
  dd_core_stop(&core);

  // Clean up SDK resources when done
  dd_logger_destroy(logger);
  dd_logging_destroy(logging);
  dd_core_destroy(core);
}
```

For more detailed usage examples, see [the C example program](./examples/c/main.c).

## Crash Reporting

The Crash Reporting feature reports crashes to Datadog as RUM Errors.

No crash handler is enabled by default. You can enable each handler you want your application to be able to use.

```cpp
datadog::CrashReportingConfig crash_config;
crash_config.EnableHandler(datadog::CrashHandler::Crashpad);
crash_config.EnableHandler(datadog::CrashHandler::Inprocess);
auto crash_reporting = datadog::CrashReporting::Register(core, crash_config);

// Check which handler was selected, and whether it's active
datadog::CrashHandlerStatus status = crash_reporting->GetHandlerStatus();
```

The SDK will always prefer Crashpad if it's enabled and usable, but will fall back to the in-process handler if it is enabled and Crashpad can't be used: it isn't compiled in, `crashpad_handler` is missing, or the app runs in the macOS App Sandbox. If Crashpad is selected but then fails to start, no handler is active; check `GetHandlerStatus()`. `EnableHandler` returns false for a handler that isn't compiled into the SDK. Which handlers are compiled in depends on the `DD_CRASH_MODE` CMake option, whose modes are additive:

- `DD_CRASH_MODE=noop`: no crash handler.
- `DD_CRASH_MODE=inprocess` (default): the in-process handler, which records the crashing thread's callstack and uploads the report on the next launch.
- `DD_CRASH_MODE=crashpad`: the in-process handler and the Crashpad handler, which captures a minidump in a separate `crashpad_handler` process and uploads it immediately.

To use the Crashpad handler, deploy the `crashpad_handler` executable (`crashpad_handler.exe` on Windows) with your application. By default, the SDK looks for it next to your application's executable. Use `CrashReportingConfig::SetHandlerExePath` if you deploy it elsewhere.

The prebuilt packages published with each [release](https://github.com/DataDog/dd-sdk-cpp/releases) are built with `DD_CRASH_MODE=crashpad`, so they include both handlers. Each package ships `crashpad_handler` in `bin/`, along with its debug symbols (`crashpad_handler.pdb`, `crashpad_handler.dSYM`, or `crashpad_handler.debug`). The exception is the Linux libc++ package built for Unreal Engine, which is built with `DD_CRASH_MODE=inprocess`. In static-library packages, Crashpad's client libraries are merged into the SDK library, so you only need to link that one library. Each package is published with a `.sha256` file that you can use to verify the download.

If you consume the SDK through CMake with `find_package(Datadog)`, `datadog_enable(<target>)` copies the crashpad executable next to your executable at build time.

*Note:* Crashpad can't be used from macOS apps running in the App Sandbox.

*Note:* The SDK's public headers require only C++17, so you can use a prebuilt SDK from C++17 code. Building the SDK from source with `DD_CRASH_MODE=crashpad` requires a C++20 toolchain, since Crashpad does.

## Contributing

For more information about working on the SDK itself, see [`CONTRIBUTING.md`](./CONTRIBUTING.md). Before submitting a PR, run `cmake --build build --target check-all` to match the formatting and static-analysis checks that CI runs.

## License

The Datadog C++ SDK is licensed under the [Apache License Version 2.0](./LICENSE.md).
