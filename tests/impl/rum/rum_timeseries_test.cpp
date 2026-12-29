// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdint>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>

#include "datadog/rum.hpp"

#include "datadog/impl/core/platform/cpu_info_provider.hpp"
#include "datadog/impl/core/platform/memory_info_provider.hpp"
#include "datadog/impl/rum/rum.hpp"
#include "datadog/impl/rum/timeseries/collector.hpp"
#include "datadog/impl/rum/timeseries/configuration.hpp"

#include "impl/rum/timeseries/fakes.hpp"
#include "mock/clock.hpp"
#include "support/context.hpp"
#include "support/core.hpp"
#include "support/feature.hpp"
#include "support/json_validation.hpp"
#include "support/rum_test_access.hpp"

using namespace datadog;
using namespace datadog::impl;
using namespace std::chrono_literals;

namespace {

const UUID APPLICATION_ID = *UUID::Parse("a991ca10-4004-4004-4004-beefbeefbeef");

class FixedCpu final : public platform::ICpuInfoProvider {
 public:
  std::optional<Duration> CpuTime() const override { return 1s; }
  std::optional<uint32_t> LogicalCpuCount() const override { return 1; }
};

class FixedMemory final : public platform::IMemoryInfoProvider {
 public:
  std::optional<platform::MemoryUsage> Usage() const override {
    return platform::MemoryUsage{1024, 0};
  }
};

RumConfig TimeseriesRumConfig(bool initial_is_foreground) {
  return RumConfig(APPLICATION_ID)
      .SetTimeseriesConfiguration(TimeseriesConfiguration(initial_is_foreground));
}

/**
 * Starts RUM with timeseries enabled. The sampling interval is long enough that no run
 * happens during a test: the tests observe the collector state, not the data.
 */
struct Fixture final {
  MockClock clock;
  FeatureTest test{MOCK_CONTEXT};
  std::shared_ptr<impl::Rum> rum;
  bool started = false;

  explicit Fixture(const RumConfig& config) {
    clock.FreezeAtMilliseconds(1700000000000);
    rum = std::make_shared<impl::Rum>(
        config, clock, std::weak_ptr<SamplingDecisionProvider>{}
    );
    InternalTimeseriesConfiguration internal_config;
    internal_config.sampling_interval = 1h;
    RumTestAccess::SetTimeseriesInternals(
        *rum,
        internal_config,
        std::make_unique<FixedCpu>(),
        std::make_unique<FixedMemory>()
    );
  }

  ~Fixture() {
    if (started) {
      Stop();
    }
  }
  Fixture(const Fixture&) = delete;
  Fixture& operator=(const Fixture&) = delete;
  Fixture(Fixture&&) = delete;
  Fixture& operator=(Fixture&&) = delete;

  void Start() {
    test.Start(rum);
    started = true;
  }

  void Stop() {
    test.Stop(rum);
    started = false;
  }

  std::shared_ptr<const TimeseriesCollector> Collector() const {
    return RumTestAccess::GetTimeseriesCollector(*rum);
  }

  UUID SessionId() const {
    const CoreContext ctx = test.GetContextSync();
    return ctx.rum ? ctx.rum->session_id : UUID::Zero;
  }
};

}  // namespace

