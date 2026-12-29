// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <cinttypes>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "datadog/api.hpp"
#include "datadog/attribute.hpp"
#include "datadog/core.hpp"
#include "datadog/network_instrumentation.hpp"
#include "datadog/timestamp.hpp"
#include "datadog/uuid.hpp"

namespace datadog {

// Forward declarations
namespace impl {
class Rum;
struct RumScopeDependencies;
}  // namespace impl

/**
 * Snapshot of RUM state that is delivered to the receiver registered via
 * RumConfig::SetContextReceiver().
 */
struct RumContextMessage {
  /**
   * ID of the active RUM session, or UUID::Zero if there is no active session or if the
   * active session was not sampled.
   */
  UUID session_id;
  /**
   * Anonymous user ID persisted for this device, or UUID::Zero if anonymous user
   * tracking is disabled (see RumConfig::SetTrackAnonymousUser()) or no ID is
   * available.
   */
  UUID anonymous_id;
  /**
   * ID of the active RUM view, or UUID::Zero if there is no active view, or if there is
   * no active, sampled session.
   */
  UUID view_id;
  /**
   * ID of the current user, as set via Core::SetUserInfo(), or an empty string if none
   * is set.
   */
  std::string user_id;
  /**
   * ID of the current account, as set via Core::SetAccountInfo(), or an empty string if
   * none is set.
   */
  std::string account_id;
};

/**
 * Callback that receives a RumContextMessage whenever the RUM state it describes
 * changes.
 */
using RumContextReceiver = std::function<void(const RumContextMessage&)>;

/**
 * Kinds of process metrics that can be collected as RUM timeseries.
 *
 * This API is in preview and may change in future releases.
 */
enum class TimeseriesType : uint8_t {
  /** Process CPU usage, as a percentage of the total capacity of all logical CPUs. */
  Cpu,
  /** Process memory usage. */
  Memory,
};

/**
 * Configures the collection of RUM timeseries: process metrics sampled periodically
 * while a sampled RUM session is active and the application is in the foreground.
 * Pass it to RumConfig::SetTimeseriesConfiguration() to enable collection, which is
 * disabled by default.
 *
 * This API is in preview and may change in future releases.
 */
struct TimeseriesConfiguration {
  friend struct impl::RumScopeDependencies;
  friend class impl::Rum;

 private:
  bool initial_is_foreground;
  std::set<TimeseriesType> types{TimeseriesType::Cpu, TimeseriesType::Memory};

 public:
  /**
   * Collects every timeseries type.
   *
   * @param in_initial_is_foreground Whether the application is in the foreground when
   *  RUM is registered. Report every later change with Rum::OnEnterForeground() and
   *  Rum::OnEnterBackground(): timeseries are only collected in the foreground.
   */
  DATADOG_API explicit TimeseriesConfiguration(bool in_initial_is_foreground);

  /**
   * Sets which timeseries to collect. Default is every type; an empty set disables
   * timeseries collection.
   */
  DATADOG_API TimeseriesConfiguration& SetTypes(std::set<TimeseriesType> value);
};

/**
 * Configures the details of the RUM feature upon initialization.
 */
struct RumConfig {
  friend class Rum;
  friend class impl::Rum;
  friend struct impl::RumScopeDependencies;

 private:
  UUID application_id;  // UUID::Zero if uninitialized or invalid
  float session_sample_rate{100.0f};
  bool track_anonymous_user{true};
  std::shared_ptr<const RumContextReceiver> context_receiver;
  std::optional<TimeseriesConfiguration> timeseries_configuration;

 public:
  /**
   * Initializes a new RUM configuration object with all required values.
   *
   * @param in_application_id The ID of your RUM Application. This value can be found
   *  under RUM Applications (https://app.datadoghq.com/rum/list), in the
   *  "SDK Configuration" settings for your Application.
   */
  DATADOG_API explicit RumConfig(std::string_view in_application_id);
  DATADOG_API explicit RumConfig(const UUID& in_application_id);

  ~RumConfig() = default;

