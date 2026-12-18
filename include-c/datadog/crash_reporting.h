// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#ifndef DATADOG_INCLUDE_CRASH_REPORTING_H
#define DATADOG_INCLUDE_CRASH_REPORTING_H

#include <inttypes.h>
#include <stdbool.h>

#include "datadog/api.h"
#include "datadog/core.h"

#ifdef __cplusplus
extern "C" {
#endif

// === Crash Reporting configuration ===

/**
 * Identifies a crash handler implementation: the mechanism that detects crashes in the
 * application's process and records them for upload to Datadog.
 *
 * Which handlers are available depends on the CMake option DD_CRASH_MODE that the SDK
 * was built with. Modes are additive:
 *
 * | DD_CRASH_MODE | INPROCESS | CRASHPAD |
 * |---------------|-----------|----------|
 * | noop          |           |          |
 * | inprocess     | yes       |          |
 * | crashpad      | yes       | yes      |
 *
 * The prebuilt packages published with each release are built with
 * DD_CRASH_MODE=crashpad, so they include both handlers, and ship the
 * `crashpad_handler` executable in bin/. The exception is the Linux libc++ package
 * built for Unreal Engine, which is built with DD_CRASH_MODE=inprocess.
 *
 * - DD_CRASH_HANDLER_NONE: No crash handler: crashes in the current process aren't
 *   reported. Crash reports left behind by previous processes are still uploaded.
 * - DD_CRASH_HANDLER_INPROCESS: In-process handler: captures the callstack of the
 *   crashing thread from a signal handler (POSIX) or unhandled-exception filter
 *   (Windows) in the crashing process, and uploads the report on the application's next
 *   launch.
 * - DD_CRASH_HANDLER_CRASHPAD: Crashpad handler: launches a `crashpad_handler` process
 *   alongside the application, which captures a minidump of the crashing process and
 *   uploads it immediately. The `crashpad_handler` executable must be deployed with the
 *   application.
 */
typedef enum {
  DD_CRASH_HANDLER_NONE,
  DD_CRASH_HANDLER_INPROCESS,
  DD_CRASH_HANDLER_CRASHPAD,
} dd_crash_handler_t;

/**
 * Describes the crash handler that the Crash Reporting feature selected when it was
 * registered, as returned by dd_crash_reporting_get_handler_status().
 */
typedef struct {
  /** The handler that was selected. */
  dd_crash_handler_t handler;

  /** Whether the selected handler initialized and is detecting crashes. */
  bool is_active;
} dd_crash_handler_status_t;

/**
 * Crash Reporting configuration. Create a config with
 * dd_crash_reporting_config_create(), set optional values with
 * dd_crash_reporting_config_set_<value>(), pass it to dd_crash_reporting_init(), and
 * then release it with dd_crash_reporting_config_destroy().
 *
 * Setters copy any string arguments, so the caller needs to keep those arguments valid
 * only for the duration of the call. Setters have no effect when given a NULL config.
 *
 * No crash handler is enabled by default: call
 * dd_crash_reporting_config_enable_handler() for each handler your application can use.
 * When the feature is registered, the SDK selects one of the enabled handlers, in this
 * order:
 *
 * 1. DD_CRASH_HANDLER_CRASHPAD, if it's enabled, compiled into the SDK, and usable: the
 *    `crashpad_handler` executable exists (see
 *    dd_crash_reporting_config_set_handler_exe_path()), and, on macOS, the application
 *    isn't running in the App Sandbox, which prevents launching it.
 * 2. Otherwise, DD_CRASH_HANDLER_INPROCESS, if it's enabled and compiled into the SDK.
 * 3. Otherwise, DD_CRASH_HANDLER_NONE.
 *
 * The SDK falls back from Crashpad to the in-process handler only if your application
 * enables both. It doesn't fall back if the selected handler is usable but then fails
 * to start: in that case, no handler is active. Use
 * dd_crash_reporting_get_handler_status() to find out which handler was selected and
 * whether it's active.
 *
 * The SDK doesn't detect or disable crash handlers installed by other code. If your
 * application runs inside an engine or framework that installs its own crash handler
 * (e.g. a game engine), decide which one should report crashes. The in-process handler
 * forwards each crash to the signal handlers (POSIX) or unhandled-exception filter
 * (Windows) that were installed before it, so registering Crash Reporting after the
 * engine installs its handler lets both see the crash. A handler installed after the
 * SDK's may replace it.
 */
typedef struct dd_crash_reporting_config dd_crash_reporting_config_t;

/**
 * Creates a new Crash Reporting config with default settings. You MUST call
 * dd_crash_reporting_config_destroy() when finished with the config.
 */
DATADOG_API dd_crash_reporting_config_t* dd_crash_reporting_config_create(void);

/**
 * Frees all memory allocated for the given config. A Crash Reporting feature
 * initialized from this config is unaffected. Has no effect if `config` is NULL.
 */
DATADOG_API void dd_crash_reporting_config_destroy(dd_crash_reporting_config_t* config);

/**
 * Allows the SDK to select `handler` when the feature is registered. See
 * dd_crash_reporting_config_t for how the SDK selects among enabled handlers.
 *
 * Returns true if `handler` is compiled into this SDK build and is now enabled. Returns
 * false, leaving the config unchanged, if `config` is NULL, if `handler` is
 * DD_CRASH_HANDLER_NONE or an invalid value, or if `handler` isn't compiled into this
 * SDK build (see dd_crash_handler_t for which DD_CRASH_MODE includes it).
 */
DATADOG_API bool dd_crash_reporting_config_enable_handler(
    dd_crash_reporting_config_t* config, dd_crash_handler_t handler
);

/**
 * Sets the path to the `crashpad_handler` executable, overriding the default path.
 *
 * By default, the SDK looks for a file named `crashpad_handler` (POSIX) or
 * `crashpad_handler.exe` (Windows) in the same directory as your application's
 * executable. Supply the full path if you deploy it elsewhere. If no file exists at the
 * resulting path, the SDK doesn't select DD_CRASH_HANDLER_CRASHPAD.
 *
 * Only DD_CRASH_HANDLER_CRASHPAD uses this value. Both NULL and "" restore the default
 * path.
 */
DATADOG_API void dd_crash_reporting_config_set_handler_exe_path(
    dd_crash_reporting_config_t* config, const char* value
);

// === Crash Reporting feature interface ===

// You must register Crash Reporting as a feature after calling dd_core_create() and
// before calling dd_core_start().

/**
 * Interface to the Datadog SDK's Crash Reporting feature. Use dd_crash_reporting_init()
 * to register the feature with the core. You MUST call dd_crash_reporting_destroy()
 * when done.
 */
typedef struct dd_crash_reporting dd_crash_reporting_t;

/**
 * Registers the Crash Reporting feature with the core of the Datadog SDK. MUST be
 * matched with a call to dd_crash_reporting_destroy().
 *
 * If `config` is NULL, the default configuration values will be used. Otherwise, the
 * feature keeps its own copy of the configuration, so the caller may destroy `config`
 * as soon as this call returns.
 */
DATADOG_API dd_crash_reporting_t* dd_crash_reporting_init(
    dd_core_t* core, const dd_crash_reporting_config_t* config
);

/**
 * Returns the crash handler that was selected the first time Crash Reporting was
 * registered in this process, and whether it's active. Only one crash handler can be
 * installed per process, so the status is the same for every `crash_reporting` value,
 * including NULL (as returned when registration fails, and by every call to
 * dd_crash_reporting_init() after the first).
 *
 * Before Crash Reporting is first registered, returns `{DD_CRASH_HANDLER_NONE, false}`.
 * Safe to call from any thread.
 */
DATADOG_API dd_crash_handler_status_t
dd_crash_reporting_get_handler_status(const dd_crash_reporting_t* crash_reporting);

/**
 * Frees all memory allocated for the Crash Reporting feature.
 */
DATADOG_API void dd_crash_reporting_destroy(dd_crash_reporting_t* crash_reporting);

#ifdef __cplusplus
}
#endif

#endif  // DATADOG_INCLUDE_CRASH_REPORTING_H
