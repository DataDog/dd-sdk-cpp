// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <memory>
#include <mutex>
#include <utility>

#include "datadog/impl/core/platform/cpu_info_provider.hpp"
#include "datadog/impl/core/platform/memory_info_provider.hpp"
#include "datadog/impl/rum/rum.hpp"
#include "datadog/impl/rum/timeseries/collector.hpp"
#include "datadog/impl/rum/timeseries/configuration.hpp"
#include "datadog/impl/rum/timeseries/session_registry.hpp"

/**
 * Gives tests access to the private members of datadog::impl::Rum, which declares it a
 * friend.
 */
struct RumTestAccess {
  /** Whether the configuration enables timeseries collection. */
  static bool IsTimeseriesEnabled(const datadog::impl::Rum& rum) {
    return rum.IsTimeseriesEnabled();
  }

  /** Whether the application is in the foreground, as RUM last recorded it. */
  static bool IsAppForeground(const datadog::impl::Rum& rum) {
    std::lock_guard lock(rum._timeseries_mutex);
    return rum._is_app_foreground;
  }

  /**
   * Replaces the internal timeseries configuration and the CPU and memory info
   * providers. Must be called before the SDK starts; no-op if timeseries are disabled.
   */
  static void SetTimeseriesInternals(
      datadog::impl::Rum& rum,
      const datadog::impl::InternalTimeseriesConfiguration& internal_config,
      std::unique_ptr<const datadog::platform::ICpuInfoProvider> cpu_info_provider,
      std::unique_ptr<const datadog::platform::IMemoryInfoProvider> memory_info_provider
  ) {
    if (!IsTimeseriesEnabled(rum)) {
      return;
    }
    rum._internal_timeseries_configuration = internal_config;
    rum._cpu_info_provider = std::move(cpu_info_provider);
    rum._memory_info_provider = std::move(memory_info_provider);
  }

  /**
   * The timeseries collector; null if disabled, or if the SDK is stopped or about to
   * stop. The copy keeps it alive after RUM drops it.
   */
  static std::shared_ptr<const datadog::impl::TimeseriesCollector>
  GetTimeseriesCollector(const datadog::impl::Rum& rum) {
    std::lock_guard lock(rum._timeseries_mutex);
    return rum._timeseries_collector;
  }

  /** Whether RUM owns a scheduler, and so its thread. */
  static bool HasScheduler(const datadog::impl::Rum& rum) {
    return rum._vital_scheduler != nullptr;
  }

  /**
   * Whether a timeseries data point was buffered for `session_id`; false if timeseries
   * are disabled.
   */
  static bool IsTimeseriesCollected(
      const datadog::impl::Rum& rum, const datadog::UUID& session_id
  ) {
    const auto& registry = rum._deps.collected_sessions_registry;
    return registry && registry->IsTimeseriesCollected(session_id);
  }
};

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
