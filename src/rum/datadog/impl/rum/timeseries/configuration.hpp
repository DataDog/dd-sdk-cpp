// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <chrono>
#include <cstddef>

#include "datadog/rum.hpp"
#include "datadog/timestamp.hpp"

namespace datadog::impl {

inline const char* TimeseriesType_ToString(TimeseriesType value) {
  switch (value) {
    case TimeseriesType::Cpu:
      return "cpu";
    case TimeseriesType::Memory:
      return "memory";
  }
  return "";
}

/**
 * How timeseries are sampled. Internal: not part of the public TimeseriesConfiguration,
 * which only selects the types; tests change these values to shorten their waits.
 */
struct InternalTimeseriesConfiguration final {
  /** Number of data points per timeseries event. */
  size_t buffer_size = 120;
  /** How often each timeseries is sampled. */
  Duration sampling_interval = std::chrono::milliseconds(1000);
};

}  // namespace datadog::impl
