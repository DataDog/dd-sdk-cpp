// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include "datadog/timestamp.hpp"
#include "datadog/uuid.hpp"

#include "datadog/impl/types/rum.hpp"

namespace datadog::impl {

/**
 * The RUM session timeseries are collected for, as seen after a RUM command: only a
 * session that is sampled and active. RUM builds it from the session scope and passes
 * it to the timeseries collector after every command.
 *
 * The pipelines created for the session keep a copy and use its session-scoped values
 * for every event they write, regardless of what `CoreContext::rum` says at write time
 * (which can already describe a newer session). Build it from the session scope:
 * RumFeatureContext zeroes the ID of unsampled sessions and lacks the precondition.
 */
struct TimeseriesBoundSession final {
  /** Every value is required, so none can be forgotten when the state is built. */
  TimeseriesBoundSession(
      const UUID& in_application_id,
      const UUID& in_session_id,
      RumSessionType in_type,
      RumSessionPrecondition in_precondition,
      float in_session_sample_rate,
      Timestamp in_expiry_deadline
  )
      : application_id(in_application_id),
        session_id(in_session_id),
        type(in_type),
        precondition(in_precondition),
        session_sample_rate(in_session_sample_rate),
        expiry_deadline(in_expiry_deadline) {}

  UUID application_id;
  UUID session_id;
  RumSessionType type;
  /** Why the session started; serialized as `_dd.session.session_precondition`. */
  RumSessionPrecondition precondition;
  /**
   * RumConfig::session_sample_rate in [0, 100] when the session started, serialized
   * as `_dd.configuration.session_sample_rate`.
   */
  float session_sample_rate;
  /**
   * See RumSessionScope::GetExpiryDeadline(), as of the command the state was built
   * after. Only the collector uses it; the copy a pipeline keeps is not updated.
   */
  Timestamp expiry_deadline;
};

}  // namespace datadog::impl
