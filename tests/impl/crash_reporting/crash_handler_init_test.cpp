// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/crash_reporting/crash_handler_init.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "datadog/impl/core/storage/path.hpp"
#include "datadog/impl/crash_reporting/types.hpp"

#include "mock/filesystem.hpp"
#include "support/catch.hpp"
#include "support/crash_handler.hpp"
#include "support/diagnostics.hpp"

using namespace datadog::impl;
using Catch::Matchers::ContainsSubstring;
using datadog::CrashHandler;

namespace {

/**
 * Fake CrashHandlerEnvironment in which every handler is compiled and usable, and
 * which counts calls to each check.
 */
struct FakeEnvironment {
  std::string crashpad_handler_path{"/fake/crashpad_handler"};
  bool crashpad_handler_exists{true};
  bool is_app_sandboxed{false};
  size_t num_exists_calls{0};
  size_t num_sandbox_calls{0};
  std::string last_configured_exe_path;

  CrashHandlerEnvironment Get(bool inprocess_compiled, bool crashpad_compiled) {
    return CrashHandlerEnvironment{
        inprocess_compiled,
        crashpad_compiled,
        [this](std::string_view configured_exe_path) {
          num_exists_calls++;
          last_configured_exe_path = configured_exe_path;
          return CrashpadHandlerLookup{crashpad_handler_path, crashpad_handler_exists};
        },
        [this]() {
          num_sandbox_calls++;
          return is_app_sandboxed;
        },
    };
  }
};

const uint8_t NONE = 0;
const uint8_t INPROCESS = CrashHandler_ToMask(CrashHandler::Inprocess);
const uint8_t CRASHPAD = CrashHandler_ToMask(CrashHandler::Crashpad);
const uint8_t BOTH = INPROCESS | CRASHPAD;

/**
 * MockCrashHandler whose Initialize() returns a configurable result and records that it
 * was called.
 */
class InitTrackingCrashHandler final : public MockCrashHandler {
 public:
  InitTrackingCrashHandler(bool init_result, bool& out_initialized)
      : _init_result(init_result), _out_initialized(out_initialized) {}

  bool Initialize(
      DiagnosticLogger logger,
      IFilesystem& fs,
      const StoragePath& crash_storage_dir_path,
      std::string_view helper_exe_path,
      std::string_view upload_origin,
      std::string_view client_token
  ) override {
    (void)logger;
    (void)fs;
    (void)crash_storage_dir_path;
    (void)helper_exe_path;
    (void)upload_origin;
    (void)client_token;
    _out_initialized = true;
    return _init_result;
  }

 private:
  bool _init_result;
  bool& _out_initialized;
};

}  // namespace

TEST_CASE("IsCrashHandlerCompiled", "[unit][crash_reporting]") {
  SECTION("M match DD_CRASH_MODE W checking each handler") {
    // Then None is always compiled, and other handlers per the additive crash mode
    const std::string_view mode = DATADOG_TEST_CRASH_MODE;
    REQUIRE(IsCrashHandlerCompiled(CrashHandler::None));
    REQUIRE(
        IsCrashHandlerCompiled(CrashHandler::Inprocess) ==
        (mode == "inprocess" || mode == "crashpad")
    );
    REQUIRE(IsCrashHandlerCompiled(CrashHandler::Crashpad) == (mode == "crashpad"));
  }
}

TEST_CASE("SelectCrashHandler", "[unit][crash_reporting]") {
  // Given an environment in which every handler is compiled and usable
  FakeEnvironment fake;
  CrashHandlerEnvironment env = fake.Get(true, true);

  // And a logger that captures diagnostic messages
  DiagnosticMessageBuffer diagnostics;
  const DiagnosticLogger logger{diagnostics.CreateHandler(), DiagnosticLevel::Debug};

  SECTION("M select None and check nothing W no handler is enabled") {
    REQUIRE(SelectCrashHandler(NONE, "", env, logger) == CrashHandler::None);
    REQUIRE(fake.num_exists_calls == 0);
    REQUIRE(fake.num_sandbox_calls == 0);
    REQUIRE(diagnostics.warning.size() == 1);
    REQUIRE_THAT(diagnostics.warning[0], ContainsSubstring("no crash handler enabled"));
  }

  SECTION("M select Inprocess without checking Crashpad W only Inprocess is enabled") {
    REQUIRE(SelectCrashHandler(INPROCESS, "", env, logger) == CrashHandler::Inprocess);
    REQUIRE(fake.num_exists_calls == 0);
    REQUIRE(fake.num_sandbox_calls == 0);
    REQUIRE(diagnostics.TotalSize() == 0);
  }

  SECTION("M select Crashpad W both are enabled and Crashpad is usable") {
    REQUIRE(
        SelectCrashHandler(BOTH, "/x/handler", env, logger) == CrashHandler::Crashpad
    );
    REQUIRE(fake.num_exists_calls == 1);
    REQUIRE(fake.last_configured_exe_path == "/x/handler");
    REQUIRE(fake.num_sandbox_calls == 1);
    REQUIRE(diagnostics.TotalSize() == 0);
  }

  SECTION("M fall back to Inprocess with a status W crashpad_handler is missing") {
    fake.crashpad_handler_exists = false;
    REQUIRE(SelectCrashHandler(BOTH, "", env, logger) == CrashHandler::Inprocess);
    REQUIRE(diagnostics.warning.empty());
    REQUIRE(diagnostics.status.size() == 1);
    REQUIRE_THAT(diagnostics.status[0], ContainsSubstring("in-process"));
  }

  SECTION("M fall back to Inprocess W the app is sandboxed") {
    fake.is_app_sandboxed = true;
    REQUIRE(SelectCrashHandler(BOTH, "", env, logger) == CrashHandler::Inprocess);
    REQUIRE(diagnostics.warning.empty());
    REQUIRE(diagnostics.status.size() == 1);
  }

  SECTION("M fall back to Inprocess W Crashpad isn't compiled") {
    env = fake.Get(true, false);
    REQUIRE(SelectCrashHandler(BOTH, "", env, logger) == CrashHandler::Inprocess);
    REQUIRE(fake.num_exists_calls == 0);
    REQUIRE(diagnostics.status.size() == 1);
  }

  SECTION("M fall back to Inprocess W the default handler path can't be resolved") {
    fake.crashpad_handler_path = "";
    REQUIRE(SelectCrashHandler(BOTH, "", env, logger) == CrashHandler::Inprocess);
    REQUIRE(fake.num_sandbox_calls == 0);
    REQUIRE(diagnostics.status.size() == 1);
  }

  SECTION("M select None with a warning W only Crashpad is enabled and unusable") {
    fake.crashpad_handler_exists = false;
    REQUIRE(SelectCrashHandler(CRASHPAD, "", env, logger) == CrashHandler::None);
    REQUIRE(fake.num_sandbox_calls == 0);
    REQUIRE(diagnostics.warning.size() == 1);
    REQUIRE_THAT(diagnostics.warning[0], ContainsSubstring("Crashpad"));
  }

  SECTION("M select None with a warning W Inprocess is enabled but not compiled") {
    env = fake.Get(false, false);
    REQUIRE(SelectCrashHandler(INPROCESS, "", env, logger) == CrashHandler::None);
    REQUIRE(diagnostics.warning.size() == 1);
    REQUIRE_THAT(diagnostics.warning[0], ContainsSubstring("not compiled"));
  }
}

