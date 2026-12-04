// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <mach/mach.h>

#include <optional>

#include "datadog/impl/core/platform/memory_info_provider.hpp"

namespace datadog::platform {

// https://developer.apple.com/forums/thread/105088
std::optional<MemoryUsage> MemoryInfoProvider::Usage() const {
  // phys_footprint is what Xcode and Activity Monitor show, and what iOS reports; it
  // includes the compressed memory, which is the non-resident part
  task_vm_info_data_t info{};
  mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
  const kern_return_t result = task_info(
      mach_task_self(),
      TASK_VM_INFO,
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
      reinterpret_cast<task_info_t>(&info),
      &count
  );
  // Older kernels may fill in fewer fields than phys_footprint needs
  if (result != KERN_SUCCESS || count < TASK_VM_INFO_REV1_COUNT) {
    return std::nullopt;
  }
  MemoryUsage usage;
  usage.footprint_bytes = info.phys_footprint;
  usage.non_resident_bytes = info.compressed;
  return usage;
}

}  // namespace datadog::platform
