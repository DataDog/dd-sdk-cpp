// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <optional>
#include <string_view>

#include "datadog/impl/core/platform/memory_info_provider.hpp"

namespace datadog::platform {

/**
 * Parses the memory usage out of the contents of a /proc/<pid>/status file
 * (https://man7.org/linux/man-pages/man5/proc_pid_status.5.html), the way Android
 * vitals measures it (https://developer.android.com/google/play/vitals/memory-usage):
 *  - footprint is the anonymous resident memory (RssAnon) plus the swapped-out memory
 *    (VmSwap). File-backed pages (RssFile) are left out: the kernel drops and rereads
 *    them without swapping, so they would make the footprint fall under memory
 *    pressure. Shared memory (RssShmem) is left out too, as on Windows;
 *  - non-resident is VmSwap, which counts zram and zswap as well as disk swap.
 * Kernels before 4.5 have no RssAnon, so VmRSS replaces it. A missing VmSwap line
 * means that nothing is swapped out. Returns std::nullopt if neither RssAnon nor VmRSS
 * can be read, or if a value overflows.
 *
 * Used by the Linux MemoryInfoProvider; built on every platform, so that its tests
 * run everywhere.
 */
std::optional<MemoryUsage> ParseProcStatusMemory(std::string_view status);

}  // namespace datadog::platform
