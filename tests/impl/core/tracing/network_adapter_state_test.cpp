// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#include "datadog/impl/core/tracing/network_adapter_state.hpp"

#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <optional>

#include "datadog/uuid.hpp"

#include "datadog/impl/types/tracing/deterministic_sampler.hpp"
#include "datadog/impl/types/tracing/random_sampler.hpp"

using datadog::TrackingConsent;
using datadog::UUID;
using namespace datadog::impl;

namespace datadog::impl {

struct AdapterStateFixture {
  NetworkAdapterState state{true, true, TrackingConsent::Granted, "", ""};
  NetworkAdapterState::CachedSampler cache;

  const std::shared_ptr<ISampler>& GetCachedSampler() const { return cache._sampler; }

  const std::optional<UUID>& GetCachedSessionID() const { return cache._session_id; }
};

}  // namespace datadog::impl

namespace {

constexpr float SESSION_SAMPLE_RATE = 80.0F;
constexpr float TRACE_SAMPLE_RATE = 75.0F;
constexpr float COMBINED_SAMPLE_RATE = 60.0F;
const UUID FIRST_SESSION_ID = *UUID::Parse("458f9d68-e3ce-4540-b65a-b7834046fb18");
const UUID SECOND_SESSION_ID = *UUID::Parse("5e551017-4114-4114-4114-beeeefbeeeef");

}  // namespace

TEST_CASE_METHOD(
    AdapterStateFixture,
    "M reuse deterministic sampler cache W session does not change",
    "[unit][tracing]"
) {
  // The cache is empty
  REQUIRE_FALSE(GetCachedSessionID());
  REQUIRE_FALSE(GetCachedSampler());

  // Then a session is created and a snapshot is obtained, containing a deterministic
  // sampler
  state.SetSessionSnapshot(
      FIRST_SESSION_ID, DeterministicSampler(FIRST_SESSION_ID, SESSION_SAMPLE_RATE)
  );
  const auto FIRST = state.GetSnapshot(cache, TRACE_SAMPLE_RATE);
  REQUIRE(GetCachedSessionID() == FIRST_SESSION_ID);
  REQUIRE(GetCachedSampler());
  REQUIRE(FIRST.session_id == FIRST_SESSION_ID);
  REQUIRE(FIRST.sampler == GetCachedSampler());
  REQUIRE(FIRST.sampler->Sample());
  REQUIRE(std::dynamic_pointer_cast<DeterministicSampler>(FIRST.sampler));
  REQUIRE(FIRST.sampler->GetSampleRate() == COMBINED_SAMPLE_RATE);

  // Then, a second snapshot is obtained, and the cache does not change
  const auto SECOND = state.GetSnapshot(cache, TRACE_SAMPLE_RATE);
  REQUIRE(GetCachedSessionID() == FIRST_SESSION_ID);
  REQUIRE(GetCachedSampler() == FIRST.sampler);
  REQUIRE(SECOND.session_id == FIRST.session_id);
  REQUIRE(SECOND.sampler == FIRST.sampler);
  REQUIRE(SECOND.sampler->Sample());
  REQUIRE(std::dynamic_pointer_cast<DeterministicSampler>(SECOND.sampler));
  REQUIRE(SECOND.sampler->GetSampleRate() == COMBINED_SAMPLE_RATE);
}

