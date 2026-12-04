// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/core/tracing/network_adapter.hpp"

#include <uriparser/Uri.h>

#include <memory>
#include <optional>
#include <utility>

#include "datadog/impl/core/tracing/first_party_hosts_matcher.hpp"
#include "datadog/impl/core/tracing/http_header_writer.hpp"
#include "datadog/impl/types/tracing/random_sampler.hpp"
#include "datadog/impl/types/tracing/trace_context.hpp"

namespace datadog::impl {

NetworkAdapter::NetworkAdapter(
    TraceInjectionPolicy policy,
    float sample_rate,
    std::optional<FirstPartyHosts> first_party_hosts,
    std::optional<FirstPartyHosts> custom_first_party_hosts,
    std::weak_ptr<NetworkAdapterState> state,
    DiagnosticLogger logger,
    std::unique_ptr<ITraceIDGenerator> trace_id_generator,
    std::unique_ptr<ISpanIDGenerator> span_id_generator
)
    : _policy(policy),
      _sample_rate(sample_rate),
      _first_party_hosts(std::move(first_party_hosts)),
      _custom_first_party_hosts(std::move(custom_first_party_hosts)),
      _state(std::move(state)),
      _logger(std::move(logger)),
      _trace_id_generator(std::move(trace_id_generator)),
      _span_id_generator(std::move(span_id_generator)) {}

std::optional<std::string> NetworkAdapter::ExtractHostname(std::string_view url) {
  // Parse the URL.
  UriUriA parsed_uri{};
  if (uriParseSingleUriExA(&parsed_uri, url.data(), url.data() + url.size(), nullptr) !=
      URI_SUCCESS) {
    return std::nullopt;
  }

  // Make sure the contents of the UriUriA struct are deallocated when leaving this
  // function scope. Note the struct itself is not deallocated by uriFreeUriMembersA.
  const std::unique_ptr<UriUriA, decltype(&uriFreeUriMembersA)> uri(
      &parsed_uri, uriFreeUriMembersA
  );
  if (uri->hostText.first == nullptr ||
      uri->hostText.first == uri->hostText.afterLast) {
    return std::nullopt;
  }

  // Return a copy of the hostname.
  return std::string(uri->hostText.first, uri->hostText.afterLast);
}

std::unique_ptr<ISampler> NetworkAdapter::GetSampler(
    const std::optional<SamplingDecisionProvider::SessionSnapshot>& session_snapshot
) {
  if (session_snapshot) {
    // TODO(RUM-20697): Avoid creating a sampler every call.
    return std::make_unique<DeterministicSampler>(
        session_snapshot->sampler.CombineWith(_sample_rate)
    );
  }
  return std::make_unique<RandomSampler>(_sample_rate);
}

std::optional<NetworkAdapter::RequestTrace> NetworkAdapter::TraceForUrl(
    std::string_view url
) {
  if (auto hostname = NetworkAdapter::ExtractHostname(url)) {
    return TraceForHostname(*hostname);
  }
  return std::nullopt;
}

NetworkAdapter::RequestTrace NetworkAdapter::TraceForHostname(
    [[maybe_unused]] std::string_view hostname
) {
  const auto state = _state.lock();
  if (!state) {
    return {};
  }

  const auto state_snapshot = state->GetSnapshot();
  if (state_snapshot.is_running == false ||
      state_snapshot.tracking_consent != TrackingConsent::Granted) {
    return {};
  }

  const auto& session_snapshot = state_snapshot.session_snapshot;
  std::optional<UUID> session_id;
  if (session_snapshot) {
    session_id = session_snapshot->session_id;
  }
  std::unique_ptr<ISampler> sampler = GetSampler(session_snapshot);
  bool sample = sampler->Sample();

  if (_policy == TraceInjectionPolicy::Sampled && sample == false) {
    return {};
  }

  TraceContext context(
      _trace_id_generator->Generate(),
      _span_id_generator->Generate(),
      std::nullopt,
      sampler->GetSampleRate(),
      sample ? SamplingPriority::AutoKeep : SamplingPriority::AutoDrop,
      SamplingMechanism::AgentRate,
      session_id,
      state_snapshot.user_id,
      state_snapshot.account_id,
      std::nullopt
  );

  std::optional<TracingHeaderTypes> tracing_headers;
  if (_custom_first_party_hosts) {
    tracing_headers =
        FirstPartyHostsMatcher::MatchesHost(*_custom_first_party_hosts, hostname);
  }
  if ((!tracing_headers || *tracing_headers == TracingHeaderTypes::None) &&
      _first_party_hosts) {
    tracing_headers =
        FirstPartyHostsMatcher::MatchesHost(*_first_party_hosts, hostname);
  }
  if (!tracing_headers || *tracing_headers == TracingHeaderTypes::None) {
    return {};
  }

  auto headers = HttpHeaderWriter::CreateHeaders(
      context,
      _policy,
      *tracing_headers,
      state_snapshot.rum_enabled ? std::optional<std::string_view>{RUM_ORIGIN}
                                 : std::nullopt,
      _logger
  );

  std::optional<ResourceTraceContext> trace_context;
  if (sample && !headers.empty()) {
    std::optional<std::string> parent_span_id;
    if (context.parent_span_id) {
      parent_span_id = context.parent_span_id->ToDecimalString();
    }
    trace_context = ResourceTraceContext{
        context.trace_id.ToHexString(),
        context.span_id.ToDecimalString(),
        std::move(parent_span_id),
        static_cast<double>(context.sample_rate) / 100.0
    };
  }
  return {std::move(headers), std::move(trace_context)};
}

}  // namespace datadog::impl
