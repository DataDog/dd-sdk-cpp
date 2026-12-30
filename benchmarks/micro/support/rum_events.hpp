// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <cstddef>
#include <string>

#include "datadog/impl/types/rum.hpp"

namespace datadog::bench {

/**
 * Returns a RUM view event with the fields that the SDK populates for an active view
 * on a desktop platform: the required view, session, and application details, the
 * view's name, `ddtags`, OS, device, and user properties, and `custom_attribute_count`
 * custom attributes from MakeCustomAttributes() in its `context`. Values are made up,
 * and fixed, so that the event's encoded size doesn't vary between runs.
 */
impl::RumViewEvent MakeRumViewEvent(size_t custom_attribute_count);

/**
 * Returns the JSON encoding of MakeRumViewEvent(`custom_attribute_count`), as the SDK
 * would write it to storage.
 */
std::string MakeRumViewEventJson(size_t custom_attribute_count);

}  // namespace datadog::bench
