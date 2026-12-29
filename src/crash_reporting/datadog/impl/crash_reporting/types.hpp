// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <cstdint>
#include <optional>

#include "datadog/crash_reporting.h"
#include "datadog/crash_reporting.hpp"

namespace datadog {

/**
 * Converts a C API crash handler value to its C++ equivalent. Returns nullopt if
 * `value` isn't a valid dd_crash_handler_t.
 */
inline std::optional<CrashHandler> CrashHandler_FromC(dd_crash_handler_t value) {
  static_assert(static_cast<int>(CrashHandler::None) == DD_CRASH_HANDLER_NONE);
  static_assert(
      static_cast<int>(CrashHandler::Inprocess) == DD_CRASH_HANDLER_INPROCESS
  );
  static_assert(static_cast<int>(CrashHandler::Crashpad) == DD_CRASH_HANDLER_CRASHPAD);
  switch (value) {
    case DD_CRASH_HANDLER_NONE:
    case DD_CRASH_HANDLER_INPROCESS:
    case DD_CRASH_HANDLER_CRASHPAD:
      return static_cast<CrashHandler>(value);
    default:
      return std::nullopt;
  }
}

inline dd_crash_handler_t CrashHandler_ToC(CrashHandler value) {
  return static_cast<dd_crash_handler_t>(value);
}

inline const char* CrashHandler_ToString(CrashHandler value) {
  switch (value) {
    case CrashHandler::None:
      return "None";
    case CrashHandler::Inprocess:
      return "Inprocess";
    case CrashHandler::Crashpad:
      return "Crashpad";
    default:
      return "";
  }
}

namespace impl {

/**
 * Returns the bit that represents `handler` in a set of enabled crash handlers, as
 * stored in `CrashReportingConfig::enabled_handlers`.
 */
inline uint8_t CrashHandler_ToMask(CrashHandler handler) {
  return static_cast<uint8_t>(1U << static_cast<uint8_t>(handler));
}

}  // namespace impl

}  // namespace datadog
