// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/rum/scope.hpp"

#include "datadog/rum.hpp"
#include "datadog/uuid.hpp"

namespace datadog::impl {

RumScopeDependencies::RumScopeDependencies(
    const RumConfig& config,
    const platform::IClock& in_clock,
    std::weak_ptr<SamplingDecisionProvider> in_sampling_decision_provider
)
    : application_id(config.application_id),
      clock(in_clock),
      sampling_decision_provider(std::move(in_sampling_decision_provider)),
      track_anonymous_user(config.track_anonymous_user),
      context_receiver(config.context_receiver),
      collected_sessions_registry(
          config.timeseries_configuration &&
                  !config.timeseries_configuration->types.empty()
              ? std::make_shared<CollectedTimeseriesSessionRegistry>()
              : nullptr
      ),
      _sampling_rate(config.session_sample_rate) {
  _encode_buffer.reserve(8192);
  _pending_messages.reserve(4);
}

}  // namespace datadog::impl
