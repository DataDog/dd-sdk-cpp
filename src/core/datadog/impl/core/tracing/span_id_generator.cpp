// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "span_id_generator.hpp"

#include <cstdint>

#include "datadog/impl/types/util/insecure_random_generator.hpp"

namespace datadog::impl {

DefaultSpanIDGenerator::DefaultSpanIDGenerator() = default;

SpanID DefaultSpanIDGenerator::Generate() {
  // Intentionally capped at INT64_MAX since some tracers cannot handle
  // the most significant bit set.
  thread_local InsecureRandomUInt64Generator random_generator(1, INT64_MAX);
  return SpanID(random_generator.NextValue());
}

}  // namespace datadog::impl
