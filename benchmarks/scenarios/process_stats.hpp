// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <cstdint>
#include <optional>

/**
 * Resource usage of the current process, measured with the operating system's own
 * accounting rather than any instrumentation inside the process. Each platform has its
 * own implementation, in process_stats_<platform>.cpp.
 */
namespace datadog::scenarios {

/**
 * The process's resource usage at the moment it's read.
 */
struct ProcessStats {
  /** CPU time spent by every thread since the process started, including threads that
   * are still running and threads that have exited, in user mode plus kernel mode, in
   * nanoseconds. Successive readings can be subtracted to measure a phase of the run.
   */
  double cpu_time_ns;

  /** The largest resident set size (on Windows, working set) the process has reached,
   * in bytes, as the OS reports it. On Linux, this can miss memory that was released
   * before the OS brought its peak up to date, so it can be lower than an earlier
   * reading of `rss_bytes`. */
  double peak_rss_bytes;

  /** The current resident set size (on Windows, working set), in bytes. */
  double rss_bytes;

  /** The number of threads currently running in the process. */
  int64_t thread_count;
};

/**
 * Reads the process's resource usage. On success, returns every value in ProcessStats.
 * On failure to read any of them, returns std::nullopt.
 */
std::optional<ProcessStats> ReadProcessStats();

}  // namespace datadog::scenarios
