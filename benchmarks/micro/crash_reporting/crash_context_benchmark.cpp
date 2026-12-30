// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

// Benchmarks of the crash context file that the in-process crash handler maintains
// (src/crash_reporting/datadog/impl/crash_reporting/data/crash_context_write.cpp).
// The file records the SDK state that a crash report needs: configuration, OS and
// device details, user and account info, the RUM session's state, the active RUM
// view's last event, and the global RUM attributes. CrashReporting rewrites it whenever
// that state changes, so that it's current if the process crashes.
//
// This file is only built when DD_CRASH_MODE is `inprocess`, since the other crash
// handlers don't write a crash context file.

#include <benchmark/benchmark.h>

#include <memory>
#include <string>
#include <vector>

#include "datadog/attribute.hpp"
#include "datadog/core.hpp"
#include "datadog/uuid.hpp"

#include "datadog/impl/core/storage/filesystem.hpp"
#include "datadog/impl/core/storage/path.hpp"
#include "datadog/impl/crash_reporting/data/crash_context_write.hpp"
#include "datadog/impl/types/crash_reporting.hpp"

#include "micro/support/attributes.hpp"
#include "micro/support/rum_events.hpp"
#include "micro/support/sdk_setup.hpp"

using namespace datadog;
using namespace datadog::bench;

/**
 * Returns a CrashContext with every field populated, as it would be while a RUM view is
 * active, with `global_attribute_count` global RUM attributes. The last view event's
 * JSON carries the same attributes in its `context`, as RUM's view events do.
 */
static impl::CrashContext make_crash_context(size_t global_attribute_count) {
  impl::CrashContext ctx{};
  ctx.service = "benchmark-service";
  ctx.env = "benchmark";
  ctx.application_version = "1.2.3";
  ctx.variant = "Release";
  ctx.source = "cpp";
  ctx.sdk_version = "0.0.0";
  ctx.tracking_consent = TrackingConsent::Granted;
  ctx.os_name = "Windows";
  ctx.os_version = "10.0.19045";
  ctx.os_build = "19045";
  ctx.os_version_major = "10";
  ctx.device_type = "desktop";
  ctx.device_name = "BENCHMARK-PC";
  ctx.device_model = "Desktop";
  ctx.device_brand = "Microsoft";
  ctx.device_architecture = "x86_64";
  ctx.device_locale = "en-US";
  ctx.device_time_zone = "America/New_York";
  ctx.user_id = "user-1234";
  ctx.user_name = "Benchmark User";
  ctx.user_email = "user@example.com";
  ctx.user_anonymous_id = UUID::Zero;
  ctx.user_extra = Attribute::Object();
  ctx.account_id = "account-5678";
  ctx.account_name = "Benchmark Account";
  ctx.account_extra = Attribute::Object();
  ctx.rum_initial_config.application_id =
      *UUID::Parse("a991ca10-4004-4004-4004-beefbeefbeef");
  ctx.rum_initial_config.session_sample_rate = 100.0F;
  ctx.rum_session_state.session_id =
      *UUID::Parse("5e551017-4114-4114-4114-beeeefbeeeef");
  ctx.rum_session_state.is_sampled = true;
  ctx.rum_session_state.is_active = true;
  ctx.rum_session_state.is_initial_session = true;
  ctx.rum_session_state.has_tracked_any_view = true;
  ctx.rum_session_state.did_start_with_replay = false;
  ctx.last_view_event_json = MakeRumViewEventJson(global_attribute_count);
  ctx.global_rum_attributes = MakeCustomAttributes(global_attribute_count, "custom");
  return ctx;
}

// The crash context to write, the paths it's written to, and the encode buffer, created
// in the benchmark's Setup callback so that creating them isn't measured. Members are
// destroyed in reverse order, so the path strings outlive the PlatformPaths that point
// to them.
struct CrashContextWriteState {
  TempDirectory dir;
  std::unique_ptr<impl::IFilesystem> fs{impl::CreateFilesystem()};
  std::string path_utf8{PathToUtf8(dir.Path() / "crash.ctx")};
  std::string tmp_path_utf8{PathToUtf8(dir.Path() / "crash.ctx.tmp")};
  impl::PlatformPath path;
  impl::PlatformPath tmp_path;
  std::vector<char> encode_buf;
  impl::CrashContext ctx;
  bool initialized{false};
};
static std::unique_ptr<CrashContextWriteState> s_crash_context_write;

/**
 * Measures one WriteCrashContext() of a CrashContext from make_crash_context(), into a
 * temporary directory, with an encode buffer that every iteration reuses. Each write
 * creates a temporary file, writes the context to it, and renames it over the file
 * that the previous iteration wrote. Setup writes the file once, so that every
 * iteration replaces an existing file and finds the encode buffer already allocated.
 *
 * Runs on the benchmark's thread only, with no SDK threads.
 *
 * CrashReporting does this on the messaging thread whenever the CoreContext changes and
 * whenever RUM updates the active view, which can be twice for every RUM API call. No
 * microbenchmark measures that interaction end to end, since the SDK installs its crash
 * handler only once per process; the `typical` scenario does.
 * AttributeBinarySerialization::Write() makes several unbuffered writes for each
 * attribute (src/core/datadog/impl/core/attribute/binary.cpp), so most of the cost is
 * in system calls, which only the timings reflect: instruction counts from Callgrind
 * include user-space code only.
 *
 * The `global_attributes` parameter is the number of global RUM attributes, which the
 * context holds both on their own and in the last view event's `context`.
 */
static void crash_reporting_crash_context_write(benchmark::State& state) {
  CrashContextWriteState& s = *s_crash_context_write;

  // Setup failed to write the file; later writes would fail the same way
  if (!s.initialized) {
    state.SkipWithError("Failed to write the initial crash context file");
    return;
  }

  for (auto _ : state) {
    // The file couldn't be written; later iterations wouldn't measure a write either
    if (!impl::WriteCrashContext(*s.fs, s.path, s.tmp_path, s.encode_buf, s.ctx)) {
      state.SkipWithError("WriteCrashContext() failed");
      break;
    }
  }
}

static void setup_crash_context_write(const benchmark::State& state) {
  s_crash_context_write = std::make_unique<CrashContextWriteState>();
  CrashContextWriteState& s = *s_crash_context_write;
  s.ctx = make_crash_context(static_cast<size_t>(state.range(0)));

  // Write the file once. If any step fails, the benchmark reports the error.
  s.initialized =
      s.path.Encode(s.path_utf8.c_str()) &&
      s.tmp_path.Encode(s.tmp_path_utf8.c_str()) &&
      impl::WriteCrashContext(*s.fs, s.path, s.tmp_path, s.encode_buf, s.ctx);
}

BENCHMARK(crash_reporting_crash_context_write)
    ->Name("CrashReporting.CrashContext.Write")
    ->ArgName("global_attributes")
    ->Arg(0)
    ->Arg(16)
    ->Setup(setup_crash_context_write)
    ->Teardown([](const benchmark::State&) { s_crash_context_write.reset(); })
    ->Unit(benchmark::kMicrosecond);
