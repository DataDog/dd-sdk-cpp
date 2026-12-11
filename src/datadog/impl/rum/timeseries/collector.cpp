// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/rum/timeseries/collector.hpp"

#include <exception>
#include <utility>

#include "datadog/impl/types/assert.hpp"

namespace datadog::impl {

namespace {

/**
 * Receives the result of each sampling run (Scheduler requires one). A run returns
 * nothing, so only failures matter: an exception thrown by a run is logged, and the
 * task stays scheduled.
 */
class SamplingCallback final : public Callback<void> {
 public:
  explicit SamplingCallback(DiagnosticLogger logger) : _logger(std::move(logger)) {}

  void OnSuccess() override {}
  void OnFailure(std::exception_ptr /*error*/) override {
    _logger.Error("Timeseries sampling run threw an exception");
  }

 private:
  const DiagnosticLogger _logger;
};

}  // namespace

std::shared_ptr<TimeseriesCollector> TimeseriesCollector::Create(
    PipelinesFactory pipelines_factory,
    IScheduler& scheduler,
    const platform::IClock& clock,
    DiagnosticLogger logger,
    bool is_foreground
) {
  // Not make_shared: the constructor is private
  return std::shared_ptr<TimeseriesCollector>(new TimeseriesCollector(
      std::move(pipelines_factory), scheduler, clock, std::move(logger), is_foreground
  ));
}

TimeseriesCollector::TimeseriesCollector(
    PipelinesFactory pipelines_factory,
    IScheduler& scheduler,
    const platform::IClock& clock,
    DiagnosticLogger logger,
    bool is_foreground
)
    : _pipelines_factory(std::move(pipelines_factory)),
      _scheduler(&scheduler),
      _sampling_callback(std::make_shared<SamplingCallback>(std::move(logger))),
      _clock(&clock),
      _is_foreground(is_foreground) {
  DATADOG_ASSERT(_pipelines_factory, "timeseries collector requires a factory");
}

TimeseriesCollector::~TimeseriesCollector() {
  // No-op if Shutdown() was already called. Otherwise the tasks would outlive the
  // collector: they hold their pipelines, and once the deadline passes they could no
  // longer reach the collector to cancel themselves
  Shutdown();
}

void TimeseriesCollector::SetSessionState(
    const std::optional<TimeseriesBoundSession>& new_session
) {
  std::lock_guard lock(_state_mutex);
  const UUID new_session_id = new_session ? new_session->session_id : UUID::Zero;
  const UUID current_session_id =
      _current_session ? _current_session->session_id : UUID::Zero;
  if (new_session_id != current_session_id) {
    // Session started, ended or renewed: the pipelines of the previous session (if
    // any) must not write into the new one
    StopCollection();
    _current_session = new_session;
  } else if (new_session && _current_session) {
    // Same session. A command issued before the deadline but processed after a run saw
    // it pass keeps the session alive: collection resumes below
    _current_session->expiry_deadline = new_session->expiry_deadline;
  }
  if (new_session) {
    _expiry_deadline->store(new_session->expiry_deadline, std::memory_order_relaxed);
  }

  ToggleCollection();
}

void TimeseriesCollector::SetForeground(bool is_foreground) {
  std::lock_guard lock(_state_mutex);
  _is_foreground = is_foreground;
  ToggleCollection();
}

void TimeseriesCollector::Shutdown() {
  std::lock_guard lock(_state_mutex);
  // A sampling run that saw the expiry may still call OnSessionExpired() once a command
  // has pushed the deadline back: it must not start collection again
  _is_shut_down = true;
  StopCollection();
}

void TimeseriesCollector::ToggleCollection() {
  // The expiry is checked against the clock: RUM only notices it on the next command
  const bool can_collect = !_is_shut_down && _current_session && _is_foreground &&
                           _clock->Now() < _current_session->expiry_deadline;
  if (!can_collect) {
    StopCollection();
  } else if (_pipelines.empty()) {
    StartCollection();
  }
}

void TimeseriesCollector::StartCollection() {
  DATADOG_ASSERT(
      _current_session.has_value(), "timeseries collection requires a session"
  );
  DATADOG_ASSERT(_pipelines.empty(), "timeseries collection is already running");

  _pipelines = _pipelines_factory(*_current_session);

  const std::weak_ptr<TimeseriesCollector> weak_self = weak_from_this();
  for (const std::shared_ptr<IPipeline>& pipeline : _pipelines) {
    // The task holds the pipeline: Cancel() does not wait for a run already dispatched.
    // Such a run may even see the next session's deadline, as the deadline is shared,
    // but its pipeline is closed by then and drops what it reads
    auto task =
        [pipeline, expiry_deadline = _expiry_deadline, clock = _clock, weak_self] {
          if (clock->Now() < expiry_deadline->load(std::memory_order_relaxed)) {
            pipeline->Execute();
            return;
          }
          // The session has expired: read nothing more, and stop collecting
          if (auto self = weak_self.lock()) {
            self->OnSessionExpired();
          }
        };

    const std::optional<Scheduler::TaskId> task_id =
        _scheduler->Schedule(pipeline->Interval(), std::move(task), _sampling_callback);
    // Fails only for an invalid interval, or once the scheduler has stopped, which RUM
    // does only after dropping the collector. Not logged: _state_mutex is held, and the
    // application's diagnostic handler may call back into the SDK
    DATADOG_ASSERT(task_id.has_value(), "failed to schedule timeseries sampling");
    if (!task_id) {
      continue;
    }
    _task_ids.push_back(*task_id);
  }
}

void TimeseriesCollector::StopCollection() {
  for (const Scheduler::TaskId task_id : _task_ids) {
    _scheduler->Cancel(task_id);
  }
  for (const std::shared_ptr<IPipeline>& pipeline : _pipelines) {
    // Rejected only once the context queue has stopped, which RUM never lets happen
    // before shutting the collector down. Not logged: _state_mutex is held, and the
    // application's diagnostic handler may call back into the SDK
    const bool posted = pipeline->Close();
    DATADOG_ASSERT(posted, "timeseries batch rejected by the context thread");
  }
  _task_ids.clear();
  _pipelines.clear();
}

void TimeseriesCollector::OnSessionExpired() {
  std::lock_guard lock(_state_mutex);
  // Stops collection unless it has already stopped (e.g. the other pipeline's run in
  // the same tick saw the expiry first) or a command pushed the deadline back
  ToggleCollection();
}

}  // namespace datadog::impl
