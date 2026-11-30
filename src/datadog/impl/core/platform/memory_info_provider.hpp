// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <cstdint>
#include <optional>
#ifdef __linux__
#include <string>
#endif

namespace datadog::platform {

/** Memory charged to the current process, as reported by the operating system. */
struct MemoryUsage final {
  /**
   * Memory charged to the process, including pages the system has compressed or
   * swapped out to reclaim space.
   */
  uint64_t footprint_bytes = 0;
  /**
   * Part of `footprint_bytes` that is compressed or swapped out, or std::nullopt if
   * the platform cannot tell. 0 means nothing is reclaimed, not that it is unknown.
   */
  std::optional<uint64_t> non_resident_bytes;
};

/**
 * Memory counters of the current process, read from the operating system. Usage() is
 * thread-safe, never throws, and returns std::nullopt if the value cannot be read.
 */
class IMemoryInfoProvider {
 public:
  IMemoryInfoProvider() = default;
  IMemoryInfoProvider(const IMemoryInfoProvider&) = default;
  IMemoryInfoProvider& operator=(const IMemoryInfoProvider&) = default;
  IMemoryInfoProvider(IMemoryInfoProvider&&) = default;
  IMemoryInfoProvider& operator=(IMemoryInfoProvider&&) = default;
  virtual ~IMemoryInfoProvider() = default;

  /** Returns the current memory usage of the process. */
  virtual std::optional<MemoryUsage> Usage() const = 0;
};

/**
 * The implementation for the platform the SDK runs on, defined in
 * memory_info_provider_<platform>.cpp:
 *  - Linux: RssAnon (VmRSS before kernel 4.5) + VmSwap from /proc/self/status, as
 *    Android vitals does; non-resident is VmSwap, 0 if the line is missing;
 *  - macOS: phys_footprint from task_info(TASK_VM_INFO); non-resident is the
 *    compressed memory, as on iOS;
 *  - Windows: PrivateUsage (commit charge); non-resident is not reported, since
 *    Windows has no cheap per-process figure for it.
 */
class MemoryInfoProvider final : public IMemoryInfoProvider {
 public:
  MemoryInfoProvider() = default;
#ifdef __linux__
  /**
   * Test-only: reads `status_path` instead of /proc/self/status. The parsing of the
   * status file stays private to memory_info_provider_linux.cpp, so the tests cover
   * its edge cases (missing RssAnon or VmSwap, malformed lines, a long Groups line)
   * through Usage(), with a crafted file. The SDK always uses the default constructor.
   */
  explicit MemoryInfoProvider(std::string status_path);
#endif

  std::optional<MemoryUsage> Usage() const override;

#ifdef __linux__
 private:
  std::string _status_path = "/proc/self/status";
#endif
};

}  // namespace datadog::platform
