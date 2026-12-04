// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/rum/timeseries/memory_reader.hpp"

#include <utility>

#include "datadog/impl/types/assert.hpp"

namespace datadog::impl {

MemoryReader::MemoryReader(
    const platform::IClock& clock,
    Duration interval,
    std::shared_ptr<const platform::IMemoryInfoProvider> memory_info_provider
)
    : DataPointsReader(clock, interval),
      _memory_info_provider(std::move(memory_info_provider)) {
  DATADOG_ASSERT(
      _memory_info_provider != nullptr, "memory reader requires a memory info provider"
  );
}

std::optional<platform::MemoryUsage> MemoryReader::ReadValue() {
  return _memory_info_provider->Usage();
}

}  // namespace datadog::impl
