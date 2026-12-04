// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/core/platform/memory_info_provider.hpp"

#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

using namespace datadog;

// Smoke tests against the real OS: exact values are not asserted, to avoid flakes

TEST_CASE("MemoryInfoProvider", "[unit][platform-memory-info-provider]") {
  const platform::MemoryInfoProvider memory;

  SECTION("M return a positive footprint W it is read") {
    const std::optional<platform::MemoryUsage> usage = memory.Usage();
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes > 0);
    if (usage->non_resident_bytes.has_value()) {
      CHECK(*usage->non_resident_bytes <= usage->footprint_bytes);
    }
  }

  SECTION("M report the non-resident part W the platform provides it") {
    const std::optional<platform::MemoryUsage> usage = memory.Usage();
    REQUIRE(usage.has_value());
#if defined(_WIN32)
    // Windows has no cheap per-process figure for it
    CHECK_FALSE(usage->non_resident_bytes.has_value());
#else
    // Linux: VmSwap from /proc, 0 if missing; macOS: compressed from task_info
    CHECK(usage->non_resident_bytes.has_value());
#endif
  }

  SECTION("M increase the footprint W the process touches more memory") {
    const std::optional<platform::MemoryUsage> before = memory.Usage();
    REQUIRE(before.has_value());

    constexpr size_t SIZE = 64 * 1024 * 1024;
    constexpr size_t PAGE = 4096;
    std::vector<uint8_t> block(SIZE);
    for (size_t i = 0; i < SIZE; i += PAGE) {
      block[i] = static_cast<uint8_t>(i);
    }

    const std::optional<platform::MemoryUsage> after = memory.Usage();
    REQUIRE(after.has_value());
    // Generous threshold: the allocator and the OS may account pages differently
    CHECK(after->footprint_bytes >= before->footprint_bytes + SIZE / 2);
    volatile uint8_t sink = block[SIZE - PAGE];
    (void)sink;
  }
}
