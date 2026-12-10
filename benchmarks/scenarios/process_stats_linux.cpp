// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <sys/resource.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <system_error>

#include "scenarios/process_stats.hpp"

static std::optional<double> read_current_rss_bytes() {
  // /proc/self/statm lists sizes in pages: total program size, then resident set size
  std::ifstream statm("/proc/self/statm");
  int64_t total_pages = 0;
  int64_t resident_pages = 0;

  // procfs isn't mounted; nothing to report
  if (!(statm >> total_pages >> resident_pages)) {
    return std::nullopt;
  }
  return static_cast<double>(resident_pages) *
         static_cast<double>(sysconf(_SC_PAGESIZE));
}

static std::optional<int64_t> count_threads() {
  // Linux lists each of a process's threads as a subdirectory of /proc/self/task
  std::error_code ec;
  std::filesystem::directory_iterator it("/proc/self/task", ec);

  // procfs isn't mounted; nothing to report
  if (ec) {
    return std::nullopt;
  }

  int64_t thread_count = 0;
  for (; it != std::filesystem::directory_iterator(); it.increment(ec)) {
    // The directory couldn't be read to the end, so the count would be wrong
    if (ec) {
      return std::nullopt;
    }
    ++thread_count;
  }
  return thread_count;
}

namespace datadog::scenarios {

std::optional<ProcessStats> ReadProcessStats() {
  struct rusage usage{};

  // getrusage only fails for an invalid argument; nothing to report
  if (getrusage(RUSAGE_SELF, &usage) != 0) {
    return std::nullopt;
  }

  const double user_ns = static_cast<double>(usage.ru_utime.tv_sec) * 1e9 +
                         static_cast<double>(usage.ru_utime.tv_usec) * 1e3;
  const double system_ns = static_cast<double>(usage.ru_stime.tv_sec) * 1e9 +
                           static_cast<double>(usage.ru_stime.tv_usec) * 1e3;
  const auto rss_bytes = read_current_rss_bytes();
  const auto thread_count = count_threads();

  // The current resident set size or the thread count couldn't be read; nothing to
  // report
  if (!rss_bytes || !thread_count) {
    return std::nullopt;
  }

  // On Linux, unlike macOS, ru_maxrss is in kilobytes
  return ProcessStats{
      user_ns + system_ns,
      static_cast<double>(usage.ru_maxrss) * 1024.0,
      *rss_bytes,
      *thread_count,
  };
}

}  // namespace datadog::scenarios
