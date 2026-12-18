// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#pragma once

#include <functional>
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
    /// The current RUM session ID, or nullopt if no active session exists.
    std::optional<UUID> session_id;
    /// Sampler that should be used by a network adapter. It's either a combined
    /// deterministic sampler if an active RUM session exists, or a random sampler
    /// otherwise. The shared_ptr always contains a value, it's guaranteed to never be
    /// `nullptr.`
    std::shared_ptr<ISampler> sampler;
    /// Core is running.
    bool is_running;
    /// RUM is enabled.
    bool rum_enabled;
    /// The current tracking consent.
    TrackingConsent tracking_consent;
    /// The current user ID.
    std::string user_id;
    /// The current account ID.
    std::string account_id;
  };

  /**
   * Network Adapters cache their sampler in instances of `CachedSampler`.
   *
   * The `CachedSampler` is passed to the `GetSnapshot` method to be read
   * and updated as necessary.
   */
  class CachedSampler {
   public:
    CachedSampler() = default;

   private:
    friend class NetworkAdapterState;
    friend struct AdapterStateFixture;

    std::optional<UUID> _session_id;
    std::shared_ptr<ISampler> _sampler;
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

  /**
   * Sets the user ID to `user_id` and runs `callback` synchronously under the same
   * lock.
   *
   * Use the callback to trigger a context update. This guarantees that, in a situation
   * with concurrent calls, the order of synchronous updates in this
   * `NetworkAdapterState` and asynchronous context update is the same, and both will
   * eventually end up with the same value.
   */
  void SetUserId(std::string_view user_id, const std::function<void()>& callback);
  /**
   * Sets the account ID to `account_id` and runs `callback` synchronously under the
   * same lock.
   *
   * Use the callback to trigger a context update. This guarantees that, in a situation
   * with concurrent calls, the order of synchronous updates in this
   * `NetworkAdapterState` and asynchronous context update is the same, and both will
   * eventually end up with the same value.
   */
  void SetAccountId(std::string_view account_id, const std::function<void()>& callback);

  void SetSessionSnapshot(
      const UUID& session_id, const DeterministicSampler& sampler
  ) override;
  void ClearSessionSnapshot() override;

  /**
   * Obtains a network adapter state snapshot.
   *
   * @param cache The network adapter sampler cache. `cache` will be read and updated if
   * necessary, and can only be accessed while holding `_mutex`. This method will handle
   * locking automatically. The caller should handle it as an opaque object.
   * @param sample_rate The network adapter sample rate, used to obtain a combined
   * sample rate.
   *
   * @returns A new state snapshot, including the sampler the adapter should use for the
   * current request.
   */
  Snapshot GetSnapshot(CachedSampler& cache, const float sample_rate) const;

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
