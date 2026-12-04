// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/rum/timeseries/memory_event_factory.hpp"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "datadog/timestamp.hpp"
#include "datadog/uuid.hpp"

#include "impl/rum/timeseries/fakes.hpp"
#include "support/context.hpp"
#include "support/json_serialization.hpp"

using namespace datadog;
using namespace datadog::impl;
using namespace timeseries_test;

namespace {

constexpr uint64_t MIB = 1024 * 1024;

Timestamp At(int64_t ns) { return Timestamp{std::chrono::nanoseconds(ns)}; }

DataPoint<platform::MemoryUsage> Point(
    int64_t ns, uint64_t footprint_bytes, std::optional<uint64_t> non_resident_bytes
) {
  return {At(ns), platform::MemoryUsage{footprint_bytes, non_resident_bytes}};
}

nlohmann::json EncodeToJson(
    MemoryEventFactory& factory,
    const CoreContext& ctx,
    const TimeseriesBoundSession& session,
    const std::vector<DataPoint<platform::MemoryUsage>>& points
) {
  const std::optional<std::string_view> json = factory.Encode(ctx, session, points);
  REQUIRE(json.has_value());
  REQUIRE_FALSE(json->empty());
  return nlohmann::json::parse(*json);
}

}  // namespace

TEST_CASE("MemoryEventFactory", "[unit][rum][timeseries]") {
  MemoryEventFactory factory;
  TimeseriesBoundSession session = SessionState();
  const std::vector<DataPoint<platform::MemoryUsage>> points{
      Point(1761829844000000001, 100 * MIB, 0),
      Point(1761829845000000002, 1536, 512),
      Point(1761829846000000003, 0, 0),
  };

  SECTION("M encode a timeseries memory event W a batch is encoded") {
    const nlohmann::json got = EncodeToJson(factory, MOCK_CONTEXT, session, points);
    RequireEventMatch(got, DATADOG_RUM_EVENT_LITERAL(R"({
      "date": 1761829844000,
      "application": {
        "id": "09090909-0808-0808-0707-070706060606"
      },
      "ddtags": "service:mock-service,env:mock-env,sdk_version:1.2.3",
      "session": {
        "id": "01020304-0506-0708-090a-0b0c0d0e0f10",
        "type": "user",
        "is_main_process": true,
        "has_timeseries": true
      },
      "os": {
        "name": "mock-os",
        "version": "2.3.4",
        "build": "mock-build-number",
        "version_major": "2"
      },
      "device": {
        "type": "desktop",
        "name": "mock-device",
        "model": "mock-model",
        "brand": "mock-brand",
        "architecture": "x86_64",
        "locale": "en-US",
        "time_zone": "America/New_York"
      },
      "_dd": {
        "format_version": 2,
        "session": {
          "session_precondition": "inactivity_timeout"
        },
        "configuration": {
          "session_sample_rate": 25.0
        }
      },
      "type": "timeseries",
      "timeseries": {
        "id": "${__NONZERO_UUID__}",
        "name": "memory",
        "schema": "object-v2",
        "start": 1761829844000000001,
        "end": 1761829846000000003,
        "data": {
          "timestamps": [
            1761829844000000001,
            1761829845000000002,
            1761829846000000003
          ],
          "values": {
            "memory_footprint": [102400.0, 1.5, 0.0],
            "memory_non_resident": [0.0, 0.5, 0.0]
          }
        }
      }
    })"));
  }

  SECTION("M omit memory_non_resident W the platform does not report it") {
    const std::vector<DataPoint<platform::MemoryUsage>> no_non_resident{
        Point(1000, 2048, std::nullopt),
        Point(2000, 4096, std::nullopt),
    };
    const nlohmann::json got =
        EncodeToJson(factory, MOCK_CONTEXT, session, no_non_resident);
    const nlohmann::json& values = got["timeseries"]["data"]["values"];
    CHECK(values["memory_footprint"] == nlohmann::json::array({2.0, 4.0}));
    CHECK_FALSE(values.contains("memory_non_resident"));
  }

  SECTION("M omit memory_non_resident W some points of the batch lack it") {
    const std::vector<DataPoint<platform::MemoryUsage>> mixed{
        Point(1000, 2048, 1024),
        Point(2000, 4096, std::nullopt),
    };
    const nlohmann::json got = EncodeToJson(factory, MOCK_CONTEXT, session, mixed);
    const nlohmann::json& values = got["timeseries"]["data"]["values"];
    CHECK(values["memory_footprint"].size() == 2);
    CHECK_FALSE(values.contains("memory_non_resident"));
  }

  SECTION("M omit memory_non_resident W the first point of the batch lacks it") {
    // A later value must not restart the array, which would misalign it
    const std::vector<DataPoint<platform::MemoryUsage>> mixed{
        Point(1000, 2048, std::nullopt),
        Point(2000, 4096, 1024),
        Point(3000, 8192, 2048),
    };
    const nlohmann::json got = EncodeToJson(factory, MOCK_CONTEXT, session, mixed);
    const nlohmann::json& values = got["timeseries"]["data"]["values"];
    CHECK(values["memory_footprint"] == nlohmann::json::array({2.0, 4.0, 8.0}));
    CHECK_FALSE(values.contains("memory_non_resident"));
  }

  SECTION("M bound the batch by its extrema W the wall clock goes backward") {
    const std::vector<DataPoint<platform::MemoryUsage>> backward{
        Point(5'000'000'000, 1024, 0),
        Point(4'000'000'000, 2048, 0),
        Point(4'500'000'000, 4096, 0),
    };
    const nlohmann::json got = EncodeToJson(factory, MOCK_CONTEXT, session, backward);
    const nlohmann::json& timeseries = got["timeseries"];
    // The points keep their order, paired with their values
    CHECK(
        timeseries["data"]["timestamps"] ==
        nlohmann::json::array({5'000'000'000, 4'000'000'000, 4'500'000'000})
    );
    CHECK(
        timeseries["data"]["values"]["memory_footprint"] ==
        nlohmann::json::array({1.0, 2.0, 4.0})
    );
    CHECK(timeseries["start"] == 4'000'000'000);
    CHECK(timeseries["end"] == 5'000'000'000);
    CHECK(got["date"] == 4000);  // the start, in ms
  }

  SECTION("M encode nothing W the batch is empty") {
    CHECK_FALSE(factory.Encode(MOCK_CONTEXT, session, {}).has_value());
  }

  SECTION("M use the bound session W ctx.rum describes another session") {
    const std::string bound_id = SomeSession().ToString();
    const std::string application_id = SomeApplication().ToString();

    SECTION("other session") {
      const nlohmann::json got =
          EncodeToJson(factory, ContextWithSession(OtherSession()), session, points);
      CHECK(got["session"]["id"] == bound_id);
      CHECK(got["application"]["id"] == application_id);
    }

    SECTION("zero session") {
      const nlohmann::json got =
          EncodeToJson(factory, ContextWithSession(UUID::Zero), session, points);
      CHECK(got["session"]["id"] == bound_id);
      CHECK(got["application"]["id"] == application_id);
    }

    SECTION("no RUM context") {
      const nlohmann::json got = EncodeToJson(factory, MOCK_CONTEXT, session, points);
      CHECK(got["session"]["id"] == bound_id);
      CHECK(got["application"]["id"] == application_id);
    }
  }

  SECTION("M use the bound session type W the session is synthetics") {
    session.type = RumSessionType::Synthetics;
    const nlohmann::json got = EncodeToJson(factory, MOCK_CONTEXT, session, points);
    CHECK(got["session"]["type"] == "synthetics");
  }

  SECTION("M generate a new timeseries ID W each batch is encoded") {
    const nlohmann::json first = EncodeToJson(factory, MOCK_CONTEXT, session, points);
    const nlohmann::json second = EncodeToJson(factory, MOCK_CONTEXT, session, points);
    const std::optional<UUID> first_id =
        UUID::Parse(first["timeseries"]["id"].get<std::string>());
    const std::optional<UUID> second_id =
        UUID::Parse(second["timeseries"]["id"].get<std::string>());
    REQUIRE(first_id.has_value());
    REQUIRE(second_id.has_value());
    CHECK(*first_id != UUID::Zero);
    CHECK(*first_id != *second_id);
  }
}
