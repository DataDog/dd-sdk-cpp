// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/rum/timeseries/pipeline_factory.hpp"

#include <utility>

#include "datadog/impl/rum/timeseries/buffer.hpp"
#include "datadog/impl/rum/timeseries/cpu_event_factory.hpp"
#include "datadog/impl/rum/timeseries/cpu_reader.hpp"
#include "datadog/impl/rum/timeseries/memory_event_factory.hpp"
#include "datadog/impl/rum/timeseries/memory_reader.hpp"

namespace datadog::impl {

PipelineFactory::PipelineFactory(
    std::set<TimeseriesType> types,
    InternalTimeseriesConfiguration internal_config,
    const platform::IClock& clock,
    const platform::ICpuInfoProvider& cpu_info_provider,
    const platform::IMemoryInfoProvider& memory_info_provider,
    std::shared_ptr<CollectedTimeseriesSessionRegistry> collected_sessions_registry,
    RunOnContextThread run_on_context_thread,
    DiagnosticLogger logger
)
    : _types(std::move(types)),
      _internal_config(internal_config),
      _clock(&clock),
      _cpu_info_provider(&cpu_info_provider),
      _memory_info_provider(&memory_info_provider),
      _collected_sessions_registry(std::move(collected_sessions_registry)),
      _run_on_context_thread(std::move(run_on_context_thread)),
      _logger(std::move(logger)) {}

std::vector<std::shared_ptr<IPipeline>> PipelineFactory::Create(
    const TimeseriesBoundSession& session
) const {
  // The collector only passes sampled sessions, which have an ID: this is a safeguard
  if (session.session_id == UUID::Zero) {
    return {};
  }

  std::vector<std::shared_ptr<IPipeline>> pipelines;
  pipelines.reserve(_types.size());
  for (const TimeseriesType type : _types) {
    std::shared_ptr<IPipeline> pipeline;
    switch (type) {
      case TimeseriesType::Cpu:
        pipeline = CreateCpuPipeline(session);
        break;
      case TimeseriesType::Memory:
        pipeline = CreateMemoryPipeline(session);
        break;
    }
    // Never null today: both helpers return Pipeline<T>::Create(), which allocates with
    // new. The collector would dereference a null pipeline
    DATADOG_ASSERT(pipeline != nullptr, "timeseries pipeline creation returned null");
    if (pipeline != nullptr) {
      pipelines.push_back(std::move(pipeline));
    }
  }
  return pipelines;
}

std::shared_ptr<IPipeline> PipelineFactory::CreateCpuPipeline(
    const TimeseriesBoundSession& session
) const {
  // The reader also uses the interval to detect gaps between samples
  return Pipeline<double>::Create(
      session,
      std::make_unique<CpuReader>(
          *_clock, _internal_config.sampling_interval, *_cpu_info_provider
      ),
      std::make_unique<CpuEventFactory>(),
      Buffer<double>(_internal_config.buffer_size),
      _collected_sessions_registry,
      _run_on_context_thread,
      _logger
  );
}

std::shared_ptr<IPipeline> PipelineFactory::CreateMemoryPipeline(
    const TimeseriesBoundSession& session
) const {
  return Pipeline<platform::MemoryUsage>::Create(
      session,
      std::make_unique<MemoryReader>(
          *_clock, _internal_config.sampling_interval, *_memory_info_provider
      ),
      std::make_unique<MemoryEventFactory>(),
      Buffer<platform::MemoryUsage>(_internal_config.buffer_size),
      _collected_sessions_registry,
      _run_on_context_thread,
      _logger
  );
}

}  // namespace datadog::impl
