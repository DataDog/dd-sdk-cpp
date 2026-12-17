// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <utility>

#include "datadog/timestamp.hpp"

#include "datadog/impl/types/diagnostics.hpp"

namespace datadog::impl {

/**
 * Receives the outcome of every run of a scheduled task. Both methods are called on the
 * scheduler thread. An exception escaping either of them is logged and the task stays
 * scheduled; without exception support it terminates the program.
 *
 * Common part of Callback<T> and Callback<void>, which differ only in OnSuccess.
 */
class CallbackBase {
 public:
  CallbackBase() = default;
  // Non-copyable and non-movable: copying through a base reference would slice off the
  // derived listener's state. Callbacks are shared via std::shared_ptr, never copied.
  CallbackBase(const CallbackBase&) = delete;
  CallbackBase& operator=(const CallbackBase&) = delete;
  CallbackBase(CallbackBase&&) = delete;
  CallbackBase& operator=(CallbackBase&&) = delete;
  virtual ~CallbackBase() = default;

  /**
   * Called with the exception thrown by a run. Never called when the SDK is built
   * without exception support.
   */
  virtual void OnFailure(std::exception_ptr error) = 0;
};

template <typename T>
class Callback : public CallbackBase {
 public:
  using Task = std::function<T()>;

  /** Called with the task's result after each run that returns normally. */
  virtual void OnSuccess(T result) = 0;
};

template <>
class Callback<void> : public CallbackBase {
 public:
  using Task = std::function<void()>;

  /** Called after each run that returns normally. */
  virtual void OnSuccess() = 0;
};

/**
 * Runs periodic tasks returning nothing. Lets code that schedules tasks be tested with
 * a fake, without a real Scheduler and its thread. Its methods are thread-safe.
 */
class IScheduler {
 public:
  using TaskId = std::uint64_t;

  virtual ~IScheduler() = default;

  /** See Scheduler::Schedule(). */
  virtual std::optional<TaskId> Schedule(
      Duration period,
      Callback<void>::Task task,
      std::shared_ptr<Callback<void>> callback
  ) = 0;

  /** See Scheduler::Cancel(). */
  virtual bool Cancel(TaskId id) = 0;

 protected:
  IScheduler() = default;

  // Polymorphic base: copying/moving through a base reference would slice
  IScheduler(const IScheduler&) = delete;
  IScheduler& operator=(const IScheduler&) = delete;
  IScheduler(IScheduler&&) = delete;
  IScheduler& operator=(IScheduler&&) = delete;
};

/**
 * Runs periodic tasks on a dedicated background thread.
 *
 * The thread sleeps on a condition variable until the earliest task is due (or until
 * a task is added/cancelled, or the scheduler is shut down), so it never busy-waits.
 * Tasks run serially on the scheduler thread, outside of any internal lock, and use a
 * monotonic clock so wall-clock changes don't affect their cadence.
 *
 * Schedule(), Cancel() and Shutdown() are thread-safe. The destructor must not run
 * concurrently with a Shutdown() called from another thread than the scheduler's.
 */
class Scheduler final : public IScheduler {
 public:
  using TaskId = IScheduler::TaskId;

  /** Longest accepted period; keeps deadline arithmetic far from clock overflow. */
  static constexpr Duration MAX_PERIOD = std::chrono::hours(24 * 365);

  /** Starts the scheduler thread; `diagnostic_logger` reports exceptions from
   * callbacks. */
  explicit Scheduler(DiagnosticLogger diagnostic_logger = {});

  /**
   * Equivalent to Shutdown(true), including after an earlier Shutdown(false). When run
   * from a task on the scheduler thread, which cannot join itself, the thread finishes
   * that run and exits on its own instead.
   */
  ~Scheduler() override;

  // Non-copyable: the scheduler owns its thread, so a copy would mean two owners of it.
  // Non-movable: a moved-from object would need null-state handling in every method;
  // pinning the object keeps that out. Hold it in a std::unique_ptr if it must move.
  Scheduler(const Scheduler&) = delete;
  Scheduler& operator=(const Scheduler&) = delete;
  Scheduler(Scheduler&&) = delete;
  Scheduler& operator=(Scheduler&&) = delete;

