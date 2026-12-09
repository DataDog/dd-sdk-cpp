// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include "datadog/impl/types/tracing/span_id.hpp"

namespace datadog::impl {

/**
 * Interface for a SpanID generator.
 *
 * Implementations must be thread-safe, `Generate()` can be called from multiple threads
 * simultaneously.
 */
class ISpanIDGenerator {
 public:
  virtual ~ISpanIDGenerator() = default;

  /** Generate a SpanID. */
  virtual SpanID Generate() = 0;

 protected:
  ISpanIDGenerator() = default;
};

/**
 * Default SpanID generator.
 *
 * This generator generates random, uniformely distributed SpanIDs.
 */
class DefaultSpanIDGenerator final : public ISpanIDGenerator {
 public:
  DefaultSpanIDGenerator();
  DefaultSpanIDGenerator(const DefaultSpanIDGenerator&) = delete;
  DefaultSpanIDGenerator& operator=(const DefaultSpanIDGenerator&) = delete;
  DefaultSpanIDGenerator(DefaultSpanIDGenerator&&) = delete;
  DefaultSpanIDGenerator& operator=(DefaultSpanIDGenerator&&) = delete;
  virtual ~DefaultSpanIDGenerator() override = default;

  /** Generate a random SpanID. */
  SpanID Generate() override;
};

}  // namespace datadog::impl
