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
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "datadog/logging.hpp"
#include "datadog/network_adapter.hpp"
#include "datadog/rum.hpp"

#include "support/core.hpp"
#include "support/json_validation.hpp"
#include "support/request_trace.hpp"

using namespace datadog;

TEST_CASE("NetworkAdapter public instrumentation", "[unit][tracing][cpp-api]") {
  const bool use_url = GENERATE(false, true);
  auto config = MOCK_CORE_CONFIG;
  config.SetFirstPartyHosts(FirstPartyHosts(std::vector<std::string>{"example.com"}));
  auto test = CoreTestHarness::Init(config);
  auto core = CoreTestHarness::WrapForCpp(test);
  auto initial_session = std::make_shared<std::promise<UUID>>();
  auto initial_session_future = initial_session->get_future();
  RumConfig rum_config("a991ca10-4004-4004-4004-beefbeefbeef");
  rum_config.SetContextReceiver(
      [initial_session, delivered = false](const RumContextMessage& context) mutable {
        if (!delivered && context.session_id != UUID::Zero) {
          delivered = true;
          initial_session->set_value(context.session_id);
        }
      }
  );
  auto rum = Rum::Register(core, rum_config);
  REQUIRE(core->Start());
  auto adapter = core->CreateNetworkAdapter(TraceInjectionPolicy::All, 100.0F);
  REQUIRE(adapter);

  auto instrument = [&](const std::shared_ptr<datadog::NetworkAdapter>& target) {
    if (use_url) {
      return target->TraceForUrl("https://example.com:443/path?foo=bar");
    }
    return std::optional<RequestTrace>{target->TraceForHostname("example.com")};
  };

  auto expected_request = [&](std::string_view user_id = "",
                              std::string_view account_id = "") {
    auto expected = ExpectedMockRequestTrace();
    REQUIRE(
        initial_session_future.wait_for(std::chrono::seconds(5)) ==
        std::future_status::ready
    );
    expected.origin = "rum";
    expected.baggage = "session.id=" + initial_session_future.get().ToString() +
                       ",user.id=" + std::string(user_id) +
                       ",account.id=" + std::string(account_id);
    return expected;
  };

  SECTION("M return context matching headers W host is configured") {
    const auto header_mask = GENERATE(Catch::Generators::range(0U, 16U));
    CAPTURE(header_mask, use_url);
    const auto types = static_cast<TracingHeaderTypes>(header_mask);
    auto typed_adapter = core->CreateNetworkAdapter(
        TraceInjectionPolicy::All,
        100.0F,
        FirstPartyHosts(std::vector<FirstPartyHost>{{"example.com", types}})
    );
    REQUIRE(typed_adapter);
    core->SetUserInfo("user-123", "", "");
    core->SetAccountInfo("account-456", "");
    const auto instrumentation = instrument(typed_adapter);
    REQUIRE(instrumentation);
    auto expected = expected_request("user-123", "account-456");
    expected.header_types = types;
    RequireRequestTrace(*instrumentation, expected);
  }

  SECTION("M return empty instrumentation W host is not configured") {
    const auto instrumentation =
        use_url ? adapter->TraceForUrl("https://other.com/path")
                : std::optional<RequestTrace>{adapter->TraceForHostname("other.com")};
    REQUIRE(instrumentation);
    REQUIRE(instrumentation->headers.empty());
    REQUIRE_FALSE(instrumentation->trace_context);
  }

  SECTION("M return no URL result W URL cannot provide a hostname") {
    const auto* url = GENERATE("", "not a URL", "https:///path");
    REQUIRE_FALSE(adapter->TraceForUrl(url));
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
    const auto expected = expected_request();
    adapter.reset();
    rum.reset();
    core.reset();
    RequireRequestTrace(*instrumentation, expected);
  }

  SECTION("M pass returned context to RUM W resource is completed") {
    const bool context_on_stop = GENERATE(false, true);
    const bool finish_with_error = GENERATE(false, true);
    auto instrumentation = instrument(adapter);
    REQUIRE(instrumentation);
    REQUIRE(instrumentation->trace_context);
    const auto expected = expected_request();
    RequireRequestTrace(*instrumentation, expected);
    rum->StartView("view");
    rum->StartResource(
        "resource",
        RumResourceMethod::Get,
        "https://example.com",
        Attribute(),
        context_on_stop ? std::nullopt : instrumentation->trace_context
    );
    if (!context_on_stop) instrumentation.reset();
    if (finish_with_error) {
      rum->StopResourceWithError(
          "resource",
          "failed",
          "",
          "",
          true,
          0,
          Attribute(),
          context_on_stop ? instrumentation->trace_context : std::nullopt
      );
    } else {
      rum->StopResource(
          "resource",
          200,
          10,
          RumResourceType::Fetch,
          Attribute(),
          context_on_stop ? instrumentation->trace_context : std::nullopt
      );
    }
    instrumentation.reset();
    core->Stop();
    const auto events = MergeJsonArrays(test.client.requests);
    size_t resource_count = 0;
    for (const auto& event : events) {
      if (event["type"] == (finish_with_error ? "error" : "resource")) {
        REQUIRE(
            event["_dd"]["trace_id"] == TraceTestHexID(expected.trace_id_high) +
                                            TraceTestHexID(expected.trace_id_low)
        );
        REQUIRE(event["_dd"]["span_id"] == std::to_string(expected.span_id));
        REQUIRE(event["_dd"]["rule_psr"] == expected.rule_psr);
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
    auto expected = expected_request();
    expected.policy = policy;
    expected.sampled = false;
    expected.rule_psr = 0.0;
    RequireRequestTrace(*instrumentation, expected);
  }
}

TEST_CASE("NetworkAdapter no-op instrumentation", "[unit][tracing][cpp-api]") {
  CoreConfig config("", "", "");
  config.SetDiagnosticHandler(nullptr);
  auto core = Core::Create(config, TrackingConsent::Granted);
  auto adapter = core->CreateNetworkAdapter(TraceInjectionPolicy::All, 100.0F);
  REQUIRE(adapter);
  const auto instrumentation = adapter->TraceForHostname("example.com");
  REQUIRE(instrumentation.headers.empty());
  REQUIRE_FALSE(instrumentation.trace_context);
  REQUIRE_FALSE(adapter->TraceForUrl("https://example.com"));
}

TEST_CASE("NetworkAdapter public host overrides", "[unit][tracing][cpp-api]") {
  const bool use_url = GENERATE(false, true);
  auto config = MOCK_CORE_CONFIG;
  config.SetFirstPartyHosts(FirstPartyHosts(
      std::vector<FirstPartyHost>{
          {"example.com", TracingHeaderTypes::Default},
          {"core-only.example", TracingHeaderTypes::Tracecontext}
      }
  ));
  auto test = CoreTestHarness::Init(config);
  auto core = CoreTestHarness::WrapForCpp(test);
  auto logging = Logging::Register(core);
  REQUIRE(logging);
  REQUIRE(core->Start());
  auto adapter = core->CreateNetworkAdapter(
      TraceInjectionPolicy::All,
      100.0F,
      FirstPartyHosts(
          std::vector<FirstPartyHost>{
              {"private.example.com", TracingHeaderTypes::None},
              {"example.com", TracingHeaderTypes::B3}
          }
      )
  );
  size_t request_index = 0;
  for (const auto* hostname :
       {"private.example.com", "api.example.com", "core-only.example"}) {
    const auto trace =
        use_url ? adapter->TraceForUrl(std::string("https://") + hostname)
                : std::optional<RequestTrace>{adapter->TraceForHostname(hostname)};
    REQUIRE(trace);
    auto expected = ExpectedMockRequestTrace(request_index++);
    if (std::string_view(hostname) == "private.example.com") {
      expected.header_types = TracingHeaderTypes::None;
    } else {
      expected.header_types = std::string_view(hostname) == "api.example.com"
                                  ? TracingHeaderTypes::B3
                                  : TracingHeaderTypes::Tracecontext;
    }
    RequireRequestTrace(*trace, expected);
  }
  core->Stop();
}

TEST_CASE("NetworkAdapter public Core state propagation", "[unit][tracing][cpp-api]") {
  // Create an adapter before Core starts and verify it returns no headers.
  auto config = MOCK_CORE_CONFIG;
  config.SetFirstPartyHosts(FirstPartyHosts(std::vector<std::string>{"example.com"}));
  auto test = CoreTestHarness::Init(config, TrackingConsent::Pending);
  auto core = CoreTestHarness::WrapForCpp(test);
  auto logging = Logging::Register(core);
  REQUIRE(logging);
  auto adapter = core->CreateNetworkAdapter(TraceInjectionPolicy::All, 100.0F);
  auto trace = [&] { return adapter->TraceForHostname("example.com"); };
  auto headers_for = [&](const RequestTrace& result) {
    std::map<std::string_view, std::string> headers;
    for (const auto& header : result.headers)
      headers.emplace(header.GetName(), header.GetValue());
    return headers;
  };
  REQUIRE(trace().headers.empty());

  // Start Core and verify consent and user/account updates reach the adapter.
  core->SetUserInfo("alice", "Alice", "alice@example.com");
  core->SetAccountInfo("acme", "Acme");
  REQUIRE(core->Start());
  REQUIRE(trace().headers.empty());
  core->SetTrackingConsent(TrackingConsent::Granted);
  const auto original = trace();
  REQUIRE(original.trace_context);
  const auto original_headers = headers_for(original);
  auto expected_original = ExpectedMockRequestTrace();
  expected_original.baggage = "user.id=alice,account.id=acme";
  RequireRequestTrace(original, expected_original);

  core->SetUserInfo("bob", "Bob", "bob@example.com");
  core->SetAccountInfo("other", "Other");
  const auto changed = trace();
  REQUIRE(changed.trace_context);
  auto expected_changed = ExpectedMockRequestTrace(1);
  expected_changed.baggage = "user.id=bob,account.id=other";
  RequireRequestTrace(changed, expected_changed);
  core->ClearUserInfo();
  core->ClearAccountInfo();
  const auto cleared = trace();
  REQUIRE(cleared.trace_context);
  RequireRequestTrace(cleared, ExpectedMockRequestTrace(2));
  REQUIRE(headers_for(original) == original_headers);
  for (auto consent : {TrackingConsent::NotGranted, TrackingConsent::Pending}) {
    core->SetTrackingConsent(consent);
    REQUIRE(trace().headers.empty());
  }
  core->SetTrackingConsent(TrackingConsent::Granted);
  RequireRequestTrace(trace(), ExpectedMockRequestTrace(3));

  // Stop Core and verify the adapter returns no headers.
  core->Stop();
  REQUIRE(trace().headers.empty());

  // Restart Core with RUM and verify the origin and initial session ID.
  auto initial_session = std::make_shared<std::promise<UUID>>();
  auto initial_session_future = initial_session->get_future();
  auto rollover = std::make_shared<std::promise<UUID>>();
  auto next_session = rollover->get_future();
  RumConfig rum_config("a991ca10-4004-4004-4004-beefbeefbeef");
  rum_config.SetContextReceiver([initial_session, rollover, last_session = UUID::Zero](
                                    const RumContextMessage& context
                                ) mutable {
    if (context.session_id == UUID::Zero || context.session_id == last_session) return;
    if (last_session == UUID::Zero) {
      initial_session->set_value(context.session_id);
    } else {
      rollover->set_value(context.session_id);
    }
    last_session = context.session_id;
  });
  auto rum = Rum::Register(core, rum_config);
  REQUIRE(core->Start());
  const auto initial = trace();
  REQUIRE(initial.trace_context);
  const auto initial_headers = headers_for(initial);
  REQUIRE(
      initial_session_future.wait_for(std::chrono::seconds(5)) ==
      std::future_status::ready
  );
  auto expected_initial = ExpectedMockRequestTrace(4);
  expected_initial.origin = "rum";
  expected_initial.baggage =
      "session.id=" + initial_session_future.get().ToString() + ",user.id=,account.id=";
  RequireRequestTrace(initial, expected_initial);

  // Roll over the RUM session and verify the new ID reaches the adapter.
  rum->StopSession();
  rum->StartView("next-view");
  REQUIRE(next_session.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
  const auto next_session_id = next_session.get();
  const auto next = trace();
  REQUIRE(next.trace_context);
  auto expected_next = ExpectedMockRequestTrace(5);
  expected_next.origin = "rum";
  expected_next.baggage =
      "session.id=" + next_session_id.ToString() + ",user.id=,account.id=";
  RequireRequestTrace(next, expected_next);
  REQUIRE(headers_for(next).at("baggage") != initial_headers.at("baggage"));
  REQUIRE(
      headers_for(next).at("baggage").find(
          "session.id=" + next_session_id.ToString()
      ) == 0
  );
  REQUIRE(headers_for(initial) == initial_headers);

  // Stop Core again and verify the adapter returns no headers.
  core->Stop();
  REQUIRE(trace().headers.empty());
}