TEST_CASE_METHOD(
    AdapterStateFixture,
    "M rebuild sampler cache W session rollsover",
    "[unit][tracing]"
) {
  // Given an initial session, the cache is created and matches the returned sampler
  state.SetSessionSnapshot(
      FIRST_SESSION_ID, DeterministicSampler(FIRST_SESSION_ID, SESSION_SAMPLE_RATE)
  );
  const auto FIRST = state.GetSnapshot(cache, TRACE_SAMPLE_RATE);
  REQUIRE(FIRST.sampler->Sample());
  REQUIRE(GetCachedSampler()->Sample());
  REQUIRE(FIRST.session_id == FIRST_SESSION_ID);
  REQUIRE(GetCachedSessionID() == FIRST_SESSION_ID);
  REQUIRE(std::dynamic_pointer_cast<DeterministicSampler>(FIRST.sampler));
  REQUIRE(std::dynamic_pointer_cast<DeterministicSampler>(GetCachedSampler()));
  REQUIRE(FIRST.sampler->GetSampleRate() == COMBINED_SAMPLE_RATE);
  REQUIRE(GetCachedSampler()->GetSampleRate() == COMBINED_SAMPLE_RATE);

  // Then the session rollsover, a new sampler is created and the cache is updated
  state.SetSessionSnapshot(
      SECOND_SESSION_ID, DeterministicSampler(SECOND_SESSION_ID, SESSION_SAMPLE_RATE)
  );
  const auto SECOND = state.GetSnapshot(cache, TRACE_SAMPLE_RATE);

  REQUIRE_FALSE(SECOND.sampler->Sample());
  REQUIRE_FALSE(GetCachedSampler()->Sample());
  REQUIRE(GetCachedSessionID() == SECOND_SESSION_ID);
  REQUIRE(SECOND.session_id == SECOND_SESSION_ID);
  REQUIRE(SECOND.sampler == GetCachedSampler());
  REQUIRE(SECOND.sampler != FIRST.sampler);
  REQUIRE(std::dynamic_pointer_cast<DeterministicSampler>(SECOND.sampler));
  REQUIRE(std::dynamic_pointer_cast<DeterministicSampler>(GetCachedSampler()));
  REQUIRE(SECOND.sampler->GetSampleRate() == COMBINED_SAMPLE_RATE);
  REQUIRE(GetCachedSampler()->GetSampleRate() == COMBINED_SAMPLE_RATE);

  // Then a new snapshot it obtained and the cache should not change
  const auto THIRD = state.GetSnapshot(cache, TRACE_SAMPLE_RATE);
  REQUIRE(THIRD.session_id == SECOND_SESSION_ID);
  REQUIRE(THIRD.sampler == SECOND.sampler);
  REQUIRE(GetCachedSampler() == SECOND.sampler);
}

TEST_CASE_METHOD(
    AdapterStateFixture,
    "M switch to and reuse random sampler W session is stopped",
    "[unit][tracing]"
) {
  // A session is created and a snapshot obtained, caching a deterministic sampler
  state.SetSessionSnapshot(
      FIRST_SESSION_ID, DeterministicSampler(FIRST_SESSION_ID, SESSION_SAMPLE_RATE)
  );
  const auto INITIAL = state.GetSnapshot(cache, TRACE_SAMPLE_RATE);
  REQUIRE(std::dynamic_pointer_cast<DeterministicSampler>(INITIAL.sampler));

  // Then the session is stopped, and a snapshot is obtained with a random sampler
  state.ClearSessionSnapshot();
  const auto STOPPED = state.GetSnapshot(cache, TRACE_SAMPLE_RATE);
  REQUIRE(GetCachedSessionID() == std::nullopt);
  REQUIRE(STOPPED.session_id == std::nullopt);
  REQUIRE(STOPPED.sampler == GetCachedSampler());
  REQUIRE(STOPPED.sampler != INITIAL.sampler);
  REQUIRE(std::dynamic_pointer_cast<RandomSampler>(STOPPED.sampler));
  REQUIRE(STOPPED.sampler->GetSampleRate() == TRACE_SAMPLE_RATE);

  // Then a new snapshot is obtained and the cached sampler did not change
  const auto REPEATED = state.GetSnapshot(cache, TRACE_SAMPLE_RATE);
  REQUIRE(GetCachedSessionID() == std::nullopt);
  REQUIRE(GetCachedSampler() == STOPPED.sampler);
  REQUIRE(REPEATED.session_id == std::nullopt);
  REQUIRE(REPEATED.sampler == STOPPED.sampler);
  REQUIRE(std::dynamic_pointer_cast<RandomSampler>(REPEATED.sampler));
  REQUIRE(REPEATED.sampler->GetSampleRate() == TRACE_SAMPLE_RATE);
}