  /**
   * Schedules a task to run every `period`, first run one `period` from now. Runs are
   * fixed-rate: if a run overruns, the ticks it overran are skipped rather than run in
   * a burst, and the next run happens on the original grid. Tasks run serially, so
   * keep them short and offload long work to another thread.
   * The outcome of each run is reported to `callback`.
   *
   * Returns the ID used to cancel the task, or std::nullopt if the scheduler has been
   * shut down, the task or callback is empty, or the period is not positive or exceeds
   * MAX_PERIOD.
   */
  template <typename T>
  std::optional<TaskId> Schedule(
      Duration period,
      typename Callback<T>::Task task,
      std::shared_ptr<Callback<T>> callback
  ) {
    if (!task || !callback) {
      return std::nullopt;
    }
    return ScheduleRun(
        period, [task = std::move(task), callback = std::move(callback)] {
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
          // Callbacks run outside the try: an exception thrown by OnSuccess must not be
          // reported as a failure of the task
          if constexpr (std::is_void_v<T>) {
            try {
              task();
            } catch (...) {
              callback->OnFailure(std::current_exception());
              return;
            }
            callback->OnSuccess();
          } else {
            std::optional<T> result;
            try {
              result.emplace(task());
            } catch (...) {
              callback->OnFailure(std::current_exception());
              return;
            }
            callback->OnSuccess(std::move(*result));
          }
#else
          if constexpr (std::is_void_v<T>) {
            task();
            callback->OnSuccess();
          } else {
            callback->OnSuccess(task());
          }
#endif
        }
    );
  }

  /** IScheduler::Schedule(), for tasks returning nothing; see Schedule<T>(). */
  std::optional<TaskId> Schedule(
      Duration period,
      Callback<void>::Task task,
      std::shared_ptr<Callback<void>> callback
  ) override;

  /**
   * Cancels a scheduled task so it is never dispatched again. Returns false if no such
   * task is scheduled.
   *
   * Does not wait for a run already in progress or being dispatched: it may still
   * execute once after Cancel() returns. The task's closure stays alive until then, so
   * capture state by value or std::shared_ptr rather than by reference.
   */
  bool Cancel(TaskId id) override;

  /**
   * Stops the scheduler thread and drops all scheduled tasks. A run in progress is not
   * interrupted.
   *
   * @param wait If true, blocks until the in-progress run (if any) finishes and the
   *  thread has fully exited (it is joined). If false, returns immediately and the
   *  thread exits on its own; destruction or a later Shutdown(true) joins it.
   *  When called from a task on the scheduler thread, never blocks.
   */
  void Shutdown(bool wait);

 private:
  using Clock = std::chrono::steady_clock;

  struct Task final {
    Clock::time_point next_run;
    Clock::duration period;
    // Shared so a run can proceed outside the lock even if the task is cancelled
    std::shared_ptr<std::function<void()>> fn;
  };

  // Shared with the thread so it never outlives the state, even once detached by a
  // destructor running on it
  struct State final {
    explicit State(DiagnosticLogger logger) : diagnostic_logger(std::move(logger)) {}

    std::mutex mutex;
    std::condition_variable cv;
    bool stopped = false;
    // Set once the thread has been joined, for Shutdown(true) callers that did not join
    bool joined = false;
    TaskId next_id = 1;
    std::unordered_map<TaskId, Task> tasks;
    const DiagnosticLogger diagnostic_logger;
  };

  // Callback-less entry point; private so every task reports its outcome
  std::optional<TaskId> ScheduleRun(Duration period, std::function<void()> run);

  static void ThreadMain(const std::shared_ptr<State>& state);

  std::shared_ptr<State> _state;
  // Guarded by _state->mutex; empty once a Shutdown(true) has taken it to join it
  std::thread _thread;
  const std::thread::id _worker_id;
};

}  // namespace datadog::impl
