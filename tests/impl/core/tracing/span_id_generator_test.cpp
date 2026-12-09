// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/core/tracing/span_id_generator.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include "mock/span_id_generator.hpp"
#include "support/threading.hpp"

using namespace datadog::impl;

TEST_CASE("DefaultSpanIDGenerator", "[unit][tracing]") {
  SECTION("M generate IDs with random bits") {
    constexpr std::size_t RUN_COUNT = 1000;
    constexpr std::size_t MINIMUM_UNIQUE_VALUES = RUN_COUNT * 95 / 100;

    DefaultSpanIDGenerator generator;

    std::unordered_set<std::string> values;
    for (std::size_t iteration = 0; iteration < RUN_COUNT; ++iteration) {
      const SpanID id = generator.Generate();
      values.insert(id.ToHexString());
    }

    // The probability of this test failing, assuming a good quality, truly uniform
    // distribution is ~2.31e-760. So if it fails, there's probably a real bug.
    REQUIRE(values.size() >= MINIMUM_UNIQUE_VALUES);

    // Make sure all values have their most significant bit unset.
    for (const auto& value : values) {
      const uint64_t numeric_value = std::stoull(value, nullptr, 16);
      REQUIRE(numeric_value <= INT64_MAX);
    }
  }
}

TEST_CASE("SpanID generators concurrency", "[unit][tracing]") {
  const bool use_mock = GENERATE(false, true);
  std::shared_ptr<ISpanIDGenerator> generator;
  if (use_mock) {
    generator = std::make_shared<MockSpanIDGenerator>();
  } else {
    generator = std::make_shared<DefaultSpanIDGenerator>();
  }
  std::array<std::vector<SpanID>, 4> results;
  auto threads = RunParallel(results.size(), [&](size_t thread_index) {
    auto& ids = results[thread_index];
    ids.reserve(1000);
    for (size_t i = 0; i < 1000; ++i) {
      ids.push_back(generator->Generate());
    }
  });
  for (auto& thread : threads) thread.join();

  std::unordered_set<std::string> values;
  for (const auto& ids : results) {
    REQUIRE(ids.size() == 1000);
    for (const auto& id : ids) {
      REQUIRE(id.IsValid());
      REQUIRE(std::stoull(id.ToDecimalString()) <= INT64_MAX);
      REQUIRE(values.insert(id.ToHexString()).second);
      if (use_mock) {
        const auto numeric_value = std::stoull(id.ToDecimalString());
        REQUIRE(numeric_value >= 100);
        REQUIRE(numeric_value < 4100);
      }
    }
  }
}
