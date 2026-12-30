// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

// Benchmarks of the periodic work of timeseries collection. Each pipeline takes one
// sample per second, and writes one event per 120 samples.

#include <benchmark/benchmark.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string_view>
#include <thread>
#include <vector>

#include "datadog/rum.hpp"
#include "datadog/uuid.hpp"

#include "datadog/impl/core/platform/clock.hpp"
#include "datadog/impl/core/platform/cpu_info_provider.hpp"
#include "datadog/impl/core/platform/memory_info_provider.hpp"
#include "datadog/impl/rum/timeseries/configuration.hpp"
#include "datadog/impl/rum/timeseries/cpu_event_factory.hpp"
#include "datadog/impl/rum/timeseries/memory_event_factory.hpp"
#include "datadog/impl/rum/timeseries/pipeline_factory.hpp"
#include "datadog/impl/rum/timeseries/session_registry.hpp"
#include "datadog/impl/types/diagnostics.hpp"

#include "support/context.hpp"

using namespace datadog;

static impl::TimeseriesBoundSession make_session() {
  return impl::TimeseriesBoundSession(
      *UUID::Parse("a991ca10-4004-4004-4004-beefbeefbeef"),
      *UUID::Parse("5e551017-4114-4114-4114-beeeefbeeeef"),
      impl::RumSessionType::User,
      impl::RumSessionPrecondition::UserAppLaunch,
      100.0F,
      Timestamp::max()
  );
}

/**
 * Measures one Pipeline::Execute(): reading the process's CPU time or memory usage from
 * the operating system, and buffering it. Full buffers are discarded, so encoding is
 * excluded. Runs hot, so a real sample, taken after a second of sleep, costs more.
 */
static void rum_timeseries_sample(benchmark::State& state, TimeseriesType type) {
  const auto clock = platform::Clock::Init();
  const platform::CpuInfoProvider cpu;
  const platform::MemoryInfoProvider memory;
  const impl::PipelineFactory factory(
      {type},
      impl::InternalTimeseriesConfiguration{},
      *clock,
      cpu,
      memory,
      std::make_shared<impl::CollectedTimeseriesSessionRegistry>(),
      [](const impl::ContextThreadFunc&) { return true; },
      impl::DiagnosticLogger()
  );
  const auto pipelines = factory.Create(make_session());

  // Idle threads, standing in for those of a large application: some platforms visit
  // every thread to compute the process's CPU time
  std::mutex mutex;
  std::condition_variable cv;
  bool done = false;
  std::vector<std::thread> threads;
  for (int64_t i = 0; i < state.range(0); ++i) {
    threads.emplace_back([&] {
      std::unique_lock lock(mutex);
      cv.wait(lock, [&] { return done; });
    });
  }
  for (auto _ : state) {
    pipelines.front()->Execute();
  }
  {
    std::lock_guard lock(mutex);
    done = true;
  }
  cv.notify_all();
  for (std::thread& thread : threads) {
    thread.join();
  }
}

/**
 * Measures encoding one event of 120 samples, which happens on the context thread every
 * two minutes. The `encoded_bytes` counter is the size of the event.
 */
template <typename Factory, typename T>
static void encode_event(benchmark::State& state, T (*make_value)(size_t)) {
  const impl::CoreContext ctx = MOCK_CONTEXT;
  const impl::TimeseriesBoundSession session = make_session();
  std::vector<impl::DataPoint<T>> points;
  const size_t sample_count = impl::InternalTimeseriesConfiguration{}.buffer_size;
  for (size_t i = 0; i < sample_count; ++i) {
    points.push_back(
        {Timestamp{std::chrono::seconds(1700000000 + i)}, make_value(i)}
    );
  }
  Factory factory;
  size_t size = 0;
  for (auto _ : state) {
    const std::optional<std::string_view> json = factory.Encode(ctx, session, points);
    size = json ? json->size() : 0;
  }
  state.counters["encoded_bytes"] = static_cast<double>(size);
}

static void rum_timeseries_encode_cpu(benchmark::State& state) {
  encode_event<impl::CpuEventFactory, double>(state, [](size_t i) {
    return 100.0 / (3.0 + static_cast<double>(i));
  });
}

static void rum_timeseries_encode_memory(benchmark::State& state) {
  encode_event<impl::MemoryEventFactory, platform::MemoryUsage>(state, [](size_t i) {
    return platform::MemoryUsage{(200ULL << 20) + i * 16384, i * 16384};
  });
}

BENCHMARK_CAPTURE(rum_timeseries_sample, cpu, TimeseriesType::Cpu)
    ->Name("Rum.Timeseries.SampleCpu")
    ->ArgName("extra_threads")
    ->Arg(0)
    ->Arg(128);
BENCHMARK_CAPTURE(rum_timeseries_sample, memory, TimeseriesType::Memory)
    ->Name("Rum.Timeseries.SampleMemory")
    ->ArgName("extra_threads")
    ->Arg(0)
    ->Arg(128);
BENCHMARK(rum_timeseries_encode_cpu)->Name("Rum.Timeseries.EncodeCpuEvent");
BENCHMARK(rum_timeseries_encode_memory)->Name("Rum.Timeseries.EncodeMemoryEvent");
