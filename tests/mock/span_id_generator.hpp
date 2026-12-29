// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#pragma once

#include <atomic>
#include <cstdint>

#include "datadog/impl/core/tracing/span_id_generator.hpp"

class MockSpanIDGenerator : public datadog::impl::ISpanIDGenerator {
 public:
  datadog::impl::SpanID Generate() override {
    return datadog::impl::SpanID(_next.fetch_add(1, std::memory_order_relaxed));
  }

 private:
  std::atomic<uint64_t> _next{100};
};
