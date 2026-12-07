// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#include "datadog/impl/core/tracing/network_adapter.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cstdint>
#include <future>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "mock/clock.hpp"
#include "mock/span_id_generator.hpp"
#include "mock/trace_id_generator.hpp"
#include "support/request_trace.hpp"
#include "support/threading.hpp"

using datadog::FirstPartyHost;
using datadog::FirstPartyHosts;
using datadog::RequestTrace;
using datadog::TraceInjectionPolicy;
using datadog::TracingHeaderTypes;
using datadog::TrackingConsent;
using datadog::UUID;
using namespace datadog::impl;

namespace {

struct AdapterFixture {
  std::shared_ptr<NetworkAdapterState> state = std::make_shared<NetworkAdapterState>(
      true, false, TrackingConsent::Granted, "", ""
  );

  std::unique_ptr<datadog::impl::NetworkAdapter> MakeAdapter(
      TraceInjectionPolicy policy = TraceInjectionPolicy::All,
      float sample_rate = 100.0F,
      std::optional<FirstPartyHosts> core_hosts =
          FirstPartyHosts(std::vector<std::string>{"example.com"}),
      std::optional<FirstPartyHosts> custom_hosts = std::nullopt
  ) {
    return std::make_unique<datadog::impl::NetworkAdapter>(
        policy,
        sample_rate,
        std::move(core_hosts),
        std::move(custom_hosts),
        state,
        DiagnosticLogger{},
        std::make_shared<MockTraceIDGenerator>(),
        std::make_shared<MockSpanIDGenerator>()
    );
  }
};

static FirstPartyHosts hosts(std::initializer_list<FirstPartyHost> entries) {
  return FirstPartyHosts(std::vector<FirstPartyHost>(entries));
}

static std::map<std::string, std::string> header_values(const RequestTrace& trace) {
  std::map<std::string, std::string> values;
  for (const auto& header : trace.headers) {
    REQUIRE(values.emplace(header.GetName(), header.GetValue()).second);
  }
  return values;
}

}  // namespace

TEST_CASE("NetworkAdapter concurrent tracing", "[unit][tracing]") {
  const bool use_url = GENERATE(false, true);
  const bool use_multiple_adapters = GENERATE(false, true);
  auto clock = std::make_shared<MockClock>();
  clock->FreezeAtMilliseconds(0x12345678LL * 1000);
  AdapterFixture fixture;
  auto trace_id_generator = std::make_shared<DefaultTraceIDGenerator>(clock);
  auto span_id_generator = std::make_shared<DefaultSpanIDGenerator>();
  datadog::impl::NetworkAdapter adapter(
      TraceInjectionPolicy::All,
      100.0F,
      FirstPartyHosts(std::vector<std::string>{"example.com"}),
      std::nullopt,
      fixture.state,
      DiagnosticLogger{},
      trace_id_generator,
      span_id_generator
  );
  datadog::impl::NetworkAdapter other_adapter(
      TraceInjectionPolicy::All,
      100.0F,
      FirstPartyHosts(std::vector<std::string>{"example.com"}),
      std::nullopt,
      fixture.state,
      DiagnosticLogger{},
      trace_id_generator,
      span_id_generator
  );
  std::array<std::vector<std::optional<RequestTrace>>, 4> results;
  auto threads = RunParallel(results.size(), [&](size_t thread_index) {
    auto& target =
        use_multiple_adapters && thread_index % 2 != 0 ? other_adapter : adapter;
    auto& traces = results[thread_index];
    traces.reserve(1000);
    for (size_t i = 0; i < 1000; ++i) {
      traces.push_back(
          use_url ? target.TraceForUrl("https://example.com/path")
                  : std::optional<RequestTrace>{target.TraceForHostname("example.com")}
      );
    }
  });
  for (auto& thread : threads) thread.join();

  std::unordered_set<std::string> trace_ids;
  std::unordered_set<std::string> span_ids;
  for (const auto& traces : results) {
    REQUIRE(traces.size() == 1000);
    for (const auto& trace : traces) {
      REQUIRE(trace);
      REQUIRE_FALSE(trace->headers.empty());
      REQUIRE(trace->trace_context);
      const auto& context = *trace->trace_context;
      REQUIRE(context.GetTraceID().size() == 32);
      REQUIRE(context.GetTraceID().substr(0, 16) == "1234567800000000");
      REQUIRE(context.GetTraceID().substr(16) != "0000000000000000");
      const auto span_id = std::stoull(context.GetSpanID());
      REQUIRE(span_id >= 1);
      REQUIRE(span_id <= INT64_MAX);
      REQUIRE(trace_ids.insert(context.GetTraceID()).second);
      REQUIRE(span_ids.insert(context.GetSpanID()).second);
    }
  }
}

