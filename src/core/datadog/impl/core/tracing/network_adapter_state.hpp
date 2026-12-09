// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#pragma once

#include <mutex>
#include <optional>
#include <string>
#include <string_view>

#include "datadog/core.hpp"

#include "datadog/impl/types/tracing/sampling_decision_provider.hpp"

namespace datadog::impl {

class NetworkAdapterState : public SamplingDecisionProvider {
 public:
  struct Snapshot {
    std::optional<SessionSnapshot> session_snapshot;
    bool is_running;
    bool rum_enabled;
    TrackingConsent tracking_consent;
    std::string user_id;
    std::string account_id;
  };

  explicit NetworkAdapterState(
      bool is_running,
      bool rum_enabled,
      TrackingConsent tracking_consent,
      std::string user_id,
      std::string account_id
  );

  void SetIsRunning(bool is_running);
  void SetRumEnabled(bool rum_enabled) override;
  void SetTrackingConsent(TrackingConsent tracking_consent);
  void SetUserId(std::string_view user_id);
  void SetAccountId(std::string_view account_id);

  void SetSessionSnapshot(
      const UUID& session_id, const DeterministicSampler& sampler
  ) override;
  void ClearSessionSnapshot() override;
  Snapshot GetSnapshot() const;

 private:
  mutable std::mutex _mutex;
  bool _is_running;
  bool _rum_enabled;
  TrackingConsent _tracking_consent;
  std::string _user_id;
  std::string _account_id;
  std::optional<SessionSnapshot> _session_snapshot;
};

}  // namespace datadog::impl
