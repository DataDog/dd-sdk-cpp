// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <cstddef>
#include <string_view>

#include "datadog/attribute.hpp"

namespace datadog::bench {

/**
 * Returns an object attribute with `count` properties, standing in for the custom
 * attributes that an application attaches to its events. Properties are named
 * `<key_prefix>_<index>`, so that sets built with different prefixes share no keys,
 * and their values cycle through strings, integers, floating-point numbers, and
 * booleans. Some of the strings contain characters that JSON requires to be escaped.
 *
 * The result depends only on the arguments, so every benchmark that uses the same
 * arguments measures the same input.
 */
Attribute MakeCustomAttributes(size_t count, std::string_view key_prefix);

}  // namespace datadog::bench
