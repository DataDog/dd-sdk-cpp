// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <catch2/catch_test_macros.hpp>
#include <string_view>
#include <vector>

#include "datadog/crash_reporting.h"

// Registering Crash Reporting with a working core would install a process-global crash
// handler in the test process, so crash reporting behavior is covered by the
// integration tests instead. These tests cover only calls without a valid core.

TEST_CASE("dd_crash_reporting null safety", "[unit][crash_reporting][c-api]") {
  SECTION("M safely do nothing W the core is null") {
    // Given a config with a custom handler path, and a null config
    dd_crash_reporting_config_t* config = dd_crash_reporting_config_create();
    REQUIRE(config != nullptr);
    dd_crash_reporting_config_set_handler_exe_path(config, "crashpad_handler");
    std::vector<dd_crash_reporting_config_t*> configs = {config, nullptr};

    for (dd_crash_reporting_config_t* c : configs) {
      // When we register the Crash Reporting feature without a core
      dd_crash_reporting_t* crash_reporting = dd_crash_reporting_init(nullptr, c);

      // Then we get null, which is safe to destroy
      REQUIRE(crash_reporting == nullptr);
      dd_crash_reporting_destroy(crash_reporting);
    }
    dd_crash_reporting_config_destroy(config);
  }

  SECTION("M safely do nothing W the config is null") {
    dd_crash_reporting_config_set_handler_exe_path(nullptr, "crashpad_handler");
    REQUIRE_FALSE(
        dd_crash_reporting_config_enable_handler(nullptr, DD_CRASH_HANDLER_INPROCESS)
    );
    dd_crash_reporting_config_destroy(nullptr);
  }
}

TEST_CASE(
    "dd_crash_reporting_config handler selection", "[unit][crash_reporting][c-api]"
) {
  // Given a default config
  dd_crash_reporting_config_t* config = dd_crash_reporting_config_create();
  REQUIRE(config != nullptr);

  SECTION("M refuse to enable W the handler is NONE or invalid") {
    // (3 is the largest value in the enum's range, so passing it isn't undefined)
    REQUIRE_FALSE(
        dd_crash_reporting_config_enable_handler(config, DD_CRASH_HANDLER_NONE)
    );
    REQUIRE_FALSE(dd_crash_reporting_config_enable_handler(
        config, static_cast<dd_crash_handler_t>(3)
    ));
  }

  SECTION("M enable only compiled handlers W enable_handler is called") {
    // Then each handler can be enabled iff it's compiled in per DD_CRASH_MODE
    const std::string_view mode = DATADOG_TEST_CRASH_MODE;
    REQUIRE(
        dd_crash_reporting_config_enable_handler(config, DD_CRASH_HANDLER_INPROCESS) ==
        (mode == "inprocess" || mode == "crashpad")
    );
    REQUIRE(
        dd_crash_reporting_config_enable_handler(config, DD_CRASH_HANDLER_CRASHPAD) ==
        (mode == "crashpad")
    );
  }

  dd_crash_reporting_config_destroy(config);
}

TEST_CASE("dd_crash_reporting_get_handler_status", "[unit][crash_reporting][c-api]") {
  SECTION("M report no active handler W called with a null handle") {
    // When we query the handler status, before any handler was initialized in this
    // process
    const dd_crash_handler_status_t status =
        dd_crash_reporting_get_handler_status(nullptr);

    // Then no handler is active
    REQUIRE(status.handler == DD_CRASH_HANDLER_NONE);
    REQUIRE_FALSE(status.is_active);
  }
}
