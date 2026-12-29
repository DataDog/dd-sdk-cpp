// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "datadog/crash_reporting.hpp"

#include "datadog/impl/crash_reporting/crash_handler.hpp"
#include "datadog/impl/types/diagnostics.hpp"

#if WITH_DATADOG_CRASHPAD_CRASH_HANDLER
#include <filesystem>
#endif

namespace datadog::impl {

class IFilesystem;
class StoragePath;

/**
 * Returns whether `handler` is compiled into this SDK build, as determined by
 * DD_CRASH_MODE. CrashHandler::None is always available.
 */
bool IsCrashHandlerCompiled(CrashHandler handler);

#if WITH_DATADOG_CRASHPAD_CRASH_HANDLER
/**
 * Returns the default path to the `crashpad_handler` executable: `crashpad_handler`
 * (POSIX) or `crashpad_handler.exe` (Windows) in the directory that contains the
 * current process's executable. Returns an empty path if the executable path can't be
 * resolved.
 */
std::filesystem::path GetDefaultCrashpadHandlerPath();
#endif

/**
 * Result of looking for the `crashpad_handler` executable: the path that was checked
 * (UTF-8; empty if the default path couldn't be resolved), and whether a file exists
 * there.
 */
struct CrashpadHandlerLookup {
  std::string path;
  bool exists;
};

/**
 * Facts about the build and the running process that determine which crash handler can
 * be selected. Each check is called only if the handler it applies to is enabled.
 */
struct CrashHandlerEnvironment {
  bool is_inprocess_compiled;
  bool is_crashpad_compiled;

  /**
   * Looks for the `crashpad_handler` executable at `configured_exe_path` if non-empty,
   * or otherwise at GetDefaultCrashpadHandlerPath(). Always reports an empty path when
   * Crashpad isn't compiled in.
   */
  std::function<CrashpadHandlerLookup(std::string_view configured_exe_path)>
      find_crashpad_handler;

  /**
   * Returns whether the process runs in the macOS App Sandbox, which prevents it from
   * launching `crashpad_handler`. Always false on other platforms.
   */
  std::function<bool()> is_app_sandboxed;

  /**
   * Returns the environment of the current process and SDK build.
   */
  static CrashHandlerEnvironment GetCurrent();
};

/**
 * Selects the crash handler to install, given the set of handlers that the application
 * enabled (`enabled_handlers`, a mask built with CrashHandler_ToMask) and the
 * `crashpad_handler` path it configured (`configured_exe_path`, empty for the default).
 *
 * Selects CrashHandler::Crashpad if it's enabled, compiled, its executable exists, and
 * the process isn't sandboxed; otherwise CrashHandler::Inprocess if it's enabled and
 * compiled; otherwise CrashHandler::None. Logs why via `logger` when an enabled handler
 * can't be used: as a status message when falling back to the in-process handler, and
 * as a warning when no handler is selected.
 */
CrashHandler SelectCrashHandler(
    uint8_t enabled_handlers,
    std::string_view configured_exe_path,
    const CrashHandlerEnvironment& env,
    const DiagnosticLogger& logger
);

namespace CrashHandlerFactory {

/**
 * Constructs a new instance of the ICrashHandler implementation identified by
 * `handler`, using the factory functions declared in crash_handler.hpp. Returns null if
 * `handler` isn't compiled into this SDK build. CrashHandler::None yields the no-op
 * handler.
 */
std::unique_ptr<ICrashHandler> Create(CrashHandler handler);

}  // namespace CrashHandlerFactory

/**
 * Result of InitializeCrashHandler: a handler that's ready to be installed, along with
 * the status to report for it.
 */
struct InitializedCrashHandler {
  std::unique_ptr<ICrashHandler> handler;
  CrashHandlerStatus status;
};

/**
 * Creates the handler identified by `which` via `create`, then initializes it. Unlike
 * InitializeCrashHandlerOnce(), this has no process-global effects of its own, beyond
 * those of ICrashHandler::Initialize().
 *
 * Always returns a non-null handler: if `which` is CrashHandler::None, or if the
 * selected handler can't be created or fails to initialize, returns an initialized
 * no-op handler. The returned status is `{which, true}` if the selected handler
 * initialized successfully, and `{which, false}` otherwise.
 *
 * See InitializeCrashHandlerOnce() for a description of the remaining parameters.
 */
InitializedCrashHandler InitializeCrashHandler(
    CrashHandler which,
    const std::function<std::unique_ptr<ICrashHandler>(CrashHandler)>& create,
    const DiagnosticLogger& logger,
    IFilesystem& fs,
    const StoragePath& crash_storage_dir_path,
    std::string_view helper_exe_path,
    std::string_view upload_origin,
    std::string_view client_token
);

/**
 * On first call, selects a crash handler from `enabled_handlers` (see
 * SelectCrashHandler), then creates and initializes the process-global ICrashHandler
 * instance to be used by the CrashReporting feature, and records its status for
 * GetCrashHandlerStatus(). Returns a pointer to the handler, which remains alive for
 * the duration of the process.
 *
 * The first call always returns a valid handler: if no handler is selected, or if the
 * selected handler fails to initialize, the no-op handler is installed, so that crash
 * reports left by previous processes are still uploaded. All subsequent calls return
 * null, without selecting or initializing any handler.
 *
 * @param enabled_handlers Set of handlers that the application enabled, as a mask
 *  built with CrashHandler_ToMask.
 * @param logger Allows diagnostic messages to be emitted during initialization. Passed
 *  by value to ensure that the handler can not retain references to state owned by the
 *  Core. DiagnosticLogger wraps a std::function that is safe to call throughout the
 *  lifetime of the process: the handler MAY store the logger value and use it later.
 *  However, the handler MUST NOT use the logger during a crash, as it can not be
 *  assumed that the diagnostic-handler callback is async-signal-safe.
 * @param crash_storage_dir_path Path to the directory where this handler may store
 *  crash-related artifacts.
 * @param helper_exe_path Configured path to a helper executable that may be used by the
 *  crash handler, if any. Valid only for the scope of the function call.
 * @param upload_origin HTTP origin of the Datadog host that accepts data for this
 *  application, as determined by its configured site and/or custom endpoint.
 * @param client_token Client token value used to authorize uploads to that endpoint for
 *  this application.
 */
ICrashHandler* InitializeCrashHandlerOnce(
    uint8_t enabled_handlers,
    DiagnosticLogger logger,
    IFilesystem& fs,
    const StoragePath& crash_storage_dir_path,
    std::string_view helper_exe_path,
    std::string_view upload_origin,
    std::string_view client_token
);

/**
 * Returns the status recorded by the first call to InitializeCrashHandlerOnce(), or
 * `{CrashHandler::None, false}` if it hasn't been called. Safe to call from any thread.
 */
CrashHandlerStatus GetCrashHandlerStatus();

}  // namespace datadog::impl
