// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/core/util/url.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <optional>
#include <string_view>

TEST_CASE("ExtractHostname", "[unit][tracing]") {
  SECTION("M extract only the hostname W a URL has a host") {
    const auto [url, expected_hostname] = GENERATE(
        Catch::Generators::table<std::string_view, std::string_view>({
            {"http://example.com", "example.com"},
            {"https://example.com/", "example.com"},
            {"HTTPS://example.com/", "example.com"},
            {"https://example.com./", "example.com."},
            {"https://example.com:8443/path?q=value#fragment", "example.com"},
            {"https://example.com:/path", "example.com"},
            {"https://example.com:000443/path", "example.com"},
            {"https://example.com:65535/path", "example.com"},
            {"https://example.com:0000065535/path", "example.com"},
            {"https://example.com?q=value", "example.com"},
            {"https://example.com#fragment", "example.com"},
            {"https://user:password@example.com:8443/path", "example.com"},
            {"https://user%40name:pass%3Aword@example.com/path", "example.com"},
            {"https://example.com/path?next=https://other.com/#fragment",
             "example.com"},
            {"https://example.com/path/%ZZ", "example.com"},
            {"http://localhost:8080/path", "localhost"},
            {"http://192.168.1.10:8080/path", "192.168.1.10"},
            {"https://[2001:db8::1]:8443/path", "2001:db8::1"},
            {"https://[::ffff:192.0.2.1]/", "::ffff:192.0.2.1"},
            {"https://[::1]/", "::1"},
            {"https://ExAmPlE.CoM/path", "ExAmPlE.CoM"},
            {"https://xn--bcher-kva.example/path", "xn--bcher-kva.example"},
            {"https://my_host.example/", "my_host.example"},
        })
    );
    CAPTURE(url);

    const auto hostname = datadog::impl::ExtractHostname(url);

    REQUIRE(hostname.has_value());
    REQUIRE(*hostname == expected_hostname);
  }

  SECTION("M extract the host an HTTP client connects to W a URL is ambiguous") {
    // In each of these, everything after the first '?' or '#' is query or fragment,
    // so the '@' there doesn't introduce userinfo
    const auto [url, expected_hostname] = GENERATE(
        Catch::Generators::table<std::string_view, std::string_view>({
            {"https://other.com?@example.com/", "other.com"},
            {"https://other.com#@example.com/", "other.com"},
            {"https://other.com/@example.com/", "other.com"},
        })
    );
    CAPTURE(url);

    REQUIRE(datadog::impl::ExtractHostname(url) == expected_hostname);
  }

  SECTION("M return no hostname W the URL is malformed") {
    const auto* url = GENERATE(
        "not a URL",
        "https://exa mple.com/path",
        "https://[::1/path",
        "https://[::1]x/path",
        "https://example.com:invalid/path",
        "https://example.com:123456/path",
        "https://example.com:65536/path",
        "https://example.com:99999/path",
        "https://example.com:0000065536/path",
        "https://us er@example.com/",
        "https://user%4@example.com/",
        "https://user%G0@example.com/"
    );
    CAPTURE(url);

    REQUIRE_FALSE(datadog::impl::ExtractHostname(url).has_value());
  }

  SECTION("M return no hostname W the host could be parsed differently by a client") {
    const auto* url = GENERATE(
        // WHATWG parsers treat '\' as '/', so a client would connect to other.com
        "https://other.com\\@example.com/",
        "https://other.com\\.example.com/",
        // A second '@' is ambiguous about where the userinfo ends
        "https://user@other.com@example.com/",
        // Percent-encoding and sub-delims in a host may be decoded or rejected
        "https://example%2Ecom/",
        "https://other.com%2F.example.com/",
        "https://other.com;.example.com/",
        // IPv6 zone IDs and IPvFuture literals
        "https://[fe80::1%25eth0]/",
        "https://[v1.example]/",
        // Non-ASCII hostnames must be given in their punycode form
        "https://b\xC3\xBC"
        "cher.example/"
    );
    CAPTURE(url);

    REQUIRE_FALSE(datadog::impl::ExtractHostname(url).has_value());
  }

  SECTION("M return no hostname W the URL has no host or an empty host") {
    const auto* url = GENERATE(
        "",
        "/relative/path",
        "//example.com/path",
        "example.com/path",
        "mailto:user@example.com",
        "data:text/plain,hello",
        "file:///tmp/file.txt",
        "ftp://example.com/",
        "https:///path",
        "https://",
        "https://user@/path",
        "https://:8443/path",
        "https://[]/path"
    );
    CAPTURE(url);

    REQUIRE_FALSE(datadog::impl::ExtractHostname(url).has_value());
  }

  SECTION("M return a view into the input W a URL has a host") {
    const auto url = GENERATE(
        std::string_view("https://user@example.com:8443/path"),
        std::string_view("https://[2001:db8::1]:8443/path")
    );
    CAPTURE(url);

    const auto hostname = datadog::impl::ExtractHostname(url);

    REQUIRE(hostname.has_value());
    REQUIRE(hostname->data() >= url.data());
    REQUIRE(hostname->data() + hostname->size() <= url.data() + url.size());
  }
}