  // RumConfig is copyable and movable
  DATADOG_API RumConfig(const RumConfig&) noexcept;
  DATADOG_API RumConfig& operator=(const RumConfig&) noexcept;
  DATADOG_API RumConfig(RumConfig&&) noexcept;
  DATADOG_API RumConfig& operator=(RumConfig&&) noexcept;

  /**
   * Sets the RUM Application ID, overriding the value passed to the constructor.
   */
  DATADOG_API RumConfig& SetApplicationId(std::string_view value);
  DATADOG_API RumConfig& SetApplicationId(const UUID& value);

  /**
   * Sets the sample rate to a value between 0.0 and 100.0, indicating what percentage
   * of RUM sessions should be sampled. At 100.0, events for all sessions are sent to
   * intake; at 0.0, no RUM events are generated. Default is 100.0.
   */
  DATADOG_API RumConfig& SetSessionSampleRate(float value);

  /**
   * Sets whether an anonymous user id should be generated and tracked for the current
   * device, persisted across app launches. If true (the default), a randomly-generated
   * id is written to a file in the SDK's configured storage directory and is included
   * as `usr.anonymous_id` on RUM and Log events.
   */
  DATADOG_API RumConfig& SetTrackAnonymousUser(bool value);

  /**
   * Registers a callback that is notified of changes to RUM state: the active session,
   * the anonymous user ID, the active view, the user ID, and the account ID.
   *
   * The receiver is invoked once when the SDK starts, with the current state, and again
   * whenever any value in RumContextMessage changes. It runs on an SDK-internal
   * thread, so it must be thread-safe and should return quickly. It is never invoked
   * after Core::Stop() returns.
   */
  DATADOG_API RumConfig& SetContextReceiver(RumContextReceiver receiver);

  /**
   * Enables the collection of RUM timeseries (e.g. process CPU and memory usage) with
   * the given configuration. Timeseries are disabled by default.
   *
   * This API is in preview and may change in future releases.
   */
  DATADOG_API RumConfig& SetTimeseriesConfiguration(
      const TimeseriesConfiguration& configuration
  );
};

enum class RumActionType : uint8_t { Tap, Click, Scroll, Swipe, Custom };

/**
 * HTTP method used to initiate the retrieval of a resource.
 */
enum class RumResourceMethod : uint8_t {
  Get,
  Head,
  Post,
  Put,
  Delete,
  Connect,
  Options,
  Trace,
  Patch
};

/**
 * Type of resource retrieved; typically inferred from a response's Content-Type.
 */
enum class RumResourceType : uint8_t {
  Unknown,
  Beacon,
  Fetch,
  Xhr,
  Document,
  Native,
  Image,
  Js,
  Font,
  Css,
  Media,
  Other
};

/**
 * Describes the reason why a operation failed.
 *
 * This API is in preview and may change in future releases.
 */
enum class RumOperationFailureReason : uint8_t {
  /** Operation failed due to an error. */
  Error,
  /** Operation was abandoned (e.g. user navigated away). */
  Abandoned,
  /** Operation failed for another reason. */
  Other
};

/**
 * Describes a component of the application from which a RUM error originates.
 */
enum class RumErrorSource : uint8_t {
  Network,
  Source,
  Console,
  Logger,
  Agent,
  Webview,
  Custom,
  Report
};

/**
 * Special attribute keys recognized by the RUM feature.
 */
namespace RumAttributes {
/**
 * Attribute key that, when included in the `attributes` passed to AddError(), sets a
 * custom Error Tracking grouping fingerprint on the resulting RUM error event.
 */
inline constexpr std::string_view ErrorCustomFingerprintAttributeKey =
    "_dd.error.fingerprint";
}  // namespace RumAttributes

/**
 * A set of feature flag evaluations to pass to Rum::AddFeatureFlagEvaluations().
 */
class RumFeatureFlagEvaluations {
  friend class Rum;

 public:
  /** Initializes an empty set of feature flag evaluations. */
  DATADOG_API RumFeatureFlagEvaluations();
  DATADOG_API ~RumFeatureFlagEvaluations();

