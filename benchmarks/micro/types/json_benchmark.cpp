// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

// Benchmarks of the JSON encoder in src/types/datadog/impl/types/json/, which encodes
// every event that the SDK produces before it's written to storage. The encoder first
// computes the exact (or worst-case) size of a value with GetJsonSize(), then writes it
// with WriteJson(), both generated per struct by the DATADOG_JSON_STRUCT() macros.

#include <benchmark/benchmark.h>

#include <cstdint>
#include <memory>
#include <vector>

#include "datadog/impl/types/json.hpp"
#include "datadog/impl/types/rum.hpp"

#include "micro/support/rum_events.hpp"

using namespace datadog;
using namespace datadog::bench;

// The number of custom attributes in the encoded event's `context`
static const size_t VIEW_EVENT_CUSTOM_ATTRIBUTE_COUNT = 16;

// The event to encode, and the buffer it's encoded into, created in the benchmark's
// Setup callback so that creating them isn't measured
struct EncodeViewEventState {
  impl::RumViewEvent event{MakeRumViewEvent(VIEW_EVENT_CUSTOM_ATTRIBUTE_COUNT)};
  std::vector<uint8_t> buffer;
};
static std::unique_ptr<EncodeViewEventState> s_encode_view_event;

/**
 * Measures one EncodeJson() of a RUM view event, from MakeRumViewEvent(), into a buffer
 * that every iteration reuses. Setup encodes the event once, so the buffer already has
 * the capacity it needs, and no iteration allocates for it.
 *
 * Runs on the benchmark's thread only, with no SDK threads.
 *
 * Every event the SDK produces goes through this encoder, and a view event exercises
 * most of it: nested structs, optional fields, string escaping, floating-point numbers,
 * UUIDs, and custom attributes. RUM encodes a view event for every update to the
 * active view, and CrashReporting encodes it again to keep its crash context current.
 */
static void types_json_encode_rum_view_event(benchmark::State& state) {
  for (auto _ : state) {
    impl::EncodeJson(s_encode_view_event->buffer, s_encode_view_event->event);
    benchmark::DoNotOptimize(s_encode_view_event->buffer.data());
    benchmark::ClobberMemory();
  }
  state.SetBytesProcessed(
      static_cast<int64_t>(state.iterations()) *
      static_cast<int64_t>(s_encode_view_event->buffer.size())
  );
}

BENCHMARK(types_json_encode_rum_view_event)
    ->Name("Types.Json.EncodeRumViewEvent")
    ->Setup([](const benchmark::State&) {
      s_encode_view_event = std::make_unique<EncodeViewEventState>();
      impl::EncodeJson(s_encode_view_event->buffer, s_encode_view_event->event);
    })
    ->Teardown([](const benchmark::State&) { s_encode_view_event.reset(); })
    ->Unit(benchmark::kNanosecond);
