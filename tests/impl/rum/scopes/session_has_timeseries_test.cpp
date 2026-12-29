// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "datadog/rum.hpp"
#include "datadog/uuid.hpp"

#include "datadog/impl/core/feature_scope.hpp"
#include "datadog/impl/core/platform/system_info.hpp"
#include "datadog/impl/rum/rum_context.hpp"
#include "datadog/impl/rum/scopes/application.hpp"
#include "datadog/impl/rum/scopes/session.hpp"
#include "datadog/impl/rum/timeseries/session_registry.hpp"

#include "mock/clock.hpp"
#include "support/rum_event_capture.hpp"

using namespace datadog;
using namespace datadog::impl;

namespace {

constexpr const char* APPLICATION_ID = "a991ca10-4004-4004-4004-beefbeefbeef";
constexpr const char* SESSION_ID = "5e551017-4114-4114-4114-beeeefbeeeef";
constexpr const char* OTHER_SESSION_ID = "07e57e57-4774-4774-4774-beeeefbeeeef";

/**
 * Drives a RumSessionScope through commands that produce every kind of event the RUM
 * scopes emit, and exposes the captured events.
 */
class HasTimeseriesFixture {
 public:
  MockClock clock;
  RumConfig config;
  RumScopeDependencies deps;
  RumApplicationScope parent;
  RumSessionScope scope;
  RumEventCapture event_capture;

  HasTimeseriesFixture()
      : config(APPLICATION_ID),
        deps(config, clock, {}),
        parent(deps),
        scope(
            deps,
            parent,
            true,
            DeterministicSampler{*UUID::Parse(SESSION_ID), 100.0f},
            *UUID::Parse(SESSION_ID),
            RumSessionPrecondition::UserAppLaunch,
            Timestamp{std::chrono::duration_cast<Duration>(
                std::chrono::milliseconds{1700000000000}
            )},
            std::nullopt
        ),
        event_capture(APPLICATION_ID, SESSION_ID, nullptr) {
    deps.diagnostic_logger = event_capture.GetFeatureScope().diagnostic_logger;
    clock.FreezeAtMilliseconds(1700000000000);
  }

  RumCommandParams GetBaseParams() { return RumCommandParams(clock.Now(), {}, {}); }

  void Process(RumCommand&& command) {
    scope.Process(
        std::move(command), event_capture.GetContext(), event_capture.GetWriter()
    );
  }

  /** Produces view, action, resource, error, long_task and vital events. */
  void ProduceAllEvents() {
    Process(RumCommand::StartView(GetBaseParams(), "view-key", "View"));
    Process(RumCommand::AddLongTask(GetBaseParams(), std::chrono::milliseconds(50)));
    Process(
        RumCommand::AddError(
            GetBaseParams(),
            RumErrorSource::Source,
            RumErrorDetails{"oops", "Error", "stack"}
        )
    );
    Process(
        RumCommand::StartResource(
            GetBaseParams(),
            "resource-key",
            RumRequestDetails{RumResourceMethod::Get, "http://localhost:5000/foo"}
        )
    );
    Process(
        RumCommand::StopResource(
            GetBaseParams(),
            "resource-key",
            RumResponseDetails{200, 16, RumResourceType::Other}
        )
    );
    Process(RumCommand::StartAction(GetBaseParams(), RumActionType::Click, "button"));
    Process(RumCommand::StopAction(GetBaseParams(), ""));
    Process(RumCommand::StartOperation(GetBaseParams(), "checkout", std::nullopt));
    Process(RumCommand::StopView(GetBaseParams(), "view-key"));
  }

  /** Checks that every captured event has the expected session.has_timeseries. */
  void RequireHasTimeseries(bool expected) {
    for (const char* type :
         {"view", "action", "resource", "error", "long_task", "vital"}) {
      const auto events = event_capture.FilterByType(type);
      INFO(type);
      REQUIRE(!events.empty());
      for (const auto& ev : events) {
        INFO(ev.dump());
        const auto& session = ev["session"];
        if (expected) {
          REQUIRE(session.contains("has_timeseries"));
          REQUIRE(session["has_timeseries"] == true);
        } else {
          REQUIRE(!session.contains("has_timeseries"));
        }
      }
    }
  }
};

}  // namespace

TEST_CASE_METHOD(
    HasTimeseriesFixture, "RUM events session.has_timeseries", "[unit][rum]"
) {
  SECTION("M omit the flag W timeseries are disabled (no registry)") {
    REQUIRE(deps.collected_sessions_registry == nullptr);
    REQUIRE(!deps.HasTimeseries(*UUID::Parse(SESSION_ID)));

    ProduceAllEvents();

    RequireHasTimeseries(false);
  }

  SECTION("M omit the flag W the session has no collected timeseries") {
    deps.collected_sessions_registry =
        std::make_shared<CollectedTimeseriesSessionRegistry>();

    ProduceAllEvents();

    RequireHasTimeseries(false);
  }

  SECTION("M omit the flag W only a different session has collected timeseries") {
    deps.collected_sessions_registry =
        std::make_shared<CollectedTimeseriesSessionRegistry>();
    deps.collected_sessions_registry->SetTimeseriesCollected(
        *UUID::Parse(OTHER_SESSION_ID)
    );

    ProduceAllEvents();

    RequireHasTimeseries(false);
  }

  SECTION("M set the flag on all events W the session has collected timeseries") {
    deps.collected_sessions_registry =
        std::make_shared<CollectedTimeseriesSessionRegistry>();
    deps.collected_sessions_registry->SetTimeseriesCollected(*UUID::Parse(SESSION_ID));

    ProduceAllEvents();

    RequireHasTimeseries(true);
  }

  SECTION("M set the flag on app launch vital W the session has collected timeseries") {
    deps.collected_sessions_registry =
        std::make_shared<CollectedTimeseriesSessionRegistry>();
    deps.collected_sessions_registry->SetTimeseriesCollected(*UUID::Parse(SESSION_ID));
    Process(RumCommand::StartView(GetBaseParams(), "view-key", "View"));
    CoreContext ctx = event_capture.GetContext();
    ctx.process_launch_time = Timestamp{
        std::chrono::duration_cast<Duration>(std::chrono::milliseconds{1699999995000})
    };

    scope.Process(
        RumCommand::ReportAppDisplayInitialized(GetBaseParams()),
        ctx,
        event_capture.GetWriter()
    );

    const auto vitals = event_capture.Vitals();
    REQUIRE(vitals.size() == 1);
    REQUIRE(vitals[0]["session"]["has_timeseries"] == true);
  }

  SECTION("M start setting the flag W timeseries are collected mid-session") {
    deps.collected_sessions_registry =
        std::make_shared<CollectedTimeseriesSessionRegistry>();
    Process(RumCommand::StartView(GetBaseParams(), "view-key", "View"));
    const auto before = event_capture.Views();
    REQUIRE(!before.empty());
    REQUIRE(!before.back()["session"].contains("has_timeseries"));

    deps.collected_sessions_registry->SetTimeseriesCollected(*UUID::Parse(SESSION_ID));
    Process(RumCommand::StopView(GetBaseParams(), "view-key"));

    const auto after = event_capture.Views();
    REQUIRE(after.size() > before.size());
    REQUIRE(after.back()["session"]["has_timeseries"] == true);
  }
}
