// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <benchmark/benchmark.h>

#include <string>

/**
 * Support for counting instructions with Callgrind, Valgrind's instruction-counting
 * tool. Run the benchmark binary with `valgrind --tool=callgrind --instr-atstart=no`,
 * so that Callgrind counts only the instructions inside each benchmark's loop.
 *
 * The markers that start and stop counting are client requests: short instruction
 * sequences that do nothing unless the process runs under Valgrind. When Valgrind's
 * headers aren't available at build time, they compile to nothing.
 */
#if defined(__has_include)
#if __has_include(<valgrind/callgrind.h>)
#include <valgrind/callgrind.h>
#define WITH_DATADOG_CALLGRIND 1
#endif
#endif

namespace datadog::bench {

/**
 * Returns true if the process is running under Valgrind. Always false when Valgrind's
 * headers weren't available at build time.
 */
inline bool IsRunningUnderValgrind() {
#ifdef WITH_DATADOG_CALLGRIND
  return RUNNING_ON_VALGRIND != 0;
#else
  return false;
#endif
}

/**
 * Makes Callgrind count the instructions in each benchmark's loop, on every thread, and
 * write them to a separate profile dump per benchmark. Google Benchmark calls these
 * hooks immediately before and after the loop, during a separate run of each benchmark
 * with the same number of iterations as its timed run.
 *
 * Callgrind names each dump `callgrind.out.<pid>.<n>`, numbering them in the order the
 * benchmarks run, and labels it with the benchmark's name and iteration count, e.g.
 * `Core.StartStop iterations=100`, in the dump's `desc:` field. Divide the dump's total
 * by the iteration count to get the instructions per iteration. The name excludes the
 * benchmark's arguments, so benchmarks that differ only in their arguments share a
 * label, and only their order tells them apart. Callgrind also writes its usual file at
 * exit, which holds nothing of interest, since nothing is counted between benchmarks.
 */
class CallgrindProfilerManager final : public benchmark::ProfilerManager {
 public:
  void AfterSetupStartWithState(const benchmark::State&) override {
#ifdef WITH_DATADOG_CALLGRIND
    CALLGRIND_ZERO_STATS;
    CALLGRIND_START_INSTRUMENTATION;
#endif
  }

  void BeforeTeardownStopWithState(const benchmark::State& state) override {
#ifdef WITH_DATADOG_CALLGRIND
    CALLGRIND_STOP_INSTRUMENTATION;

    // Build the label after counting has stopped, so that building it isn't counted
    const std::string label =
        state.name() + " iterations=" + std::to_string(state.max_iterations);
    CALLGRIND_DUMP_STATS_AT(label.c_str());
#else
    (void)state;
#endif
  }
};

}  // namespace datadog::bench
