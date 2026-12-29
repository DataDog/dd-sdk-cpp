// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "datadog/network_instrumentation.hpp"

#include "datadog/impl/core/tracing/network_adapter_state.hpp"
#include "datadog/impl/core/tracing/span_id_generator.hpp"
#include "datadog/impl/core/tracing/trace_id_generator.hpp"
#include "datadog/impl/types/diagnostics.hpp"
#include "datadog/impl/types/tracing/sampling_decision_provider.hpp"

namespace datadog::impl {

class NetworkAdapter {
 public:
  using RequestTrace = datadog::RequestTrace;

  NetworkAdapter(
      TraceInjectionPolicy policy,
      float sample_rate,
      std::optional<FirstPartyHosts> first_party_hosts,
      std::optional<FirstPartyHosts> custom_first_party_hosts,
      std::weak_ptr<NetworkAdapterState> state,
      DiagnosticLogger logger,
      std::shared_ptr<ITraceIDGenerator> trace_id_generator,
      std::shared_ptr<ISpanIDGenerator> span_id_generator
  );

  std::optional<RequestTrace> TraceForUrl(std::string_view url);

  RequestTrace TraceForHostname(std::string_view hostname);

 private:
  static constexpr std::string_view RUM_ORIGIN = "rum";

  const TraceInjectionPolicy _policy;
  const float _sample_rate;
  const std::optional<FirstPartyHosts> _first_party_hosts;
  const std::optional<FirstPartyHosts> _custom_first_party_hosts;
  const std::weak_ptr<NetworkAdapterState> _state;
  const DiagnosticLogger _logger;
  const std::shared_ptr<ITraceIDGenerator> _trace_id_generator;
  const std::shared_ptr<ISpanIDGenerator> _span_id_generator;

  /**
   * Caches the session ID and the sampler used for the adapter tracing.
   *
   * Caching the sampler avoids creating a new one combining the session
   * and trace sampling rates on every request. A reference to this cache
   * must be passed when obtaining a snapshot from `NetworkAdapterState::GetSnapshot()`.
   *
   * @important: This object should only be read and modified by `NetworkAdapterState`
   * as described above, while its mutex is locked. This is done automatically by
   * `NetworkAdapterState::GetSnapshot()`. No method in `NetworkAdapter` should
   * read or write this object, otherwise data races may occur.
   */
  NetworkAdapterState::CachedSampler _cached_sampler;
};

}  // namespace datadog::impl
