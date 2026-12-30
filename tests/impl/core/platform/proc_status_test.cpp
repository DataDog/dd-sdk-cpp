// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/core/platform/proc_status.hpp"

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <optional>
#include <string>

using namespace datadog;
using platform::ParseProcStatusMemory;

namespace {
constexpr uint64_t KIB = 1024;
}  // namespace

TEST_CASE("ParseProcStatusMemory", "[unit][platform-memory-info-provider]") {
  SECTION("M sum anonymous resident and swapped memory W both lines are present") {
    // File-backed (RssFile) and shared (RssShmem) memory are left out
    const std::optional<platform::MemoryUsage> usage = ParseProcStatusMemory(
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
        ParseProcStatusMemory("VmRSS:\t 1000 kB\nVmSwap:\t 50 kB\n");
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes == (1000 + 50) * KIB);
    CHECK(usage->non_resident_bytes == std::optional<uint64_t>(50 * KIB));
  }

  SECTION("M use VmRSS W RssAnon is malformed") {
    const std::optional<platform::MemoryUsage> usage =
        ParseProcStatusMemory("VmRSS:\t 1000 kB\nRssAnon:\t abc kB\nVmSwap:\t 1 kB\n");
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes == (1000 + 1) * KIB);
  }

  SECTION("M report 0 non-resident W VmSwap is missing") {
    const std::optional<platform::MemoryUsage> usage =
        ParseProcStatusMemory("VmRSS:\t 1000 kB\nRssAnon:\t 600 kB\n");
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes == 600 * KIB);
    CHECK(usage->non_resident_bytes == std::optional<uint64_t>(0));
  }

  SECTION("M report 0 non-resident W VmSwap is malformed") {
    const std::optional<platform::MemoryUsage> usage =
        ParseProcStatusMemory("RssAnon:\t 600 kB\nVmSwap:\t abc kB\n");
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes == 600 * KIB);
    CHECK(usage->non_resident_bytes == std::optional<uint64_t>(0));
  }

  SECTION("M read the last line W it has no trailing newline") {
    const std::optional<platform::MemoryUsage> usage =
        ParseProcStatusMemory("VmSwap:\t 1 kB\nRssAnon:\t 10 kB");
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes == (10 + 1) * KIB);
  }

  SECTION("M find the memory lines W a long Groups line comes first") {
    // The Groups line grows with the user's groups and comes before the memory lines
    std::string status = "Name:\ttests\nGroups:\t";
    for (int group = 100000; group < 102000; ++group) {
      status += std::to_string(group) + " ";
    }
    status += "\nRssAnon:\t 600 kB\nVmSwap:\t 50 kB\n";
    REQUIRE(status.size() > 8192);
    const std::optional<platform::MemoryUsage> usage = ParseProcStatusMemory(status);
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes == (600 + 50) * KIB);
  }

  SECTION("M ignore a key W it only starts with the expected name") {
    const std::optional<platform::MemoryUsage> usage =
        ParseProcStatusMemory("RssAnonX:\t 999 kB\nRssAnon:\t 10 kB\n");
    REQUIRE(usage.has_value());
    CHECK(usage->footprint_bytes == 10 * KIB);
  }

  SECTION("M return no value W neither RssAnon nor VmRSS can be read") {
    CHECK_FALSE(ParseProcStatusMemory("").has_value());
    CHECK_FALSE(ParseProcStatusMemory("Name:\ttests\nVmSwap:\t 0 kB\n").has_value());
    CHECK_FALSE(ParseProcStatusMemory("RssAnon:\t abc kB\n").has_value());
    CHECK_FALSE(ParseProcStatusMemory("RssAnon:\t -10 kB\n").has_value());
    CHECK_FALSE(ParseProcStatusMemory("RssAnon:\t\n").has_value());
    CHECK_FALSE(ParseProcStatusMemory("RssAnon:\t 10\n").has_value());
    CHECK_FALSE(ParseProcStatusMemory("RssAnon:\t 10 MB\n").has_value());
    CHECK_FALSE(ParseProcStatusMemory("RssAnon:\t 123").has_value());
  }

  SECTION("M return no value W a value overflows") {
    // KiB to bytes overflows
    CHECK_FALSE(
        ParseProcStatusMemory("RssAnon:\t 18446744073709551615 kB\n").has_value()
    );
    // Resident + swap overflows
    CHECK_FALSE(ParseProcStatusMemory(
                    "RssAnon:\t 18014398509481983 kB\n"
                    "VmSwap:\t 18014398509481983 kB\n"
    )
                    .has_value());
  }
}
