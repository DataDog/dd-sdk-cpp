// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/rum/timeseries/memory_event_factory.hpp"

#include <algorithm>
#include <utility>

#include "datadog/timestamp.hpp"
#include "datadog/uuid.hpp"

#include "datadog/impl/rum/scopes/event_enrichment.hpp"
#include "datadog/impl/types/events/timestamp.hpp"
#include "datadog/impl/types/json.hpp"
#include "datadog/impl/types/rum.hpp"

namespace datadog::impl {

namespace {

constexpr double BYTES_IN_KIB = 1024.0;

double ToKib(uint64_t bytes) { return static_cast<double>(bytes) / BYTES_IN_KIB; }

}  // namespace

std::optional<std::string_view> MemoryEventFactory::Encode(
    const CoreContext& ctx,
    const TimeseriesBoundSession& session,
    const std::vector<DataPoint<platform::MemoryUsage>>& points
) {
  if (points.empty()) {
    return std::nullopt;
  }

  // memory_non_resident is dropped as soon as one point lacks it
  std::vector<NanoTimestamp> timestamps;
  std::vector<double> footprints;
  std::vector<double> non_resident;
  timestamps.reserve(points.size());
  footprints.reserve(points.size());
  non_resident.reserve(points.size());
  bool has_non_resident = true;
  for (const DataPoint<platform::MemoryUsage>& point : points) {
    timestamps.push_back(point.timestamp);
    footprints.push_back(ToKib(point.value.footprint_bytes));
    const std::optional<uint64_t>& reclaimed = point.value.non_resident_bytes;
    if (has_non_resident && reclaimed.has_value()) {
      non_resident.push_back(ToKib(*reclaimed));
    } else {
      has_non_resident = false;
    }
  }
  if (!has_non_resident) {
    non_resident.clear();
  }

  // Wall-clock timestamps may go backward within a batch (see DataPointsReader), and
  // the points keep their order: the bounds are the extrema, so that the interval
  // contains every point. The event is dated at the start of the batch
  const auto [earliest, latest] = std::minmax_element(
      timestamps.begin(),
      timestamps.end(),
      [](const NanoTimestamp& a, const NanoTimestamp& b) { return a.value < b.value; }
  );
  const Timestamp start = earliest->value;
  const Timestamp end = latest->value;
  RumTimeseriesMemoryEvent ev{
      start,
      session.application_id,
      session.session_id,
      session.type,
      UUID::Random(),
      start,
      end,
  };
  ev.timeseries.data.timestamps = std::move(timestamps);
  ev.timeseries.data.values.memory_footprint = std::move(footprints);
  ev.timeseries.data.values.memory_non_resident.value = std::move(non_resident);

  // Session-scoped values come from the bound session only: ctx.rum may already
  // describe a newer session
  RumTimeseriesMemoryEvent::Internal::Session dd_session;
  dd_session.session_precondition = session.precondition;
  ev._dd.session.value = dd_session;
  ev._dd.configuration.value =
      RumTimeseriesMemoryEvent::Internal::Configuration(session.session_sample_rate);

  // SDK-wide values come from ctx
  RumEventEnrichment::PopulateSystemProperties(ctx, ev);

  EncodeJson(_encode_buffer, ev);
  return std::string_view(
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
      reinterpret_cast<const char*>(_encode_buffer.data()),
      _encode_buffer.size()
  );
}

}  // namespace datadog::impl
