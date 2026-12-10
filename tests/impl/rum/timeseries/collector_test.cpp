// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/rum/timeseries/collector.hpp"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "datadog/impl/core/scheduler.hpp"
#include "datadog/impl/rum/timeseries/pipeline.hpp"

#include "impl/rum/timeseries/fakes.hpp"
#include "mock/clock.hpp"
#include "support/diagnostics.hpp"
#include "support/rum_test_access.hpp"

using namespace datadog;
using namespace datadog::impl;
using namespace timeseries_test;
using namespace std::chrono_literals;

namespace {

/** Pipeline counting the calls it receives; bound to the session it was created for. */
class CountingPipeline final : public IPipeline {
 public:
  explicit CountingPipeline(TimeseriesBoundSession in_session, Duration interval)
      : session(std::move(in_session)), _interval(interval) {}

  Duration Interval() const override { return _interval; }
  void Execute() override { executes++; }
  void Flush() override { flushes++; }

  const TimeseriesBoundSession session;
  size_t executes = 0;
  size_t flushes = 0;

 private:
  const Duration _interval;
};

/** IScheduler forwarding every call to the functions a test sets. */
class FakeScheduler final : public IScheduler {
 public:
  std::function<std::optional<Scheduler::TaskId>(Duration, std::function<void()>)>
      on_schedule;
  std::function<void(Scheduler::TaskId)> on_cancel;

  std::optional<TaskId> Schedule(
      Duration period,
      Callback<void>::Task task,
      std::shared_ptr<Callback<void>> /*callback*/
  ) override {
    return on_schedule(period, std::move(task));
  }
  bool Cancel(TaskId task_id) override {
    on_cancel(task_id);
    return true;
  }
};

/**
 * Drives a TimeseriesCollector without threads: scheduled tasks run only when the test
 * asks for it.
 */
struct Harness final {
  MockClock clock;
  DiagnosticMessageBuffer diagnostics;
  size_t pipelines_per_session = 2;
  bool schedule_fails = false;

  std::vector<std::shared_ptr<CountingPipeline>> created;
  std::map<Scheduler::TaskId, std::function<void()>> tasks;
  std::vector<Duration> scheduled_periods;
  std::vector<Scheduler::TaskId> cancelled;
  Scheduler::TaskId next_task_id = 1;

  FakeScheduler scheduler;
  std::shared_ptr<TimeseriesCollector> collector;

  explicit Harness(bool is_foreground = true) {
    clock.FreezeAt(Timestamp{std::chrono::hours(500'000)});
    scheduler.on_schedule = [this](
                                Duration period, std::function<void()> task
                            ) -> std::optional<Scheduler::TaskId> {
      if (schedule_fails) {
        return std::nullopt;
      }
      scheduled_periods.push_back(period);
      const Scheduler::TaskId id = next_task_id++;
      tasks.emplace(id, std::move(task));
      return id;
    };
    scheduler.on_cancel = [this](Scheduler::TaskId id) {
      cancelled.push_back(id);
      tasks.erase(id);
    };
    collector = TimeseriesCollector::Create(
        [this](const TimeseriesBoundSession& session) {
          std::vector<std::shared_ptr<IPipeline>> pipelines;
          for (size_t i = 0; i < pipelines_per_session; i++) {
            auto pipeline = std::make_shared<CountingPipeline>(session, 1s);
            created.push_back(pipeline);
            pipelines.push_back(pipeline);
          }
          return pipelines;
        },
        scheduler,
        clock,
        diagnostics.CreateTestLogger(),
        is_foreground
    );
  }

  /** Runs every scheduled task once, as one tick of the scheduler. */
  void Tick() {
    // Copy: a task never changes the set of tasks synchronously, but be safe
    const auto snapshot = tasks;
    for (const auto& [id, task] : snapshot) {
      task();
    }
  }

  TimeseriesBoundSession State(UUID session_id, Duration time_to_expiry = 15min) {
    TimeseriesBoundSession state = SessionState();
    state.session_id = session_id;
    state.expiry_deadline = clock.Now() + time_to_expiry;
    return state;
  }

  size_t TotalExecutes() const {
    size_t total = 0;
    for (const auto& pipeline : created) {
      total += pipeline->executes;
    }
    return total;
  }
};

}  // namespace

TEST_CASE("TimeseriesCollector session lifecycle", "[unit][rum][timeseries]") {
  SECTION("M collect nothing W there is no session") {
    Harness h;
    h.collector->SetSessionState(std::nullopt);

    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    CHECK(h.created.empty());
    CHECK(h.tasks.empty());
  }

  SECTION("M schedule one task per pipeline W a session starts") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession()));