TEST_CASE("NetworkAdapter resource trace context", "[unit][tracing]") {
  auto state = std::make_shared<NetworkAdapterState>(
      true, true, TrackingConsent::Granted, "", ""
  );
  const auto session_id = *UUID::Parse("00000000-0000-0000-0000-000000000004");
  state->SetSessionSnapshot(session_id, DeterministicSampler(session_id, 100.0F));

  auto make_adapter = [&](TraceInjectionPolicy policy, float sample_rate) {
    return std::make_unique<datadog::impl::NetworkAdapter>(
        policy,
        sample_rate,
        FirstPartyHosts(std::vector<std::string>{"example.com"}),
        std::nullopt,
        state,
        DiagnosticLogger{},
        std::make_shared<MockTraceIDGenerator>(),
        std::make_shared<MockSpanIDGenerator>()
    );
  };

  SECTION("M return trace context matching headers W request is sampled") {
    auto adapter = make_adapter(TraceInjectionPolicy::All, 50.0F);
    const auto instrumentation = adapter->TraceForHostname("example.com");
    auto expected = ExpectedMockRequestTrace();
    expected.rule_psr = 0.5;
    expected.origin = "rum";
    expected.baggage = "session.id=" + session_id.ToString() + ",user.id=,account.id=";
    RequireRequestTrace(instrumentation, expected);
  }

  SECTION("M omit resource trace context W request is sampled out") {
    const auto policy =
        GENERATE(TraceInjectionPolicy::All, TraceInjectionPolicy::Sampled);
    auto adapter = make_adapter(policy, 0.0F);
    const auto instrumentation = adapter->TraceForHostname("example.com");
    auto expected = ExpectedMockRequestTrace();
    expected.policy = policy;
    expected.sampled = false;
    expected.rule_psr = 0.0;
    expected.origin = "rum";
    expected.baggage = "session.id=" + session_id.ToString() + ",user.id=,account.id=";
    RequireRequestTrace(instrumentation, expected);
  }

  SECTION("M return no instrumentation W host does not match") {
    auto adapter = make_adapter(TraceInjectionPolicy::All, 100.0F);
    const auto instrumentation = adapter->TraceForHostname("other.com");
    REQUIRE(instrumentation.headers.empty());
    REQUIRE_FALSE(instrumentation.trace_context);
  }
}

