// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#include "datadog/impl/core/tracing/network_adapter.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "mock/clock.hpp"

using datadog::FirstPartyHosts;
using datadog::TraceInjectionPolicy;
using datadog::TrackingConsent;
using datadog::UUID;
using namespace datadog::impl;

TEST_CASE("NetworkAdapter resource trace context", "[unit][tracing]") {
  auto clock = std::make_shared<MockClock>();
  clock->FreezeAtMilliseconds(1700000000000);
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
        std::make_shared<DefaultTraceIDGenerator>(clock),
        std::make_shared<DefaultSpanIDGenerator>()
    );
  };

  SECTION("M return trace context matching headers W request is sampled") {
    auto adapter = make_adapter(TraceInjectionPolicy::All, 50.0F);
    const auto instrumentation = adapter->TraceForHostname("example.com");
    REQUIRE(instrumentation.trace_context);
    const auto& trace_context = *instrumentation.trace_context;
    REQUIRE(trace_context.GetRulePSR() == 0.5);
    REQUIRE_FALSE(trace_context.GetParentSpanID());

    std::map<std::string_view, std::string> headers;
    for (const auto& header : instrumentation.headers) {
      headers.emplace(header.GetName(), header.GetValue());
    }
    REQUIRE(headers.at("traceparent").substr(3, 32) == trace_context.GetTraceID());
    REQUIRE(headers.at("x-datadog-parent-id") == trace_context.GetSpanID());
    REQUIRE(
        headers.at("x-datadog-trace-id") ==
        std::to_string(std::stoull(trace_context.GetTraceID().substr(16), nullptr, 16))
    );
  }

  SECTION("M omit resource trace context W request is sampled out") {
    const auto policy =
        GENERATE(TraceInjectionPolicy::All, TraceInjectionPolicy::Sampled);
    auto adapter = make_adapter(policy, 0.0F);
    const auto instrumentation = adapter->TraceForHostname("example.com");
    REQUIRE_FALSE(instrumentation.trace_context);
    REQUIRE(
        instrumentation.headers.empty() == (policy == TraceInjectionPolicy::Sampled)
    );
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
