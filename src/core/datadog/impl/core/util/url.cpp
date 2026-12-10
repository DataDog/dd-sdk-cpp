// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/core/util/url.hpp"

#include <algorithm>
#include <cstddef>

namespace datadog::impl {

// Largest valid port number, written as a string so that a port's digits can be
// compared against it without parsing them
static constexpr std::string_view MAX_PORT = "65535";

static constexpr bool is_alpha(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static constexpr bool is_digit(char c) { return c >= '0' && c <= '9'; }

static constexpr bool is_hex_digit(char c) {
  return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// RFC 3986 "unreserved" characters
static constexpr bool is_unreserved(char c) {
  return is_alpha(c) || is_digit(c) || c == '-' || c == '.' || c == '_' || c == '~';
}

// RFC 3986 "sub-delims" characters
static constexpr bool is_sub_delim(char c) {
  return std::string_view("!$&'()*+,;=").find(c) != std::string_view::npos;
}

static constexpr char to_ascii_lower(char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

static bool is_http_scheme(std::string_view scheme) {
  const auto equals_ignoring_case = [scheme](std::string_view expected) {
    return std::equal(
        scheme.begin(),
        scheme.end(),
        expected.begin(),
        expected.end(),
        [](char lhs, char rhs) { return to_ascii_lower(lhs) == rhs; }
    );
  };
  return equals_ignoring_case("http") || equals_ignoring_case("https");
}

// Accepts RFC 3986 userinfo: unreserved characters, sub-delims, ':', and
// percent-encoded octets ("%" followed by two hex digits)
static bool is_valid_userinfo(std::string_view userinfo) {
  for (size_t i = 0; i < userinfo.size(); ++i) {
    const char c = userinfo[i];
    if (c == '%') {
      if (i + 2 >= userinfo.size() || !is_hex_digit(userinfo[i + 1]) ||
          !is_hex_digit(userinfo[i + 2])) {
        // Truncated or non-hex percent-encoding
        return false;
      }
      i += 2;
    } else if (!is_unreserved(c) && !is_sub_delim(c) && c != ':') {
      return false;
    }
  }
  return true;
}

std::optional<std::string_view> ExtractHostname(std::string_view url) {
  // An absolute http(s) URL has this shape, where the authority ends at the first
  // '/', '?', or '#' (or at the end of the URL):
  //
  //   https://user:pass@example.com:8443/path?query#fragment
  //   \___/   \_______/ \_________/ \__/
  //   scheme  userinfo     host     port
  //           \________________________/
  //                   authority
  const auto scheme_end = url.find("://");
  if (scheme_end == std::string_view::npos ||
      !is_http_scheme(url.substr(0, scheme_end))) {
    // Not an absolute http(s) URL; there's no host we'd send trace headers to
    return std::nullopt;
  }

  // A backslash is not treated as a delimiter here, even though WHATWG parsers treat it
  // like '/'. Instead it remains part of the authority and fails validation below, so
  // that a URL such as "https://evil.com\@example.com/" is rejected rather than
  // reported as "example.com".
  auto authority = url.substr(scheme_end + 3);
  authority = authority.substr(0, authority.find_first_of("/?#"));

  // Userinfo can't contain an unencoded '@', so the first '@' ends it. Any further '@'
  // is left in the host, which then fails validation.
  const auto userinfo_end = authority.find('@');
  if (userinfo_end != std::string_view::npos) {
    if (!is_valid_userinfo(authority.substr(0, userinfo_end))) {
      return std::nullopt;
    }
    authority.remove_prefix(userinfo_end + 1);
  }

  std::string_view host;
  std::string_view port;
  if (!authority.empty() && authority.front() == '[') {
    // IPv6 literal, e.g. "[2001:db8::1]:8443". Only hex digits, ':', and '.' (for an
    // embedded IPv4 address) are accepted, which excludes zone IDs ("%25eth0") and
    // IPvFuture literals ("[v1.x]").
    const auto bracket_end = authority.find(']');
    if (bracket_end == std::string_view::npos) {
      // Unterminated IPv6 literal
      return std::nullopt;
    }
    host = authority.substr(1, bracket_end - 1);
    const auto after_host = authority.substr(bracket_end + 1);
    if (!after_host.empty()) {
      if (after_host.front() != ':') {
        // Unexpected characters after the IPv6 literal
        return std::nullopt;
      }
      port = after_host.substr(1);
    }
    const bool is_valid_ipv6_character =
        std::all_of(host.begin(), host.end(), [](char c) {
          return is_hex_digit(c) || c == ':' || c == '.';
        });
    if (host.empty() || !is_valid_ipv6_character) {
      return std::nullopt;
    }
  } else {
    // Registered name or IPv4 address. RFC 3986 also permits sub-delims and
    // percent-encoding in a registered name, but no DNS hostname needs them, and an
    // HTTP client might decode or reject them differently, so they're rejected here.
    const auto host_end = authority.find(':');
    host = authority.substr(0, host_end);
    if (host_end != std::string_view::npos) {
      port = authority.substr(host_end + 1);
    }
    if (host.empty() || !std::all_of(host.begin(), host.end(), is_unreserved)) {
      return std::nullopt;
    }
  }

  // RFC 3986 allows a port of any number of digits, including none, and HTTP clients
  // read leading zeros as part of the number ("000443" is port 443). Skip them before
  // checking the range, so that zero-padded ports are accepted and out-of-range ports
  // (which the client would reject) are not.
  if (!std::all_of(port.begin(), port.end(), is_digit)) {
    // Non-numeric port
    return std::nullopt;
  }
  const auto first_nonzero = port.find_first_not_of('0');
  const auto port_digits = first_nonzero == std::string_view::npos
                               ? std::string_view()
                               : port.substr(first_nonzero);
  // Equal-length strings of digits compare in the same order as their numeric values
  if (port_digits.size() > MAX_PORT.size() ||
      (port_digits.size() == MAX_PORT.size() && port_digits > MAX_PORT)) {
    // Port out of range
    return std::nullopt;
  }

  return host;
}

}  // namespace datadog::impl