TEST_CASE("NetworkAdapter::ExtractHostname", "[unit][tracing]") {
  SECTION("M extract only the hostname W a URL has a host") {
    const auto [url, expected_hostname] = GENERATE(
        Catch::Generators::table<std::string_view, std::string_view>({
            {"http://example.com", "example.com"},
            {"https://example.com/", "example.com"},
            {"https://example.com./", "example.com."},
            {"https://example.com:8443/path?q=value#fragment", "example.com"},
            {"https://user:password@example.com:8443/path", "example.com"},
            {"https://user%40name:pass%3Aword@example.com/path", "example.com"},
            {"https://example.com/path?next=https://other.com/#fragment",
             "example.com"},
            {"http://localhost:8080/path", "localhost"},
            {"http://192.168.1.10:8080/path", "192.168.1.10"},
            {"https://[2001:db8::1]:8443/path", "2001:db8::1"},
            {"https://[::1]/", "::1"},
            {"//example.com/path", "example.com"},
            {"https://ExAmPlE.CoM/path", "ExAmPlE.CoM"},
            {"https://xn--bcher-kva.example/path", "xn--bcher-kva.example"},
        })
    );
    CAPTURE(url);

    const auto hostname = datadog::impl::NetworkAdapter::ExtractHostname(url);

    REQUIRE(hostname.has_value());
    REQUIRE(*hostname == expected_hostname);
  }

  SECTION("M return no hostname W the URL is malformed") {
    const auto* url = GENERATE(
        "not a URL",
        "https://exa mple.com/path",
        "https://[::1/path",
        "https://example.com:invalid/path",
        "https://example.com/path/%ZZ"
    );
    CAPTURE(url);

    REQUIRE_FALSE(datadog::impl::NetworkAdapter::ExtractHostname(url).has_value());
  }

  SECTION("M return no hostname W the URL has no host or an empty host") {
    const auto* url = GENERATE(
        "",
        "/relative/path",
        "example.com/path",
        "mailto:user@example.com",
        "data:text/plain,hello",
        "file:///tmp/file.txt",
        "https:///path",
        "https://"
    );
    CAPTURE(url);

    REQUIRE_FALSE(datadog::impl::NetworkAdapter::ExtractHostname(url).has_value());
  }

  SECTION("M own the returned hostname W the input changes") {
    std::string url =
        "https://a-long-hostname-beyond-short-string-storage.example/path";

    const auto hostname = datadog::impl::NetworkAdapter::ExtractHostname(url);
    url.assign(url.size(), 'x');

    REQUIRE(hostname == "a-long-hostname-beyond-short-string-storage.example");
  }
}

TEST_CASE("NetworkAdapter running state and consent", "[unit][tracing]") {
  const bool running = GENERATE(false, true);
  const auto consent = GENERATE(
      TrackingConsent::Pending, TrackingConsent::NotGranted, TrackingConsent::Granted
  );
  const bool expired = GENERATE(false, true);
  AdapterFixture fixture;
  fixture.state->SetIsRunning(running);
  fixture.state->SetTrackingConsent(consent);
  auto adapter = fixture.MakeAdapter();
  if (expired) fixture.state.reset();

  const auto trace = adapter->TraceForHostname("example.com");
  const bool expected = running && consent == TrackingConsent::Granted && !expired;
  REQUIRE(trace.headers.empty() == !expected);
  REQUIRE(trace.trace_context.has_value() == expected);
}

TEST_CASE("NetworkAdapter deterministic sampling", "[unit][tracing]") {
  const auto policy =
      GENERATE(TraceInjectionPolicy::All, TraceInjectionPolicy::Sampled);
  const auto [session_string, kept] = GENERATE(
      Catch::Generators::table<std::string_view, bool>(
          {{"00000000-0000-0000-0000-000000000001", true},
           {"00000000-0000-0000-0000-000000000002", false},
           {"00000000-0000-0000-0000-000000000004", false}}
      )
  );
  AdapterFixture fixture;
  const auto session_id = *UUID::Parse(session_string);
  fixture.state->SetSessionSnapshot(
      session_id, DeterministicSampler(session_id, 20.0F)
  );
  auto adapter = fixture.MakeAdapter(policy, 50.0F);
  for (size_t i = 0; i < 16; ++i) {
    CAPTURE(session_string, kept, i);
    auto expected = ExpectedMockRequestTrace(i);
    expected.policy = policy;
    expected.sampled = kept;
    expected.rule_psr = 0.1;
    expected.baggage =
        "session.id=" + std::string(session_string) + ",user.id=,account.id=";
    RequireRequestTrace(adapter->TraceForHostname("example.com"), expected);
  }
}