TEST_CASE("Rum timeseries configuration", "[unit][rum][timeseries]") {
  SECTION("M create no collector or scheduler W timeseries are not configured") {
    Fixture f{RumConfig(APPLICATION_ID)};
    f.Start();

    CHECK(f.Collector() == nullptr);
    CHECK_FALSE(RumTestAccess::HasScheduler(*f.rum));
  }

  SECTION("M create no collector or scheduler W the configuration has no type") {
    Fixture f(
        RumConfig(APPLICATION_ID)
            .SetTimeseriesConfiguration(TimeseriesConfiguration(true).SetTypes({}))
    );
    f.Start();

    CHECK(f.Collector() == nullptr);
    CHECK_FALSE(RumTestAccess::HasScheduler(*f.rum));
  }

  SECTION("M own a scheduler only while the SDK runs W timeseries are enabled") {
    Fixture f(TimeseriesRumConfig(true));
    CHECK_FALSE(RumTestAccess::HasScheduler(*f.rum));

    f.Start();
    CHECK(RumTestAccess::HasScheduler(*f.rum));

    f.Stop();
    CHECK_FALSE(RumTestAccess::HasScheduler(*f.rum));
  }

  SECTION("M follow the state reported before the SDK starts") {
    Fixture f(TimeseriesRumConfig(false));
    f.rum->OnEnterForeground();

    f.Start();

    REQUIRE(f.Collector() != nullptr);
    CHECK(TimeseriesCollectorTestAccess::IsCollecting(*f.Collector()));
  }

  SECTION("M collect for the first session W initially in the foreground") {
    Fixture f(TimeseriesRumConfig(true));
    f.Start();

    REQUIRE(f.Collector() != nullptr);
    CHECK(TimeseriesCollectorTestAccess::IsCollecting(*f.Collector()));
    CHECK(
        TimeseriesCollectorTestAccess::GetCollectedSessionId(*f.Collector()) ==
        f.SessionId()
    );
    CHECK(f.SessionId() != UUID::Zero);
  }

  SECTION("M wait for the foreground W initially in the background") {
    Fixture f(TimeseriesRumConfig(false));
    f.Start();

    REQUIRE(f.Collector() != nullptr);
    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*f.Collector()));

    f.rum->OnEnterForeground();
    CHECK(TimeseriesCollectorTestAccess::IsCollecting(*f.Collector()));

    f.rum->OnEnterBackground();
    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*f.Collector()));
  }
}

TEST_CASE("Rum timeseries session lifecycle", "[unit][rum][timeseries]") {
  SECTION("M stop collecting W the session is stopped") {
    Fixture f(TimeseriesRumConfig(true));
    f.Start();
    REQUIRE(TimeseriesCollectorTestAccess::IsCollecting(*f.Collector()));

    f.rum->StopSession();

    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*f.Collector()));
  }

  SECTION("M collect for the new session W a view starts after StopSession") {
    Fixture f(TimeseriesRumConfig(true));
    f.Start();
    const UUID first_session = f.SessionId();
    f.rum->StopSession();

    f.rum->StartView("home");

    CHECK(TimeseriesCollectorTestAccess::IsCollecting(*f.Collector()));
    CHECK(
        TimeseriesCollectorTestAccess::GetCollectedSessionId(*f.Collector()) ==
        f.SessionId()
    );
    CHECK(f.SessionId() != first_session);
  }

  SECTION("M collect for the renewed session W the session expires") {
    Fixture f(TimeseriesRumConfig(true));
    f.Start();
    const UUID first_session = f.SessionId();

    f.clock.Tick(5h);
    f.rum->StartView("home");

    CHECK(f.SessionId() != first_session);
    CHECK(
        TimeseriesCollectorTestAccess::GetCollectedSessionId(*f.Collector()) ==
        f.SessionId()
    );
  }

  SECTION("M collect nothing W the session is not sampled") {
    Fixture f(TimeseriesRumConfig(true).SetSessionSampleRate(0.0f));
    f.Start();
    f.rum->StartView("home");

    REQUIRE(f.Collector() != nullptr);
    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*f.Collector()));
  }
}