    REQUIRE(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    REQUIRE(h.created.size() == 2);
    CHECK(h.created[0]->session.session_id == SomeSession());
    CHECK(h.tasks.size() == 2);
    CHECK(h.scheduled_periods == std::vector<Duration>{1s, 1s});

    h.Tick();
    CHECK(h.created[0]->executes == 1);
    CHECK(h.created[1]->executes == 1);
  }

  SECTION("M keep the same pipelines W later commands keep the same session") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession()));
    h.collector->SetSessionState(h.State(SomeSession()));
    h.collector->SetSessionState(h.State(SomeSession()));

    CHECK(h.created.size() == 2);
    CHECK(h.tasks.size() == 2);
    CHECK(h.cancelled.empty());
  }

  SECTION("M cancel then flush W the session ends") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession()));

    h.collector->SetSessionState(std::nullopt);

    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    CHECK(h.cancelled.size() == 2);
    CHECK(h.tasks.empty());
    CHECK(h.created[0]->flushes == 1);
    CHECK(h.created[1]->flushes == 1);
  }

  SECTION("M replace the pipelines W the session is renewed") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession()));

    h.collector->SetSessionState(h.State(OtherSession()));

    REQUIRE(h.created.size() == 4);
    CHECK(h.created[0]->flushes == 1);
    CHECK(h.created[1]->flushes == 1);
    CHECK(h.created[2]->session.session_id == OtherSession());
    CHECK(h.created[2]->flushes == 0);
    CHECK(h.tasks.size() == 2);

    h.Tick();
    CHECK(h.created[0]->executes == 0);
    CHECK(h.created[2]->executes == 1);
  }

  SECTION("M collect for the next session W it starts after a gap") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession()));
    h.collector->SetSessionState(std::nullopt);

    h.collector->SetSessionState(h.State(OtherSession()));

    REQUIRE(h.created.size() == 4);
    CHECK(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    CHECK(h.created[2]->session.session_id == OtherSession());
  }

  SECTION("M log and skip a pipeline W it cannot be scheduled") {
    Harness h;
    h.schedule_fails = true;
    h.collector->SetSessionState(h.State(SomeSession()));

    CHECK(h.tasks.empty());
    CHECK(h.diagnostics.error.size() == 2);

    // The pipelines are still flushed when the session ends
    h.collector->SetSessionState(std::nullopt);
    CHECK(h.created[0]->flushes == 1);
    CHECK(h.cancelled.empty());
  }

  SECTION("M schedule nothing W the factory creates no pipeline") {
    Harness h;
    h.pipelines_per_session = 0;
    h.collector->SetSessionState(h.State(SomeSession()));

    CHECK(h.tasks.empty());
    CHECK(h.diagnostics.TotalSize() == 0);
  }
}

TEST_CASE("TimeseriesCollector visibility", "[unit][rum][timeseries]") {
  SECTION("M collect nothing W the app is in the background") {
    Harness h(false);
    h.collector->SetSessionState(h.State(SomeSession()));

    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    CHECK(h.created.empty());
  }

  SECTION("M start collecting W the app enters the foreground") {
    Harness h(false);
    h.collector->SetSessionState(h.State(SomeSession()));

    h.collector->SetForeground(true);

    CHECK(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    CHECK(h.created.size() == 2);
  }

  SECTION("M cancel and flush at once W the app enters the background") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession()));

    h.collector->SetForeground(false);

    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    CHECK(h.cancelled.size() == 2);
    CHECK(h.created[0]->flushes == 1);
  }

  SECTION("M create new pipelines for the same session W the app returns") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession()));
    h.collector->SetForeground(false);

    h.collector->SetForeground(true);

    REQUIRE(h.created.size() == 4);
    CHECK(h.created[2]->session.session_id == SomeSession());
    CHECK(h.tasks.size() == 2);
  }

  SECTION("M ignore repeated visibility reports") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession()));
    h.collector->SetForeground(true);
    h.collector->SetForeground(true);

    CHECK(h.created.size() == 2);
    CHECK(h.cancelled.empty());

    h.collector->SetForeground(false);
    h.collector->SetForeground(false);
    CHECK(h.cancelled.size() == 2);
    CHECK(h.created[0]->flushes == 1);
  }

  SECTION("M start nothing W the app enters the foreground without a session") {
    Harness h(false);
    h.collector->SetForeground(true);

    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    CHECK(h.created.empty());
  }
}

