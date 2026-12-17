// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/core/platform/proc_status.hpp"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <system_error>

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

}  // namespace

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

}  // namespace datadog::platform
