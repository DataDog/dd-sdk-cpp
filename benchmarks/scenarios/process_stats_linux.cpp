// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <sys/resource.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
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

static std::optional<double> read_peak_rss_bytes() {
  // getrusage's ru_maxrss isn't usable here: Linux preserves it across execve, so a
  // process started by a larger one, such as the Python script that runs the scenarios,
  // reports its parent's peak until its own exceeds it. VmHWM ("high water mark") in
  // /proc/self/status is the peak of the process's address space, which execve
  // replaces, so it covers only this program. Its line looks like "VmHWM:   1234 kB".
  std::ifstream status("/proc/self/status");
  const std::string_view prefix = "VmHWM:";
  std::string line;
  while (std::getline(status, line)) {
    if (line.compare(0, prefix.size(), prefix) != 0) {
      continue;
    }

    std::istringstream fields(line.substr(prefix.size()));
    int64_t peak_kb = 0;
    std::string unit;

    // The line isn't a size in kilobytes; unable to parse
    if (!(fields >> peak_kb >> unit) || unit != "kB") {
      return std::nullopt;
    }
    return static_cast<double>(peak_kb) * 1024.0;
  }

  // procfs isn't mounted, or the kernel doesn't report VmHWM; nothing to report
  return std::nullopt;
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
  const auto peak_rss_bytes = read_peak_rss_bytes();
  const auto rss_bytes = read_current_rss_bytes();
  const auto thread_count = count_threads();

  // The peak or current resident set size, or the thread count, couldn't be read;
  // nothing to report
  if (!peak_rss_bytes || !rss_bytes || !thread_count) {
    return std::nullopt;
  }

  return ProcessStats{
      user_ns + system_ns,
      *peak_rss_bytes,
      *rss_bytes,
      *thread_count,
  };
}

}  // namespace datadog::scenarios
