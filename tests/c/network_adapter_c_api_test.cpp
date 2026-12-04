// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "datadog/network_adapter.h"
#include "datadog/rum.h"

#include "support/core.hpp"
#include "support/json_validation.hpp"

using InstrumentationPtr = std::unique_ptr<
    dd_network_instrumentation_t,
    decltype(&dd_network_instrumentation_destroy)>;
using AdapterPtr =
    std::unique_ptr<dd_network_adapter_t, decltype(&dd_network_adapter_destroy)>;

TEST_CASE("dd_network_adapter instrumentation", "[unit][tracing][c-api]") {
  const bool use_url = GENERATE(false, true);
  auto config = MOCK_CORE_CONFIG;
  config.SetFirstPartyHosts(FirstPartyHosts(std::vector<std::string>{"example.com"}));
  auto test = CoreTestHarness::Init(config);
  test.clock.FreezeAtMilliseconds(1700000000000);
  std::unique_ptr<dd_core_t, decltype(&dd_core_destroy)> core(
      CoreTestHarness::WrapForC(test), dd_core_destroy
  );
  std::unique_ptr<dd_rum_config_t, decltype(&dd_rum_config_destroy)> rum_config(
      dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef"),
      dd_rum_config_destroy
  );
  std::unique_ptr<dd_rum_t, decltype(&dd_rum_destroy)> rum(
      dd_rum_init(core.get(), rum_config.get()), dd_rum_destroy
  );
  REQUIRE(dd_core_start(core.get()));
  AdapterPtr adapter(
      dd_core_create_network_adapter(
          core.get(), DD_TRACE_INJECTION_POLICY_ALL, 100.0F, nullptr
      ),
      dd_network_adapter_destroy
  );
  REQUIRE(adapter);
  auto instrument = [&](const dd_network_adapter_t* target) {
    return InstrumentationPtr(
        use_url
            ? dd_network_adapter_instrumentation_for_url(
                  target, "https://example.com:443/path?foo=bar"
              )
            : dd_network_adapter_instrumentation_for_hostname(target, "example.com"),
        dd_network_instrumentation_destroy
    );
  };

  SECTION("M return context matching headers W host is configured") {
    const auto instrumentation = instrument(adapter.get());
    REQUIRE(instrumentation);
    dd_resource_trace_context_t context{};
    REQUIRE(
        dd_network_instrumentation_get_trace_context(instrumentation.get(), &context)
    );
    REQUIRE(context.trace_id);
    REQUIRE(context.span_id);
    REQUIRE(context.parent_span_id == nullptr);
    REQUIRE(context.rule_psr == 1.0);
    const auto* headers = dd_network_instrumentation_get_headers(instrumentation.get());
    REQUIRE(headers);
    std::map<std::string_view, std::string> values;
    for (size_t i = 0; i < dd_http_headers_count(headers); ++i) {
      dd_http_header_t header{};
      REQUIRE(dd_http_headers_get(headers, i, &header));
      values.emplace(header.name, header.value);
    }
    REQUIRE(values.at("traceparent").substr(3, 32) == context.trace_id);
    REQUIRE(values.at("x-datadog-parent-id") == context.span_id);
  }

  SECTION("M return empty instrumentation W host is not configured") {
    InstrumentationPtr instrumentation(
        use_url ? dd_network_adapter_instrumentation_for_url(
                      adapter.get(), "https://other.com/path"
                  )
                : dd_network_adapter_instrumentation_for_hostname(
                      adapter.get(), "other.com"
                  ),
        dd_network_instrumentation_destroy
    );
    REQUIRE(instrumentation);
    REQUIRE(
        dd_http_headers_count(
            dd_network_instrumentation_get_headers(instrumentation.get())
        ) == 0
    );
    dd_resource_trace_context_t context{};
    REQUIRE_FALSE(
        dd_network_instrumentation_get_trace_context(instrumentation.get(), &context)
    );
    REQUIRE(context.trace_id == nullptr);
    REQUIRE(context.span_id == nullptr);
    REQUIRE(context.parent_span_id == nullptr);
    REQUIRE(context.rule_psr == 0.0);
  }

  SECTION("M return null W URL cannot provide a hostname") {
    const auto* url = GENERATE("", "not a URL", "https:///path");
    REQUIRE(dd_network_adapter_instrumentation_for_url(adapter.get(), url) == nullptr);
  }

  SECTION("M return null W input is null") {
    REQUIRE(
        dd_network_adapter_instrumentation_for_url(adapter.get(), nullptr) == nullptr
    );
    REQUIRE(
        dd_network_adapter_instrumentation_for_hostname(adapter.get(), nullptr) ==
        nullptr
    );
  }

  SECTION("M return empty instrumentation W Core is stopped") {
    dd_core_stop(core.get());
    const auto instrumentation = instrument(adapter.get());
    REQUIRE(instrumentation);
    REQUIRE(
        dd_http_headers_count(
            dd_network_instrumentation_get_headers(instrumentation.get())
        ) == 0
    );
    dd_resource_trace_context_t context{};
    REQUIRE_FALSE(
        dd_network_instrumentation_get_trace_context(instrumentation.get(), &context)
    );
  }

  SECTION("M return empty instrumentation W Core is destroyed") {
    rum.reset();
    core.reset();
    const auto instrumentation = instrument(adapter.get());
    REQUIRE(instrumentation);
    REQUIRE(
        dd_http_headers_count(
            dd_network_instrumentation_get_headers(instrumentation.get())
        ) == 0
    );
    dd_resource_trace_context_t context{};
    REQUIRE_FALSE(
        dd_network_instrumentation_get_trace_context(instrumentation.get(), &context)
    );
  }

  SECTION("M retain instrumentation W adapter and Core are destroyed") {
    const auto instrumentation = instrument(adapter.get());
    REQUIRE(instrumentation);
    dd_resource_trace_context_t context{};
    REQUIRE(
        dd_network_instrumentation_get_trace_context(instrumentation.get(), &context)
    );
    const std::string expected_span_id = context.span_id;
    const auto* headers = dd_network_instrumentation_get_headers(instrumentation.get());
    adapter.reset();
    rum.reset();
    core.reset();
    REQUIRE(std::string_view(context.span_id) == expected_span_id);
    bool found_span_id = false;
    for (size_t i = 0; i < dd_http_headers_count(headers); ++i) {
      dd_http_header_t header{};
      REQUIRE(dd_http_headers_get(headers, i, &header));
      if (std::string_view(header.name) == "x-datadog-parent-id") {
        REQUIRE(std::string_view(header.value) == expected_span_id);
        found_span_id = true;
      }
    }
    REQUIRE(found_span_id);
  }

  SECTION("M pass returned context to RUM W resource is started") {
    auto instrumentation = instrument(adapter.get());
    REQUIRE(instrumentation);
    dd_resource_trace_context_t context{};
    REQUIRE(
        dd_network_instrumentation_get_trace_context(instrumentation.get(), &context)
    );
    const std::string expected_trace_id = context.trace_id;
    const std::string expected_span_id = context.span_id;
    dd_rum_start_view(rum.get(), "view", "", nullptr);
    dd_rum_start_resource_with_trace_context(
        rum.get(),
        "resource",
        DD_RUM_RESOURCE_METHOD_GET,
        "https://example.com",
        nullptr,
        &context
    );
    instrumentation.reset();
    dd_rum_stop_resource(
        rum.get(), "resource", 200, 10, DD_RUM_RESOURCE_TYPE_FETCH, nullptr
    );
    dd_core_stop(core.get());
    const auto events = MergeJsonArrays(test.client.requests);
    size_t resource_count = 0;
    for (const auto& event : events) {
      if (event["type"] == "resource") {
        REQUIRE(event["_dd"]["trace_id"] == expected_trace_id);
        REQUIRE(event["_dd"]["span_id"] == expected_span_id);
        REQUIRE(event["_dd"]["rule_psr"] == 1.0);
        ++resource_count;
      }
    }
    REQUIRE(resource_count == 1);
  }

  SECTION("M preserve policy W request is sampled out") {
    const auto policy =
        GENERATE(DD_TRACE_INJECTION_POLICY_ALL, DD_TRACE_INJECTION_POLICY_SAMPLED);
    AdapterPtr unsampled_adapter(
        dd_core_create_network_adapter(core.get(), policy, 0.0F, nullptr),
        dd_network_adapter_destroy
    );
    const auto instrumentation = instrument(unsampled_adapter.get());
    REQUIRE(instrumentation);
    const auto count = dd_http_headers_count(
        dd_network_instrumentation_get_headers(instrumentation.get())
    );
    REQUIRE((count == 0) == (policy == DD_TRACE_INJECTION_POLICY_SAMPLED));
    dd_resource_trace_context_t context{};
    REQUIRE_FALSE(
        dd_network_instrumentation_get_trace_context(instrumentation.get(), &context)
    );
  }
}

TEST_CASE("dd_network_adapter null safety", "[unit][tracing][c-api]") {
  REQUIRE(
      dd_network_adapter_instrumentation_for_url(nullptr, "https://example.com") ==
      nullptr
  );
  REQUIRE(
      dd_network_adapter_instrumentation_for_hostname(nullptr, "example.com") == nullptr
  );
  REQUIRE(dd_network_instrumentation_get_headers(nullptr) == nullptr);
  dd_resource_trace_context_t context{"trace", "span", "parent", 1.0};
  REQUIRE_FALSE(dd_network_instrumentation_get_trace_context(nullptr, &context));
  REQUIRE(context.trace_id == nullptr);
  REQUIRE(context.span_id == nullptr);
  REQUIRE(context.parent_span_id == nullptr);
  REQUIRE(context.rule_psr == 0.0);
  REQUIRE_FALSE(dd_network_instrumentation_get_trace_context(nullptr, nullptr));
  dd_network_instrumentation_destroy(nullptr);
}