TEST_CASE("NetworkAdapter random sampling", "[unit][tracing]") {
  constexpr size_t request_count = 2000;
  const auto policy =
      GENERATE(TraceInjectionPolicy::All, TraceInjectionPolicy::Sampled);
  const float rate = GENERATE(0.0F, 20.0F, 50.0F, 80.0F, 100.0F);
  CAPTURE(policy, rate);
  AdapterFixture fixture;
  fixture.state->SetRumEnabled(false);
  auto adapter = fixture.MakeAdapter(policy, rate);
  size_t sampled_count = 0;
  size_t generated_ids = 0;
  for (size_t i = 0; i < request_count; ++i) {
    CAPTURE(i);
    const auto trace = adapter->TraceForHostname("example.com");
    const bool sampled = trace.trace_context.has_value();
    if (sampled) ++sampled_count;
    auto expected = ExpectedMockRequestTrace(generated_ids);
    expected.policy = policy;
    expected.sampled = sampled;
    expected.rule_psr = rate / 100.0;
    RequireRequestTrace(trace, expected);
    if (policy == TraceInjectionPolicy::All || sampled) ++generated_ids;
  }

  const double observed_rate =
      100.0 * static_cast<double>(sampled_count) / static_cast<double>(request_count);
  const double tolerance = rate == 0.0F || rate == 100.0F ? 0.0 : 10.0;
  REQUIRE_THAT(observed_rate, Catch::Matchers::WithinAbs(rate, tolerance));
}

TEST_CASE("NetworkAdapter first-party host precedence", "[unit][tracing]") {
  const auto policy =
      GENERATE(TraceInjectionPolicy::All, TraceInjectionPolicy::Sampled);
  const auto [name, core_hosts, custom_hosts, hostname, expected_types] = GENERATE(
      Catch::Generators::table<
          std::string_view,
          std::optional<FirstPartyHosts>,
          std::optional<FirstPartyHosts>,
          std::string_view,
          TracingHeaderTypes>(
          {{"neither configured",
            std::nullopt,
            std::nullopt,
            "example.com",
            TracingHeaderTypes::None},
           {"core only",
            hosts({{"example.com", TracingHeaderTypes::Tracecontext}}),
            std::nullopt,
            "example.com",
            TracingHeaderTypes::Tracecontext},
           {"custom only",
            std::nullopt,
            hosts({{"example.com", TracingHeaderTypes::B3}}),
            "example.com",
            TracingHeaderTypes::B3},
           {"custom overrides core",
            hosts({{"example.com", TracingHeaderTypes::Tracecontext}}),
            hosts({{"example.com", TracingHeaderTypes::B3}}),
            "example.com",
            TracingHeaderTypes::B3},
           {"custom None overrides core",
            hosts({{"example.com", TracingHeaderTypes::Default}}),
            hosts({{"example.com", TracingHeaderTypes::None}}),
            "example.com",
            TracingHeaderTypes::None},
           {"custom miss falls back",
            hosts({{"example.com", TracingHeaderTypes::Tracecontext}}),
            hosts({{"other.com", TracingHeaderTypes::B3}}),
            "example.com",
            TracingHeaderTypes::Tracecontext},
           {"empty custom falls back",
            hosts({{"example.com", TracingHeaderTypes::Tracecontext}}),
            hosts({}),
            "example.com",
            TracingHeaderTypes::Tracecontext},
           {"empty core and custom",
            hosts({}),
            hosts({}),
            "example.com",
            TracingHeaderTypes::None},
           {"core None",
            hosts({{"example.com", TracingHeaderTypes::None}}),
            std::nullopt,
            "example.com",
            TracingHeaderTypes::None},
           {"custom misses and no core",
            std::nullopt,
            hosts({{"other.com", TracingHeaderTypes::B3}}),
            "example.com",
            TracingHeaderTypes::None},
           {"case insensitive subdomain",
            hosts({{"example.com", TracingHeaderTypes::Tracecontext}}),
            std::nullopt,
            "API.Example.COM",
            TracingHeaderTypes::Tracecontext},
           {"domain boundary",
            hosts({{"example.com", TracingHeaderTypes::Default}}),
            std::nullopt,
            "notexample.com",
            TracingHeaderTypes::None},
           {"specific custom None blocks broad core",
            hosts({{"example.com", TracingHeaderTypes::Default}}),
            hosts({{"private.example.com", TracingHeaderTypes::None}}),
            "private.example.com",
            TracingHeaderTypes::None},
           {"custom first match wins",
            std::nullopt,
            hosts(
                {{"example.com", TracingHeaderTypes::B3},
                 {"api.example.com", TracingHeaderTypes::None}}
            ),
            "api.example.com",
            TracingHeaderTypes::B3}}
      )
  );
  CAPTURE(name);
  AdapterFixture fixture;
  auto adapter = fixture.MakeAdapter(policy, 100.0F, core_hosts, custom_hosts);
  const auto trace = adapter->TraceForHostname(hostname);
  auto expected = ExpectedMockRequestTrace();
  expected.policy = policy;
  expected.header_types = expected_types;
  RequireRequestTrace(trace, expected);
}

