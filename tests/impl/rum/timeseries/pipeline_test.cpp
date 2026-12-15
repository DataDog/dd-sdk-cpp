// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/rum/timeseries/pipeline.hpp"

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "datadog/impl/core/scheduler.hpp"

#include "impl/rum/timeseries/fakes.hpp"
#include "support/diagnostics.hpp"

using namespace datadog;
using namespace datadog::impl;
using namespace timeseries_test;
using namespace std::chrono_literals;

TEST_CASE("Pipeline", "[unit][rum][timeseries]") {
  SECTION("M report the reader's interval W asked") {
    Fixture f;
    CHECK(f.pipeline->Interval() == 10ms);
  }

  SECTION("M write one event per full buffer W points are read") {
    Fixture f;

    for (int i = 0; i < 2; i++) {
      f.pipeline->Execute();
    }
    CHECK(f.writer_capture.events.empty());

    f.pipeline->Execute();
    CHECK(f.writer_capture.events.size() == 1);

    for (int i = 0; i < 6; i++) {
      f.pipeline->Execute();
    }
    REQUIRE(f.writer_capture.events.size() == 3);
    REQUIRE(f.factory_state->batches.size() == 3);
    CHECK(f.factory_state->batches[0] == Range(0, 3));
    CHECK(f.factory_state->batches[1] == Range(3, 3));
    CHECK(f.factory_state->batches[2] == Range(6, 3));
    CHECK(f.writer_capture.events[0] == "event:1");
    CHECK(f.diagnostics.TotalSize() == 0);
  }

  SECTION("M register its session W a point is collected") {
    Fixture f;
    f.reader->available = false;
    f.Execute(1);
    CHECK_FALSE(f.collected_sessions_registry->IsTimeseriesCollected(SomeSession()));

    f.reader->available = true;
    f.Execute(1);  // the buffer is not full yet: registered anyway
    CHECK(f.collected_sessions_registry->IsTimeseriesCollected(SomeSession()));
    CHECK(f.writer_capture.events.empty());
  }

  SECTION("M tag the batch with its bound session W batch is written") {
    Fixture f;
    f.Execute(3);
    REQUIRE(f.factory_state->sessions.size() == 1);
    const TimeseriesBoundSession& session = f.factory_state->sessions[0];
    CHECK(session.session_id == SomeSession());
    CHECK(session.application_id == SomeApplication());
    CHECK(session.type == RumSessionType::User);
    CHECK(session.precondition == RumSessionPrecondition::InactivityTimeout);
  }

  SECTION("M write the partial batch W closed") {
    Fixture f;

    SECTION("M write nothing W buffer is empty") {
      CHECK(f.Close());
      CHECK(f.writer_capture.events.empty());
      CHECK(f.factory_state->batches.empty());
    }

    SECTION("M write it W buffer is partially filled") {
      f.pipeline->Execute();
      f.pipeline->Execute();
      CHECK(f.Close());
      REQUIRE(f.factory_state->batches.size() == 1);
      CHECK(f.factory_state->batches[0] == Range(0, 2));
    }
  }

  SECTION("M drop the points and not register the session W executed after Close") {
    // A run the scheduler dispatched just before the collector cancelled the task
    Fixture f;
    CHECK(f.Close());

    f.Execute(3);  // would fill the buffer

    CHECK(f.posts == 0);
    CHECK(f.writer_capture.events.empty());
    CHECK_FALSE(f.collected_sessions_registry->IsTimeseriesCollected(SomeSession()));
  }

  SECTION("M log an error and drop the batch W the post is rejected") {
    Fixture f;
    f.reject = true;
    f.Execute(3);
    CHECK(f.posts == 1);
    CHECK(f.writer_capture.events.empty());
    REQUIRE(f.diagnostics.error.size() == 1);
    CHECK(f.diagnostics.error[0].find("dropping batch") != std::string::npos);

    // The batch is gone, not retried
    f.reject = false;
    CHECK(f.Close());
    CHECK(f.posts == 1);
    CHECK(f.writer_capture.events.empty());
  }

  SECTION("M return false and log nothing W the batch posted on close is rejected") {
    Fixture f;
    f.Execute(2);
    f.reject = true;

    CHECK_FALSE(f.Close());

    CHECK(f.posts == 1);
    CHECK(f.writer_capture.events.empty());
    CHECK(f.diagnostics.TotalSize() == 0);

    // The batch is gone, not retried
    f.reject = false;
    CHECK(f.Close());
    CHECK(f.posts == 1);
  }

  SECTION("M let the diagnostic handler call back into the pipeline W a post fails") {
    // A handler logging under the buffer mutex would deadlock on the callback
    Fixture f;
    f.reject = true;
    f.diagnostics_callback = [&f] { CHECK(f.Close()); };

    f.Execute(3);

    REQUIRE(f.diagnostics.error.size() == 1);
  }

  SECTION("M skip the point W reader has no value") {
    Fixture f;
    f.pipeline->Execute();
    f.reader->available = false;
    f.pipeline->Execute();
    f.pipeline->Execute();
    f.pipeline->Execute();
    CHECK(f.writer_capture.events.empty());

    f.reader->available = true;
    f.pipeline->Execute();
    f.pipeline->Execute();
    REQUIRE(f.factory_state->batches.size() == 1);
    CHECK(f.factory_state->batches[0] == Range(0, 3));
  }

  SECTION("M drop the batch and log W encoding fails") {
    Fixture f;
    f.factory_state->fail = true;

    for (int i = 0; i < 9; i++) {
      f.pipeline->Execute();
    }
    CHECK(f.factory_state->contexts.size() == 3);  // encode attempted each time
    CHECK(f.writer_capture.events.empty());
    CHECK(f.diagnostics.error.size() == 3);

    // Recovery: later batches are written
    f.factory_state->fail = false;
    for (int i = 0; i < 3; i++) {
      f.pipeline->Execute();
    }
    CHECK(f.writer_capture.events.size() == 1);
    CHECK(f.diagnostics.error.size() == 3);
  }

  SECTION("M drop the batch and log W writing fails") {
    Fixture f;
    f.writer_capture.result = false;

    for (int i = 0; i < 6; i++) {
      f.pipeline->Execute();
    }
    f.pipeline->Execute();
    f.Close();
    CHECK(f.writer_capture.events.size() == 3);  // attempted each time
    CHECK(f.diagnostics.error.size() == 3);
  }

  SECTION("M write the posted batch W pipeline is released before it runs") {
    Fixture f;
    f.hold = true;
    for (int i = 0; i < 3; i++) {
      f.pipeline->Execute();
    }
    REQUIRE(f.held.size() == 1);

    f.pipeline.reset();  // the posted function keeps the pipeline alive
    f.Run(f.held[0]);
    REQUIRE(f.writer_capture.events.size() == 1);
    CHECK(f.factory_state->batches[0] == Range(0, 3));
  }

  SECTION("M write its own batch W several posted functions run") {
    Fixture f;
    f.hold = true;
    for (int i = 0; i < 6; i++) {
      f.pipeline->Execute();
    }
    REQUIRE(f.held.size() == 2);

    f.Run(f.held[0]);
    REQUIRE(f.factory_state->batches.size() == 1);
    CHECK(f.factory_state->batches[0] == Range(0, 3));

    f.Run(f.held[1]);
    REQUIRE(f.factory_state->batches.size() == 2);
    CHECK(f.factory_state->batches[1] == Range(3, 3));
  }

  SECTION("M post batches W driven by a real Scheduler") {
    Fixture f(2);
    std::atomic<bool> posted{false};
    struct Noop final : Callback<void> {
      void OnSuccess() override {}
      void OnFailure(std::exception_ptr) override {}
    };

    {
      Scheduler scheduler;
      auto pipeline = f.pipeline;
      const auto id = scheduler.Schedule<void>(
          5ms, [pipeline] { pipeline->Execute(); }, std::make_shared<Noop>()
      );
      REQUIRE(id.has_value());

      const auto deadline = std::chrono::steady_clock::now() + 10s;
      while (f.posts.load() == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(1ms);
      }
      posted = f.posts.load() > 0;
      scheduler.Shutdown(true);
    }

    REQUIRE(posted);
    // Synchronous posting wrote on the scheduler thread; Shutdown joined it
    REQUIRE_FALSE(f.factory_state->batches.empty());
    f.writer_capture.CheckCleanWrites();
    CHECK(f.factory_state->batches[0] == Range(0, 2));
  }
}

