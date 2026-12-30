// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

// Benchmarks of RUM command processing, with and without timeseries collection. RUM
// normally processes commands on the context thread. Here, a synchronous FeatureScope
// makes it process them on the benchmark's thread, so each iteration ends with its work
// finished.
//
// `timeseries:1` requests timeseries collection. An SDK without support for it ignores
// the request, so comparing `timeseries:1` between the two SDKs gives the cost of
// enabling the feature, and `timeseries:0` gives the cost of merely including it.

#include <benchmark/benchmark.h>

#include <memory>
#include <vector>

#include "datadog/core.hpp"
#include "datadog/rum.hpp"
#include "datadog/uuid.hpp"

#include "datadog/impl/core/context.hpp"
#include "datadog/impl/core/feature_scope.hpp"
#include "datadog/impl/core/platform/clock.hpp"
#include "datadog/impl/rum/rum.hpp"
#include "datadog/impl/types/diagnostics.hpp"

#include "micro/support/sdk_setup.hpp"
#include "support/context.hpp"

using namespace datadog;
using namespace datadog::bench;

static RumConfig make_rum_config(bool timeseries) {
  RumConfig config("a991ca10-4004-4004-4004-beefbeefbeef");
#if WITH_BENCHMARK_TIMESERIES
  if (timeseries) {
    config.SetTimeseriesConfiguration(TimeseriesConfiguration(true));
  }
#else
  (void)timeseries;
#endif
  return config;
}

// A started RUM feature that processes commands synchronously and discards its events
struct SyncRum {
  std::unique_ptr<platform::IClock> clock{platform::Clock::Init()};
  impl::CoreContextProvider context{MOCK_CONTEXT};
  std::shared_ptr<impl::Rum> rum;

  explicit SyncRum(bool timeseries)
      : rum(
            std::make_shared<impl::Rum>(
                make_rum_config(timeseries),
                *clock,
                std::weak_ptr<impl::SamplingDecisionProvider>{}
            )
        ) {
    const impl::EventWriter writer(
        [](impl::Block, impl::Block, bool) { return true; },
        [](std::vector<uint8_t>&&, impl::Block, bool) { return true; }
    );
    rum->OnCoreStarted(
        impl::FeatureScope::CreateForTesting(
            context,
            writer,
            [](const impl::FeatureMessage&) { return true; },
            impl::DiagnosticLogger()
        )
    );
  }

  ~SyncRum() {
    rum->OnCoreStopRequested();
    rum->OnCoreStopping();
  }

  SyncRum(const SyncRum&) = delete;
  SyncRum& operator=(const SyncRum&) = delete;
  SyncRum(SyncRum&&) = delete;
  SyncRum& operator=(SyncRum&&) = delete;
};
static std::unique_ptr<SyncRum> s_rum;

static void setup_sync_rum(const benchmark::State& state) {
  s_rum = std::make_unique<SyncRum>(state.range(0) != 0);
  s_rum->rum->StartView("view");
}

/**
 * Measures one custom action in an active view: processing the command, and encoding
 * the action event and the view update that it causes.
 */
static void rum_command_add_action(benchmark::State& state) {
  for (auto _ : state) {
    s_rum->rum->AddAction(RumActionType::Custom, "action");
  }
}

/**
 * Measures a command that changes RUM's state without generating an event, for which
 * any fixed cost per command is the largest share.
 */
static void rum_command_add_view_attribute(benchmark::State& state) {
  const Attribute value = Attribute::Int(1);
  for (auto _ : state) {
    s_rum->rum->AddViewAttribute("attribute", value);
  }
}

/**
 * Measures one short session: starting a view, which starts a session, then stopping
 * the session.
 */
static void rum_command_session(benchmark::State& state) {
  for (auto _ : state) {
    s_rum->rum->StartView("view");
    s_rum->rum->StopSession();
  }
}

// Storage directory shared by every iteration of Rum.StartStop
static std::unique_ptr<TempDirectory> s_storage;

/**
 * Measures one lifecycle of an SDK with only RUM registered, as Core.StartStop does for
 * Logging. Includes the work of all of the SDK's threads, which Stop() joins.
 */
static void rum_start_stop(benchmark::State& state) {
  const CoreConfig config = MakeBenchmarkConfig(s_storage->Path());
  const RumConfig rum_config = make_rum_config(state.range(0) != 0);
  for (auto _ : state) {
    auto core = Core::Create(config, TrackingConsent::Pending);
    auto rum = Rum::Register(core, rum_config);

    // The SDK failed to start; there's nothing to measure
    if (!core->Start()) {
      state.SkipWithError("Core::Start() failed");
      break;
    }
    core->Stop();
  }
}

BENCHMARK(rum_command_add_action)
    ->Name("Rum.Command.AddAction")
    ->ArgName("timeseries")
    ->Arg(0)
    ->Arg(1)
    ->Setup(setup_sync_rum)
    ->Teardown([](const benchmark::State&) { s_rum.reset(); })
    ->Unit(benchmark::kNanosecond);
BENCHMARK(rum_command_add_view_attribute)
    ->Name("Rum.Command.AddViewAttribute")
    ->ArgName("timeseries")
    ->Arg(0)
    ->Arg(1)
    ->Setup(setup_sync_rum)
    ->Teardown([](const benchmark::State&) { s_rum.reset(); })
    ->Unit(benchmark::kNanosecond);
BENCHMARK(rum_command_session)
    ->Name("Rum.Command.Session")
    ->ArgName("timeseries")
    ->Arg(0)
    ->Arg(1)
    ->Setup(setup_sync_rum)
    ->Teardown([](const benchmark::State&) { s_rum.reset(); })
    ->Unit(benchmark::kNanosecond);
BENCHMARK(rum_start_stop)
    ->Name("Rum.StartStop")
    ->ArgName("timeseries")
    ->Arg(0)
    ->Arg(1)
    ->Setup([](const benchmark::State&) {
      s_storage = std::make_unique<TempDirectory>();
    })
    ->Teardown([](const benchmark::State&) { s_storage.reset(); })
    ->MeasureProcessCPUTime()
    ->Unit(benchmark::kMicrosecond);