TEST_CASE("NetworkAdapter header formats and identifiers", "[unit][tracing]") {
  const auto header_mask = GENERATE(Catch::Generators::range(0U, 16U));
  const auto policy =
      GENERATE(TraceInjectionPolicy::All, TraceInjectionPolicy::Sampled);
  const bool sampled = GENERATE(false, true);
  const bool rum_enabled = GENERATE(false, true);
  CAPTURE(header_mask, policy, sampled, rum_enabled);
  const auto types = static_cast<TracingHeaderTypes>(header_mask);
  AdapterFixture fixture;
  fixture.state->SetRumEnabled(rum_enabled);
  auto adapter = fixture.MakeAdapter(
      policy, sampled ? 100.0F : 0.0F, hosts({{"example.com", types}})
  );
  auto expected = ExpectedMockRequestTrace();
  expected.header_types = types;
  expected.policy = policy;
  expected.sampled = sampled;
  expected.rule_psr = sampled ? 1.0 : 0.0;
  if (rum_enabled) expected.origin = "rum";
  RequireRequestTrace(adapter->TraceForHostname("example.com"), expected);
}

TEST_CASE("NetworkAdapter latest state and retained results", "[unit][tracing]") {
  AdapterFixture fixture;
  auto adapter = fixture.MakeAdapter(TraceInjectionPolicy::All, 50.0F);
  const auto first_id = *UUID::Parse("00000000-0000-0000-0000-000000000001");
  const auto second_id = *UUID::Parse("00000000-0000-0000-0000-000000000002");
  fixture.state->SetRumEnabled(true);
  fixture.state->SetUserId("user one");
  fixture.state->SetAccountId("account,one");
  fixture.state->SetSessionSnapshot(first_id, DeterministicSampler(first_id, 20.0F));
  const auto first = adapter->TraceForHostname("example.com");
  const auto first_headers = header_values(first);
  auto expected_first = ExpectedMockRequestTrace();
  expected_first.rule_psr = 0.1;
  expected_first.origin = "rum";
  expected_first.baggage = "session.id=" + first_id.ToString() +
                           ",user.id=user%20one,account.id=account%2Cone";
  RequireRequestTrace(first, expected_first);

  fixture.state->SetUserId("user-two");
  fixture.state->SetAccountId("account-two");
  fixture.state->SetSessionSnapshot(second_id, DeterministicSampler(second_id, 20.0F));
  const auto second = adapter->TraceForHostname("example.com");
  auto expected_second = ExpectedMockRequestTrace(1);
  expected_second.sampled = false;
  expected_second.rule_psr = 0.1;
  expected_second.origin = "rum";
  expected_second.baggage =
      "session.id=" + second_id.ToString() + ",user.id=user-two,account.id=account-two";
  RequireRequestTrace(second, expected_second);

  fixture.state->SetUserId("");
  fixture.state->SetAccountId("");
  fixture.state->SetRumEnabled(false);
  auto expected_cleared = ExpectedMockRequestTrace(2);
  expected_cleared.sampled = false;
  expected_cleared.rule_psr = 0.1;
  expected_cleared.baggage =
      "session.id=" + second_id.ToString() + ",user.id=,account.id=";
  RequireRequestTrace(adapter->TraceForHostname("example.com"), expected_cleared);
  RequireRequestTrace(first, expected_first);
  REQUIRE(header_values(first) == first_headers);

  for (auto consent : {TrackingConsent::Pending, TrackingConsent::NotGranted}) {
    fixture.state->SetTrackingConsent(consent);
    REQUIRE(adapter->TraceForHostname("example.com").headers.empty());
  }
  fixture.state->SetTrackingConsent(TrackingConsent::Granted);
  REQUIRE_FALSE(adapter->TraceForHostname("example.com").headers.empty());
  fixture.state->SetIsRunning(false);
  REQUIRE(adapter->TraceForHostname("example.com").headers.empty());
  fixture.state->SetIsRunning(true);
  REQUIRE_FALSE(adapter->TraceForHostname("example.com").headers.empty());
}

