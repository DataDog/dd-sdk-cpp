// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "datadog/network_adapter.hpp"
#include "datadog/rum.hpp"

#include "support/core.hpp"
#include "support/json_validation.hpp"

using namespace datadog;

TEST_CASE("NetworkAdapter public instrumentation", "[unit][tracing][cpp-api]") {
  const bool use_url = GENERATE(false, true);
  auto config = MOCK_CORE_CONFIG;
  config.SetFirstPartyHosts(FirstPartyHosts(std::vector<std::string>{"example.com"}));
  auto test = CoreTestHarness::Init(config);
  test.clock.FreezeAtMilliseconds(1700000000000);
  auto core = CoreTestHarness::WrapForCpp(test);
  auto rum = Rum::Register(core, RumConfig("a991ca10-4004-4004-4004-beefbeefbeef"));
  REQUIRE(core->Start());
  auto adapter = core->CreateNetworkAdapter(TraceInjectionPolicy::All, 100.0F);
  REQUIRE(adapter);

  auto instrument = [&](const std::shared_ptr<datadog::NetworkAdapter>& target) {
    if (use_url) {
      return target->InstrumentationForUrl("https://example.com:443/path?foo=bar");
    }
    return std::optional<NetworkInstrumentation>{
        target->InstrumentationForHostname("example.com")
    };
  };

  SECTION("M return context matching headers W host is configured") {
    const auto instrumentation = instrument(adapter);
    REQUIRE(instrumentation);
    REQUIRE(instrumentation->trace_context);
    std::map<std::string_view, std::string> headers;
    for (const auto& header : instrumentation->headers) {
      headers.emplace(header.GetName(), header.GetValue());
    }
    const auto& context = *instrumentation->trace_context;
    REQUIRE(headers.at("traceparent").substr(3, 32) == context.trace_id);
    REQUIRE(headers.at("x-datadog-parent-id") == context.span_id);
    REQUIRE(context.rule_psr == 1.0);
    REQUIRE_FALSE(context.parent_span_id);
  }

  SECTION("M return empty instrumentation W host is not configured") {
    const auto instrumentation =
        use_url ? adapter->InstrumentationForUrl("https://other.com/path")
                : std::optional<NetworkInstrumentation>{
                      adapter->InstrumentationForHostname("other.com")
                  };
    REQUIRE(instrumentation);
    REQUIRE(instrumentation->headers.empty());
    REQUIRE_FALSE(instrumentation->trace_context);
  }

  SECTION("M return no URL result W URL cannot provide a hostname") {
    const auto* url = GENERATE("", "not a URL", "https:///path");
    REQUIRE_FALSE(adapter->InstrumentationForUrl(url));
  }

  SECTION("M return empty instrumentation W Core is stopped") {
    core->Stop();
    const auto instrumentation = instrument(adapter);
    REQUIRE(instrumentation);
    REQUIRE(instrumentation->headers.empty());
    REQUIRE_FALSE(instrumentation->trace_context);
  }

  SECTION("M return empty instrumentation W Core is destroyed") {
    rum.reset();
    core.reset();
    const auto instrumentation = instrument(adapter);
    REQUIRE(instrumentation);
    REQUIRE(instrumentation->headers.empty());
    REQUIRE_FALSE(instrumentation->trace_context);
  }

  SECTION("M retain instrumentation W adapter and Core are destroyed") {
    const auto instrumentation = instrument(adapter);
    REQUIRE(instrumentation);
    REQUIRE(instrumentation->trace_context);
    const auto expected_span_id = instrumentation->trace_context->span_id;
    adapter.reset();
    rum.reset();
    core.reset();
    bool found_span_id = false;
    for (const auto& header : instrumentation->headers) {
      if (header.GetName() == "x-datadog-parent-id") {
        REQUIRE(header.GetValue() == expected_span_id);
        found_span_id = true;
      }
    }
    REQUIRE(found_span_id);
    REQUIRE(instrumentation->trace_context->span_id == expected_span_id);
  }

  SECTION("M pass returned context to RUM W resource is started") {
    auto instrumentation = instrument(adapter);
    REQUIRE(instrumentation);
    REQUIRE(instrumentation->trace_context);
    const auto expected_context = *instrumentation->trace_context;
    rum->StartView("view");
    rum->StartResource(
        "resource",
        RumResourceMethod::Get,
        "https://example.com",
        Attribute(),
        instrumentation->trace_context
    );
    instrumentation.reset();
    rum->StopResource("resource", 200, 10, RumResourceType::Fetch);
    core->Stop();
    const auto events = MergeJsonArrays(test.client.requests);
    size_t resource_count = 0;
    for (const auto& event : events) {
      if (event["type"] == "resource") {
        REQUIRE(event["_dd"]["trace_id"] == expected_context.trace_id);
        REQUIRE(event["_dd"]["span_id"] == expected_context.span_id);
        REQUIRE(event["_dd"]["rule_psr"] == expected_context.rule_psr);
        ++resource_count;
      }
    }
    REQUIRE(resource_count == 1);
  }

  SECTION("M preserve policy W request is sampled out") {
    const auto policy =
        GENERATE(TraceInjectionPolicy::All, TraceInjectionPolicy::Sampled);
    auto unsampled_adapter = core->CreateNetworkAdapter(policy, 0.0F);
    const auto instrumentation = instrument(unsampled_adapter);
    REQUIRE(instrumentation);
    REQUIRE_FALSE(instrumentation->trace_context);
    REQUIRE(
        instrumentation->headers.empty() == (policy == TraceInjectionPolicy::Sampled)
    );
  }
}

TEST_CASE("NetworkAdapter no-op instrumentation", "[unit][tracing][cpp-api]") {
  CoreConfig config("", "", "");
  config.SetDiagnosticHandler(nullptr);
  auto core = Core::Create(config, TrackingConsent::Granted);
  auto adapter = core->CreateNetworkAdapter(TraceInjectionPolicy::All, 100.0F);
  REQUIRE(adapter);
  const auto instrumentation = adapter->InstrumentationForHostname("example.com");
  REQUIRE(instrumentation.headers.empty());
  REQUIRE_FALSE(instrumentation.trace_context);
  REQUIRE_FALSE(adapter->InstrumentationForUrl("https://example.com"));
}
