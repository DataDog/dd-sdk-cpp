// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <memory>
#include <optional>

#include "datadog/timestamp.hpp"

#include "datadog/impl/core/platform/clock.hpp"
#include "datadog/impl/core/platform/memory_info_provider.hpp"
#include "datadog/impl/rum/timeseries/data_points_reader.hpp"

namespace datadog::impl {

/**
 * Samples the memory usage of the process. Stateless: every successful read is a
 * value, including the first one. A failed read produces no value.
 */
class MemoryReader final : public DataPointsReader<platform::MemoryUsage> {
 public:
  /**
   * @param clock Stamps the sampled values; must outlive the reader.
   * @param interval How often the value is sampled; must be positive.
   * @param memory_info_provider Reads the memory counters of the process; must be
   *  set. Shared, so it lives as long as the readers using it.
   */
  MemoryReader(
      const platform::IClock& clock,
      Duration interval,
      std::shared_ptr<const platform::IMemoryInfoProvider> memory_info_provider
  );

 protected:
  std::optional<platform::MemoryUsage> ReadValue() override;

 private:
  const std::shared_ptr<const platform::IMemoryInfoProvider> _memory_info_provider;
};

}  // namespace datadog::impl
