// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/core/tracing/trace_id_generator.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include "mock/clock.hpp"
#include "mock/trace_id_generator.hpp"
#include "support/threading.hpp"

using namespace datadog::impl;

TEST_CASE("DefaultTraceIDGenerator", "[unit][tracing]") {
  SECTION("M generate timestamped IDs with varied random low bits") {
    constexpr std::size_t RUN_COUNT = 1000;
    constexpr std::size_t MINIMUM_UNIQUE_VALUES = RUN_COUNT * 95 / 100;

    std::shared_ptr<const datadog::platform::IClock> clock =
        datadog::platform::Clock::Init();
    REQUIRE(clock != nullptr);

    DefaultTraceIDGenerator generator(clock);
    const auto now_in_seconds = std::chrono::duration_cast<std::chrono::seconds>(
        clock->Now().time_since_epoch()
    );
    const auto lower_time_bound = static_cast<uint32_t>(now_in_seconds.count());

    std::unordered_set<std::string> low_values;
    for (std::size_t iteration = 0; iteration < RUN_COUNT; ++iteration) {
      const TraceID id = generator.Generate();
      const uint64_t high = std::stoull(id.ToHighHexString(), nullptr, 16);

      const auto seconds = static_cast<uint32_t>(high >> 32);
      REQUIRE(seconds >= lower_time_bound);
      REQUIRE(static_cast<uint32_t>(high) == 0);

      low_values.insert(id.ToLowDecimalString());
    }

    // The probability of this test failing, assuming a good quality, truly uniform
    // distribution is ~2.31e-760. So if it fails, there's probably a real bug.
    REQUIRE(low_values.size() >= MINIMUM_UNIQUE_VALUES);
  }

  SECTION("M high bits represent the current clock in seconds") {
    constexpr uint32_t KNOWN_SECONDS = 0x12345678;

    auto clock = std::make_shared<MockClock>();
    clock->FreezeAt(
        datadog::Timestamp{datadog::Duration{std::chrono::seconds{KNOWN_SECONDS}}}
    );

    DefaultTraceIDGenerator generator(clock);
    const TraceID id = generator.Generate();
    const uint64_t high = std::stoull(id.ToHighHexString(), nullptr, 16);

    REQUIRE(static_cast<uint32_t>(high >> 32) == KNOWN_SECONDS);
    REQUIRE(static_cast<uint32_t>(high) == 0);
  }

  SECTION("M retain the clock W its original owner is released") {
    auto clock = std::make_shared<MockClock>();
    clock->FreezeAtMilliseconds(0x12345678LL * 1000);
    const std::weak_ptr<MockClock> weak_clock = clock;
    auto generator = std::make_shared<DefaultTraceIDGenerator>(clock);
    clock.reset();
    REQUIRE_FALSE(weak_clock.expired());
    REQUIRE(generator->Generate().ToHighHexString() == "1234567800000000");
    generator.reset();
    REQUIRE(weak_clock.expired());
  }
}

TEST_CASE("TraceID generators concurrency", "[unit][tracing]") {
  const bool use_mock = GENERATE(false, true);
  auto clock = std::make_shared<MockClock>();
  clock->FreezeAtMilliseconds(0x12345678LL * 1000);
  std::shared_ptr<ITraceIDGenerator> generator;
  if (use_mock) {
    generator = std::make_shared<MockTraceIDGenerator>();
  } else {
    generator = std::make_shared<DefaultTraceIDGenerator>(clock);
  }
  std::array<std::vector<TraceID>, 4> results;
  auto threads = RunParallel(results.size(), [&](size_t thread_index) {
    auto& ids = results[thread_index];
    ids.reserve(1000);
    for (size_t i = 0; i < 1000; ++i) {
      ids.push_back(generator->Generate());
    }
  });
  for (auto& thread : threads) thread.join();

  std::unordered_set<std::string> low_values;
  for (const auto& ids : results) {
    REQUIRE(ids.size() == 1000);
    for (const auto& id : ids) {
      REQUIRE(id.IsValid());
      REQUIRE(
          id.ToHighHexString() == (use_mock ? "0123456789abcdef" : "1234567800000000")
      );
      REQUIRE(low_values.insert(id.ToLowDecimalString()).second);
      if (use_mock) {
        REQUIRE(std::stoull(id.ToLowDecimalString()) <= 4000);
      }
    }
  }
}
