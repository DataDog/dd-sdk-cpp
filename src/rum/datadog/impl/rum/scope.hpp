// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <algorithm>
#include <cinttypes>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "datadog/rum.hpp"
#include "datadog/uuid.hpp"

#include "datadog/impl/core/feature_message.hpp"
#include "datadog/impl/core/feature_scope.hpp"
#include "datadog/impl/core/platform/clock.hpp"
#include "datadog/impl/rum/command.hpp"
#include "datadog/impl/rum/timeseries/session_registry.hpp"
#include "datadog/impl/types/diagnostics.hpp"
#include "datadog/impl/types/tracing/deterministic_sampler.hpp"
#include "datadog/impl/types/tracing/sampling_decision_provider.hpp"

namespace datadog {
struct RumConfig;
}

namespace datadog::impl {

/**
 * Set of input values used during RumScope processing. The configuration details are
 * immutable. The only state that changes is context-thread scratch space: a buffer for
 * encoding events, and a queue of messages announcing the events that scopes generate,
 * which `Rum` publishes once it has finished processing a command.
 */
struct RumScopeDependencies {
  // Configuration details
  UUID application_id;
  DiagnosticLogger diagnostic_logger;
  const platform::IClock& clock;
  std::weak_ptr<SamplingDecisionProvider> sampling_decision_provider;
  bool track_anonymous_user;  // From RumConfig::track_anonymous_user
  std::shared_ptr<const RumContextReceiver> context_receiver;  // May be null
  /**
   * Sessions for which timeseries data was collected; filled by the timeseries
   * pipelines and read when RUM events are built. Null if timeseries are disabled
   * (no TimeseriesConfiguration or empty types).
   */
  std::shared_ptr<CollectedTimeseriesSessionRegistry> collected_sessions_registry;

 private:
  float _sampling_rate;  // [0.0f..100.f], from RumConfig::session_sample_rate

  // Reusable buffer for encoding events; accessed only on the context thread
  mutable std::vector<uint8_t> _encode_buffer;

  // Messages produced while processing the current command; accessed only on the
  // context thread
  mutable std::vector<FeatureMessage> _pending_messages;

 public:
  explicit RumScopeDependencies(
      const RumConfig& config,
      const platform::IClock& in_clock,
      std::weak_ptr<SamplingDecisionProvider> in_sampling_decision_provider
  );

 public:
  /**
   * Whether at least one timeseries data point was collected for the session with
   * `session_id`; serialized as `session.has_timeseries`. Always false if timeseries
   * are disabled. Thread-safe.
   */
  bool HasTimeseries(const UUID& session_id) const {
    return collected_sessions_registry &&
           collected_sessions_registry->IsTimeseriesCollected(session_id);
  }

  /** Returns the configured session sample rate in [0.0, 100.0]. */
  float GetSessionSampleRate() const { return _sampling_rate; }

  /**
   * Returns a mutable reference to the reusable buffer where RUM event payloads are
   * encoded. May only be called from the context thread.
   */
  std::vector<uint8_t>& GetEncodeBuffer() const { return _encode_buffer; }

  /**
   * Queues a message to be published once processing of the current command completes.
   * Scopes use this to announce events that they generate. May only be called from the
   * context thread.
   */
  void QueueMessage(FeatureMessage message) const {
    _pending_messages.push_back(std::move(message));
  }

  /**
   * Returns the messages queued since the last call to ClearQueuedMessages(). May only
   * be called from the context thread.
   */
  std::vector<FeatureMessage>& GetQueuedMessages() const { return _pending_messages; }

  /**
   * Empties the queue of messages, retaining its capacity for reuse. May only be called
   * from the context thread.
   */
  void ClearQueuedMessages() const { _pending_messages.clear(); }

  /**
   * Encodes a RUM event to JSON without writing it. The caller uses the returned
   * string_view with the EventWriter callback to actually write the event.
   *
   * @param event RUM event to encode
   * @return JSON-encoded event as a string_view referencing the internal encode buffer.
   *  Valid until the next call to EncodeEvent().
   */
  template <typename T>
  std::string_view EncodeEvent(const T& event) const {
    EncodeJson(_encode_buffer, event);
    return std::string_view(
        reinterpret_cast<const char*>(_encode_buffer.data()), _encode_buffer.size()
    );
  }
};

/**
 * Result of processing a single RumCommand in a single RumScope.
 */
enum class RumScopeResult : uint8_t {
  /** Command processed; scope should be left open. */
  RemainOpen,
  /** Command processed; scope should be closed. */
  Close
};

/**
 * `RumScope` describes any type that defines the following member function:
 *
 * - RumScopeResult Process(const RumCommand& command);
 *
 * RUM models application state as a hierarchy of RUM "scopes," rooted at the
 * `RumApplicationScope` and proceeding with increasing granularity toward leaf nodes
 * like `RumResourceScope` and `RumActionScope`. At any given time, there is:
 *
 * - Exactly 1 `RumApplicationScope`
 *   - Either 0 or 1 active `RumSessionScope`, potentially overlapping with the
 *     previous session once it's no longer active
 *     - Either 0 or 1 active `RumViewScope`, with any number in existence
 *       - Any number of `RumActionScope` belonging to each view
 *       - Any number of `RumResourceScope` belonging to each view
 *
 * Each of these types implements `RumScope`.
 *
 * When application state changes in a way that's relevant to RUM, a `RumCommand` is
 * generated and propagated to all relevant scopes via the `Process` function. When a
 * Scope processes a command, it returns either `RumScopeResult::RemainOpen` or
 * `RumScopeResult::Close` to indicate whether that event should close the scope.
 */
struct RumScope {};

/**
 * Non-owning, nullable reference to a single child scope.
 */
template <typename T>
using ScopeRef = std::optional<std::reference_wrapper<T>>;

}  // namespace datadog::impl
