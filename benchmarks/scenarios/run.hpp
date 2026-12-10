// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include "scenarios/scenario.hpp"

namespace datadog::scenarios {

/**
 * Runs `scenario` once, in three phases, and records their measurements in `ctx`:
 *
 *   startup   Creates the SDK, registers the scenario's features, starts it, and waits
 *             for it to finish the work that starting queued.
 *   usage     Runs the workload, keeps running for `idle_ms` without calling the SDK,
 *             and waits for the SDK to store the data the workload produced.
 *   shutdown  Stops the SDK, which uploads every stored batch, then releases it, which
 *             destroys the Core and its features.
 *
 * Phases are measured from cumulative process-wide readings taken between them, so
 * each phase's CPU time includes every thread. Every upload happens in the shutdown
 * phase: the run fails if the SDK runs for more than a few seconds (MAX_USAGE_DURATION
 * in run.cpp) before the end of the usage phase, since its upload thread could have run
 * by then.
 *
 * Records, by name (see ScenarioContext::metrics):
 *
 *   startup.cpu_time, usage.cpu_time, shutdown.cpu_time
 *       CPU time used during each phase. startup.cpu_time is measured from the start of
 *       the process, so it includes launching it.
 *   cpu_time
 *       CPU time used by the whole process, the sum of the three phases.
 *   rss_after_startup, rss_after_usage
 *       The resident set size at the end of the startup and usage phases.
 *   peak_rss_after_startup, peak_rss
 *       The largest resident set size reached by the end of the startup phase, and by
 *       the end of the run. The peak can't be measured for the usage phase alone, since
 *       the process's peak only ever increases.
 *   thread_count
 *       The number of threads at the end of the usage phase.
 *   create_time, start_time, stop_time
 *       How long creating the SDK (including registering features), Start(), and
 *       Stop() each block the caller.
 *
 * Under Callgrind, also writes the instructions that each phase executes, on every
 * thread, to a dump labeled "phase=startup", "phase=usage", or "phase=shutdown" (see
 * callgrind.hpp). The startup phase's count starts with the process, as its CPU time
 * does.
 *
 * A baseline run executes the same code, while Sdk skips every SDK call. On success,
 * returns true. On failure, sets `ctx.error`, stops the SDK if it started, and returns
 * false.
 */
bool RunScenario(const Scenario& scenario, ScenarioContext& ctx);

}  // namespace datadog::scenarios
