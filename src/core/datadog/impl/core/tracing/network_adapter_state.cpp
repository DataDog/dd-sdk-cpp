// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#include "datadog/impl/core/tracing/network_adapter_state.hpp"

#include <mutex>
#include <utility>

#include "datadog/impl/types/tracing/random_sampler.hpp"

namespace datadog::impl {

NetworkAdapterState::NetworkAdapterState(
    bool is_running,
    bool rum_enabled,
    TrackingConsent tracking_consent,
    std::string user_id,
    std::string account_id
)
    : _is_running(is_running),
      _rum_enabled(rum_enabled),
      _tracking_consent(tracking_consent),
      _user_id(std::move(user_id)),
      _account_id(std::move(account_id)) {}

void NetworkAdapterState::SetIsRunning(bool is_running) {
  std::lock_guard lock(_mutex);
  _is_running = is_running;
}

void NetworkAdapterState::SetRumEnabled(bool rum_enabled) {
  std::lock_guard lock(_mutex);
  _rum_enabled = rum_enabled;
}

void NetworkAdapterState::SetTrackingConsent(TrackingConsent tracking_consent) {
  std::lock_guard lock(_mutex);
  _tracking_consent = tracking_consent;
}

void NetworkAdapterState::SetUserId(
    std::string_view user_id, const std::function<void()>& callback
) {
  std::lock_guard lock(_mutex);
  _user_id = user_id;
  (callback)();
}

void NetworkAdapterState::SetAccountId(
    std::string_view account_id, const std::function<void()>& callback
) {
  std::lock_guard lock(_mutex);
  _account_id = account_id;
  (callback)();
}

void NetworkAdapterState::SetSessionSnapshot(
    const UUID& session_id, const DeterministicSampler& sampler
) {
  std::lock_guard lock(_mutex);
  _session_snapshot = SessionSnapshot{session_id, sampler};
}

void NetworkAdapterState::ClearSessionSnapshot() {
  std::lock_guard lock(_mutex);
  _session_snapshot.reset();
}

NetworkAdapterState::Snapshot NetworkAdapterState::GetSnapshot(
    CachedSampler& cache, const float sample_rate
) const {
  std::lock_guard lock(_mutex);

  const std::optional<UUID> SESSION_ID =
      _session_snapshot ? std::optional<UUID>{_session_snapshot->session_id}
                        : std::nullopt;

  // If the cache is not fresh, or not initialized yet, generate the sampler
  if (cache._session_id != SESSION_ID || cache._sampler == nullptr) {
    if (_session_snapshot) {
      cache._sampler = std::make_shared<DeterministicSampler>(
          _session_snapshot->sampler.CombineWith(sample_rate)
      );
    } else {
      cache._sampler = std::make_shared<RandomSampler>(sample_rate);
    }
    cache._session_id = SESSION_ID;
  }

  return {
      SESSION_ID,
      cache._sampler,
      _is_running,
      _rum_enabled,
      _tracking_consent,
      _user_id,
      _account_id
  };
}

}  // namespace datadog::impl
