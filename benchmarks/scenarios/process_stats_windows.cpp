// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// clang-format off
#include <windows.h>
#include <psapi.h>     // GetProcessMemoryInfo; must follow windows.h
#include <tlhelp32.h>  // CreateToolhelp32Snapshot; must follow windows.h
// clang-format on

#include "scenarios/process_stats.hpp"

// Converts a FILETIME, which counts 100-nanosecond intervals, to nanoseconds
static double filetime_to_ns(const FILETIME& time) {
  ULARGE_INTEGER value;
  value.LowPart = time.dwLowDateTime;
  value.HighPart = time.dwHighDateTime;
  return static_cast<double>(value.QuadPart) * 100.0;
}

static std::optional<int64_t> count_threads() {
  // A snapshot of threads includes every thread in the system, so count only those
  // that belong to this process
  const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);

  // The snapshot couldn't be taken, e.g. for lack of memory; nothing to report
  if (snapshot == INVALID_HANDLE_VALUE) {
    return std::nullopt;
  }

  const DWORD process_id = GetCurrentProcessId();
  int64_t thread_count = 0;
  THREADENTRY32 entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL found = Thread32First(snapshot, &entry); found;
       found = Thread32Next(snapshot, &entry)) {
    if (entry.th32OwnerProcessID == process_id) {
      ++thread_count;
    }
  }
  CloseHandle(snapshot);
  return thread_count;
}

namespace datadog::scenarios {

std::optional<ProcessStats> ReadProcessStats() {
  const HANDLE process = GetCurrentProcess();

  // The kernel and user times include every thread, including those that have exited
  FILETIME creation_time;
  FILETIME exit_time;
  FILETIME kernel_time;
  FILETIME user_time;
  if (!GetProcessTimes(process, &creation_time, &exit_time, &kernel_time, &user_time)) {
    // The handle to the current process is always valid; nothing to report
    return std::nullopt;
  }

  // Windows calls the resident set the working set
  PROCESS_MEMORY_COUNTERS memory{};
  if (!GetProcessMemoryInfo(process, &memory, sizeof(memory))) {
    // The handle to the current process is always valid; nothing to report
    return std::nullopt;
  }

  const auto thread_count = count_threads();

  // The threads couldn't be counted; nothing to report
  if (!thread_count) {
    return std::nullopt;
  }

  return ProcessStats{
      filetime_to_ns(kernel_time) + filetime_to_ns(user_time),
      static_cast<double>(memory.PeakWorkingSetSize),
      static_cast<double>(memory.WorkingSetSize),
      *thread_count,
  };
}

}  // namespace datadog::scenarios
