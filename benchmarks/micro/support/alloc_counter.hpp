// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <benchmark/benchmark.h>

#include <cstdint>

/**
 * The benchmark binary replaces the global `operator new` and `operator delete` with
 * versions that count every allocation, on every thread, before passing the request on
 * to `malloc`. AllocCountingMemoryManager reports those counts to Google Benchmark.
 *
 * Only allocations made through `operator new` are counted, which covers standard
 * containers, `std::make_shared`, and so on. Direct calls to `malloc`, including those
 * that the SDK's dependencies make internally, are not.
 */
namespace datadog::bench {

/**
 * Reports the allocations made on every thread between Start() and Stop(). Google
 * Benchmark calls these around a separate run of each benchmark, after its timed run
 * and outside the benchmark's Setup and Teardown callbacks, and includes the results
 * in its JSON output as `allocs_per_iter` and `total_allocated_bytes`.
 */
class AllocCountingMemoryManager final : public benchmark::MemoryManager {
 public:
  void Start() override;
  void Stop(Result& result) override;

 private:
  uint64_t _start_count{0};
  uint64_t _start_bytes{0};
};

}  // namespace datadog::bench