  // RumFeatureFlagEvaluations is copyable and movable
  DATADOG_API RumFeatureFlagEvaluations(const RumFeatureFlagEvaluations&) noexcept;
  DATADOG_API RumFeatureFlagEvaluations& operator=(
      const RumFeatureFlagEvaluations&
  ) noexcept;
  DATADOG_API RumFeatureFlagEvaluations(RumFeatureFlagEvaluations&&) noexcept;
  DATADOG_API RumFeatureFlagEvaluations& operator=(
      RumFeatureFlagEvaluations&&
  ) noexcept;

  /**
   * Sets the result of evaluating the feature flag `name`, replacing any previous
   * value. `name` must be a non-empty string; otherwise, the entry is ignored.
   */
  DATADOG_API RumFeatureFlagEvaluations& Set(
      std::string_view name, const Attribute& value
  );

 private:
  Attribute _flags;
};

/**
 * Interface to the Datadog SDK's RUM feature.
 */
class Rum {
 private:
  struct PrivateCtorTag {};

 public:
  // Callers should use Rum::Register
  explicit Rum(PrivateCtorTag);
  explicit Rum(
      std::shared_ptr<impl::Rum>&& impl,
      DiagnosticHandler diagnostic_handler,
      DiagnosticLevel diagnostic_threshold,
      PrivateCtorTag
  );
  DATADOG_API ~Rum();

 public:
  /**
   * Registers the RUM feature with the core of the Datadog SDK.
   */
  DATADOG_API static std::shared_ptr<Rum> Register(
      const std::shared_ptr<class Core>& core, const RumConfig& config
  );

  /**
   * Adds or updates a global attribute value that will be included with all RUM events
   * emitted hereafter.
   */
  DATADOG_API void AddAttribute(std::string_view name, const Attribute& value);

  /**
   * Removes a global attribute value, if one has been previously added with the given
   * name.
   */
  DATADOG_API void RemoveAttribute(std::string_view name);

  /**
   * Explicitly stops the current RUM session, if one is active.
   *
   * Once a session has been explicitly stopped, the next call to StartView(),
   * StartAction(), or AddAction() will automatically start a new session. If that new
   * session is created in response to an action, the last active view from the previous
   * session will be restarted in the new session.
   */
  DATADOG_API void StopSession();

  /**
   * Starts a new RUM view, recording that the user has navigated to the portion of the
   * application uniquely identified by the given string key.
   *
   * If no RUM session is currently active, starting a view will implicitly create a new
   * session.
   *
   * When a new view is started, all existing views are implicitly stopped.
   *
   * @param name An optional human-readable view name to be used in the Datadog UI. If
   *  not specified, defaults to the value of `key`.
   * @param attributes An optional set of custom attributes to associate with the view.
   */
  DATADOG_API void StartView(
      std::string_view key,
      std::string_view name = std::string_view{},
      const Attribute& attributes = Attribute()
  );

  /**
   * Adds or updates a custom attribute value stored in the context of the current view.
   *
   * All events produced within the context of a view will include the set of custom
   * attributes formed from both global and view-level attributes, with view attributes
   * taking precedence in the case of name conflicts.
   *
   * View attributes are scoped to the lifetime of the view and do not persist to
   * subsequent views.
   */
  DATADOG_API void AddViewAttribute(std::string_view name, const Attribute& value);

  /**
   * Removes any custom attribute value stored under the given name in the context of
   * the current view.
   *
   * If the view-level attribute being removed was shadowing a global attribute of the
   * same name, subsequent events will once again use the global attribute value.
   */
  DATADOG_API void RemoveViewAttribute(std::string_view name);

  /**
   * Adds the result of evaluating the feature flag `name` to the current view. `name`
   * must be a non-empty string.
   *
   * Feature flag evaluations are local to the active view and are cleared when the view
   * is stopped. To add more than one evaluation at the same time, consider using
   * AddFeatureFlagEvaluations() instead.
   */
  DATADOG_API void AddFeatureFlagEvaluation(
      std::string_view name, const Attribute& value
  );

  /**
   * Adds the results of evaluating a set of feature flags to the current view.
   *
   * Feature flag evaluations are local to the active view and are cleared when the view
   * is stopped.
   */
  DATADOG_API void AddFeatureFlagEvaluations(
      const RumFeatureFlagEvaluations& evaluations
  );

  /**
   * Stops any active RUM views that are identified with the given key.
   */
  DATADOG_API void StopView(
      std::string_view key, const Attribute& attributes = Attribute()
  );

