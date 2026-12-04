// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/rum/timeseries/memory_reader.hpp"

namespace datadog::impl {

MemoryReader::MemoryReader(
    const platform::IClock& clock,
    Duration interval,
    const platform::IMemoryInfoProvider& memory_info_provider
)
    : DataPointsReader(clock, interval), _memory_info_provider(&memory_info_provider) {}

std::optional<platform::MemoryUsage> MemoryReader::ReadValue() {
  return _memory_info_provider->Usage();
}

}  // namespace datadog::impl
