// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/crash_reporting.hpp"

#include "datadog/core.hpp"

#include "datadog/impl/core/core.hpp"
#include "datadog/impl/core/feature.hpp"
#include "datadog/impl/crash_reporting/crash_handler_init.hpp"
#include "datadog/impl/crash_reporting/crash_reporting.hpp"
#include "datadog/impl/crash_reporting/types.hpp"

namespace datadog {

CrashReportingConfig::CrashReportingConfig() : enabled_handlers(0) {}

CrashReportingConfig::CrashReportingConfig(const CrashReportingConfig&) = default;
CrashReportingConfig& CrashReportingConfig::operator=(const CrashReportingConfig&) =
    default;
CrashReportingConfig::CrashReportingConfig(CrashReportingConfig&&) noexcept = default;
CrashReportingConfig& CrashReportingConfig::operator=(CrashReportingConfig&&) noexcept =
    default;

bool CrashReportingConfig::EnableHandler(CrashHandler handler) {
  // Only handlers compiled into this build can be enabled; None isn't a handler that
  // can be selected
  if (handler == CrashHandler::None || !impl::IsCrashHandlerCompiled(handler)) {
    return false;
  }
  enabled_handlers |= impl::CrashHandler_ToMask(handler);
  return true;
}

CrashReportingConfig& CrashReportingConfig::SetHandlerExePath(std::string_view value) {
  handler_exe_path = value;
  return *this;
}

CrashReporting::CrashReporting(CrashReporting::PrivateCtorTag)
    : _impl(nullptr),
      _diagnostic_handler(nullptr),
      _diagnostic_threshold(DiagnosticLevel::Error) {}

CrashReporting::CrashReporting(
    std::shared_ptr<impl::CrashReporting>&& impl,
    DiagnosticHandler diagnostic_handler,
    DiagnosticLevel diagnostic_threshold,
    CrashReporting::PrivateCtorTag
)
    : _impl(std::move(impl)),
      _diagnostic_handler(std::move(diagnostic_handler)),
      _diagnostic_threshold(diagnostic_threshold) {
  // The C++ crash reporting API doesn't currently emit any diagnostic messages, but
  // storing these values ensures that we can do so in the future without ABI changes
  (void)_diagnostic_handler;
  (void)_diagnostic_threshold;
}

CrashReporting::~CrashReporting() = default;

std::shared_ptr<CrashReporting> CrashReporting::Register(
    const std::shared_ptr<Core>& core, const CrashReportingConfig& config
) {
  // Return a no-op CrashReporting interface if called without a valid core
  if (!core || !core->_impl) {
    return std::make_shared<CrashReporting>(CrashReporting::PrivateCtorTag{});
  }

  // Create and register the feature, returning a no-op CrashReporting interface on
  // failure
  auto crash_reporting_impl = impl::CrashReporting::CreateAndRegister(
      *core->_impl,
      config,
      impl::DiagnosticLogger{core->_diagnostic_handler, core->_diagnostic_threshold}
  );
  if (!crash_reporting_impl) {
    return std::make_shared<CrashReporting>(CrashReporting::PrivateCtorTag{});
  }

  // Initialize and return the API object that represents our user-facing interface
  // for the crash reporting feature
  return std::make_shared<CrashReporting>(
      std::move(crash_reporting_impl),
      core->_diagnostic_handler,
      core->_diagnostic_threshold,
      CrashReporting::PrivateCtorTag{}
  );
}

// Status is process-wide, but the API exposes it per instance so that it's queried from
// the handle returned by Register()
// NOLINTNEXTLINE(readability-convert-member-functions-to-static)
CrashHandlerStatus CrashReporting::GetHandlerStatus() const {
  return impl::CrashReporting::GetHandlerStatus();
}

}  // namespace datadog
