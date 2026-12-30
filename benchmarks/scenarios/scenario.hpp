// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

/**
 * A scenario measures what one SDK feature, or a typical combination of features, costs
 * an application. It registers only those features and runs a fixed workload that uses
 * them, either with the SDK (an instrumented run) or without it (a baseline run). Each
 * run happens in a fresh process, so the difference between the two runs' process-wide
 * measurements is the cost that the SDK adds.
 *
 * Scenario code never uses SDK types: it makes every SDK call through Sdk (see
 * sdk.hpp), which skips the call in a baseline run. The build enforces this, since only
 * sdk.cpp has the SDK's headers on its include path.
 */
namespace datadog::scenarios {

class Sdk;

/**
 * An SDK feature that a scenario can register.
 */
enum class Feature : uint8_t {
  Logging,
  Rum,
  // Requests timeseries collection from RUM. Has no effect on an SDK without support for
  // it, so that the same scenario can be compared between the two.
  RumTimeseries,
  CrashReporting,
  Profiling,
};

using FeatureSet = std::set<Feature>;

/**
 * The inputs and outputs of one run of a scenario.
 */
struct ScenarioContext {
  /** If true, the scenario must run the same code without initializing the SDK or
   * calling any SDK function. Sdk skips every call in a baseline run. */
  bool baseline = false;

  /** The URL that the SDK uploads to, standing in for Datadog's intake. */
  std::string endpoint;

  /** The directory that the SDK stores data in. */
  std::string storage_path;

  /** Every parameter of the scenario, including those common to every scenario (see
   * COMMON_PARAMS), with its value for this run. */
  std::map<std::string, int64_t> params;

  /** Measurements recorded during the run, by name. Durations are in nanoseconds and
   * sizes in bytes. A name of the form `phase.metric` is the amount used during one
   * phase of the run (see RunScenario() in run.hpp). */
  std::map<std::string, double> metrics;

  /** Why the run failed, if it did. */
  std::string error;
};

/**
 * A named workload, and the features it registers. `workload` makes the scenario's SDK
 * calls; it runs while the SDK is started, between the startup and shutdown phases.
 * `default_params` lists every parameter that the workload reads, in addition to
 * COMMON_PARAMS. `callgrind_params` replaces some of those defaults when the scenario
 * runs under Callgrind (see COMMON_CALLGRIND_PARAMS); it may only name parameters that
 * `default_params` or COMMON_PARAMS define.
 */
struct Scenario {
  const char* name;
  const char* description;
  FeatureSet features;
  std::map<std::string, int64_t> default_params;
  std::map<std::string, int64_t> callgrind_params;
  void (*workload)(Sdk& sdk, const ScenarioContext& ctx);
};

/**
 * Parameters that every scenario accepts, with their defaults. `idle_ms` is how long
 * the application keeps running after its workload, without calling the SDK, before the
 * SDK stops, so that the SDK's background work during that time is measured. The
 * workload and the idle period together must end within a limit that keeps uploads out
 * of the usage phase (see RunScenario() in run.hpp), or the run fails.
 */
inline const std::map<std::string, int64_t> COMMON_PARAMS{{"idle_ms", 5000}};

/**
 * Defaults that replace those of COMMON_PARAMS when a scenario runs under Callgrind,
 * which counts the instructions that each phase executes. Valgrind runs the process
 * many times slower, so a scenario's workload has to be smaller to finish within the
 * usage phase's limit. The idle period is skipped: the SDK's work while idle depends on
 * how much time passes, so it would make instruction counts vary between runs.
 */
inline const std::map<std::string, int64_t> COMMON_CALLGRIND_PARAMS{{"idle_ms", 0}};

/**
 * Returns every scenario that this binary can run.
 */
const std::vector<Scenario>& AllScenarios();

/**
 * Calls `fn` and returns how long it took, in nanoseconds.
 */
template <typename Fn>
double MeasureNs(Fn&& fn) {
  const auto start = std::chrono::steady_clock::now();
  std::forward<Fn>(fn)();
  const auto end = std::chrono::steady_clock::now();
  return std::chrono::duration<double, std::nano>(end - start).count();
}

}  // namespace datadog::scenarios
