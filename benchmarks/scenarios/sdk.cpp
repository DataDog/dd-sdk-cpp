// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "scenarios/sdk.hpp"

#include "datadog/attribute.hpp"
#include "datadog/core.hpp"
#include "datadog/crash_reporting.hpp"
#include "datadog/logging.hpp"
#include "datadog/profiling.hpp"
#include "datadog/rum.hpp"

// The RUM application that events are attributed to. The stub intake accepts any value.
static const char* const BENCHMARK_RUM_APPLICATION_ID =
    "00000000-0000-4000-8000-000000000000";

namespace datadog::scenarios {

Sdk::Sdk(const ScenarioContext& ctx)
    : _enabled(!ctx.baseline),
      _endpoint(ctx.endpoint),
      _storage_path(ctx.storage_path) {}

Sdk::~Sdk() = default;

void Sdk::Create(const FeatureSet& features) {
  if (!_enabled) {
    return;
  }

  CoreConfig config("benchmark-client-token", "benchmark-service", "benchmark");
  config.SetApplicationStoragePath(_storage_path);

  // Printing diagnostic messages isn't part of the cost being measured
  config.SetDiagnosticHandler(nullptr);
  config.Internal_UseCustomEndpoint(_endpoint);

  // Uploads happen in Stop(), so that they're measured in the shutdown phase rather
  // than the usage phase. The upload thread's first cycle runs a fixed time after
  // Start() that depends on the upload frequency (see MAX_USAGE_DURATION in run.cpp),
  // so the frequency is set explicitly rather than left to the SDK's default.
  config.Internal_FlushHttpRequestsOnStop();
  config.SetUploadFrequency(UploadFrequency::Average);

  _core = Core::Create(config, TrackingConsent::Granted);
  if (features.count(Feature::Logging) != 0) {
    _logging = Logging::Register(_core);
    _logger = _logging->CreateLogger();
  }
  if (features.count(Feature::Rum) != 0) {
    RumConfig rum_config(BENCHMARK_RUM_APPLICATION_ID);
    rum_config.SetSessionSampleRate(100.0F);
#if WITH_BENCHMARK_TIMESERIES
    if (features.count(Feature::RumTimeseries) != 0) {
      rum_config.SetTimeseriesConfiguration(TimeseriesConfiguration(true));
    }
#endif
    _rum = Rum::Register(_core, rum_config);
  }
  if (features.count(Feature::CrashReporting) != 0) {
    _crash_reporting = CrashReporting::Register(_core);
  }
  if (features.count(Feature::Profiling) != 0) {
    _profiling = Profiling::Register(_core);
  }
}

bool Sdk::Start() {
  if (!_enabled) {
    return true;
  }
  return _core->Start();
}

void Sdk::Stop() {
  if (!_enabled) {
    return;
  }
  _core->Stop();
}

void Sdk::Release() {
  if (!_enabled) {
    return;
  }

  // Release each object before the ones it was created from
  _logger.reset();
  _profiling.reset();
  _crash_reporting.reset();
  _rum.reset();
  _logging.reset();
  _core.reset();
}

void Sdk::FlushWork() {
  if (!_enabled) {
    return;
  }
  _core->Internal_FlushWork();
}

void Sdk::Log(std::string_view message, int64_t sequence) {
  if (!_enabled || !Require(_logger)) {
    return;
  }
  Attribute attributes = Attribute::Object(2);
  attributes.SetObjectProperty("sequence", Attribute::Int(sequence));
  attributes.SetObjectProperty("source", Attribute::String("benchmark"));
  _logger->Info(message, LogError(), attributes);
}

void Sdk::StartView(std::string_view key) {
  if (!_enabled || !Require(_rum)) {
    return;
  }
  _rum->StartView(key);
}

void Sdk::StopView(std::string_view key) {
  if (!_enabled || !Require(_rum)) {
    return;
  }
  _rum->StopView(key);
}

void Sdk::AddAction(std::string_view name) {
  if (!_enabled || !Require(_rum)) {
    return;
  }
  _rum->AddAction(RumActionType::Custom, name);
}

void Sdk::StartResource(std::string_view key, std::string_view url) {
  if (!_enabled || !Require(_rum)) {
    return;
  }
  _rum->StartResource(key, RumResourceMethod::Get, url);
}

void Sdk::StopResource(std::string_view key, int32_t status_code, int64_t size) {
  if (!_enabled || !Require(_rum)) {
    return;
  }
  _rum->StopResource(key, status_code, size, RumResourceType::Fetch);
}

void Sdk::AddError(std::string_view message) {
  if (!_enabled || !Require(_rum)) {
    return;
  }
  _rum->AddError(RumErrorSource::Source, message);
}

void Sdk::StopSession() {
  if (!_enabled || !Require(_rum)) {
    return;
  }
  _rum->StopSession();
}

}  // namespace datadog::scenarios
