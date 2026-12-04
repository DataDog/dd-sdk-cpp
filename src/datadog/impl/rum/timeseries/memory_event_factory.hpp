// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "datadog/impl/core/context.hpp"
#include "datadog/impl/core/platform/memory_info_provider.hpp"
#include "datadog/impl/rum/timeseries/bound_session.hpp"
#include "datadog/impl/rum/timeseries/data_point.hpp"
#include "datadog/impl/rum/timeseries/event_factory.hpp"

namespace datadog::impl {

/**
 * Encodes a batch of memory usage samples as one RumTimeseriesMemoryEvent.
 *
 * `memory_footprint` and `memory_non_resident` are in KiB (bytes / 1024), aligned
 * index-for-index with `timestamps`. `memory_non_resident` is only sent when every
 * point of the batch has it: a missing value is never replaced by 0, which would mean
 * "nothing reclaimed". `timeseries.start` and `timeseries.end` are the first and last
 * timestamps, and `date` is the start of the batch. Each event gets a new random
 * `timeseries.id`.
 */
class MemoryEventFactory final : public EventFactory<platform::MemoryUsage> {
 public:
  MemoryEventFactory() = default;

  std::optional<std::string_view> Encode(
      const CoreContext& ctx,
      const TimeseriesBoundSession& session,
      const std::vector<DataPoint<platform::MemoryUsage>>& points
  ) override;

 private:
  std::vector<uint8_t> _encode_buffer;
};

}  // namespace datadog::impl
