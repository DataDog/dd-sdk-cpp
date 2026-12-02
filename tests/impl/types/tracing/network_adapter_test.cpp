// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#include "datadog/impl/types/tracing/network_adapter.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <string>
#include <string_view>

using namespace datadog::impl;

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

    const auto hostname = NetworkAdapter::ExtractHostname(url);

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

    REQUIRE_FALSE(NetworkAdapter::ExtractHostname(url).has_value());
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

    REQUIRE_FALSE(NetworkAdapter::ExtractHostname(url).has_value());
  }

  SECTION("M own the returned hostname W the input changes") {
    std::string url =
        "https://a-long-hostname-beyond-short-string-storage.example/path";

    const auto hostname = NetworkAdapter::ExtractHostname(url);
    url.assign(url.size(), 'x');

    REQUIRE(hostname == "a-long-hostname-beyond-short-string-storage.example");
  }
}