TEST_CASE("InitializeCrashHandler", "[unit][crash_reporting]") {
  // Given dependencies that the handler doesn't exercise in this test
  MockFilesystem fs;
  StoragePath path;
  REQUIRE(path.Set("unused-path"));
  DiagnosticMessageBuffer diagnostics;
  const DiagnosticLogger logger{diagnostics.CreateHandler(), DiagnosticLevel::Debug};

  // And a factory that creates a handler whose initialization succeeds or fails as
  // configured, recording which handlers it was asked for
  bool init_result = true;
  bool initialized = false;
  std::vector<CrashHandler> created;
  InitTrackingCrashHandler* created_handler = nullptr;
  const auto create = [&](CrashHandler which) -> std::unique_ptr<ICrashHandler> {
    created.push_back(which);
    auto handler = std::make_unique<InitTrackingCrashHandler>(init_result, initialized);
    created_handler = handler.get();
    return handler;
  };

  const auto initialize = [&](CrashHandler which) {
    return InitializeCrashHandler(
        which, create, logger, fs, path, "", "https://example.com", "token"
    );
  };

  SECTION("M return the selected handler as active W initialization succeeds") {
    InitializedCrashHandler result = initialize(CrashHandler::Inprocess);
    REQUIRE(created == std::vector<CrashHandler>{CrashHandler::Inprocess});
    REQUIRE(initialized);
    REQUIRE(result.handler.get() == created_handler);
    REQUIRE(result.status.handler == CrashHandler::Inprocess);
    REQUIRE(result.status.is_active);
  }

  SECTION("M return an inactive status and a no-op handler W initialization fails") {
    init_result = false;
    InitializedCrashHandler result = initialize(CrashHandler::Crashpad);

    // Then the selected handler was attempted, with no fallback to another handler
    REQUIRE(created == std::vector<CrashHandler>{CrashHandler::Crashpad});
    REQUIRE(initialized);

    // And a different (no-op) handler is returned, with an inactive status
    REQUIRE(result.handler != nullptr);
    REQUIRE(result.handler.get() != created_handler);
    REQUIRE(result.status.handler == CrashHandler::Crashpad);
    REQUIRE_FALSE(result.status.is_active);
    REQUIRE(diagnostics.error.size() == 1);
  }

  SECTION("M return a no-op handler without calling the factory W None is selected") {
    InitializedCrashHandler result = initialize(CrashHandler::None);
    REQUIRE(created.empty());
    REQUIRE(result.handler != nullptr);
    REQUIRE(result.status.handler == CrashHandler::None);
    REQUIRE_FALSE(result.status.is_active);
    REQUIRE(diagnostics.TotalSize() == 0);
  }
}

TEST_CASE("CrashHandlerFactory::Create", "[unit][crash_reporting]") {
  SECTION("M create the no-op handler W None is requested") {
    REQUIRE(CrashHandlerFactory::Create(CrashHandler::None) != nullptr);
  }
}

TEST_CASE("GetCrashHandlerStatus", "[unit][crash_reporting]") {
  SECTION("M report no active handler W no crash handler was initialized") {
    // The test process never registers Crash Reporting with a working core
    const datadog::CrashHandlerStatus status = GetCrashHandlerStatus();
    REQUIRE(status.handler == CrashHandler::None);
    REQUIRE_FALSE(status.is_active);
  }
}
