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

#include "datadog/attribute.hpp"
#include "datadog/network_instrumentation.hpp"

#include "datadog/impl/core/tracing/network_adapter_state.hpp"
#include "datadog/impl/core/tracing/span_id_generator.hpp"
#include "datadog/impl/core/tracing/trace_id_generator.hpp"
#include "datadog/impl/types/diagnostics.hpp"
#include "datadog/impl/types/tracing/sampling_decision_provider.hpp"

namespace datadog::impl {

class NetworkAdapter {
 public:
  struct NetworkInstrumentation {
    std::vector<HttpHeader> headers;
    std::optional<Attribute> attributes;
  };

  NetworkAdapter(
      TraceInjectionPolicy policy,
      float sample_rate,
      std::optional<FirstPartyHosts> first_party_hosts,
      std::optional<FirstPartyHosts> custom_first_party_hosts,
      std::weak_ptr<NetworkAdapterState> state,
      DiagnosticLogger logger,
      std::unique_ptr<ITraceIDGenerator> trace_id_generator,
      std::unique_ptr<ISpanIDGenerator> span_id_generator
  );

  /**
   * Extracts a hostname from the given absolute URL.
   *
   * The URL must strictly meet the RFC 3986 specification.
   */
  static std::optional<std::string> ExtractHostname(std::string_view url);

  std::optional<NetworkInstrumentation> InstrumentationForUrl(std::string_view url);

  NetworkInstrumentation InstrumentationForHostname(std::string_view hostname);

 private:
  static constexpr std::string_view RUM_ORIGIN = "rum";

  struct CachedSampler {
    std::optional<UUID> session_id;
    std::shared_ptr<ISampler> sampler;
  };

  const TraceInjectionPolicy _policy;
  const float _sample_rate;
  const std::optional<FirstPartyHosts> _first_party_hosts;
  const std::optional<FirstPartyHosts> _custom_first_party_hosts;
  const std::weak_ptr<NetworkAdapterState> _state;
  const DiagnosticLogger _logger;
  const std::unique_ptr<ITraceIDGenerator> _trace_id_generator;
  const std::unique_ptr<ISpanIDGenerator> _span_id_generator;

  // CachedSampler _cached_sampler;
  // std::mutex _cached_sampler_mutex;

  std::unique_ptr<ISampler> GetSampler(
      const std::optional<SamplingDecisionProvider::SessionSnapshot>& session_snapshot
  );
};

}  // namespace datadog::impl
