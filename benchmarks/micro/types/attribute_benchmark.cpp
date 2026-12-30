// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

// Benchmarks of Attribute, the JSON-like value type that holds custom attributes, and
// of the operations in src/types/datadog/impl/types/attribute/ that the SDK applies to
// it. An object attribute stores its properties in a vector of name-value pairs, with
// copy-on-write sharing of nested values (see attribute/cow.hpp).

#include <benchmark/benchmark.h>

#include <cstddef>
#include <memory>

#include "datadog/attribute.hpp"

#include "datadog/impl/types/attribute/merge.hpp"

#include "micro/support/attributes.hpp"

using namespace datadog;
using namespace datadog::bench;

// The three objects to merge and the reused destination, created in the benchmark's
// Setup callback so that creating them isn't measured
struct AssembleObjectState {
  Attribute first;
  Attribute second;
  Attribute third;
  Attribute destination{Attribute::Object()};
};
static std::unique_ptr<AssembleObjectState> s_assemble_object;

/**
 * Measures one AttributeMerge::AssembleObject() of three object attributes into a
 * destination object that every iteration reuses. Setup builds the three objects with
 * MakeCustomAttributes(), each with its own key prefix so that no keys collide, and
 * merges them twice, so that the destination holds a merged result and has the
 * capacity that every later merge reserves, as it does in steady state.
 *
 * Runs on the benchmark's thread only, with no SDK threads.
 *
 * Logger::Log() runs this merge on the caller's thread for every log call, combining
 * global, logger, and per-call attributes, and RUM runs it on the context thread for
 * most events. CowValue::SetProperty() finds each key by linear search
 * (src/types/datadog/impl/types/attribute/cow.cpp), so a merge is O(N²) in the total
 * number of properties. The complexity fit reported with the results makes that growth
 * visible.
 *
 * The `properties` parameter is the total number of properties across the three input
 * objects, split as evenly as possible between them.
 */
static void types_attribute_assemble_object(benchmark::State& state) {
  for (auto _ : state) {
    impl::AttributeMerge::AssembleObject(
        s_assemble_object->destination,
        {s_assemble_object->first, s_assemble_object->second, s_assemble_object->third}
    );
    benchmark::ClobberMemory();
  }
  state.SetComplexityN(state.range(0));
}

static void setup_assemble_object(const benchmark::State& state) {
  // Split the properties between the three objects, giving any remainder to the
  // first ones, e.g. 4 as 2, 1, and 1
  const auto total = static_cast<size_t>(state.range(0));
  const size_t first_count = (total + 2) / 3;
  const size_t second_count = (total + 1) / 3;
  const size_t third_count = total / 3;

  s_assemble_object = std::make_unique<AssembleObjectState>();
  s_assemble_object->first = MakeCustomAttributes(first_count, "global");
  s_assemble_object->second = MakeCustomAttributes(second_count, "logger");
  s_assemble_object->third = MakeCustomAttributes(third_count, "call");

  // A merge reserves room for the destination's existing properties plus the inputs',
  // so the first merge into a destination that already holds a result grows its
  // storage once more. Merge twice, so that no iteration of the benchmark allocates.
  for (int i = 0; i < 2; i++) {
    impl::AttributeMerge::AssembleObject(
        s_assemble_object->destination,
        {s_assemble_object->first, s_assemble_object->second, s_assemble_object->third}
    );
  }
}

BENCHMARK(types_attribute_assemble_object)
    ->Name("Types.Attribute.AssembleObject")
    ->ArgName("properties")
    ->Arg(4)
    ->Arg(32)
    ->Arg(128)
    ->Complexity()
    ->Setup(setup_assemble_object)
    ->Teardown([](const benchmark::State&) { s_assemble_object.reset(); })
    ->Unit(benchmark::kNanosecond);
