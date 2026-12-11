// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <chrono>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "datadog/logging.h"
#include "datadog/network_instrumentation.h"
#include "datadog/rum.h"
#include "datadog/uuid.h"

#include "support/core.hpp"
#include "support/json_validation.hpp"
#include "support/request_trace.hpp"

using RequestTracePtr =
    std::unique_ptr<dd_request_trace_t, decltype(&dd_request_trace_destroy)>;
using AdapterPtr =
    std::unique_ptr<dd_network_adapter_t, decltype(&dd_network_adapter_destroy)>;

TEST_CASE("dd_network_adapter instrumentation", "[unit][tracing][c-api]") {
  const bool use_url = GENERATE(false, true);
  struct InitialSession {
    std::promise<dd_uuid_t> value;
    bool delivered{false};
  } initial_session;
  auto initial_session_future = initial_session.value.get_future();
  auto config = MOCK_CORE_CONFIG;
  config.SetFirstPartyHosts(FirstPartyHosts(std::vector<std::string>{"example.com"}));
  auto test = CoreTestHarness::Init(config);
  std::unique_ptr<dd_core_t, decltype(&dd_core_destroy)> core(
      CoreTestHarness::WrapForC(test), dd_core_destroy
  );
  std::unique_ptr<dd_rum_config_t, decltype(&dd_rum_config_destroy)> rum_config(
      dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef"),
      dd_rum_config_destroy
  );
  dd_rum_config_set_context_receiver_userdata(rum_config.get(), &initial_session);
  dd_rum_config_set_context_receiver(
      rum_config.get(), [](const dd_rum_context_message_t* message, void* userdata) {
        auto& receiver = *static_cast<InitialSession*>(userdata);
        if (!receiver.delivered && !dd_uuid_is_zero(&message->session_id)) {
          receiver.delivered = true;
          receiver.value.set_value(message->session_id);
        }
      }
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
    return RequestTracePtr(
        use_url ? dd_network_adapter_trace_for_url(
                      target, "https://example.com:443/path?foo=bar"
                  )
                : dd_network_adapter_trace_for_hostname(target, "example.com"),
        dd_request_trace_destroy
    );
  };

  auto expected_request = [&](std::string_view user_id = "",
                              std::string_view account_id = "") {
    auto expected = ExpectedMockRequestTrace();
    REQUIRE(
        initial_session_future.wait_for(std::chrono::seconds(5)) ==
        std::future_status::ready
    );
    const auto session_id = initial_session_future.get();
    char session_buffer[37];
    dd_uuid_to_string(&session_id, session_buffer);
    expected.origin = "rum";
    expected.baggage = std::string("session.id=") + session_buffer +
                       ",user.id=" + std::string(user_id) +
                       ",account.id=" + std::string(account_id);
    return expected;
  };

  SECTION("M return context matching headers W host is configured") {
    const auto header_mask = GENERATE(Catch::Generators::range(0U, 16U));
    CAPTURE(header_mask, use_url);
    const dd_first_party_host_t entry{
        "example.com", static_cast<dd_tracing_header_types_t>(header_mask)
    };
    const dd_first_party_hosts_t custom_hosts{&entry, 1};
    AdapterPtr typed_adapter(
        dd_core_create_network_adapter(
            core.get(), DD_TRACE_INJECTION_POLICY_ALL, 100.0F, &custom_hosts
        ),
        dd_network_adapter_destroy
    );
    REQUIRE(typed_adapter);
    dd_core_set_user_info(core.get(), "user-123", nullptr, nullptr, nullptr);
    dd_core_set_account_info(core.get(), "account-456", nullptr, nullptr);
    const auto instrumentation = instrument(typed_adapter.get());
    REQUIRE(instrumentation);
    auto expected = expected_request("user-123", "account-456");
    expected.header_types = static_cast<datadog::TracingHeaderTypes>(header_mask);
    RequireRequestTrace(instrumentation.get(), expected);
  }

  SECTION("M return empty instrumentation W host is not configured") {
    RequestTracePtr instrumentation(
        use_url
            ? dd_network_adapter_trace_for_url(adapter.get(), "https://other.com/path")
            : dd_network_adapter_trace_for_hostname(adapter.get(), "other.com"),
        dd_request_trace_destroy
    );
    REQUIRE(instrumentation);
    REQUIRE(
        dd_http_headers_count(dd_request_trace_get_headers(instrumentation.get())) == 0
    );
    REQUIRE(dd_request_trace_get_trace_context(instrumentation.get()) == nullptr);
  }

  SECTION("M return null W URL cannot provide a hostname") {
    const auto* url = GENERATE("", "not a URL", "https:///path");
    REQUIRE(dd_network_adapter_trace_for_url(adapter.get(), url) == nullptr);
  }

  SECTION("M return null W input is null") {
    REQUIRE(dd_network_adapter_trace_for_url(adapter.get(), nullptr) == nullptr);
    REQUIRE(dd_network_adapter_trace_for_hostname(adapter.get(), nullptr) == nullptr);
  }

  SECTION("M return empty instrumentation W Core is stopped") {
    dd_core_stop(core.get());
    const auto instrumentation = instrument(adapter.get());
    REQUIRE(instrumentation);
    REQUIRE(
        dd_http_headers_count(dd_request_trace_get_headers(instrumentation.get())) == 0
    );
    REQUIRE(dd_request_trace_get_trace_context(instrumentation.get()) == nullptr);
  }

  SECTION("M return empty instrumentation W Core is destroyed") {
    rum.reset();
    core.reset();
    const auto instrumentation = instrument(adapter.get());
    REQUIRE(instrumentation);
    REQUIRE(
        dd_http_headers_count(dd_request_trace_get_headers(instrumentation.get())) == 0
    );
    REQUIRE(dd_request_trace_get_trace_context(instrumentation.get()) == nullptr);
  }

  SECTION("M pass returned context to RUM W resource is completed") {
    const bool context_on_stop = GENERATE(false, true);
    const bool finish_with_error = GENERATE(false, true);
    auto instrumentation = instrument(adapter.get());
    REQUIRE(instrumentation);
    const auto* context = dd_request_trace_get_trace_context(instrumentation.get());
    REQUIRE(context);
    const auto expected = expected_request();
    RequireRequestTrace(instrumentation.get(), expected);
    dd_rum_start_view(rum.get(), "view", "", nullptr);
    dd_rum_start_resource_with_trace_context(
        rum.get(),
        "resource",
        DD_RUM_RESOURCE_METHOD_GET,
        "https://example.com",
        nullptr,
        context_on_stop ? nullptr : context
    );
    if (!context_on_stop) instrumentation.reset();
    if (finish_with_error) {
      dd_rum_stop_resource_with_error_and_trace_context(
          rum.get(),
          "resource",
          "failed",
          "",
          "",
          true,
          0,
          nullptr,
          context_on_stop ? context : nullptr
      );
    } else {
      dd_rum_stop_resource_with_trace_context(
          rum.get(),
          "resource",
          200,
          10,
          DD_RUM_RESOURCE_TYPE_FETCH,
          nullptr,
          context_on_stop ? context : nullptr
      );
    }
    instrumentation.reset();
    dd_core_stop(core.get());
    const auto events = MergeJsonArrays(test.client.requests);
    size_t resource_count = 0;
    for (const auto& event : events) {
      if (event["type"] == (finish_with_error ? "error" : "resource")) {
        REQUIRE(
            event["_dd"]["trace_id"] == TraceTestHexID(expected.trace_id_high) +
                                            TraceTestHexID(expected.trace_id_low)
        );
        REQUIRE(event["_dd"]["span_id"] == std::to_string(expected.span_id));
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
    auto expected = expected_request();
    expected.policy = static_cast<datadog::TraceInjectionPolicy>(policy);
    expected.sampled = false;
    expected.rule_psr = 0.0;
    RequireRequestTrace(instrumentation.get(), expected);
  }
}

TEST_CASE("dd_network_adapter null safety", "[unit][tracing][c-api]") {
  REQUIRE(dd_network_adapter_trace_for_url(nullptr, "https://example.com") == nullptr);
  REQUIRE(dd_network_adapter_trace_for_hostname(nullptr, "example.com") == nullptr);
  REQUIRE(dd_request_trace_get_headers(nullptr) == nullptr);
  REQUIRE(dd_request_trace_get_trace_context(nullptr) == nullptr);
  REQUIRE(dd_resource_trace_context_get_trace_id(nullptr) == nullptr);
  REQUIRE(dd_resource_trace_context_get_span_id(nullptr) == nullptr);
  REQUIRE(dd_resource_trace_context_get_parent_span_id(nullptr) == nullptr);
  REQUIRE(dd_resource_trace_context_get_rule_psr(nullptr) == 0.0);
  dd_request_trace_destroy(nullptr);
}

TEST_CASE("dd_network_adapter custom host copying", "[unit][tracing][c-api]") {
  const bool use_url = GENERATE(false, true);
  const auto header_type =
      GENERATE(DD_TRACING_HEADER_TYPES_B3, DD_TRACING_HEADER_TYPES_NONE);
  const auto policy =
      GENERATE(DD_TRACE_INJECTION_POLICY_ALL, DD_TRACE_INJECTION_POLICY_SAMPLED);
  auto config = MOCK_CORE_CONFIG;
  config.SetFirstPartyHosts(FirstPartyHosts(std::vector<std::string>{"example.com"}));
  auto test = CoreTestHarness::Init(config);
  std::unique_ptr<dd_core_t, decltype(&dd_core_destroy)> core(
      CoreTestHarness::WrapForC(test), dd_core_destroy
  );
  std::unique_ptr<dd_logging_t, decltype(&dd_logging_destroy)> logging(
      dd_logging_init(core.get()), dd_logging_destroy
  );
  REQUIRE(logging);
  REQUIRE(dd_core_start(core.get()));
  std::string hostname = "example.com";
  dd_first_party_host_t entry{hostname.c_str(), header_type};
  const dd_first_party_hosts_t custom_hosts{&entry, 1};
  AdapterPtr adapter(
      dd_core_create_network_adapter(core.get(), policy, 100.0F, &custom_hosts),
      dd_network_adapter_destroy
  );
  REQUIRE(adapter);

  // Change original and make sure the adapter still sees the old values.
  hostname.assign(hostname.size(), 'x');
  entry.header_types = DD_TRACING_HEADER_TYPES_DATADOG;
  RequestTracePtr trace(
      use_url
          ? dd_network_adapter_trace_for_url(adapter.get(), "https://example.com/path")
          : dd_network_adapter_trace_for_hostname(adapter.get(), "example.com"),
      dd_request_trace_destroy
  );
  REQUIRE(trace);
  auto expected = ExpectedMockRequestTrace();
  expected.header_types = static_cast<datadog::TracingHeaderTypes>(header_type);
  expected.policy = static_cast<datadog::TraceInjectionPolicy>(policy);
  RequireRequestTrace(trace.get(), expected);
  dd_core_stop(core.get());
}
