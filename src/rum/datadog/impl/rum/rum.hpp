// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <shared_mutex>
#include <string>
#include <string_view>

#include "datadog/attribute.hpp"
#include "datadog/rum.hpp"

#include "datadog/impl/core/feature.hpp"
#include "datadog/impl/core/platform/clock.hpp"
#include "datadog/impl/core/platform/cpu_info_provider.hpp"
#include "datadog/impl/core/platform/memory_info_provider.hpp"
#include "datadog/impl/core/scheduler.hpp"
#include "datadog/impl/rum/command.hpp"
#include "datadog/impl/rum/resource_types.hpp"
#include "datadog/impl/rum/rum_context.hpp"
#include "datadog/impl/rum/scopes/application.hpp"
#include "datadog/impl/rum/timeseries/collector.hpp"
#include "datadog/impl/rum/timeseries/configuration.hpp"
#include "datadog/impl/types/diagnostics.hpp"

// Test-only access to the private members of datadog::impl::Rum
struct RumTestAccess;

namespace datadog::impl {

class Core;

/**
 * RUM feature implementation.
 */
class Rum final : public Feature {
 public:
  explicit Rum(
      const RumConfig& config,
      const platform::IClock& clock,
      std::weak_ptr<SamplingDecisionProvider> sampling_decision_provider
  );

  /**
   * Creates the RUM feature from `config` and registers it with `core`. This is the
   * shared body of the C and C++ APIs' registration functions.
   *
   * Returns null, after logging the reason, if `config` has no valid application ID or
   * if registration fails.
   */
  static std::shared_ptr<Rum> CreateAndRegister(
      Core& core, const RumConfig& config, const DiagnosticLogger& logger
  );

  FeatureId GetId() const override { return CreateFeatureId("RUMM"); }

  std::string_view GetName() const override { return "rum"; }

  std::optional<Report> UploadThread_PrepareReport(
      BatchReader& reader, HttpRequestBuilder& builder
  ) override;

  std::optional<std::function<void(const FeatureMessage&)>>
  MakeMessageHandler() override;

 protected:
  /** Stops timeseries collection, writing the buffered data while it still can. */
  void PrepareToStop() override;

  /** Responds to SDK start by creating an initial RUM session. */
  void Start() override;

  /** Responds to SDK stop by clearing any RUM-related global state. */
  void Stop() override;

 public:
  /** Sets an attribute value that will be included in all RUM event payloads. */
  void AddAttribute(std::string_view name, const Attribute& value);

  /** Clears a global attribute value. */
  void RemoveAttribute(std::string_view name);

  /** Handles a StopSession API call, clearing the active session. */
  void StopSession();

  /** Handles a StartView API call, creating a new view with the given key. */
  void StartView(
      std::string_view key,
      std::string_view name = std::string_view{},
      const Attribute& attributes = Attribute()
  );

  /**
   * Handles an AddViewAttribute API call, mutating the set of attributes stored for the
   * active view scope.
   */
  void AddViewAttribute(std::string_view name, const Attribute& value);

  /**
   * Handles a RemoveViewAttribute API call, mutating the set of attributes stored for
   * the active view scope.
   */
  void RemoveViewAttribute(std::string_view name);

  /**
   * Handles an AddFeatureFlagEvaluation API call, recording the value that a single
   * feature flag evaluated to in the active view scope.
   */
  void AddFeatureFlagEvaluation(std::string_view name, const Attribute& value);

  /**
   * Handles an AddFeatureFlagEvaluations API call, recording the values that several
   * feature flags evaluated to in the active view scope. `flags` is an object attribute
   * mapping each flag name to its value, as built by RumFeatureFlagEvaluations.
   * If `flags` is empty, no command is dispatched.
   */
  void AddFeatureFlagEvaluations(const Attribute& flags);

  /** Handles a StopView API call, ending the view that corresponds to the given key. */
  void StopView(std::string_view key, const Attribute& attributes = Attribute());

  /** Handles an AddAction API call. */
  void AddAction(
      RumActionType type,
      std::string_view name,
      const Attribute& attributes = Attribute()
  );

  /**
   * Handles a StartAction API call, recording a continuous user action of the given
   * type.
   */
  void StartAction(
      RumActionType type,
      std::string_view name,
      const Attribute& attributes = Attribute()
  );

  /**
   * Handles a StopAction API call, recording the end of the currently-active continuous
   * user action, if any.
   */
  void StopAction(std::string_view new_name, const Attribute& attributes = Attribute());

  /**
   * Handles a StartResource API call, opening a new resource scope with the given key
   * in the currently-active view.
   */
  void StartResource(
      std::string_view key,
      const RumRequestDetails& request,
      const Attribute& attributes = Attribute(),
      const std::optional<ResourceTraceContext>& trace_context = std::nullopt
  );

  /**
   * Handles a StopResource or StopResourceWithError API call, closing the resource
   * scope with the given key, if such a scope exists in the current view.
   */
  void StopResource(
      std::string_view key,
      RumResponseDetails response,
      const std::optional<RumErrorDetails>& error = std::nullopt,
      const Attribute& attributes = Attribute(),
      const std::optional<ResourceTraceContext>& trace_context = std::nullopt
  );

  /**
   * Handles an AddError API call, causing an error to be reported in the context of the
   * current view.
   */
  void AddError(
      RumErrorSource source,
      const RumErrorDetails& error,
      const Attribute& attributes = Attribute()
  );

