// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace datadog::impl {

/**
 * Extracts a hostname from the given absolute URL.
 *
 * The URL must strictly meet the RFC 3986 specification.
 */
std::optional<std::string> ExtractHostname(std::string_view url);

}  // namespace datadog::impl
