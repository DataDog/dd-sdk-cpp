// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <memory>

#include "datadog/impl/core/platform/clock.hpp"
#include "datadog/impl/types/tracing/trace_id.hpp"

namespace datadog::impl {

/**
 * Interface for a TraceID generator.
 *
 * Implementations must be thread-safe, `Generate()` can be called from multiple threads
 * simultaneously.
 */
class ITraceIDGenerator {
 public:
  virtual ~ITraceIDGenerator() = default;

  /** Generate a TraceID. */
  virtual TraceID Generate() = 0;

 protected:
  ITraceIDGenerator() = default;
};

/**
 * Default TraceID generator.
 *
 * This generator generates TraceIDs following this method:
 * - The most significant 32 bits are the system timestamp (in seconds) at the
 * moment of the ID generation;
 * - The following 32 bits are 0;
 * - The least significative 64 bit are random, uniformely distributed.
 */
class DefaultTraceIDGenerator final : public ITraceIDGenerator {
 public:
  DefaultTraceIDGenerator(std::shared_ptr<const platform::IClock> clock);
  DefaultTraceIDGenerator(const DefaultTraceIDGenerator&) = delete;
  DefaultTraceIDGenerator& operator=(const DefaultTraceIDGenerator&) = delete;
  DefaultTraceIDGenerator(DefaultTraceIDGenerator&&) = delete;
  DefaultTraceIDGenerator& operator=(DefaultTraceIDGenerator&&) = delete;
  virtual ~DefaultTraceIDGenerator() override = default;

  TraceID Generate() override;

 private:
  const std::shared_ptr<const platform::IClock> _clock;
};

}  // namespace datadog::impl
