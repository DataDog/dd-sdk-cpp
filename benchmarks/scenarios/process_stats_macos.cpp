// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <mach/mach.h>
#include <sys/resource.h>

#include "scenarios/process_stats.hpp"

static std::optional<double> read_current_rss_bytes() {
  mach_task_basic_info_data_t info{};
  mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;

  // The task's own port is always valid; nothing to report
  if (task_info(
          mach_task_self(),
          MACH_TASK_BASIC_INFO,
          reinterpret_cast<task_info_t>(&info),
          &count
      ) != KERN_SUCCESS) {
    return std::nullopt;
  }
  return static_cast<double>(info.resident_size);
}

static std::optional<int64_t> count_threads() {
  thread_act_array_t threads = nullptr;
  mach_msg_type_number_t thread_count = 0;

  // The task's own port is always valid, so this only fails if the kernel can't
  // allocate the array; nothing to report
  if (task_threads(mach_task_self(), &threads, &thread_count) != KERN_SUCCESS) {
    return std::nullopt;
  }

  // task_threads gives the caller a send right to each thread's port and an array
  // allocated in its address space, both of which the caller must release
  for (mach_msg_type_number_t i = 0; i < thread_count; ++i) {
    mach_port_deallocate(mach_task_self(), threads[i]);
  }
  vm_deallocate(
      mach_task_self(),
      reinterpret_cast<vm_address_t>(threads),
      thread_count * sizeof(thread_act_t)
  );
  return static_cast<int64_t>(thread_count);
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

  // On macOS, unlike Linux, ru_maxrss is in bytes
  return ProcessStats{
      user_ns + system_ns,
      static_cast<double>(usage.ru_maxrss),
      *rss_bytes,
      *thread_count,
  };
}

}  // namespace datadog::scenarios
