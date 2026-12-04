// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#include "datadog/impl/core/tracing/network_adapter_state.hpp"

#include <mutex>
#include <utility>

namespace datadog::impl {

NetworkAdapterState::NetworkAdapterState(
    bool is_running,
    TrackingConsent tracking_consent,
    std::string user_id,
    std::string account_id
)
    : _is_running(is_running),
      _tracking_consent(tracking_consent),
      _user_id(std::move(user_id)),
      _account_id(std::move(account_id)) {}

void NetworkAdapterState::SetIsRunning(bool is_running) {
  std::lock_guard lock(_mutex);
  _is_running = is_running;
}

void NetworkAdapterState::SetTrackingConsent(TrackingConsent tracking_consent) {
  std::lock_guard lock(_mutex);
  _tracking_consent = tracking_consent;
}

void NetworkAdapterState::SetUserId(std::string_view user_id) {
  std::lock_guard lock(_mutex);
  _user_id = user_id;
}

void NetworkAdapterState::SetAccountId(std::string_view account_id) {
  std::lock_guard lock(_mutex);
  _account_id = account_id;
}

void NetworkAdapterState::SetSessionSnapshot(
    const UUID& session_id, const DeterministicSampler& sampler
) {
  std::lock_guard lock(_mutex);
  _session_snapshot = SessionSnapshot{session_id, sampler};
}

std::optional<SamplingDecisionProvider::SessionSnapshot>
NetworkAdapterState::GetSessionSnapshot() const {
  std::lock_guard lock(_mutex);
  return _session_snapshot;
}

}  // namespace datadog::impl
