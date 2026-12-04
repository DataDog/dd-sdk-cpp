// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <benchmark/benchmark.h>

#include "micro/support/alloc_counter.hpp"
#include "micro/support/callgrind.hpp"

// The benchmarks are only meaningful in an optimized build. The top-level
// CMakeLists.txt rejects other build types at configure time; this catches a
// multi-config generator building an unoptimized config.
#ifdef WITH_DATADOG_BENCHMARKS_UNOPTIMIZED
#error "Benchmarks must be built in the Release or RelWithDebInfo configuration"
#endif

using datadog::bench::AllocCountingMemoryManager;
using datadog::bench::CallgrindProfilerManager;
using datadog::bench::IsRunningUnderValgrind;

// Equivalent to BENCHMARK_MAIN(), plus registration of the managers that count
// allocations and instructions
int main(int argc, char** argv) {
  benchmark::Initialize(&argc, argv);
  if (benchmark::ReportUnrecognizedArguments(argc, argv)) {
    // Arguments that Google Benchmark didn't recognize have been printed to stderr;
    // don't run the benchmarks with options the caller didn't intend
    return 1;
  }

  AllocCountingMemoryManager memory_manager;
  benchmark::RegisterMemoryManager(&memory_manager);

  // A registered profiler manager costs an extra run of every benchmark, so only
  // register it when Callgrind could use it
  CallgrindProfilerManager profiler_manager;
  if (IsRunningUnderValgrind()) {
    benchmark::RegisterProfilerManager(&profiler_manager);
  }

  benchmark::RunSpecifiedBenchmarks();

  benchmark::RegisterMemoryManager(nullptr);
  benchmark::RegisterProfilerManager(nullptr);
  benchmark::Shutdown();
  return 0;
}
