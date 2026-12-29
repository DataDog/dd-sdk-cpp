// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <optional>
#include <string_view>

namespace datadog::impl {

/**
 * Extracts the hostname from an absolute `http` or `https` URL, for deciding whether a
 * request is bound for a first-party host.
 *
 * The hostname is returned exactly as written in `url`: it is not lowercased,
 * percent-decoded, or otherwise normalized. IPv6 literals are returned without their
 * enclosing brackets (`https://[::1]/` yields `::1`).
 *
 * Parsing is deliberately stricter than RFC 3986. A hostname may contain only ASCII
 * letters, digits, and `-._~`, and anything unusual in the scheme, userinfo, host, or
 * port causes the URL to be rejected. HTTP clients don't all parse URLs the same way
 * (some follow the more lenient WHATWG URL standard), and rejecting ambiguous input
 * ensures that this function never reports a host other than the one the client will
 * connect to. The path, query, and fragment are not validated, since they don't affect
 * which host a request goes to.
 *
 * On success, returns the hostname as a view into `url`, which is valid only as long as
 * the string that `url` refers to. If `url` has another scheme, has no scheme, has an
 * empty host, or is malformed in any of the ways above, returns `std::nullopt`.
 */
std::optional<std::string_view> ExtractHostname(std::string_view url);

}  // namespace datadog::impl