TEST_CASE("Pipeline thread-safety", "[unit][rum][timeseries][thread-safety]") {
  SECTION("M write the points read before Close in order, once W Close races Execute") {
    Fixture f(7);
    f.hold = true;  // posted batches are collected, then run on the "context thread"
    constexpr int ITERATIONS = 20000;

    // Runs the posted batches. Only the executor thread (and the main thread after the
    // join) calls it, so it stands in for the single context thread. The closer only
    // posts batches and never runs them: it must not contend for anything else, or an
    // unfair mutex (e.g. SRWLOCK on Windows) can starve the executor
    auto drain_posted = [&] {
      std::vector<ContextThreadFunc> funcs;
      {
        std::lock_guard lock(f.mutex);
        funcs.swap(f.held);
      }
      for (const auto& func : funcs) {
        f.Run(func);
      }
    };

    std::atomic<bool> done{false};
    std::thread executor([&] {
      for (int i = 0; i < ITERATIONS; i++) {
        f.pipeline->Execute();
        drain_posted();
      }
      done = true;
    });
    std::thread closer([&] {
      // Closes mid-stream, then keeps closing while the executor still reads
      while (!done && f.reader->reads.load() < ITERATIONS / 2) {
        std::this_thread::yield();
      }
      while (!done) {
        f.Close();
      }
    });
    executor.join();
    closer.join();
    drain_posted();

    // Batches are written serially, and every point buffered before the first Close()
    // is written while none read afterwards is: the values written are 0, 1, 2... in
    // order, without a gap or a duplicate
    int64_t expected = 0;
    bool gapless = true;
    for (const auto& batch : f.factory_state->batches) {
      CHECK_FALSE(batch.empty());
      for (const int64_t value : batch) {
        gapless = gapless && value == expected;
        expected++;
      }
    }
    CHECK(gapless);
    // The closer started once half of the points were read; the last of them may have
    // been read during the first Close()
    CHECK(expected >= ITERATIONS / 2 - 1);
  }
}