TEST_CASE("NetworkAdapter URL delegation", "[unit][tracing]") {
  const auto [url, hostname] = GENERATE(
      Catch::Generators::table<std::string_view, std::string_view>(
          {{"https://user:password@example.com:8443/path?next=https://other.com",
            "example.com"},
           {"https://other.com/path?next=https://example.com", "other.com"},
           {"https://example.com@other.com/path", "other.com"},
           {"https://other.com@example.com/path", "example.com"},
           {"https://API.Example.COM/path", "API.Example.COM"},
           {"http://192.168.1.10:8080/path", "192.168.1.10"},
           {"https://[2001:db8::1]:8443/path", "2001:db8::1"},
           {"https://xn--bcher-kva.example/path", "xn--bcher-kva.example"},
           {"//example.com/path", "example.com"}}
      )
  );
  AdapterFixture fixture;
  const auto configured = hosts(
      {{"example.com", TracingHeaderTypes::Default},
       {"192.168.1.10", TracingHeaderTypes::B3},
       {"2001:db8::1", TracingHeaderTypes::Tracecontext},
       {"xn--bcher-kva.example", TracingHeaderTypes::Default}}
  );
  auto url_adapter = fixture.MakeAdapter(TraceInjectionPolicy::All, 100.0F, configured);
  auto host_adapter =
      fixture.MakeAdapter(TraceInjectionPolicy::All, 100.0F, configured);
  const auto actual = url_adapter->TraceForUrl(url);
  REQUIRE(actual);
  const auto expected = host_adapter->TraceForHostname(hostname);
  auto expected_data = ExpectedMockRequestTrace();
  if (hostname == "other.com")
    expected_data.header_types = TracingHeaderTypes::None;
  else if (hostname == "192.168.1.10")
    expected_data.header_types = TracingHeaderTypes::B3;
  else if (hostname == "2001:db8::1")
    expected_data.header_types = TracingHeaderTypes::Tracecontext;
  RequireRequestTrace(*actual, expected_data);
  RequireRequestTrace(expected, expected_data);
  REQUIRE(header_values(*actual) == header_values(expected));
  REQUIRE(actual->trace_context.has_value() == expected.trace_context.has_value());
  if (actual->trace_context) {
    REQUIRE(
        actual->trace_context->GetTraceID() == expected.trace_context->GetTraceID()
    );
    REQUIRE(actual->trace_context->GetSpanID() == expected.trace_context->GetSpanID());
    REQUIRE(
        actual->trace_context->GetRulePSR() == expected.trace_context->GetRulePSR()
    );
  }
}

TEST_CASE("NetworkAdapter rejected URLs", "[unit][tracing]") {
  const auto* url = GENERATE(
      "",
      "/relative/path",
      "example.com/path",
      "mailto:user@example.com",
      "https:///path",
      "https://exa mple.com",
      "https://[::1/path",
      "https://example.com/%ZZ"
  );
  AdapterFixture fixture;
  auto adapter = fixture.MakeAdapter();
  REQUIRE_FALSE(adapter->TraceForUrl(url));
}