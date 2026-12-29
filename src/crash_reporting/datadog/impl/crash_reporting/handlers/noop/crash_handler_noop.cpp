// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/crash_reporting/crash_handler.hpp"
#include "datadog/impl/types/diagnostics.hpp"

namespace datadog::impl {

/**
 * Crash handler implementation that detects no crashes. It's installed when the
 * application enables no crash handler (or none that's compiled into this build), or
 * when the selected handler fails to initialize.
 *
 * The Crash Reporting feature still operates normally with this handler: it uploads
 * crash reports left behind by previous processes, but crashes in the current process
 * go unreported.
 */
class NoopCrashHandler final : public ICrashHandler {
 public:
  NoopCrashHandler() = default;

  /**
   * Initializes the no-op crash handler implementation, doing nothing and
   * unconditionally returning true. Handler selection logs why no crash handler is
   * active, so this logs nothing.
   */
  bool Initialize(
      DiagnosticLogger logger,
      IFilesystem& fs,
      const StoragePath& crash_storage_dir_path,
      std::string_view helper_exe_path,
      std::string_view upload_origin,
      std::string_view client_token
  ) override {
    (void)logger;
    (void)fs;
    (void)crash_storage_dir_path;
    (void)helper_exe_path;
    (void)upload_origin;
    (void)client_token;
    return true;
  }

  void SetCrashContext(IFilesystem&, const CrashContext&) override {}
};

std::unique_ptr<ICrashHandler> CrashHandlerFactory::CreateNoop() {
  // Return an ICrashHandler implementation that will do nothing
  return std::make_unique<NoopCrashHandler>();
}

}  // namespace datadog::impl