  /**
   * Records a discrete user action of the given type in the context of the current
   * view. A name is required, and the provided name will be used to identify the target
   * of the action in the Datadog UI.
   *
   * Discrete actions (i.e. those added via AddAction()) are momentary: they do not
   * require an explicit call to StopAction().
   *
   * Discrete actions with type RumActionType::Custom are reported immediately, and they
   * may be recorded via AddAction() at any time, regardless of whether another action
   * is curently active.
   *
   * Discrete actions of all other types will remain active for at least 100ms prior to
   * being reported, so that any RUM resources or errors occurring immediately after the
   * action may be correlated with the action.
   *
   * If StartResource() calls occur while the action is active, the action may remain
   * active until the corresponding StopResource() calls are made, even if those
   * resources remain active after the initial 100ms timeout. However, an explicit
   * StopAction() call will always stop the action, regardless of whether it's waiting
   * for resources to complete.
   *
   * Only one action may be active at any given time: if you call AddAction() or
   * StartAction() while another action is active, the new action will be ignored (with
   * the exception of AddAction() with RumActionType::Custom as described above).
   */
  DATADOG_API void AddAction(
      RumActionType type,
      std::string_view name,
      const Attribute& attributes = Attribute()
  );

  /**
   * Records a continuous user action of the given type in the context of the current
   * view. A name is required, and the provided name will be used to identify the target
   * of the action in the Datadog UI.
   *
   * A continuous user action will remain active until StopAction() is called, or until
   * a timeout duration (of at least 10 seconds) has elapsed without a call to
   * StopAction().
   *
   * If StartResource() calls occur while the action is active, the action may remain
   * active until the corresponding StopResource() calls are made, even if those
   * resources remain active after the initial 10-second timeout. However, an explicit
   * StopAction() call will always stop the action, regardless of whether it's waiting
   * for resources to complete.
   *
   * Only one action may be active at a time. If you call StartAction() while another
   * action is already active, regardless of the type you pass to StartAction(), the new
   * action will be ignored.
   */
  DATADOG_API void StartAction(
      RumActionType type,
      std::string_view name,
      const Attribute& attributes = Attribute()
  );

  /**
   * Stops the currently-active action, if any exists in the current view.
   *
   * By convention, the provided `type` value is expected to match the value passed to
   * StartAction() for the action that you intend to stop. However, this value is
   * currently ignored.
   *
   * A name value is not required. If provided, the active action will have its name
   * changed to the provided value before it is stopped. If empty, the active action
   * will be stopped without any change to its name.
   *
   * StopAction() will always stop the active action, regardless of whether it was
   * created via AddAction() or StartAction(), regardless of its type and name, and
   * regardless of whether the action is waiting for associated RUM resources to be
   * stopped.
   */
  DATADOG_API void StopAction(
      RumActionType type,
      std::string_view name = {},
      const Attribute& attributes = Attribute()
  );

  /**
   * Records that the application has initiated an HTTP request, causing that request to
   * be tracked as a RUM Resource in the context of the current view.
   *
   * @param key - An arbitrary string that uniquely identifies this specific HTTP
   *  request. Must be unique among all concurrent requests. Must be non-empty.
   * @param method - The HTTP request method used.
   * @param url - The request URL. Conventionally, this is an absolute URL. Must be
   *  non-empty.
   * @param attributes - An optional set of custom attributes describing the resource,
   *  provided as an Attribute with ValueType::Object.
   * @param trace_context - An optional object containing distributed tracing
   *  information, or `std::nullopt` (the default value) for no distributed tracing. If
   *  a `ResourceTraceContext` is passed both here and in `StopResource` or
   *  `StopResourceWithError` for the same `key`, the ones passed in the stop methods
   *  take precedence. See @ref NetworkAdapter on how to obtain a
   *  `ResourceTraceContext`.
   */
  DATADOG_API void StartResource(
      std::string_view key,
      RumResourceMethod method,
      std::string_view url,
      const Attribute& attributes = Attribute(),
      const std::optional<ResourceTraceContext>& trace_context = std::nullopt
  );

