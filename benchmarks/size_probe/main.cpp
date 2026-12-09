// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

// A minimal program, built several times to measure how much the SDK adds to an
// executable's size. With no WITH_SIZE_PROBE_* macro defined, it doesn't use the SDK
// (the baseline). WITH_SIZE_PROBE_CORE makes it create and start a Core, and each of
// WITH_SIZE_PROBE_LOGGING, _RUM, _CRASH_REPORTING, and _PROFILING additionally makes it
// use that feature. The SDK is a static library, so each build links only the code
// that the features it uses need. Only the stripped sizes of the executables matter;
// none is meant to be run.

// The size probes are only meaningful in an optimized build. The top-level
// CMakeLists.txt rejects other build types at configure time; this catches a
// multi-config generator building an unoptimized config.
#ifdef WITH_DATADOG_BENCHMARKS_UNOPTIMIZED
#error "Size probes must be built in the Release or RelWithDebInfo configuration"
#endif

#if WITH_SIZE_PROBE_CORE
#include "datadog/core.hpp"
#endif
#if WITH_SIZE_PROBE_LOGGING
#include "datadog/logging.hpp"
#endif
#if WITH_SIZE_PROBE_RUM
#include "datadog/rum.hpp"
#endif
#if WITH_SIZE_PROBE_CRASH_REPORTING
#include "datadog/crash_reporting.hpp"
#endif
#if WITH_SIZE_PROBE_PROFILING
#include "datadog/profiling.hpp"
#endif

int main() {
#if WITH_SIZE_PROBE_CORE
  using namespace datadog;

  // Reference each feature's entry points, so that the static SDK library contributes
  // the code an application using those features would link
  CoreConfig config("size-probe-client-token", "size-probe-service", "size-probe");
  auto core = Core::Create(config, TrackingConsent::Pending);
#if WITH_SIZE_PROBE_LOGGING
  auto logger = Logging::Register(core)->CreateLogger();
#endif
#if WITH_SIZE_PROBE_RUM
  auto rum = Rum::Register(core, RumConfig("00000000-0000-4000-8000-000000000000"));
#endif
#if WITH_SIZE_PROBE_CRASH_REPORTING
  auto crash_reporting = CrashReporting::Register(core);
#endif
#if WITH_SIZE_PROBE_PROFILING
  auto profiling = Profiling::Register(core);
#endif
  core->Start();
#if WITH_SIZE_PROBE_LOGGING
  logger->Info("size probe");
#endif
#if WITH_SIZE_PROBE_RUM
  rum->StartView("size-probe");
#endif
  core->Stop();
#endif
  return 0;
}
