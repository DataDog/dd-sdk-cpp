// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>

#include "datadog/rum.hpp"

#include "datadog/impl/core/platform/cpu_info_provider.hpp"
#include "datadog/impl/core/platform/memory_info_provider.hpp"
#include "datadog/impl/rum/rum.hpp"
#include "datadog/impl/rum/timeseries/collector.hpp"
#include "datadog/impl/rum/timeseries/configuration.hpp"

#include "mock/clock.hpp"
#include "support/context.hpp"
#include "support/feature.hpp"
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
    rum = std::make_shared<impl::Rum>(config, clock);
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
    rum->OnBeforeCoreStop();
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
  SECTION("M create no collector W timeseries are not configured") {
    Fixture f{RumConfig(APPLICATION_ID)};
    f.Start();

    CHECK(f.Collector() == nullptr);
  }

  SECTION("M create no collector W the configuration has no type") {
    Fixture f(
        RumConfig(APPLICATION_ID)
            .SetTimeseriesConfiguration(TimeseriesConfiguration(true).SetTypes({}))
    );
    f.Start();

    CHECK(f.Collector() == nullptr);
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

    f.rum->OnBeforeCoreStop();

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
