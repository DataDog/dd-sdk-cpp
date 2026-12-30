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

#include <intrin.h>

#include <chrono>
#include <cstdint>
#include <thread>

#include "scenarios/process_stats.hpp"

// GetProcessTimes() only advances in steps of about 15.6 ms, too coarse to compare short
// runs. Count the process's cycles instead, and convert them with the frequency of the
// timestamp counter.
static double process_cpu_time_ns() {
  static const double cycles_per_ns = [] {
    const auto start = std::chrono::steady_clock::now();
    const uint64_t cycles = __rdtsc();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const uint64_t elapsed = __rdtsc() - cycles;
    const std::chrono::duration<double, std::nano> duration =
        std::chrono::steady_clock::now() - start;
    return static_cast<double>(elapsed) / duration.count();
  }();
  ULONG64 cycles = 0;
  QueryProcessCycleTime(GetCurrentProcess(), &cycles);
  return static_cast<double>(cycles) / cycles_per_ns;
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
      process_cpu_time_ns(),
      static_cast<double>(memory.PeakWorkingSetSize),
      static_cast<double>(memory.WorkingSetSize),
      *thread_count,
  };
}

}  // namespace datadog::scenarios
