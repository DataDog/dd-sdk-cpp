// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "datadog/impl/core/platform/memory_info_provider.hpp"

namespace datadog::platform {

namespace {

/**
 * Returns the value in bytes of the `<key>:   <number> kB` line of a
 * /proc/<pid>/status file, or std::nullopt if the line is missing or malformed.
 */
std::optional<uint64_t> ReadKibField(std::string_view status, std::string_view key) {
  size_t pos = 0;
  while (pos < status.size()) {
    size_t end = status.find('\n', pos);
    if (end == std::string_view::npos) {
      end = status.size();
    }
    std::string_view line = status.substr(pos, end - pos);
    pos = end + 1;
    if (line.size() <= key.size() || line.substr(0, key.size()) != key ||
        line[key.size()] != ':') {
      continue;
    }

    line.remove_prefix(key.size() + 1);
    const size_t first_digit = line.find_first_not_of(" \t");
    if (first_digit == std::string_view::npos) {
      return std::nullopt;
    }
    line.remove_prefix(first_digit);
    uint64_t kib = 0;
    const auto [rest, error] =
        std::from_chars(line.data(), line.data() + line.size(), kib);
    if (error != std::errc() ||
        std::string_view(rest, line.data() + line.size() - rest) != " kB") {
      return std::nullopt;
    }
    if (kib > std::numeric_limits<uint64_t>::max() / 1024) {
      return std::nullopt;
    }
    return kib * 1024;  // The kernel's "kB" is really KiB
  }
  return std::nullopt;
}

/**
 * Parses the memory usage out of the contents of a /proc status file, the way Android
 * vitals measures it (https://developer.android.com/google/play/vitals/memory-usage):
 *  - footprint is the anonymous resident memory (RssAnon) plus the swapped-out memory
 *    (VmSwap). File-backed pages (RssFile) are left out: the kernel drops and rereads
 *    them without swapping, so they would make the footprint fall under memory
 *    pressure. Shared memory (RssShmem) is left out too, as on Windows;
 *  - non-resident is VmSwap, which counts zram and zswap as well as disk swap.
 * Kernels before 4.5 have no RssAnon, so VmRSS replaces it. A missing VmSwap line
 * means that nothing is swapped out. Returns std::nullopt if neither RssAnon nor VmRSS
 * can be read.
 */
std::optional<MemoryUsage> ParseProcStatusMemory(std::string_view status) {
  std::optional<uint64_t> resident = ReadKibField(status, "RssAnon");
  if (!resident.has_value()) {
    resident = ReadKibField(status, "VmRSS");
  }
  if (!resident.has_value()) {
    return std::nullopt;
  }
  const uint64_t swap = ReadKibField(status, "VmSwap").value_or(0);
  if (swap > std::numeric_limits<uint64_t>::max() - *resident) {
    return std::nullopt;
  }
  MemoryUsage usage;
  usage.footprint_bytes = *resident + swap;
  usage.non_resident_bytes = swap;
  return usage;
}

/**
 * Reads the whole file, or returns std::nullopt on a read error. Read up to the end:
 * the Groups line comes before VmRSS and grows with the number of groups of the user,
 * so a fixed-size prefix could miss the memory fields.
 */
std::optional<std::string> ReadToEnd(int fd) {
  std::string content;
  std::array<char, 4096> chunk{};
  while (true) {
    const ssize_t n = read(fd, chunk.data(), chunk.size());
    if (n > 0) {
      content.append(chunk.data(), static_cast<size_t>(n));
    } else if (n == 0) {
      return content;
    } else if (errno != EINTR) {
      return std::nullopt;
    }
  }
}

}  // namespace

MemoryInfoProvider::MemoryInfoProvider(std::string status_path)
    : _status_path(std::move(status_path)) {}

// https://man7.org/linux/man-pages/man5/proc_pid_status.5.html
std::optional<MemoryUsage> MemoryInfoProvider::Usage() const {
  // Opened on every call: a descriptor kept open would point at the parent process
  // after fork()
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
  const int fd = open(_status_path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return std::nullopt;
  }
  const std::optional<std::string> status = ReadToEnd(fd);
  close(fd);
  if (!status.has_value()) {
    return std::nullopt;
  }
  return ParseProcStatusMemory(*status);
}

}  // namespace datadog::platform
