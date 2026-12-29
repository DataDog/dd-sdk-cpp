// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "datadog/api.hpp"
#include "datadog/core.hpp"

namespace datadog {

// Forward declarations
namespace impl {
class CrashReporting;
}  // namespace impl

/**
 * Identifies a crash handler implementation: the mechanism that detects crashes in the
 * application's process and records them for upload to Datadog.
 *
 * Which handlers are available depends on the CMake option DD_CRASH_MODE that the SDK
 * was built with. Modes are additive:
 *
 * | DD_CRASH_MODE | Inprocess | Crashpad |
 * |---------------|-----------|----------|
 * | noop          |           |          |
 * | inprocess     | yes       |          |
 * | crashpad      | yes       | yes      |
 *
 * The prebuilt packages published with each release are built with
 * DD_CRASH_MODE=crashpad, so they include both handlers, and ship the
 * `crashpad_handler` executable in bin/. The exception is the Linux libc++ package
 * built for Unreal Engine, which is built with DD_CRASH_MODE=inprocess.
 */
enum class CrashHandler : uint8_t {
  /**
   * No crash handler: crashes in the current process aren't reported. Crash reports
   * left behind by previous processes are still uploaded.
   */
  None,

  /**
   * In-process handler: captures the callstack of the crashing thread from a signal
   * handler (POSIX) or unhandled-exception filter (Windows) in the crashing process,
   * and uploads the report on the application's next launch.
   */
  Inprocess,

  /**
   * Crashpad handler: launches a `crashpad_handler` process alongside the application,
   * which captures a minidump of the crashing process and uploads it immediately. The
   * `crashpad_handler` executable must be deployed with the application.
   */
  Crashpad,
};

/**
 * Describes the crash handler that the Crash Reporting feature selected when it was
 * registered, as returned by CrashReporting::GetHandlerStatus().
 */
struct CrashHandlerStatus {
  /** The handler that was selected. */
  CrashHandler handler;

  /** Whether the selected handler initialized and is detecting crashes. */
  bool is_active;
};

/**
 * Configures the Crash Reporting feature.
 *
 * No crash handler is enabled by default: call EnableHandler() for each handler your
 * application can use. When the feature is registered, the SDK selects one of the
 * enabled handlers, in this order:
 *
 * 1. CrashHandler::Crashpad, if it's enabled, compiled into the SDK, and usable: the
 *    `crashpad_handler` executable exists (see SetHandlerExePath()), and, on macOS, the
 *    application isn't running in the App Sandbox, which prevents launching it.
 * 2. Otherwise, CrashHandler::Inprocess, if it's enabled and compiled into the SDK.
 * 3. Otherwise, CrashHandler::None.
 *
 * The SDK falls back from Crashpad to the in-process handler only if your application
 * enables both. It doesn't fall back if the selected handler is usable but then fails
 * to start: in that case, no handler is active. Use CrashReporting::GetHandlerStatus()
 * to find out which handler was selected and whether it's active.
 *
 * The SDK doesn't detect or disable crash handlers installed by other code. If your
 * application runs inside an engine or framework that installs its own crash handler
 * (e.g. a game engine), decide which one should report crashes. The in-process handler
 * forwards each crash to the signal handlers (POSIX) or unhandled-exception filter
 * (Windows) that were installed before it, so registering Crash Reporting after the
 * engine installs its handler lets both see the crash. A handler installed after the
 * SDK's may replace it.
 */
struct CrashReportingConfig {
  friend class CrashReporting;
  friend class impl::CrashReporting;

 private:
  std::string handler_exe_path;
  uint8_t enabled_handlers;

 public:
  /**
   * Initializes a new Crash Reporting configuration object with default values, which
   * enable no crash handler.
   */
  DATADOG_API CrashReportingConfig();

  // CrashReportingConfig is trivially destructible
  ~CrashReportingConfig() = default;

  // CrashReportingConfig is copyable and movable
  DATADOG_API CrashReportingConfig(const CrashReportingConfig&);
  DATADOG_API CrashReportingConfig& operator=(const CrashReportingConfig&);
  DATADOG_API CrashReportingConfig(CrashReportingConfig&&) noexcept;
  DATADOG_API CrashReportingConfig& operator=(CrashReportingConfig&&) noexcept;

  /**
   * Allows the SDK to select `handler` when the feature is registered. See
   * CrashReportingConfig for how the SDK selects among enabled handlers.
   *
   * Returns true if `handler` is compiled into this SDK build and is now enabled.
   * Returns false, leaving the config unchanged, if `handler` is CrashHandler::None or
   * isn't compiled into this SDK build (see CrashHandler for which DD_CRASH_MODE
   * includes it).
   */
  DATADOG_API bool EnableHandler(CrashHandler handler);

  /**
   * Sets the path to the `crashpad_handler` executable, overriding the default path.
   *
   * By default, the SDK looks for a file named `crashpad_handler` (POSIX) or
   * `crashpad_handler.exe` (Windows) in the same directory as your application's
   * executable. Supply the full path if you deploy it elsewhere. If no file exists at
   * the resulting path, the SDK doesn't select CrashHandler::Crashpad.
   *
   * Only CrashHandler::Crashpad uses this value. An empty value restores the default
   * path.
   */
  DATADOG_API CrashReportingConfig& SetHandlerExePath(std::string_view value);
};

/**
 * Interface to the Datadog SDK's Crash Reporting feature.
 */
class CrashReporting {
 private:
  struct PrivateCtorTag {};

 public:
  // Callers should use CrashReporting::Register
  explicit CrashReporting(PrivateCtorTag);
  explicit CrashReporting(
      std::shared_ptr<impl::CrashReporting>&& impl,
      DiagnosticHandler diagnostic_handler,
      DiagnosticLevel diagnostic_threshold,
      PrivateCtorTag
  );
  DATADOG_API ~CrashReporting();

 public:
  /**
   * Registers the Crash Reporting feature with the core of the Datadog SDK.
   *
   * You MUST call this function after creating the Core and before calling
   * Core::Start().
   */
  DATADOG_API static std::shared_ptr<CrashReporting> Register(
      const std::shared_ptr<class Core>& core,
      const CrashReportingConfig& config = CrashReportingConfig()
  );

  /**
   * Returns the crash handler that was selected the first time Crash Reporting was
   * registered in this process, and whether it's active. Only one crash handler can be
   * installed per process, so every CrashReporting instance returns the same status,
   * including instances returned from later calls to Register().
   *
   * Before Crash Reporting is first registered, returns `{CrashHandler::None, false}`.
   * Safe to call from any thread.
   */
  DATADOG_API CrashHandlerStatus GetHandlerStatus() const;

 private:
  // Forbid copying/moving: we use std::shared_ptr<CrashReporting> at the API boundary
  CrashReporting(const CrashReporting&) = delete;
  CrashReporting& operator=(const CrashReporting&) = delete;
  CrashReporting(CrashReporting&&) = delete;
  CrashReporting& operator=(CrashReporting&&) = delete;

  std::shared_ptr<impl::CrashReporting> _impl;
  DiagnosticHandler _diagnostic_handler;
  DiagnosticLevel _diagnostic_threshold;
};

}  // namespace datadog
