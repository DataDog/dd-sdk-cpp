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

#ifdef __linux__
#include <fstream>
#include <string>
#include <string_view>

#include "support/tempdir.hpp"
#endif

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

#ifdef __linux__

namespace {

constexpr uint64_t KIB = 1024;

/** Reads `status` through MemoryInfoProvider, as if it were /proc/self/status. */
std::optional<platform::MemoryUsage> UsageOf(std::string_view status) {
  const TempDirectory temp;
  const std::string path = temp.path + "/status";
  {
    std::ofstream file(path, std::ios::binary);
    file << status;
  }
  return platform::MemoryInfoProvider(path).Usage();
}

}  // namespace

TEST_CASE(
    "MemoryInfoProvider on Linux", "[unit][platform-memory-info-provider][linux]"
) {
  SECTION("M sum anonymous resident and swapped memory W both lines are present") {
    // File-backed (RssFile) and shared (RssShmem) memory are left out
    const std::optional<platform::MemoryUsage> usage = UsageOf(
        "Name:\ttests\n"
        "VmPeak:\t  999999 kB\n"
        "VmRSS:\t    1000 kB\n"
        "RssAnon:\t     600 kB\n"
        "RssFile:\t     300 kB\n"
        "RssShmem:\t     100 kB\n"
        "VmSwap:\t      50 kB\n"
        "Threads:\t4\n"
    );
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes == (600 + 50) * KIB);
    CHECK(usage->non_resident_bytes == std::optional<uint64_t>(50 * KIB));
  }

  SECTION("M use VmRSS W RssAnon is missing (kernel before 4.5)") {
    const std::optional<platform::MemoryUsage> usage =
        UsageOf("VmRSS:\t 1000 kB\nVmSwap:\t 50 kB\n");
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes == (1000 + 50) * KIB);
    CHECK(usage->non_resident_bytes == std::optional<uint64_t>(50 * KIB));
  }

  SECTION("M use VmRSS W RssAnon is malformed") {
    const std::optional<platform::MemoryUsage> usage =
        UsageOf("VmRSS:\t 1000 kB\nRssAnon:\t abc kB\nVmSwap:\t 1 kB\n");
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes == (1000 + 1) * KIB);
  }

  SECTION("M report 0 non-resident W VmSwap is missing") {
    const std::optional<platform::MemoryUsage> usage =
        UsageOf("VmRSS:\t 1000 kB\nRssAnon:\t 600 kB\n");
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes == 600 * KIB);
    CHECK(usage->non_resident_bytes == std::optional<uint64_t>(0));
  }

  SECTION("M report 0 non-resident W VmSwap is malformed") {
    const std::optional<platform::MemoryUsage> usage =
        UsageOf("RssAnon:\t 600 kB\nVmSwap:\t abc kB\n");
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes == 600 * KIB);
    CHECK(usage->non_resident_bytes == std::optional<uint64_t>(0));
  }

  SECTION("M read the last line W it has no trailing newline") {
    const std::optional<platform::MemoryUsage> usage =
        UsageOf("VmSwap:\t 1 kB\nRssAnon:\t 10 kB");
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes == (10 + 1) * KIB);
  }

  SECTION("M find the memory lines W a long Groups line comes first") {
    // Larger than any fixed-size read buffer the file could be read into
    std::string status = "Name:\ttests\nGroups:\t";
    for (int group = 100000; group < 102000; ++group) {
      status += std::to_string(group) + " ";
    }
    status += "\nRssAnon:\t 600 kB\nVmSwap:\t 50 kB\n";
    REQUIRE(status.size() > 8192);
    const std::optional<platform::MemoryUsage> usage = UsageOf(status);
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes == (600 + 50) * KIB);
  }

  SECTION("M ignore a key W it only starts with the expected name") {
    const std::optional<platform::MemoryUsage> usage =
        UsageOf("RssAnonX:\t 999 kB\nRssAnon:\t 10 kB\n");
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes == 10 * KIB);
  }

  SECTION("M return no value W neither RssAnon nor VmRSS can be read") {
    CHECK_FALSE(UsageOf("").has_value());
    CHECK_FALSE(UsageOf("Name:\ttests\nVmSwap:\t 0 kB\n").has_value());
    CHECK_FALSE(UsageOf("RssAnon:\t abc kB\n").has_value());
    CHECK_FALSE(UsageOf("RssAnon:\t -10 kB\n").has_value());
    CHECK_FALSE(UsageOf("RssAnon:\t\n").has_value());
    CHECK_FALSE(UsageOf("RssAnon:\t 10\n").has_value());
    CHECK_FALSE(UsageOf("RssAnon:\t 10 MB\n").has_value());
    CHECK_FALSE(UsageOf("RssAnon:\t 123").has_value());
  }

  SECTION("M return no value W a value overflows") {
    // KiB to bytes overflows
    CHECK_FALSE(UsageOf("RssAnon:\t 18446744073709551615 kB\n").has_value());
    // Resident + swap overflows
    CHECK_FALSE(UsageOf(
                    "RssAnon:\t 18014398509481983 kB\n"
                    "VmSwap:\t 18014398509481983 kB\n"
    )
                    .has_value());
  }

  SECTION("M return no value W the file cannot be opened") {
    const TempDirectory temp;
    CHECK_FALSE(
        platform::MemoryInfoProvider(temp.path + "/missing").Usage().has_value()
    );
  }
}

#endif  // __linux__