  /**
   * Records that an HTTP request has been completed and has received a valid response.
   * A response with a 400-level or 500-level status code is still considered a valid
   * response, provided that the application encountered no errors while processing it.
   *
   * @param key - The unique identifier that was used when the target resource was
   *  started. Must be non-empty.
   * @param status_code - The HTTP status code received from the response. If unknown,
   *  supply 0.
   * @param size - The total size of the resource. Conventionally, this is the decoded
   *  size of the response body in bytes; i.e. the response size after decompression,
   *  excluding headers and framing overhead.
   * @param type - The kind of resource that was retrieved by this request.
   * @param attributes - An optional set of custom attributes describing the resource,
   *  provided as an Attribute with ValueType::Object, to be merged with any custom
   *  attribute values provided when the resource was started.
   * @param trace_context - An optional object containing distributed tracing
   *  information, or `std::nullopt` (the default value) for no distributed tracing. If
   *  a `ResourceTraceContext` is passed both in `StartResource` and here for the same
   *  `key`, the one passed here takes precedence. See @ref NetworkAdapter on how to
   *  obtain a `ResourceTraceContext`.
   */
  DATADOG_API void StopResource(
      std::string_view key,
      int32_t status_code = 0,
      int64_t size = -1,
      RumResourceType type = RumResourceType::Unknown,
      const Attribute& attributes = Attribute(),
      const std::optional<ResourceTraceContext>& trace_context = std::nullopt
  );

  /**
   * Records that an HTTP request could not be completed due to an error (and therefore
   * no response was received), or that processing of the response failed due to an
   * error.
   *
   * @param key - The unique identifier that was used when the target resource was
   *  started. Must be non-empty.
   * @param error_message - A string describing the error. Should be non-empty.
   * @param error_type - A name describing the error's type. May be empty.
   * @param error_stack_trace - The full text of a stack trace describing the context
   * for the error. May be empty.
   * @param is_network_error - Whether the request failed due to a network connection
   *  issue, such as DNS lookup failure, connection timeout, etc. Used to categorize the
   *  resulting RUM Error in either the "network" or "exception" category.
   * @param status_code - The HTTP status code received from the response, if a response
   *  was received.
   * @param attributes - An optional set of custom attributes describing the resource,
   *  provided as an Attribute with ValueType::Object, to be merged with any custom
   *  attribute values provided when the resource was started.
   * @param trace_context - An optional object containing distributed tracing
   *  information, or `std::nullopt` (the default value) for no distributed tracing. If
   *  a `ResourceTraceContext` is passed both in `StartResource` and here for the same
   *  `key`, the one passed here takes precedence. See @ref NetworkAdapter on how to
   *  obtain a `ResourceTraceContext`.
   */
  DATADOG_API void StopResourceWithError(
      std::string_view key,
      std::string_view error_message,
      std::string_view error_type = {},
      std::string_view error_stack_trace = {},
      bool is_network_error = false,
      int32_t status_code = 0,
      const Attribute& attributes = Attribute(),
      const std::optional<ResourceTraceContext>& trace_context = std::nullopt
  );

  /**
   * Records that the application has encountered an error in the context of the current
   * view.
   *
   * @param source - The source of the error. If in doubt: 'source' covers errors due to
   *  bugs in the application's source; 'network' covers network issues; and 'custom' is
   *  resonable catch-all.
   * @param message - A string describing the error. Should be non-empty.
   * @param type - A name describing the error's type. May be empty.
   * @param stack_trace - The full text of a stack trace describing the context for the
   *  error. May be empty.
   * @param attributes - An optional set of custom attributes describing the error,
   *  provided as an Attribute with ValueType::Object.
   */
  DATADOG_API void AddError(
      RumErrorSource source,
      std::string_view message,
      std::string_view type = {},
      std::string_view stack_trace = {},
      const Attribute& attributes = Attribute()
  );

  /**
   * Records that the application encountered a long task (a period during which the
   * main thread was blocked for an extended duration) in the context of the current
   * view.
   *
   * @param duration - The duration of the long task. Must be positive.
   * @param attributes - An optional set of custom attributes describing the long task,
   *  provided as an Attribute with ValueType::Object.
   */
  DATADOG_API void AddLongTask(
      Duration duration, const Attribute& attributes = Attribute()
  );

