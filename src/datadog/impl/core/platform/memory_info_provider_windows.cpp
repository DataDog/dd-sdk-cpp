// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <optional>

#include "datadog/impl/core/platform/memory_info_provider.hpp"
#include "datadog/impl/types/windows_headers.hpp"

// After windows.h
#include <psapi.h>

namespace datadog::platform {

// https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex
std::optional<MemoryUsage> MemoryInfoProvider::Usage() const {
  // PrivateUsage (commit charge) includes the pages that are paged out or compressed.
  // K32GetProcessMemoryInfo lives in kernel32, so no psapi.lib is needed
  PROCESS_MEMORY_COUNTERS_EX counters{};
  counters.cb = sizeof(counters);
  const BOOL read = K32GetProcessMemoryInfo(
      GetCurrentProcess(),
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
      reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
      sizeof(counters)
  );
  if (read == 0) {
    return std::nullopt;
  }
  MemoryUsage usage;
  usage.footprint_bytes = static_cast<uint64_t>(counters.PrivateUsage);
  return usage;
}

}  // namespace datadog::platform
