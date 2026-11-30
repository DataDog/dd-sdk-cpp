// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/rum/timeseries/memory_reader.hpp"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>

#include "datadog/timestamp.hpp"

#include "datadog/impl/core/platform/memory_info_provider.hpp"

#include "mock/clock.hpp"
#include "support/catch_timestamp.hpp"

using namespace datadog;
using namespace datadog::impl;

namespace {

constexpr Duration INTERVAL = std::chrono::seconds(1);

/** Serves a value the test sets. */
class FakeMemoryInfoProvider final : public platform::IMemoryInfoProvider {
 public:
  std::optional<platform::MemoryUsage> Usage() const override { return usage; }

  std::optional<platform::MemoryUsage> usage;
};

}  // namespace

TEST_CASE("MemoryReader", "[unit][rum][timeseries]") {
  MockClock clock;
  clock.FreezeAtMilliseconds(1'000'000);
  const auto provider = std::make_shared<FakeMemoryInfoProvider>();
  MemoryReader reader(clock, INTERVAL, provider);

  SECTION("M return the usage W the first sample is read") {
    provider->usage = platform::MemoryUsage{4096, 1024};
    const std::optional<DataPoint<platform::MemoryUsage>> point = reader.Read();
    REQUIRE(point.has_value());
    CHECK(point->value.footprint_bytes == 4096);
    CHECK(point->value.non_resident_bytes == std::optional<uint64_t>(1024));
    CHECK(point->timestamp == clock.Now());
  }

  SECTION("M pass a missing non-resident value through W the platform lacks it") {
    provider->usage = platform::MemoryUsage{4096, std::nullopt};
    const std::optional<DataPoint<platform::MemoryUsage>> point = reader.Read();
    REQUIRE(point.has_value());
    CHECK_FALSE(point->value.non_resident_bytes.has_value());
  }

  SECTION("M return no value W the usage cannot be read") {
    provider->usage.reset();
    CHECK_FALSE(reader.Read().has_value());
  }

  SECTION("M report the configured interval W asked") {
    CHECK(reader.Interval() == INTERVAL);
  }
}

TEST_CASE("MemoryReader with the platform provider", "[unit][rum][timeseries]") {
  MockClock clock;
  MemoryReader reader(
      clock, INTERVAL, std::make_shared<platform::MemoryInfoProvider>()
  );
  const std::optional<DataPoint<platform::MemoryUsage>> point = reader.Read();
  REQUIRE(point.has_value());
  CHECK(point->value.footprint_bytes > 0);
}
