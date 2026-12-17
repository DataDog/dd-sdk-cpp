// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "datadog/timestamp.hpp"

#include "datadog/impl/core/platform/clock.hpp"
#include "datadog/impl/core/scheduler.hpp"
#include "datadog/impl/rum/timeseries/bound_session.hpp"
#include "datadog/impl/rum/timeseries/pipeline.hpp"
#include "datadog/impl/types/diagnostics.hpp"

// Test-only access to the state of datadog::impl::TimeseriesCollector
struct TimeseriesCollectorTestAccess;

namespace datadog::impl {

/**
 * Starts and stops the timeseries pipelines as the RUM session and the application
 * visibility change. Collection runs while there is a sampled, active session that has
 * not expired, and the application is in the foreground.
 *
 * When these conditions start to hold, pipelines bound to the session are created and
 * scheduled. When any of them stops holding (the session ends or is renewed, the
 * application leaves the foreground, the session expires, or Shutdown() is called), the
 * tasks are cancelled and the pipelines closed, which writes what they buffer, then
 * dropped. Cancel() does not wait for a run already dispatched: that run still reads,
 * but its closed pipeline drops the point.
 *
 * Without RUM commands, the session expires without RUM noticing (it only checks on the
 * next command). Every sampling run therefore checks the session's expiry deadline
 * first: once it has passed, the run reads nothing and stops collection. A command
 * issued before the deadline but processed later can still keep the session alive;
 * collection then restarts when that command is processed.
 *
 * Thread-safe: every method may be called from any thread. The state is guarded by a
 * mutex that is held while the dependencies are called, so none of them may call back
 * into the collector.
 */
class TimeseriesCollector final
    : public std::enable_shared_from_this<TimeseriesCollector> {
 public:
  using PipelinesFactory = std::function<
      std::vector<std::shared_ptr<IPipeline>>(const TimeseriesBoundSession&)>;

  /** `scheduler` and `clock` must outlive the collector and every task it schedules. */
  static std::shared_ptr<TimeseriesCollector> Create(
      PipelinesFactory pipelines_factory,
      IScheduler& scheduler,
      const platform::IClock& clock,
      DiagnosticLogger logger,
      bool is_foreground
  );

  /**
   * Shuts the collector down if it was not already: releasing it while collecting
   * leaves no task on the scheduler, and flushes what is buffered.
   */
  ~TimeseriesCollector();
  TimeseriesCollector(const TimeseriesCollector&) = delete;
  TimeseriesCollector& operator=(const TimeseriesCollector&) = delete;
  TimeseriesCollector(TimeseriesCollector&&) = delete;
  TimeseriesCollector& operator=(TimeseriesCollector&&) = delete;

  /**
   * Called after every RUM command with the session timeseries can be collected for,
   * or std::nullopt if there is none (no session, unsampled, or stopped).
   */
  void SetSessionState(const std::optional<TimeseriesBoundSession>& new_session);

  /** Called when the application enters or leaves the foreground. */
  void SetForeground(bool is_foreground);

  /**
   * Stops collection for good, flushing what is buffered. Called when the SDK is about
   * to stop, while the context queue still accepts the flushed data. Later calls, and
   * sampling runs still in flight, start nothing.
   */
  void Shutdown();

 private:
  friend struct ::TimeseriesCollectorTestAccess;

  TimeseriesCollector(
      PipelinesFactory pipelines_factory,
      IScheduler& scheduler,
      const platform::IClock& clock,
      DiagnosticLogger logger,
      bool is_foreground
  );

  // Called by a sampling run, on the scheduler thread, that saw the session expire.
  // The expiry is checked again under the lock: a command may have pushed the deadline
  // back since
  void OnSessionExpired();

  // Failures met while _state_mutex is held. They are logged only once it is released:
  // the application's diagnostic handler may call back into the SDK
  struct Failures final {
    // Pipelines the scheduler refused to schedule
    size_t unscheduled_pipelines = 0;
    // Final batches the context thread rejected when their pipeline was closed
    size_t rejected_batches = 0;
  };

  // Logs the failures; must be called without holding _state_mutex
  void LogFailures(const Failures& failures) const;

  // The functions below require _state_mutex. They record their failures in `failures`

  // Applies a session reported by SetSessionState()
  void UpdateSessionState(
      const std::optional<TimeseriesBoundSession>& new_session, Failures& failures
  );

  // Collection is running while `_pipelines` is not empty. Stops collection if it may
  // not run (a no-op if nothing is collected), starts it if it may and nothing is
  // collected
  void ToggleCollection(Failures& failures);
  void StartCollection(Failures& failures);
  void StopCollection(Failures& failures);

  const PipelinesFactory _pipelines_factory;
  IScheduler* const _scheduler;
  // Receives the result of every sampling run: logs the exceptions
  const std::shared_ptr<Callback<void>> _sampling_callback;
  const platform::IClock* const _clock;
  const DiagnosticLogger _logger;
  // Expiry deadline of the current session; also read by the sampling runs without
  // taking _state_mutex
  const std::shared_ptr<std::atomic<Timestamp>> _expiry_deadline =
      std::make_shared<std::atomic<Timestamp>>(Timestamp{});

  mutable std::mutex _state_mutex;
  // The sampled, active RUM session, as of the last command: its expiry deadline moves
  // forward with user interactions. Guarded by _state_mutex
  std::optional<TimeseriesBoundSession> _current_session;
  // Whether the application is in the foreground; guarded by _state_mutex
  bool _is_foreground;
  // Set by Shutdown(): collection never starts again. Guarded by _state_mutex
  bool _is_shut_down = false;
  // Pipelines of the running collection, and their tasks on the scheduler; guarded by
  // _state_mutex
  std::vector<std::shared_ptr<IPipeline>> _pipelines;
  std::vector<Scheduler::TaskId> _task_ids;
};

}  // namespace datadog::impl
