// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "scenarios/scenario.hpp"

namespace datadog {
class Core;
class CrashReporting;
class Logger;
class Logging;
class Profiling;
class Rum;
}  // namespace datadog

namespace datadog::scenarios {

/**
 * The SDK as a scenario uses it. In an instrumented run, each method makes the
 * corresponding SDK call. In a baseline run, each method returns immediately, so that
 * the SDK is never initialized and no SDK code runs, while the scenario's own code is
 * identical in both runs.
 *
 * Methods take plain values rather than SDK types such as Attribute, since
 * constructing those would run SDK code in a baseline run.
 */
class Sdk {
 public:
  explicit Sdk(const ScenarioContext& ctx);
  ~Sdk();

  Sdk(const Sdk&) = delete;
  Sdk& operator=(const Sdk&) = delete;
  Sdk(Sdk&&) = delete;
  Sdk& operator=(Sdk&&) = delete;

  /**
   * Creates the Core, with tracking consent granted, and registers each feature in
   * `features`, creating a logger if Logging is among them. Stop() uploads every stored
   * batch to the scenario's endpoint before returning, so that a run includes the cost
   * of uploading the data it produces, in its shutdown phase.
   */
  void Create(const FeatureSet& features);

  /**
   * Starts the Core. Returns false if the SDK failed to start.
   */
  bool Start();

  void Stop();

  /**
   * Releases the logger, the features, and the Core. Sdk holds the only references to
   * them, so this destroys them, and its cost can be measured along with Stop()'s.
   */
  void Release();

  void FlushWork();

  // Each of these calls the API of one feature. Calling one whose feature wasn't
  // registered skips the call and marks the run as misused (see Misused()).
  void Log(std::string_view message, int64_t sequence);
  void StartView(std::string_view key);
  void StopView(std::string_view key);
  void AddAction(std::string_view name);
  void StartResource(std::string_view key, std::string_view url);
  void StopResource(std::string_view key, int32_t status_code, int64_t size);
  void AddError(std::string_view message);
  void StopSession();

  /**
   * Returns true if the scenario called the API of a feature that it didn't register,
   * in which case those calls measured nothing.
   */
  bool Misused() const { return _misused; }

 private:
  // Returns true if `feature` was registered; otherwise marks the run as misused
  template <typename T>
  bool Require(const std::shared_ptr<T>& feature) {
    if (!feature) {
      _misused = true;
      return false;
    }
    return true;
  }

  bool _enabled;
  bool _misused = false;
  std::string _endpoint;
  std::string _storage_path;
  std::shared_ptr<Core> _core;
  std::shared_ptr<Logging> _logging;
  std::shared_ptr<Logger> _logger;
  std::shared_ptr<Rum> _rum;
  std::shared_ptr<CrashReporting> _crash_reporting;
  std::shared_ptr<Profiling> _profiling;
};

}  // namespace datadog::scenarios
