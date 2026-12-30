// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "micro/support/rum_events.hpp"

#include <chrono>
#include <cstdint>
#include <vector>

#include "datadog/uuid.hpp"

#include "datadog/impl/types/json.hpp"

#include "micro/support/attributes.hpp"

using datadog::impl::RumDeviceProperties;
using datadog::impl::RumDeviceType;
using datadog::impl::RumSessionType;
using datadog::impl::RumUserProperties;
using datadog::impl::RumViewEvent;

namespace datadog::bench {

RumViewEvent MakeRumViewEvent(size_t custom_attribute_count) {
  // 2023-11-14T22:13:20Z, with the view 42 seconds old and on its 13th update
  const Timestamp date{std::chrono::milliseconds(1700000000000)};
  const uint64_t time_spent_ns = 42ULL * 1000 * 1000 * 1000;
  const uint64_t action_count = 12;
  const uint64_t error_count = 1;
  const uint64_t resource_count = 30;
  const uint64_t document_version = 13;

  RumViewEvent ev(
      date,
      *UUID::Parse("a991ca10-4004-4004-4004-beefbeefbeef"),
      *UUID::Parse("5e551017-4114-4114-4114-beeeefbeeeef"),
      RumSessionType::User,
      *UUID::Parse("f47ac10b-58cc-4372-a567-0e02b2c3d479"),
      "checkout/payment",
      time_spent_ns,
      action_count,
      error_count,
      resource_count,
      document_version
  );
  ev.view.is_active.value = true;
  ev.session.is_active.value = true;
  ev.view.name.value = "Checkout: Payment";

  // Properties that RumEventEnrichment::PopulateCommonProperties() copies from the
  // CoreContext into every RUM event
  ev.ddtags = "service:benchmark-service,env:benchmark,version:1.2.3,sdk_version:0.0.0";
  ev.os.value.emplace("Windows", "10.0.19045", "10");
  ev.os.value->build = "19045";
  RumDeviceProperties& device = ev.device.value.emplace();
  device.type = RumDeviceType::Desktop;
  device.name = "BENCHMARK-PC";
  device.model = "Desktop";
  device.brand = "Microsoft";
  device.architecture = "x86_64";
  device.locale = "en-US";
  device.time_zone = "America/New_York";
  RumUserProperties& usr = ev.usr.value.emplace();
  usr.id = "user-1234";
  usr.name = "Benchmark User";
  usr.email = "user@example.com";

  if (custom_attribute_count > 0) {
    ev.context.value = MakeCustomAttributes(custom_attribute_count, "custom");
  }
  return ev;
}

std::string MakeRumViewEventJson(size_t custom_attribute_count) {
  std::vector<uint8_t> buffer;
  impl::EncodeJson(buffer, MakeRumViewEvent(custom_attribute_count));
  return std::string(buffer.begin(), buffer.end());
}

}  // namespace datadog::bench
