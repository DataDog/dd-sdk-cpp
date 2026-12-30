// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "scenarios/scenario.hpp"
#include "scenarios/sdk.hpp"

using namespace datadog::scenarios;

// The features of the `typical` scenario, as configured in benchmarks/CMakeLists.txt
static FeatureSet typical_features() {
  FeatureSet features;
#if WITH_BENCHMARK_TYPICAL_LOGGING
  features.insert(Feature::Logging);
#endif
#if WITH_BENCHMARK_TYPICAL_RUM
  features.insert(Feature::Rum);
#endif
#if WITH_BENCHMARK_TYPICAL_CRASH_REPORTING
  features.insert(Feature::CrashReporting);
#endif
#if WITH_BENCHMARK_TYPICAL_PROFILING
  features.insert(Feature::Profiling);
#endif
  return features;
}

/**
 * Logs a message with two attributes. Building each message is the application's own
 * work, so a baseline run does it too.
 */
static void log_message(Sdk& sdk, int64_t sequence) {
  const std::string message = "Benchmark log message " + std::to_string(sequence);
  sdk.Log(message, sequence);
}

/**
 * Records one RUM session of `views` views. Each view has `actions_per_view` custom
 * actions, `resources_per_view` resources, and `errors_per_view` errors, and each of
 * those events is preceded by `logs_per_event` log messages.
 */
static void record_rum_session(
    Sdk& sdk, const ScenarioContext& ctx, int64_t logs_per_event
) {
  const int64_t views = ctx.params.at("views");
  const int64_t actions_per_view = ctx.params.at("actions_per_view");
  const int64_t resources_per_view = ctx.params.at("resources_per_view");
  const int64_t errors_per_view = ctx.params.at("errors_per_view");

  int64_t log_sequence = 0;
  const auto log_before_event = [&] {
    for (int64_t i = 0; i < logs_per_event; ++i) {
      log_message(sdk, log_sequence++);
    }
  };

  for (int64_t view = 0; view < views; ++view) {
    const std::string view_key = "view-" + std::to_string(view);
    sdk.StartView(view_key);

    for (int64_t action = 0; action < actions_per_view; ++action) {
      log_before_event();
      sdk.AddAction(view_key + "/action-" + std::to_string(action));
    }

    for (int64_t resource = 0; resource < resources_per_view; ++resource) {
      log_before_event();
      const std::string resource_key =
          view_key + "/resource-" + std::to_string(resource);
      const std::string url = "https://example.com/items/" + std::to_string(resource);
      sdk.StartResource(resource_key, url);
      sdk.StopResource(resource_key, 200, 1024);
    }

    for (int64_t error = 0; error < errors_per_view; ++error) {
      log_before_event();
      sdk.AddError(view_key + "/error-" + std::to_string(error));
    }

    sdk.StopView(view_key);
  }

  sdk.StopSession();
}

/**
 * Logs `count` messages, each with two attributes, as fast as possible.
 */
static void logging_workload(Sdk& sdk, const ScenarioContext& ctx) {
  const int64_t count = ctx.params.at("count");
  for (int64_t i = 0; i < count; ++i) {
    log_message(sdk, i);
  }
}

/**
 * Records one RUM session (see record_rum_session()), with no log messages.
 */
static void rum_workload(Sdk& sdk, const ScenarioContext& ctx) {
  record_rum_session(sdk, ctx, 0);
}

/**
 * Opens one view, adds `actions` actions to it, and leaves the session active, so that
 * whatever RUM does periodically during a session runs throughout the idle period.
 */
static void rum_active_workload(Sdk& sdk, const ScenarioContext& ctx) {
  sdk.StartView("view");
  const int64_t actions = ctx.params.at("actions");
  for (int64_t action = 0; action < actions; ++action) {
    sdk.AddAction("action-" + std::to_string(action));
  }
}

/**
 * Makes no SDK calls, for features that work without being called after they're
 * registered. Their cost is in the startup, idle, and shutdown time of the run.
 */
static void no_workload(Sdk& /*sdk*/, const ScenarioContext& /*ctx*/) {}

/**
 * Records one RUM session (see record_rum_session()), with `logs_per_event` log
 * messages before each of its events, as an application that uses several features
 * at once would.
 */
static void typical_workload(Sdk& sdk, const ScenarioContext& ctx) {
  record_rum_session(sdk, ctx, ctx.params.at("logs_per_event"));
}

namespace datadog::scenarios {

const std::vector<Scenario>& AllScenarios() {
  static const std::map<std::string, int64_t> rum_session_params{
      {"views", 20},
      {"actions_per_view", 5},
      {"resources_per_view", 5},
      {"errors_per_view", 1},
  };
  static const std::map<std::string, int64_t> typical_params = [] {
    auto params = rum_session_params;
    params["logs_per_event"] = 5;
    return params;
  }();

  // Under Callgrind, a session has fewer views, each with the same events as usual
  static const std::map<std::string, int64_t> rum_session_callgrind_params{
      {"views", 2}
  };

  // A longer idle period than usual, so that it holds as many timeseries samples as the
  // usage phase's limit allows
  static const std::map<std::string, int64_t> rum_active_params{
      {"actions", 5}, {"idle_ms", 8000}
  };

  static const std::vector<Scenario> scenarios{
      {"logging",
       "Log messages as fast as possible",
       {Feature::Logging},
       {{"count", 1000}},
       {{"count", 100}},
       &logging_workload},
      {"rum",
       "Record one RUM session of views, actions, resources, and errors",
       {Feature::Rum},
       rum_session_params,
       rum_session_callgrind_params,
       &rum_workload},
      {"rum_timeseries",
       "The rum scenario, with timeseries collection requested",
       {Feature::Rum, Feature::RumTimeseries},
       rum_session_params,
       rum_session_callgrind_params,
       &rum_workload},
      {"rum_active",
       "Keep a RUM session active while idle",
       {Feature::Rum},
       rum_active_params,
       {},
       &rum_active_workload},
      {"rum_active_timeseries",
       "The rum_active scenario, with timeseries collection requested",
       {Feature::Rum, Feature::RumTimeseries},
       rum_active_params,
       {},
       &rum_active_workload},
      {"crash_reporting",
       "Run with crash reporting installed",
       {Feature::CrashReporting},
       {},
       {},
       &no_workload},
#if WITH_BENCHMARK_PROFILER
      {"profiling",
       "Run with profiling enabled",
       {Feature::Profiling},
       {},
       {},
       &no_workload},
#endif
      {"typical",
       "Record a RUM session with log messages between its events, using the typical "
       "set of features",
       typical_features(),
       typical_params,
       rum_session_callgrind_params,
       &typical_workload},
  };
  return scenarios;
}

}  // namespace datadog::scenarios