  /**
   * Handles an AddLongTask API call, causing a long_task to be reported in the context
   * of the current view.
   */
  void AddLongTask(Duration duration, const Attribute& attributes = Attribute());

  /**
   * Handles a StartOperation API call, recording the start of a user-facing
   * operation.
   */
  void StartOperation(
      std::string_view name,
      std::optional<std::string_view> operation_key,
      const Attribute& attributes = Attribute()
  );

  /**
   * Handles a StopOperation API call (succeed or fail), recording the conclusion
   * of a user-facing operation.
   */
  void StopOperation(
      std::string_view name,
      std::optional<std::string_view> operation_key,
      std::optional<RumOperationFailureReason> failure_reason,
      const Attribute& attributes = Attribute()
  );

  /**
   * Handles a ReportAppDisplayInitialized API call. Dispatches a command that causes
   * the session scope to emit a TTID app-launch vital event. Subsequent calls are
   * silently dropped (with a warning) until the SDK is stopped and restarted.
   */
  void ReportAppDisplayInitialized();

  /**
   * Handles a ReportAppFullyDisplayed API call. Dispatches a command that causes
   * the session scope to emit a TTFD app-launch vital event. Subsequent calls are
   * silently dropped (with a warning) until the SDK is stopped and restarted.
   */
  void ReportAppFullyDisplayed();

  /** Handles an OnEnterForeground API call; see datadog::Rum::OnEnterForeground(). */
  void OnEnterForeground();

  /** Handles an OnEnterBackground API call; see datadog::Rum::OnEnterBackground(). */
  void OnEnterBackground();

 private:
  friend struct ::RumTestAccess;

  RumCommandParams GetBaseCommandParams(
      const Attribute& attributes = Attribute()
  ) const;

  void DispatchAsync(const RumCommand& command);

  void UpdateApplicationSnapshot();

  /**
   * Examines the current state of `_application` and `_application_snapshot` and
   * publishes any `FeatureMessage` values that reflect state changes since the last
   * call. Must be called on the context thread after `UpdateApplicationSnapshot()`.
   */
  void BroadcastStateChanges(const MessagePublisher& publisher);

  /** Whether RumConfig has a TimeseriesConfiguration with at least one type. */
  bool IsTimeseriesEnabled() const;

  /**
   * Records whether the application is in the foreground and hands it to the timeseries
   * collector, if the SDK runs.
   */
  void SetAppForeground(bool is_foreground);

  /**
   * Creates the timeseries collector for this run of the SDK. No-op if timeseries are
   * disabled.
   */
  void StartTimeseries();

  /**
   * Context thread, after every command: reports the session timeseries can be
   * collected for (sampled and active) to the timeseries collector, if any.
   */
  void UpdateTimeseriesSession();

 private:
  // Global attributes applied to all RUM events
  Attribute _global_attributes;
  mutable std::shared_mutex _global_attributes_mutex;

  // Input dependencies passed to all child scopes by reference
  RumScopeDependencies _deps;

  // Root scope in the hierarchy that models current application state
  RumApplicationScope _application;

  // Reusable struct for storing the latest snapshot of RUM application state
  RumContext _application_snapshot;

  // Last-broadcast values used to detect changes in BroadcastStateChanges; only
  // accessed on the context thread, so no additional locking is needed
  std::optional<RumSessionState> _last_broadcast_session_state;
  UUID _last_broadcast_view_id{UUID::Zero};

  // Guards against duplicate ReportAppDisplayInitialized() calls; cleared on Stop()
  std::atomic<bool> _ttid_reported{false};

  // Guards against duplicate ReportAppFullyDisplayed() calls; cleared on Stop()
  std::atomic<bool> _ttfd_reported{false};

  // From RumConfig::timeseries_configuration; empty when timeseries are disabled
  std::set<TimeseriesType> _timeseries_types;
  // Not configurable by the application; tests replace it via RumTestAccess
  InternalTimeseriesConfiguration _internal_timeseries_configuration;
  // Set only if timeseries are enabled; tests replace them. Rum owns them and passes
  // them by reference to the pipelines, which never outlive it: declared before the
  // collector and the scheduler, so they are destroyed after them
  std::unique_ptr<const platform::ICpuInfoProvider> _cpu_info_provider;
  std::unique_ptr<const platform::IMemoryInfoProvider> _memory_info_provider;

  mutable std::mutex _timeseries_mutex;
  // Whether the application is in the foreground, as it last reported; starts from
  // TimeseriesConfiguration's initial value and is kept across restarts. Guarded by
  // _timeseries_mutex
  bool _is_app_foreground;
  // Starts and stops the timeseries pipelines; created by Start(), dropped by Stop().
  // Null if timeseries are disabled. The pointer is guarded by _timeseries_mutex; the
  // collector itself is thread-safe
  std::shared_ptr<TimeseriesCollector> _timeseries_collector;

  // HTTP request details used on upload; owned by the upload thread
  std::string _request_url;
  std::string _request_headers;

  // Runs periodic RUM vitals sampling (e.g. CPU, memory); alive between Start() and
  // Stop(). Null if timeseries are disabled. Declared last so it is destroyed first:
  // ~Scheduler waits for a run in progress, which may still use the members above
  std::unique_ptr<Scheduler> _vital_scheduler;
};

}  // namespace datadog::impl