TEST_CASE("TimeseriesCollector session expiry", "[unit][rum][timeseries]") {
  SECTION("M sample W the deadline is ahead") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession(), 15min));
    h.clock.Tick(15min - 1ns);

    h.Tick();

    CHECK(h.TotalExecutes() == 2);
    CHECK(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
  }

  SECTION("M read nothing and stop collecting W the deadline has passed") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession(), 15min));
    h.clock.Tick(15min);

    h.Tick();

    CHECK(h.TotalExecutes() == 0);
    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    CHECK(h.cancelled.size() == 2);
    CHECK(h.created[0]->flushes == 1);
    CHECK(h.created[1]->flushes == 1);
  }

  SECTION("M stay stopped W commands keep reporting the expired session") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession(), 15min));
    const TimeseriesBoundSession expired = h.State(SomeSession(), 15min);
    h.clock.Tick(15min);
    h.Tick();

    h.collector->SetSessionState(expired);

    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    CHECK(h.created.size() == 2);
  }

  SECTION("M restart W a command pushes the deadline back for the same session") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession(), 15min));
    h.clock.Tick(15min);
    h.Tick();
    REQUIRE_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));

    // An interaction issued before the deadline was processed after the run saw it
    h.collector->SetSessionState(h.State(SomeSession(), 1min));

    CHECK(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    REQUIRE(h.created.size() == 4);
    h.Tick();
    CHECK(h.created[2]->executes == 1);
  }

  SECTION("M collect for the next session W the expired one is renewed") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession(), 15min));
    h.clock.Tick(15min);
    h.Tick();

    h.collector->SetSessionState(h.State(OtherSession()));

    CHECK(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    REQUIRE(h.created.size() == 4);
    CHECK(h.created[2]->session.session_id == OtherSession());
  }

  SECTION("M not start W the session expired while in the background") {
    Harness h(false);
    h.collector->SetSessionState(h.State(SomeSession(), 15min));
    h.clock.Tick(20min);

    h.collector->SetForeground(true);

    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    CHECK(h.created.empty());
  }

  SECTION("M stop again W a restarted collection reaches its deadline") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession(), 15min));
    h.clock.Tick(15min);
    h.Tick();
    h.collector->SetSessionState(h.State(SomeSession(), 1min));
    h.clock.Tick(1min);

    h.Tick();

    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
  }
}

TEST_CASE("TimeseriesCollector shutdown", "[unit][rum][timeseries]") {
  SECTION("M cancel and flush W shut down while collecting") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession()));

    h.collector->Shutdown();

    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    CHECK(h.cancelled.size() == 2);
    CHECK(h.created[0]->flushes == 1);
  }

  SECTION("M ignore a pending stop request W shut down") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession(), 15min));
    h.clock.Tick(15min);
    h.Tick();

    h.collector->Shutdown();

    CHECK(h.created[0]->flushes == 1);
  }

  SECTION("M not restart W a run that saw the expiry resumes after shut down") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession(), 15min));
    h.clock.Tick(15min);
    // The run saw the deadline pass, then pauses before OnSessionExpired(); meanwhile a
    // command pushes the deadline back and the SDK shuts down
    h.collector->SetSessionState(h.State(SomeSession(), 1min));
    h.collector->Shutdown();

    TimeseriesCollectorTestAccess::OnSessionExpired(*h.collector);

    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    CHECK(h.created.size() == 2);
    CHECK(h.tasks.empty());
  }

  SECTION("M cancel and flush W destroyed while collecting") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession()));

    h.collector.reset();

    CHECK(h.cancelled.size() == 2);
    CHECK(h.tasks.empty());
    CHECK(h.created[0]->flushes == 1);
    CHECK(h.created[1]->flushes == 1);
  }

  SECTION("M not cancel or flush again W destroyed after shut down") {
    Harness h;
    h.collector->SetSessionState(h.State(SomeSession()));
    h.collector->Shutdown();

    h.collector.reset();

    CHECK(h.cancelled.size() == 2);
    CHECK(h.created[0]->flushes == 1);
    CHECK(h.created[1]->flushes == 1);
  }

  SECTION("M start nothing W session or visibility changes after shut down") {
    Harness h(false);
    h.collector->SetSessionState(h.State(SomeSession()));
    h.collector->Shutdown();

    h.collector->SetForeground(true);
    h.collector->SetSessionState(h.State(OtherSession()));

    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*h.collector));
    CHECK(h.created.empty());
  }
}
