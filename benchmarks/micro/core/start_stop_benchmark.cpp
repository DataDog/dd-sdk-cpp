// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <benchmark/benchmark.h>

#include <memory>

#include "datadog/core.hpp"
#include "datadog/logging.hpp"

#include "micro/support/sdk_setup.hpp"

using namespace datadog;
using namespace datadog::bench;

// Storage directory and configuration shared by every iteration, created in the
// benchmark's Setup callback so that creating them isn't measured
struct StartStopConfig {
  TempDirectory storage_dir;
  CoreConfig config{MakeBenchmarkConfig(storage_dir.Path())};
};
static std::unique_ptr<StartStopConfig> s_config;

/**
 * Measures one SDK lifecycle: Core::Create(), registering Logging, creating a logger,
 * Start(), and Stop(). Stop() waits for the SDK threads to finish and join, so each
 * iteration includes all of the SDK's work. Every iteration reuses the same storage
 * directory.
 */
static void core_start_stop(benchmark::State& state) {
  for (auto _ : state) {
    auto core = Core::Create(s_config->config, TrackingConsent::Pending);
    auto logging = Logging::Register(core);
    auto logger = logging->CreateLogger();

    // The SDK failed to start; there's nothing to measure
    if (!core->Start()) {
      state.SkipWithError("Core::Start() failed");
      break;
    }
    core->Stop();
  }
}

BENCHMARK(core_start_stop)
    ->Name("Core.StartStop")
    ->Setup([](const benchmark::State&) {
      s_config = std::make_unique<StartStopConfig>();
    })
    ->Teardown([](const benchmark::State&) { s_config.reset(); })
    ->MeasureProcessCPUTime()
    ->Unit(benchmark::kMicrosecond);
