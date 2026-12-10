// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

/**
 * Support for counting instructions with Callgrind, Valgrind's instruction-counting
 * tool. Run the scenarios binary with `valgrind --tool=callgrind`, which counts the
 * instructions that every thread executes from the start of the process.
 *
 * The dump request is a client request: a short instruction sequence that does nothing
 * unless the process runs under Valgrind. When Valgrind's headers aren't available at
 * build time, it compiles to nothing.
 */
#if defined(__has_include)
#if __has_include(<valgrind/callgrind.h>)
#include <valgrind/callgrind.h>
#define WITH_DATADOG_CALLGRIND 1
#endif
#endif

namespace datadog::scenarios {

/**
 * Makes Callgrind write the instructions counted since the previous dump, on every
 * thread, to a new profile dump labeled `label`, and then reset its counts. Callgrind
 * names each dump `callgrind.out.<pid>.<n>`, and records `label` in its `desc:` field.
 * Does nothing unless the process runs under Valgrind.
 */
inline void DumpCallgrindStats(const char* label) {
#ifdef WITH_DATADOG_CALLGRIND
  CALLGRIND_DUMP_STATS_AT(label);
#else
  (void)label;
#endif
}

}  // namespace datadog::scenarios