  /**
   * Reports that the application's first interactive frame has been presented to the
   * user. The SDK computes the duration from process launch to this call and emits a
   * vital event with `vital.type = "app_launch"` and
   * `vital.app_launch_metric = "ttid"` (time-to-initial-display).
   *
   * This method should be called at most once, as early as the first interactive frame
   * is presented. If called when no view is active, the event is still emitted with
   * empty view context fields. If called more than once, subsequent calls are silently
   * dropped.
   */
  DATADOG_API void ReportAppDisplayInitialized();

  /**
   * Reports that the application is fully loaded and interactive. The SDK computes
   * the duration from process launch to this call and emits a vital event with
   * `vital.type = "app_launch"` and `vital.app_launch_metric = "ttfd"`
   * (time-to-full-display).
   *
   * This method should be called at most once, when the application is fully loaded
   * and interactive. If called when no view is active, the event is still emitted with
   * empty view context fields. If called more than once, subsequent calls are silently
   * dropped.
   */
  DATADOG_API void ReportAppFullyDisplayed();

  /**
   * Reports that the application is now in the foreground. RUM timeseries (see
   * RumConfig::SetTimeseriesConfiguration()) are only collected in the foreground; the
   * state before the first report is TimeseriesConfiguration's initial value.
   * Thread-safe; may be called while the SDK is stopped, and the state is kept across
   * restarts.
   *
   * This API is in preview and may change in future releases.
   */
  DATADOG_API void OnEnterForeground();

  /**
   * Reports that the application is now in the background: timeseries collection stops,
   * and the data collected so far is written. See OnEnterForeground().
   *
   * This API is in preview and may change in future releases.
   */
  DATADOG_API void OnEnterBackground();

  /**
   * Records the start of a operation (e.g. login, checkout, upload).
   *
   * Each call emits a vital operation step event with step_type "start". The backend
   * aggregates start/stop steps into full operations with computed duration and success
   * rate.
   *
   * This API is in preview and may change in future releases.
   *
   * @param name - The name of the operation. Must be non-empty.
   * @param operation_key - An optional key to distinguish parallel instances of the
   * same operation. Must be non-empty if provided.
   * @param attributes - An optional set of custom attributes for this event.
   */
  DATADOG_API void StartOperation(
      std::string_view name,
      std::string_view operation_key = {},
      const Attribute& attributes = Attribute()
  );

  /**
   * Records the successful completion of a operation.
   *
   * Each call emits a vital operation step event with step_type "end" and no failure
   * reason.
   *
   * This API is in preview and may change in future releases.
   *
   * @param name - The name of the operation. Must be non-empty.
   * @param operation_key - An optional key to distinguish parallel instances of the
   * same operation. Must be non-empty if provided.
   * @param attributes - An optional set of custom attributes for this event.
   */
  DATADOG_API void SucceedOperation(
      std::string_view name,
      std::string_view operation_key = {},
      const Attribute& attributes = Attribute()
  );

  /**
   * Records the failure of a operation.
   *
   * Each call emits a vital operation step event with step_type "end" and the specified
   * failure reason.
   *
   * This API is in preview and may change in future releases.
   *
   * @param name - The name of the operation. Must be non-empty.
   * @param failure_reason - The reason the operation failed.
   * @param operation_key - An optional key to distinguish parallel instances of the
   * same operation. Must be non-empty if provided.
   * @param attributes - An optional set of custom attributes for this event.
   */
  DATADOG_API void FailOperation(
      std::string_view name,
      RumOperationFailureReason failure_reason,
      std::string_view operation_key = {},
      const Attribute& attributes = Attribute()
  );

 private:
  // Forbid copying/moving: we use std::shared_ptr<Rum> at the API boundary
  Rum(const Rum&) = delete;
  Rum& operator=(const Rum&) = delete;
  Rum(Rum&&) = delete;
  Rum& operator=(Rum&&) = delete;

  std::shared_ptr<impl::Rum> _impl;
  DiagnosticHandler _diagnostic_handler;
  DiagnosticLevel _diagnostic_threshold;
};

}  // namespace datadog
