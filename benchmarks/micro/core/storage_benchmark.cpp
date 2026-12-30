// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

// Benchmarks of event storage, in src/core/datadog/impl/core/storage_write.cpp. The
// storage thread hands each event that a feature produces to that feature's
// BatchWriter, which appends it to a batch file on disk, starting a new batch file
// when the current one reaches its size, age, or event count limit.

#include <benchmark/benchmark.h>

#include <memory>
#include <string>

#include "datadog/core.hpp"

#include "datadog/impl/core/block.hpp"
#include "datadog/impl/core/platform/clock.hpp"
#include "datadog/impl/core/storage/feature_event.hpp"
#include "datadog/impl/core/storage/filesystem.hpp"
#include "datadog/impl/core/storage/sdk.hpp"
#include "datadog/impl/core/storage_write.hpp"
#include "datadog/impl/types/diagnostics.hpp"

#include "micro/support/rum_events.hpp"
#include "micro/support/sdk_setup.hpp"

using namespace datadog;
using namespace datadog::bench;

// The number of custom attributes in the written event's `context`
static const size_t WRITTEN_EVENT_CUSTOM_ATTRIBUTE_COUNT = 16;

// Identifies the storage directories that SdkStorage creates under the temporary
// directory. The real values (the SDK instance's name and the process ID) only keep
// separate SDK instances apart, which doesn't matter in a directory of its own.
static const char* const STORAGE_INSTANCE_NAME = "benchmark";
static const int64_t STORAGE_PID = 1;

// A BatchWriter and everything it depends on, writing into a temporary directory,
// created in the benchmark's Setup callback so that creating them isn't measured.
// Members are destroyed in reverse order, so each one outlives those that refer to it.
struct BatchWriterState {
  TempDirectory storage_dir;
  impl::DiagnosticLogger logger;
  std::unique_ptr<impl::IFilesystem> fs{impl::CreateFilesystem()};
  std::unique_ptr<platform::IClock> clock{platform::Clock::Init()};
  std::unique_ptr<impl::SdkStorage> sdk_storage;
  std::unique_ptr<impl::FeatureEventStorage> feature_storage;
  std::unique_ptr<impl::BatchWriter> writer;
  std::string event{MakeRumViewEventJson(WRITTEN_EVENT_CUSTOM_ATTRIBUTE_COUNT)};
};
static std::unique_ptr<BatchWriterState> s_batch_writer;

/**
 * Measures one BatchWriter::HandleWrite() of a RUM view event's JSON, from
 * MakeRumViewEventJson(), into a temporary storage directory, with tracking consent
 * pending. Every iteration appends to the same batch file until it reaches one of the
 * writer's limits, so iterations that start a new batch file include the cost of doing
 * so. The writer uses the limits for the SDK's default batch size.
 *
 * Runs on the benchmark's thread only, with no SDK threads.
 *
 * The storage thread does this once for every event the SDK produces.
 * BatchWriter::FlushEvent() opens the batch file, appends the TLV-encoded event, and
 * closes the file again for every write, so most of the cost is in system calls, which
 * only the timings reflect: instruction counts from Callgrind include user-space code
 * only.
 */
static void core_storage_batch_writer_write(benchmark::State& state) {
  // Storage setup failed; there's no writer to measure
  if (!s_batch_writer->writer) {
    state.SkipWithError("Failed to initialize event storage");
    return;
  }

  const impl::Block event{s_batch_writer->event};
  const impl::Block no_metadata{};
  const bool bypass_tracking_consent = false;
  for (auto _ : state) {
    // The event couldn't be written; later iterations wouldn't measure a write either
    if (!s_batch_writer->writer->HandleWrite(
            event, no_metadata, bypass_tracking_consent
        )) {
      state.SkipWithError("BatchWriter::HandleWrite() failed");
      break;
    }
  }
  state.SetBytesProcessed(
      static_cast<int64_t>(state.iterations()) * static_cast<int64_t>(event.size())
  );
}

static void setup_batch_writer(const benchmark::State&) {
  s_batch_writer = std::make_unique<BatchWriterState>();
  BatchWriterState& s = *s_batch_writer;

  // Create <storage_dir>/.datadog/<instance>/<pid>/rum/, with the consent-level
  // subdirectories that batch files are written to. If that fails, no writer is
  // created, and the benchmark reports the error.
  s.sdk_storage = std::make_unique<impl::SdkStorage>(*s.fs, s.logger, STORAGE_PID);
  if (!s.sdk_storage->Initialize(
          PathToUtf8(s.storage_dir.Path()), STORAGE_INSTANCE_NAME
      )) {
    return;
  }
  s.feature_storage = s.sdk_storage->InitializeFeatureEventStorage("rum");
  if (!s.feature_storage) {
    return;
  }

  s.writer = std::make_unique<impl::BatchWriter>(
      s.logger,
      *s.fs,
      *s.feature_storage,
      *s.clock,
      impl::BatchWriterConfig::FromBatchSize(BatchSize::Medium)
  );
}

BENCHMARK(core_storage_batch_writer_write)
    ->Name("Core.Storage.BatchWriterWrite")
    ->Setup(setup_batch_writer)
    ->Teardown([](const benchmark::State&) { s_batch_writer.reset(); })
    ->Unit(benchmark::kMicrosecond);
