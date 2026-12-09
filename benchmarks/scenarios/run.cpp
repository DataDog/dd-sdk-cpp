// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "scenarios/run.hpp"

#include <algorithm>
#include <chrono>
#include <optional>
#include <string>
#include <thread>

#include "scenarios/callgrind.hpp"
#include "scenarios/process_stats.hpp"
#include "scenarios/sdk.hpp"

using namespace datadog::scenarios;

// The longest that the SDK may run, from the start of Start() to the end of the usage
// phase. With UploadFrequency::Average, which Sdk sets, the SDK's upload thread runs
// its first upload cycle about 10 seconds after starting (see UploadThreadState in
// the core's upload_thread.cpp). A usage phase that ended later could include that
// cycle, and any uploads it makes, which belong in the shutdown phase.
static const auto MAX_USAGE_DURATION = std::chrono::seconds(9);

/**
 * Reads the process's resource usage at the end of a phase. Every reading that phases
 * are measured from goes through here. Under Callgrind, also writes the instructions
 * counted during the phase to a dump labeled `phase_label` ("phase=<name>"). If the
 * reading fails, records the failure in `ctx` (keeping an earlier error, if any) and
 * returns std::nullopt.
 */
static std::optional<ProcessStats> checkpoint(
    ScenarioContext& ctx, const char* phase_label
) {
  // Dump first, so that reading the process's usage is counted in the next phase, in
  // the same way in every run
  DumpCallgrindStats(phase_label);
  auto stats = ReadProcessStats();
  if (!stats && ctx.error.empty()) {
    ctx.error = "unable to read process resource usage";
  }
  return stats;
}

namespace datadog::scenarios {

bool RunScenario(const Scenario& scenario, ScenarioContext& ctx) {
  Sdk sdk(ctx);

  // Startup
  ctx.metrics["create_time"] = MeasureNs([&] { sdk.Create(scenario.features); });
  bool started = false;
  const auto start_called = std::chrono::steady_clock::now();
  ctx.metrics["start_time"] = MeasureNs([&] { started = sdk.Start(); });

  // The SDK failed to start; nothing else to measure
  if (!started) {
    ctx.error = "Core::Start() failed";
    return false;
  }

  sdk.FlushWork();
  const auto after_startup = checkpoint(ctx, "phase=startup");

  // Usage
  scenario.workload(sdk, ctx);
  std::this_thread::sleep_for(std::chrono::milliseconds(ctx.params.at("idle_ms")));
  sdk.FlushWork();
  const auto usage_ended = std::chrono::steady_clock::now();
  const auto after_usage = checkpoint(ctx, "phase=usage");

  // The SDK may have run an upload cycle during the usage phase, so its measurements
  // could include uploads; stop the SDK as usual, but fail the run
  const auto running_duration = usage_ended - start_called;
  if (running_duration > MAX_USAGE_DURATION && ctx.error.empty()) {
    const auto running_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(running_duration).count();
    ctx.error = "the SDK ran for " + std::to_string(running_ms) +
                " ms before the end of the usage phase, longer than the " +
                std::to_string(MAX_USAGE_DURATION.count()) +
                " s limit after which it may upload; reduce idle_ms or the workload";
  }

  // Shutdown, including destroying the SDK, which an application also pays for
  ctx.metrics["stop_time"] = MeasureNs([&] { sdk.Stop(); });
  sdk.Release();
  const auto after_shutdown = checkpoint(ctx, "phase=shutdown");

  // The peak RSS that the OS reports can be lower than an RSS read earlier in the same
  // run. Linux, for one, only brings its peak up to date at certain events, so memory
  // that's released before one of them is never counted. Report each peak as at least
  // every RSS read by then, so that the metrics never contradict each other; the peak
  // is still a lower bound, since it can miss memory released between checkpoints.
  double peak_rss_bytes = 0;
  if (after_startup) {
    peak_rss_bytes = std::max(after_startup->peak_rss_bytes, after_startup->rss_bytes);
    ctx.metrics["startup.cpu_time"] = after_startup->cpu_time_ns;
    ctx.metrics["peak_rss_after_startup"] = peak_rss_bytes;
    ctx.metrics["rss_after_startup"] = after_startup->rss_bytes;
  }
  if (after_usage) {
    peak_rss_bytes =
        std::max({peak_rss_bytes, after_usage->peak_rss_bytes, after_usage->rss_bytes});
    ctx.metrics["rss_after_usage"] = after_usage->rss_bytes;
    ctx.metrics["thread_count"] = static_cast<double>(after_usage->thread_count);
  }
  if (after_startup && after_usage) {
    ctx.metrics["usage.cpu_time"] =
        after_usage->cpu_time_ns - after_startup->cpu_time_ns;
  }
  if (after_usage && after_shutdown) {
    ctx.metrics["shutdown.cpu_time"] =
        after_shutdown->cpu_time_ns - after_usage->cpu_time_ns;
  }
  if (after_shutdown) {
    ctx.metrics["cpu_time"] = after_shutdown->cpu_time_ns;
    peak_rss_bytes = std::max(
        {peak_rss_bytes, after_shutdown->peak_rss_bytes, after_shutdown->rss_bytes}
    );
    ctx.metrics["peak_rss"] = peak_rss_bytes;
  }

  // The scenario called a feature it didn't register, so it didn't measure that
  // feature's cost
  if (sdk.Misused() && ctx.error.empty()) {
    ctx.error = std::string("scenario '") + scenario.name +
                "' called the API of a feature that it didn't register";
  }
  return ctx.error.empty();
}

}  // namespace datadog::scenarios
