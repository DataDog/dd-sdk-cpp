// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <mutex>

#include "datadog/uuid.hpp"

#include "datadog/impl/rum/timeseries/collector.hpp"

/**
 * Gives tests access to the state of datadog::impl::TimeseriesCollector, which declares
 * it a friend.
 */
struct TimeseriesCollectorTestAccess {
  /** Whether pipelines are scheduled. */
  static bool IsCollecting(const datadog::impl::TimeseriesCollector& collector) {
    std::lock_guard lock(collector._state_mutex);
    return !collector._pipelines.empty();
  }

  /**
   * Resumes a sampling run that saw the session expire: lets a test interleave it with
   * other calls, as a run paused before taking the lock would.
   */
  static void OnSessionExpired(datadog::impl::TimeseriesCollector& collector) {
    collector.OnSessionExpired();
  }

  /** ID of the session being collected for, or UUID::Zero if not collecting. */
  static datadog::UUID GetCollectedSessionId(
      const datadog::impl::TimeseriesCollector& collector
  ) {
    std::lock_guard lock(collector._state_mutex);
    return !collector._pipelines.empty() && collector._current_session
               ? collector._current_session->session_id
               : datadog::UUID::Zero;
  }
};