TEST_CASE("Rum timeseries SDK lifecycle", "[unit][rum][timeseries]") {
  SECTION("M stop collecting W the SDK is about to stop") {
    Fixture f(TimeseriesRumConfig(true));
    f.Start();
    const auto collector = f.Collector();
    REQUIRE(TimeseriesCollectorTestAccess::IsCollecting(*collector));

    f.rum->OnCoreStopRequested();

    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*collector));
    CHECK(f.Collector() == nullptr);
    // Commands and reports processed before the context queue stops don't restart it
    f.rum->StartView("home");
    f.rum->OnEnterForeground();
    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*collector));
    CHECK(f.Collector() == nullptr);
  }

  SECTION("M drop the collector W the SDK stops") {
    Fixture f(TimeseriesRumConfig(true));
    f.Start();

    f.Stop();

    CHECK(f.Collector() == nullptr);
  }

  SECTION("M collect for the new session W the SDK restarts") {
    Fixture f(TimeseriesRumConfig(true));
    f.Start();
    const UUID first_session = f.SessionId();
    f.Stop();

    f.Start();

    REQUIRE(f.Collector() != nullptr);
    CHECK(TimeseriesCollectorTestAccess::IsCollecting(*f.Collector()));
    CHECK(
        TimeseriesCollectorTestAccess::GetCollectedSessionId(*f.Collector()) ==
        f.SessionId()
    );
    CHECK(f.SessionId() != first_session);
  }

  SECTION("M keep the reported visibility W the SDK restarts") {
    Fixture f(TimeseriesRumConfig(true));
    f.Start();
    f.Stop();

    // Reported while the SDK is stopped
    f.rum->OnEnterBackground();
    f.Start();

    REQUIRE(f.Collector() != nullptr);
    CHECK_FALSE(TimeseriesCollectorTestAccess::IsCollecting(*f.Collector()));
  }
}

TEST_CASE("Rum timeseries flush on SDK stop", "[unit][rum][timeseries]") {
  SECTION("M write the partial batch with its session W the core stops") {
    // Given a running core with RUM collecting memory in the foreground, sampled often
    // enough that a point is buffered quickly, into a buffer that never fills
    auto test = CoreTestHarness::Init();
    test.clock.FreezeAtMilliseconds(1700000000000);
    auto rum = std::make_shared<impl::Rum>(
        RumConfig(APPLICATION_ID)
            .SetTimeseriesConfiguration(
                TimeseriesConfiguration(true).SetTypes({TimeseriesType::Memory})
            ),
        test.clock,
        std::weak_ptr<SamplingDecisionProvider>{}
    );
    InternalTimeseriesConfiguration internal_config;
    internal_config.buffer_size = 1000000;
    internal_config.sampling_interval = 1ms;
    RumTestAccess::SetTimeseriesInternals(
        *rum,
        internal_config,
        std::make_unique<FixedCpu>(),
        std::make_unique<FixedMemory>()
    );
    REQUIRE(test.core.RegisterFeature(rum));
    REQUIRE(test.core.Start());

    // And a point buffered for the first session, which starts on the context thread
    UUID session_id = UUID::Zero;
    REQUIRE(timeseries_test::WaitFor([&] {
      const auto collector = RumTestAccess::GetTimeseriesCollector(*rum);
      session_id =
          collector ? TimeseriesCollectorTestAccess::GetCollectedSessionId(*collector)
                    : UUID::Zero;
      return session_id != UUID::Zero;
    }));
    REQUIRE(timeseries_test::WaitFor([&] {
      return RumTestAccess::IsTimeseriesCollected(*rum, session_id);
    }));

    // When the core stops
    test.core.Stop();

    // Then the buffered points are written before the context queue stops, and
    // uploaded with the session they were collected for
    const nlohmann::json events = MergeNdjson(test.client.requests);
    size_t memory_events = 0;
    for (const nlohmann::json& event : events) {
      if (event.value("type", "") != "timeseries" ||
          event["timeseries"].value("name", "") != "memory") {
        continue;
      }
      memory_events++;
      CHECK(event["session"]["id"] == session_id.ToString());
      CHECK_FALSE(event["timeseries"]["data"]["timestamps"].empty());
    }
    CHECK(memory_events == 1);
    CHECK(test.diagnostics.error.empty());
  }
}
