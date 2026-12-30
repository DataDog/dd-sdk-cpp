// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#include <array>
#include <cstddef>
#include <optional>
#include <string>

#include "datadog/impl/core/platform/memory_info_provider.hpp"
#include "datadog/impl/core/platform/proc_status.hpp"

namespace datadog::platform {

namespace {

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

// https://man7.org/linux/man-pages/man5/proc_pid_status.5.html
std::optional<MemoryUsage> MemoryInfoProvider::Usage() const {
  // Opened on every call: a descriptor kept open would point at the parent process
  // after fork()
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
  const int fd = open("/proc/self/status", O_RDONLY | O_CLOEXEC);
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
