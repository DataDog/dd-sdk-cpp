// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "datadog/rum.h"

#include "datadog/c/network_instrumentation_glue.hpp"
#include "datadog/c/rum_glue.hpp"
#include "datadog/impl/rum/types.hpp"

#include "mock/clock.hpp"
#include "support/core.hpp"
#include "support/json_serialization.hpp"
#include "support/json_validation.hpp"
#include "support/rum_test_access.hpp"

using namespace datadog;

// Records a string-valued feature flag evaluation on the current view
static void add_string_flag(dd_rum_t* rum, const char* name, const char* value) {
  dd_attribute_t attr = dd_attribute_string(value);
  dd_rum_add_feature_flag_evaluation(rum, name, &attr);
  dd_attribute_free(&attr);
}

// Sets a string-valued entry in a set of feature flag evaluations
static void set_string_flag(
    dd_rum_feature_flag_evaluations_t* evaluations, const char* name, const char* value
) {
  dd_attribute_t attr = dd_attribute_string(value);
  dd_rum_feature_flag_evaluations_set(evaluations, name, &attr);
  dd_attribute_free(&attr);
}

TEST_CASE("dd_rum null safety", "[unit][rum][c-api]") {
  SECTION("M safely do nothing W target object is null") {
    dd_attribute_t int_100 = dd_attribute_int(100);
    dd_attribute_t obj = dd_attribute_object(1);
    dd_attribute_object_property_set(&obj, "bar", &int_100);

    REQUIRE(dd_rum_config_create(nullptr) == nullptr);
    dd_rum_config_destroy(nullptr);
    dd_rum_config_set_application_id(nullptr, "a991ca10-4004-4004-4004-beefbeefbeef");
    dd_rum_config_set_session_sample_rate(nullptr, 50.0f);
    dd_rum_config_set_track_anonymous_user(nullptr, false);
    dd_rum_config_set_context_receiver(nullptr, nullptr);
    dd_rum_config_set_context_receiver_userdata(nullptr, nullptr);

    REQUIRE(dd_rum_init(nullptr, nullptr) == nullptr);
    dd_rum_destroy(nullptr);

    dd_rum_add_attribute(nullptr, "foo", &int_100);
    dd_rum_remove_attribute(nullptr, "foo");

    dd_rum_stop_session(nullptr);

    dd_rum_start_view(nullptr, "foo", "My View", nullptr);
    dd_rum_start_view(nullptr, "foo", "My View", &obj);
    dd_rum_add_view_attribute(nullptr, "something", &int_100);
    dd_rum_remove_view_attribute(nullptr, "something");
    dd_rum_stop_view(nullptr, "foo", nullptr);
    dd_rum_stop_view(nullptr, "foo", &obj);

    dd_rum_feature_flag_evaluations_t* evaluations =
        dd_rum_feature_flag_evaluations_create();
    REQUIRE(evaluations != nullptr);
    set_string_flag(evaluations, "flag-a", "on");
    set_string_flag(evaluations, nullptr, "on");
    dd_rum_feature_flag_evaluations_set(evaluations, "flag-a", nullptr);
    set_string_flag(nullptr, "flag-a", "on");
    add_string_flag(nullptr, "flag-a", "on");
    dd_rum_add_feature_flag_evaluations(nullptr, evaluations);
    dd_rum_feature_flag_evaluations_destroy(evaluations);
    dd_rum_feature_flag_evaluations_destroy(nullptr);

    dd_rum_add_action(nullptr, DD_RUM_ACTION_TYPE_CLICK, "Button", &obj);
    dd_rum_start_action(nullptr, DD_RUM_ACTION_TYPE_CLICK, "Button", &obj);
    dd_rum_stop_action(nullptr, DD_RUM_ACTION_TYPE_CLICK, "Button", &obj);

    dd_rum_add_error(
        nullptr, DD_RUM_ERROR_SOURCE_SOURCE, "Oh no", "BadError", NULL, NULL
    );

    dd_rum_start_resource(
        nullptr, "foo", DD_RUM_RESOURCE_METHOD_GET, "http://localhost:8080", &obj
    );
    dd_rum_start_resource_with_trace_context(
        nullptr,
        "foo",
        DD_RUM_RESOURCE_METHOD_GET,
        "http://localhost:8080",
        &obj,
        nullptr
    );
    dd_rum_stop_resource(
        nullptr, "foo", 200, 65535, DD_RUM_RESOURCE_TYPE_DOCUMENT, &obj
    );
    dd_rum_stop_resource_with_trace_context(
        nullptr, "foo", 200, 65535, DD_RUM_RESOURCE_TYPE_DOCUMENT, &obj, nullptr
    );
    dd_rum_stop_resource_with_error(
        nullptr, "foo", "Bad times", "RuntimeError", nullptr, false, 0, &obj
    );
    dd_rum_stop_resource_with_error_and_trace_context(
        nullptr, "foo", "Bad times", "RuntimeError", nullptr, false, 0, &obj, nullptr
    );

    dd_rum_start_operation(nullptr, "checkout", nullptr, nullptr);
    dd_rum_succeed_operation(nullptr, "checkout", nullptr, nullptr);
    dd_rum_fail_operation(
        nullptr, "upload", DD_RUM_FAILURE_REASON_ERROR, nullptr, nullptr
    );
    dd_rum_report_app_display_initialized(nullptr);
    dd_rum_report_app_fully_displayed(nullptr);
  }
}

TEST_CASE("dd_rum_init", "[unit][rum][c-api]") {
  SECTION("M accept config W all required values are present") {
    // Given a valid core
    auto test = CoreTestHarness::Init();
    dd_core_t* core = CoreTestHarness::WrapForC(test);

    // And a valid RUM config
    dd_rum_config_t* config =
        dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef");

    // When we register the RUM feature
    dd_rum_t* rum = dd_rum_init(core, config);
    dd_rum_config_destroy(config);

    // Then we get a valid dd_rum_t
    REQUIRE(rum != nullptr);

    // Cleanup
    dd_rum_destroy(rum);
    dd_core_destroy(core);
  }

  SECTION("M reject config W required value not set") {
    // Given a valid core
    auto test = CoreTestHarness::Init();
    dd_core_t* core = CoreTestHarness::WrapForC(test);

    // And a RUM config that lacks a valid application ID
    dd_rum_config_t* config = dd_rum_config_create(
        "this-is-not-a-valid-uuid-so-application-id-will-default-to-zero"
    );

    // When we register the RUM feature
    dd_rum_t* rum = dd_rum_init(core, config);
    dd_rum_config_destroy(config);

    // Then we get null
    REQUIRE(rum == nullptr);

    // Cleanup
    dd_core_destroy(core);
  }
}

TEST_CASE("dd_rum_config_set_context_receiver", "[unit][rum][c-api]") {
  // Given a core, and a receiver that records the values it is given via its userdata
  auto test = CoreTestHarness::Init();
  dd_core_t* core = CoreTestHarness::WrapForC(test);
  std::vector<dd_rum_context_message_t> received;
  auto receiver = [](const dd_rum_context_message_t* msg, void* userdata) {
    static_cast<std::vector<dd_rum_context_message_t>*>(userdata)->push_back(*msg);
  };

  SECTION("M notify receiver of session, anonymous ID, and view W SDK runs") {
    // When we register RUM with the receiver, destroying the config as soon as RUM is
    // initialized, then run the SDK and start a view
    dd_rum_config_t* config =
        dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef");
    dd_rum_config_set_context_receiver(config, receiver);
    dd_rum_config_set_context_receiver_userdata(config, &received);
    dd_rum_t* rum = dd_rum_init(core, config);
    dd_rum_config_destroy(config);
    dd_core_start(core);
    dd_rum_start_view(rum, "main", nullptr, nullptr);
    dd_core_stop(core);

    // Then the receiver saw an active session, an anonymous ID, and an active view
    // (dd_core_stop joins the thread that invokes the receiver, so all calls have
    // completed)
    REQUIRE(!received.empty());
    REQUIRE(!dd_uuid_is_zero(&received.back().session_id));
    REQUIRE(!dd_uuid_is_zero(&received.back().anonymous_id));
    REQUIRE(!dd_uuid_is_zero(&received.back().view_id));
    dd_rum_destroy(rum);
  }

  SECTION("M pass user and account IDs W set before SDK runs") {
    // Given RUM configured with a receiver that copies the IDs, since the pointers are
    // valid only during the callback
    struct IdCapture {
      bool saw_null = false;
      std::string user_id;
      std::string account_id;
    };
    IdCapture captured;
    auto id_receiver = [](const dd_rum_context_message_t* msg, void* userdata) {
      auto* c = static_cast<IdCapture*>(userdata);
      c->saw_null = msg->user_id == nullptr || msg->account_id == nullptr;
      c->user_id = msg->user_id ? msg->user_id : "";
      c->account_id = msg->account_id ? msg->account_id : "";
    };
    dd_rum_config_t* config =
        dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef");
    dd_rum_config_set_context_receiver(config, id_receiver);
    dd_rum_config_set_context_receiver_userdata(config, &captured);
    dd_rum_t* rum = dd_rum_init(core, config);
    dd_rum_config_destroy(config);

    // When the SDK runs with no user or account set
    dd_core_start(core);
    dd_core_stop(core);

    // Then both IDs are non-NULL empty strings
    REQUIRE(!captured.saw_null);
    REQUIRE(captured.user_id.empty());
    REQUIRE(captured.account_id.empty());

    // When the SDK runs again, with a user and account set
    dd_core_set_user_info(core, "user-1", nullptr, nullptr, nullptr);
    dd_core_set_account_info(core, "account-1", nullptr, nullptr);
    dd_core_start(core);
    dd_core_stop(core);

    // Then the receiver saw both IDs
    REQUIRE(!captured.saw_null);
    REQUIRE(captured.user_id == "user-1");
    REQUIRE(captured.account_id == "account-1");
    dd_rum_destroy(rum);
  }

  SECTION("M pass each change W user and account IDs change while running") {
    // Given RUM configured with a receiver that records each message's "user,account"
    // IDs as a string, since the pointers are valid only during the callback
    std::vector<std::string> ids;
    auto id_receiver = [](const dd_rum_context_message_t* msg, void* userdata) {
      static_cast<std::vector<std::string>*>(userdata)->push_back(
          std::string(msg->user_id) + "," + msg->account_id
      );
    };
    dd_rum_config_t* config =
        dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef");
    dd_rum_config_set_context_receiver(config, id_receiver);
    dd_rum_config_set_context_receiver_userdata(config, &ids);
    dd_rum_t* rum = dd_rum_init(core, config);
    dd_rum_config_destroy(config);
    dd_core_start(core);

    // When we set, then clear, the user and account IDs
    dd_core_set_user_info(core, "user-1", nullptr, nullptr, nullptr);
    dd_core_set_account_info(core, "account-1", nullptr, nullptr);
    dd_core_clear_user_info(core);
    dd_core_clear_account_info(core);
    dd_core_stop(core);

    // Then the receiver saw each change, in order, ending with both IDs cleared
    // (stopping joins the thread that invokes the receiver, so all calls have
    // completed)
    REQUIRE(ids.size() >= 4);
    const std::vector<std::string> last_four(ids.end() - 4, ids.end());
    REQUIRE(
        last_four ==
        std::vector<std::string>{"user-1,", "user-1,account-1", ",account-1", ","}
    );
    dd_rum_destroy(rum);
  }

  SECTION("M notify receiver W userdata is set before receiver") {
    // When we register RUM with the receiver, setting its userdata first, and run the
    // SDK
    dd_rum_config_t* config =
        dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef");
    dd_rum_config_set_context_receiver_userdata(config, &received);
    dd_rum_config_set_context_receiver(config, receiver);
    dd_rum_t* rum = dd_rum_init(core, config);
    dd_rum_config_destroy(config);
    dd_core_start(core);
    dd_core_stop(core);

    // Then the receiver was called with our userdata
    REQUIRE(!received.empty());
    dd_rum_destroy(rum);
  }

  SECTION("M report zero anonymous ID W anonymous user tracking is disabled") {
    // When we register RUM with the receiver and with anonymous user tracking disabled,
    // and run the SDK
    dd_rum_config_t* config =
        dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef");
    dd_rum_config_set_context_receiver(config, receiver);
    dd_rum_config_set_context_receiver_userdata(config, &received);
    dd_rum_config_set_track_anonymous_user(config, false);
    dd_rum_t* rum = dd_rum_init(core, config);
    dd_rum_config_destroy(config);
    dd_core_start(core);
    dd_core_stop(core);

    // Then the receiver never saw an anonymous ID
    REQUIRE(!received.empty());
    for (const auto& msg : received) {
      REQUIRE(dd_uuid_is_zero(&msg.anonymous_id));
    }
    dd_rum_destroy(rum);
  }

  SECTION("M not notify receiver W receiver is cleared") {
    // When we register RUM with a receiver that's set and then cleared, and run the SDK
    dd_rum_config_t* config =
        dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef");
    dd_rum_config_set_context_receiver(config, receiver);
    dd_rum_config_set_context_receiver_userdata(config, &received);
    dd_rum_config_set_context_receiver(config, nullptr);
    dd_rum_t* rum = dd_rum_init(core, config);
    dd_rum_config_destroy(config);
    REQUIRE(rum != nullptr);
    dd_core_start(core);
    dd_core_stop(core);

    // Then the receiver is never called
    REQUIRE(received.empty());
    dd_rum_destroy(rum);
  }

  // Cleanup
  dd_core_destroy(core);
}

TEST_CASE("dd_rum usage when SDK not running", "[unit][rum][c-api]") {
  // Given an ordinary RUM config
  dd_rum_config_t* config =
      dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef");

  // And a started SDK with RUM initialized from that config
  auto test = CoreTestHarness::Init();
  test.clock.FreezeAtMilliseconds(1700000000000);
  dd_core_t* core = CoreTestHarness::WrapForC(test);
  dd_rum_t* rum = dd_rum_init(core, config);
  dd_rum_config_destroy(config);
  REQUIRE(rum);

  // And a series of RUM API calls that should be no-ops when the SDK isn't running
  auto test_func = [](dd_rum_t* rum) {
    dd_attribute_t int_100 = dd_attribute_int(100);
    dd_rum_start_view(rum, "foo", "Foo", nullptr);
    dd_rum_add_attribute(rum, "attr1", &int_100);
    dd_rum_remove_attribute(rum, "attr1");
    dd_rum_start_view(rum, "bar", "Bar", nullptr);
    dd_rum_add_view_attribute(rum, "attr2", &int_100);
    add_string_flag(rum, "flag-a", "on");
    dd_rum_feature_flag_evaluations_t* evaluations =
        dd_rum_feature_flag_evaluations_create();
    set_string_flag(evaluations, "flag-b", "variant-2");
    dd_rum_add_feature_flag_evaluations(rum, evaluations);
    dd_rum_feature_flag_evaluations_destroy(evaluations);
    dd_rum_add_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, "action1", NULL);
    dd_rum_start_resource(
        rum, "res1", DD_RUM_RESOURCE_METHOD_POST, "http://api/foo", NULL
    );
    dd_rum_stop_resource(rum, "res1", 204, 0, DD_RUM_RESOURCE_TYPE_FETCH, NULL);
    dd_rum_remove_view_attribute(rum, "attr2");
    dd_rum_stop_view(rum, "bar", nullptr);
    dd_rum_stop_session(rum);
    dd_rum_start_view(rum, "foo", "Foo", nullptr);
    dd_rum_start_resource(
        rum, "res2", DD_RUM_RESOURCE_METHOD_POST, "http://api/bar", NULL
    );
    dd_rum_stop_resource_with_error(
        rum, "res2", "Invalid", "BadError", "stack", false, 0, NULL
    );
    dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_SCROLL, "scroll1", NULL);
    dd_rum_stop_action(rum, DD_RUM_ACTION_TYPE_SCROLL, "scroll1", NULL);
    dd_rum_add_error(
        rum, DD_RUM_ERROR_SOURCE_CUSTOM, "Internal error", "66", NULL, NULL
    );
    dd_rum_report_app_display_initialized(rum);
    dd_rum_report_app_fully_displayed(rum);
    dd_attribute_free(&int_100);
  };

  SECTION("M be safe to call RUM API W SDK not yet started") {
    // When we make a bunch of RUM API calls prior to SDK initialization
    test_func(rum);

    // And then start and stop the SDK
    REQUIRE(dd_core_start(core));
    dd_core_stop(core);

    // Then no crashes occur, and no RUM events are produced
    REQUIRE(test.client.requests.empty());
  }

  SECTION("M be safe to call RUM API W SDK already stopped") {
    // When we start and then stop the SDK
    REQUIRE(dd_core_start(core));
    dd_core_stop(core);

    // And then make a bunch of RUM API calls after SDK shutdown
    test_func(rum);

    // And then restart and stop the SDK once more for good measure
    REQUIRE(dd_core_start(core));
    dd_core_stop(core);

    // Then no crashes occur, and no RUM events are produced
    REQUIRE(test.client.requests.empty());
  }

  // Cleanup
  dd_rum_destroy(rum);
  dd_core_destroy(core);
}

TEST_CASE(
    "dd_rum_report_app_display_initialized once-only guard", "[unit][rum][c-api]"
) {
  // Given an SDK with RUM initialized and an active view
  dd_rum_config_t* config =
      dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef");
  auto test = CoreTestHarness::Init();
  test.clock.FreezeAtMilliseconds(1700000000000);
  dd_core_t* core = CoreTestHarness::WrapForC(test);
  dd_rum_t* rum = dd_rum_init(core, config);
  dd_rum_config_destroy(config);
  REQUIRE(rum);
  REQUIRE(dd_core_start(core));

  dd_rum_start_view(rum, "home", "Home Screen", nullptr);

  SECTION("M be safe to call W called more than once") {
    // When we call dd_rum_report_app_display_initialized twice, the SDK should not
    // crash and both calls should complete safely (the second is silently dropped)
    dd_rum_report_app_display_initialized(rum);
    dd_rum_report_app_display_initialized(rum);

    dd_core_stop(core);
    // Then no errors were emitted (warnings are swallowed by the impl-level logger)
    REQUIRE(test.diagnostics.error.empty());
  }

  SECTION("M be safe to call W SDK is stopped and restarted") {
    // When we call dd_rum_report_app_display_initialized once, then stop and restart
    dd_rum_report_app_display_initialized(rum);
    dd_core_stop(core);
    REQUIRE(dd_core_start(core));

    // And start a new view in the fresh session
    dd_rum_start_view(rum, "home2", "Home Screen 2", nullptr);

    // Then calling again is safe (guard was reset on Stop)
    dd_rum_report_app_display_initialized(rum);
    dd_core_stop(core);

    REQUIRE(test.diagnostics.error.empty());
  }

  dd_rum_destroy(rum);
  dd_core_destroy(core);
}

TEST_CASE("dd_rum_report_app_fully_displayed once-only guard", "[unit][rum][c-api]") {
  // Given an SDK with RUM initialized and an active view
  dd_rum_config_t* config =
      dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef");
  auto test = CoreTestHarness::Init();
  test.clock.FreezeAtMilliseconds(1700000000000);
  dd_core_t* core = CoreTestHarness::WrapForC(test);
  dd_rum_t* rum = dd_rum_init(core, config);
  dd_rum_config_destroy(config);
  REQUIRE(rum);
  REQUIRE(dd_core_start(core));

  dd_rum_start_view(rum, "home", "Home Screen", nullptr);

  SECTION("M be safe to call W called more than once") {
    // When we call dd_rum_report_app_fully_displayed twice, the SDK should not
    // crash and both calls should complete safely (the second is silently dropped)
    dd_rum_report_app_fully_displayed(rum);
    dd_rum_report_app_fully_displayed(rum);

    dd_core_stop(core);
    // Then no errors were emitted (warnings are swallowed by the impl-level logger)
    REQUIRE(test.diagnostics.error.empty());
  }

  SECTION("M be safe to call W SDK is stopped and restarted") {
    // When we call dd_rum_report_app_fully_displayed once, then stop and restart
    dd_rum_report_app_fully_displayed(rum);
    dd_core_stop(core);
    REQUIRE(dd_core_start(core));

    // And start a new view in the fresh session
    dd_rum_start_view(rum, "home2", "Home Screen 2", nullptr);

    // Then calling again is safe (guard was reset on Stop)
    dd_rum_report_app_fully_displayed(rum);
    dd_core_stop(core);

    REQUIRE(test.diagnostics.error.empty());
  }

  dd_rum_destroy(rum);
  dd_core_destroy(core);
}

TEST_CASE("dd_rum argument validation", "[unit][rum][c-api]") {
  auto with_rum = [](dd_rum_config_t* config,
                     dd_core_t* core,
                     std::function<void(dd_rum_t*)> func) {
    dd_rum_t* rum = dd_rum_init(core, config);
    REQUIRE(rum);
    dd_core_start(core);
    func(rum);
    dd_core_stop(core);
    dd_rum_destroy(rum);
  };

  // Given a series of tests consisting of a set of API calls and the warnings and/or
  // errors we expect to get in response
  struct TestParams {
    std::string_view name;
    std::function<void(dd_rum_config_t*, dd_core_t*)> func;
    std::vector<std::string> want_warnings;
    std::vector<std::string> want_errors;
  };
  std::vector<TestParams> tests = {

      // === Basic usage with no errors/warnings expected ===

      {"M print no warnings or errors W used normally",
       [](dd_rum_config_t* config, dd_core_t* core) {
         // Register RUM and start the SDK
         dd_rum_t* rum = dd_rum_init(core, config);
         dd_core_start(core);

         // Add and remove global attributes
         dd_attribute_t int_val = dd_attribute_int(100);
         dd_rum_add_attribute(rum, "foo", &int_val);
         dd_attribute_set_int(&int_val, 200);
         dd_rum_add_attribute(rum, "bar", &int_val);
         dd_rum_remove_attribute(rum, "foo");

         // Start a view with attributes
         dd_attribute_t view_attributes = dd_attribute_object(1);
         dd_attribute_t str_val = dd_attribute_string("hello");
         dd_attribute_object_property_set(&view_attributes, "bar", &str_val);
         dd_rum_start_view(rum, "my-view", "My View", &view_attributes);

         // Modify view attributes
         dd_attribute_set_string(&str_val, "world");
         dd_rum_add_view_attribute(rum, "baz", &str_val);
         dd_rum_remove_view_attribute(rum, "bar");

         // Record feature flag evaluations, singly and in a batch
         add_string_flag(rum, "flag-a", "on");
         dd_rum_feature_flag_evaluations_t* evaluations =
             dd_rum_feature_flag_evaluations_create();
         set_string_flag(evaluations, "flag-b", "variant-2");
         dd_rum_add_feature_flag_evaluations(rum, evaluations);
         dd_rum_feature_flag_evaluations_destroy(evaluations);

         // Stop the view
         dd_rum_stop_view(rum, "my-view", nullptr);

         // Shut down the SDK
         dd_core_stop(core);
         dd_rum_destroy(rum);
         dd_attribute_free(&int_val);
         dd_attribute_free(&str_val);
       },
       // All of the above should complete with 0 warnings and 0 errors
       {},
       {}},

      // === dd_rum_init() ===

      {"M print init error W config is null",
       [](dd_rum_config_t* config, dd_core_t* core) {
         (void)config;
         dd_rum_init(core, nullptr);
       },
       {},
       {"RUM initialization failed: application must supply a dd_rum_config_t value to "
        "dd_rum_init"}},

      {"M print init error W configured application_id is empty string",
       [](dd_rum_config_t* config, dd_core_t* core) {
         dd_rum_config_set_application_id(config, "");
         dd_rum_init(core, config);
       },
       {},
       {"RUM initialization failed: application_id value supplied in the RUM "
        "config must be a valid, nonzero UUID"}},

      {"M print init error W configured application_id is invalid UUID",
       [](dd_rum_config_t* config, dd_core_t* core) {
         dd_rum_config_set_application_id(config, "not-a-valid-uuid");
         dd_rum_init(core, config);
       },
       {},
       {"RUM initialization failed: application_id value supplied in the RUM "
        "config must be a valid, nonzero UUID"}},

      {"M print init error W configured application_id is nil UUID",
       [](dd_rum_config_t* config, dd_core_t* core) {
         dd_rum_config_set_application_id(
             config, "00000000-0000-0000-0000-000000000000"
         );
         dd_rum_init(core, config);
       },
       {},
       {"RUM initialization failed: application_id value supplied in the RUM "
        "config must be a valid, nonzero UUID"}},

      // === dd_rum_add_attribute() ===

      {"M print warning W dd_rum_add_attribute is called with NULL name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_attribute_t int_100 = dd_attribute_int(100);
           dd_rum_add_attribute(rum, nullptr, &int_100);
           dd_attribute_free(&int_100);
         });
       },
       {"dd_rum_add_attribute call ignored: application must supply an attribute name"},
       {}},

      {"M print warning W dd_rum_add_attribute is called with NULL value",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_add_attribute(rum, "foo", nullptr);
         });
       },
       {"dd_rum_add_attribute call ignored: application must supply an attribute "
        "value"},
       {}},

      // === dd_rum_remove_attribute() ===

      {"M print warning W dd_rum_remove_attribute is called with NULL name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_remove_attribute(rum, nullptr);
         });
       },
       {"dd_rum_remove_attribute call ignored: application must supply an attribute "
        "name"},
       {}},

      // === dd_rum_start_view() ===

      {"M print warning W dd_rum_start_view is called with NULL key",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, nullptr, "My View", nullptr);
         });
       },
       {"dd_rum_start_view call ignored: application must supply a non-empty view key"},
       {}},

      {"M print warning W dd_rum_start_view is called with empty key",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "", "My View", nullptr);
         });
       },
       {"dd_rum_start_view call ignored: application must supply a non-empty view key"},
       {}},

      {"M print no warning W dd_rum_start_view is called with NULL view name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", nullptr, nullptr);
         });
       },
       {},
       {}},

      {"M print no warning W dd_rum_start_view is called with empty view name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "", nullptr);
         });
       },
       {},
       {}},

      // === dd_rum_stop_view() ===

      {"M print warning W dd_rum_stop_view is called with NULL key",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_stop_view(rum, nullptr, nullptr);
         });
       },
       {"dd_rum_stop_view call ignored: application must supply a non-empty view key"},
       {}},

      {"M print warning W dd_rum_stop_view is called with empty key",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_stop_view(rum, "", nullptr);
         });
       },
       {"dd_rum_stop_view call ignored: application must supply a non-empty view key"},
       {}},

      // === dd_rum_add_view_attribute() ===

      {"M print warning W dd_rum_add_view_attribute is called with NULL attribute name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_attribute_t int_100 = dd_attribute_int(100);
           dd_rum_add_view_attribute(rum, nullptr, &int_100);
           dd_attribute_free(&int_100);
         });
       },
       {"dd_rum_add_view_attribute call ignored: application must supply an attribute "
        "name"},
       {}},

      {"M print warning W dd_rum_add_view_attribute is called with NULL value",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_add_view_attribute(rum, "foo", nullptr);
         });
       },
       {"dd_rum_add_view_attribute call ignored: application must supply an attribute "
        "value"},
       {}},

      // === dd_rum_remove_view_attribute() ===

      {"M print warning W dd_rum_remove_view_attribute is called with NULL name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_remove_view_attribute(rum, nullptr);
         });
       },
       {"dd_rum_remove_view_attribute call ignored: application must supply an "
        "attribute name"},
       {}},

      // === dd_rum_add_feature_flag_evaluation[s]() ===

      {"M print warning W dd_rum_add_feature_flag_evaluation is called with NULL name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           add_string_flag(rum, nullptr, "on");
         });
       },
       {"dd_rum_add_feature_flag_evaluation call ignored: application must supply a "
        "non-empty flag name"},
       {}},

      {"M print warning W dd_rum_add_feature_flag_evaluation is called with empty name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           add_string_flag(rum, "", "on");
         });
       },
       {"dd_rum_add_feature_flag_evaluation call ignored: application must supply a "
        "non-empty flag name"},
       {}},

      {"M print warning W dd_rum_add_feature_flag_evaluation is called with NULL value",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_add_feature_flag_evaluation(rum, "flag-a", nullptr);
         });
       },
       {"dd_rum_add_feature_flag_evaluation call ignored: application must supply a "
        "flag value"},
       {}},

      {"M print warning W dd_rum_add_feature_flag_evaluations is called with NULL "
       "evaluations",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_add_feature_flag_evaluations(rum, nullptr);
         });
       },
       {"dd_rum_add_feature_flag_evaluations call ignored: application must supply a "
        "set of feature flag evaluations"},
       {}},

      // === dd_rum_add_action() / dd_rum_start_action() ===

      {"M print warning W dd_rum_add_action is called with NULL name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_add_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, NULL, NULL);
         });
       },
       {"dd_rum_add_action call ignored: application must supply a non-empty action "
        "name"},
       {}},

      {"M print warning W dd_rum_add_action is called with empty name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_add_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, "", NULL);
         });
       },
       {"dd_rum_add_action call ignored: application must supply a non-empty action "
        "name"},
       {}},

      {"M print warning W dd_rum_start_action is called with NULL name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, NULL, NULL);
         });
       },
       {"dd_rum_start_action call ignored: application must supply a non-empty action "
        "name"},
       {}},

      {"M print warning W dd_rum_start_action is called with empty name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, "", NULL);
         });
       },
       {"dd_rum_start_action call ignored: application must supply a non-empty action "
        "name"},
       {}},

      // === dd_rum_start_resource() / dd_rum_stop_resource[_with_error]() ===

      {"M print warning W dd_rum_start_resource is called with NULL key",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_start_resource(
               rum, NULL, DD_RUM_RESOURCE_METHOD_GET, "http://localhost:5000/foo", NULL
           );
         });
       },
       {"dd_rum_start_resource call ignored: application must supply a non-empty "
        "resource key"},
       {}},

      {"M print warning W dd_rum_start_resource is called with empty key",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_start_resource(
               rum, "", DD_RUM_RESOURCE_METHOD_GET, "http://localhost:5000/foo", NULL
           );
         });
       },
       {"dd_rum_start_resource call ignored: application must supply a non-empty "
        "resource key"},
       {}},

      {"M print warning W dd_rum_start_resource is called with NULL URL",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_start_resource(rum, "foo", DD_RUM_RESOURCE_METHOD_GET, NULL, NULL);
         });
       },
       {"dd_rum_start_resource call ignored: application must supply a non-empty URL"},
       {}},

      {"M print warning W dd_rum_start_resource is called with empty URL",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_start_resource(rum, "foo", DD_RUM_RESOURCE_METHOD_GET, "", NULL);
         });
       },
       {"dd_rum_start_resource call ignored: application must supply a non-empty URL"},
       {}},

      {"M print warning W dd_rum_stop_resource is called with NULL key",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_stop_resource(rum, NULL, 0, -1, DD_RUM_RESOURCE_TYPE_UNKNOWN, NULL);
         });
       },
       {"dd_rum_stop_resource call ignored: application must supply a non-empty "
        "resource key"},
       {}},

      {"M print warning W dd_rum_stop_resource is called with empty key",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_stop_resource(rum, "", 0, -1, DD_RUM_RESOURCE_TYPE_UNKNOWN, NULL);
         });
       },
       {"dd_rum_stop_resource call ignored: application must supply a non-empty "
        "resource key"},
       {}},

      {"M print warning W dd_rum_stop_resource_with_error is called with NULL key",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_stop_resource_with_error(
               rum, NULL, "Connection failed", "", "", false, 0, NULL
           );
         });
       },
       {"dd_rum_stop_resource_with_error call ignored: application must supply a "
        "non-empty resource key"},
       {}},

      {"M print warning W dd_rum_stop_resource_with_error is called with empty key",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_stop_resource_with_error(
               rum, "", "Connection failed", "", "", false, 0, NULL
           );
         });
       },
       {"dd_rum_stop_resource_with_error call ignored: application must supply a "
        "non-empty resource key"},
       {}},

      {"M print warning W dd_rum_stop_resource_with_error is called with NULL error "
       "message",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_stop_resource_with_error(rum, "foo", NULL, "", "", false, 0, NULL);
         });
       },
       {"dd_rum_stop_resource_with_error recording an error with no message: "
        "application should supply a non-empty error message"},
       {}},

      {"M print warning W dd_rum_stop_resource_with_error is called with empty error "
       "message",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_stop_resource_with_error(rum, "foo", "", "", "", false, 0, NULL);
         });
       },
       {"dd_rum_stop_resource_with_error recording an error with no message: "
        "application should supply a non-empty error message"},
       {}},

      // === dd_rum_add_error() ===

      {"M print warning W dd_rum_add_error is called with NULL error message",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_add_error(rum, DD_RUM_ERROR_SOURCE_SOURCE, NULL, "Error", "", NULL);
         });
       },
       {"dd_rum_add_error recording an error with no message: application should "
        "supply a non-empty error message"},
       {}},

      {"M print warning W dd_rum_add_error is called with empty error message",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_add_error(rum, DD_RUM_ERROR_SOURCE_SOURCE, "", "Error", "", NULL);
         });
       },
       {"dd_rum_add_error recording an error with no message: application should "
        "supply a non-empty error message"},
       {}},

      // === dd_rum_add_long_task() ===

      {"M print warning W dd_rum_add_long_task is called with non-positive duration",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_add_long_task(rum, 0, NULL);
         });
       },
       {"dd_rum_add_long_task call ignored: application must supply a positive "
        "duration"},
       {}},

      // === dd_rum_start/succeed/fail_operation() ===

      {"M print error W dd_rum_start_operation is called with NULL name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_start_operation(rum, nullptr, nullptr, nullptr);
         });
       },
       {},
       {"dd_rum_start_operation call ignored: application must supply a "
        "non-empty operation name"}},

      {"M print error W dd_rum_start_operation is called with empty name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_start_operation(rum, "", nullptr, nullptr);
         });
       },
       {},
       {"dd_rum_start_operation call ignored: application must supply a "
        "non-empty operation name"}},

      {"M print error W dd_rum_start_operation is called with whitespace-only "
       "name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_start_operation(rum, "   ", nullptr, nullptr);
         });
       },
       {},
       {"dd_rum_start_operation call ignored: application must supply a "
        "non-empty operation name"}},

      {"M print error W dd_rum_start_operation is called with whitespace-only "
       "key",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_start_operation(rum, "checkout", "   ", nullptr);
         });
       },
       {},
       {"dd_rum_start_operation call ignored: operation_key, if provided, must "
        "be a non-empty string"}},

      {"M print no error W dd_rum_start_operation is called with empty key",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           // Empty key means "no key" — valid
           dd_rum_start_operation(rum, "checkout", "", nullptr);
         });
       },
       {},
       {}},

      {"M print error W dd_rum_succeed_operation is called with NULL name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_succeed_operation(rum, nullptr, nullptr, nullptr);
         });
       },
       {},
       {"dd_rum_succeed_operation call ignored: application must supply a "
        "non-empty operation name"}},

      {"M print error W dd_rum_succeed_operation is called with "
       "whitespace-only "
       "name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_succeed_operation(rum, "\t", nullptr, nullptr);
         });
       },
       {},
       {"dd_rum_succeed_operation call ignored: application must supply a "
        "non-empty operation name"}},

      {"M print error W dd_rum_fail_operation is called with NULL name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_fail_operation(
               rum, nullptr, DD_RUM_FAILURE_REASON_ERROR, nullptr, nullptr
           );
         });
       },
       {},
       {"dd_rum_fail_operation call ignored: application must supply a "
        "non-empty operation name"}},

      {"M print error W dd_rum_fail_operation is called with whitespace-only "
       "name",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_fail_operation(
               rum, " \n ", DD_RUM_FAILURE_REASON_ABANDONED, nullptr, nullptr
           );
         });
       },
       {},
       {"dd_rum_fail_operation call ignored: application must supply a "
        "non-empty operation name"}},

      // Character-set validation (schema facet-path rule):
      // vital.name is documented in _vital-common-schema.json as letters,
      // digits, and - _ . @ $ only. Names outside that set produce a
      // WARNING but the event is still emitted — the backend owns the
      // authoritative policy.
      {"M warn but still emit W dd_rum_start_operation name contains a space",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_start_operation(rum, "user login", nullptr, nullptr);
         });
       },
       {"dd_rum_start_operation: operation name does not match the "
        "backend-accepted pattern [\\w.@$-]* (letters, digits, _ . @ $ -). The event "
        "will still be sent and may be rejected by the backend."},
       {}},

      {"M warn but still emit W dd_rum_succeed_operation name contains a slash",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_succeed_operation(rum, "api/v1", nullptr, nullptr);
         });
       },
       {"dd_rum_succeed_operation: operation name does not match the "
        "backend-accepted pattern [\\w.@$-]* (letters, digits, _ . @ $ -). The event "
        "will still be sent and may be rejected by the backend."},
       {}},

      {"M warn but still emit W dd_rum_fail_operation name contains non-ASCII bytes",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_fail_operation(
               rum, "ログイン", DD_RUM_FAILURE_REASON_OTHER, nullptr, nullptr
           );
         });
       },
       {"dd_rum_fail_operation: operation name does not match the "
        "backend-accepted pattern [\\w.@$-]* (letters, digits, _ . @ $ -). The event "
        "will still be sent and may be rejected by the backend."},
       {}},

      {"M print no error W dd_rum_start_operation uses every allowed character class",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           dd_rum_start_operation(rum, "Login-v2@1.0.0_step$1", nullptr, nullptr);
         });
       },
       {},
       {}},

      {"M print no error W dd_rum_start_operation operation_key contains a space",
       [&](dd_rum_config_t* config, dd_core_t* core) {
         with_rum(config, core, [](dd_rum_t* rum) {
           dd_rum_start_view(rum, "my-view", "My View", nullptr);
           // operation_key has no character-set restriction in the schema
           dd_rum_start_operation(rum, "login", "session 42 / user foo", nullptr);
         });
       },
       {},
       {}},
  };
  for (const auto& tt : tests) {
    DYNAMIC_SECTION(tt.name) {
      // Given a default RUM config and a core
      dd_rum_config_t* config =
          dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef");
      auto test = CoreTestHarness::Init();
      test.clock.FreezeAtMilliseconds(1700000000000);
      dd_core_t* core = CoreTestHarness::WrapForC(test);

      // When we execute our test function to exercise the RUM API
      tt.func(config, core);
      dd_rum_config_destroy(config);

      // Then we get the expected set of diagnostic warnings and errors
      REQUIRE(test.diagnostics.warning == tt.want_warnings);
      REQUIRE(test.diagnostics.error == tt.want_errors);
    }
  }
}

static nlohmann::json filter_events(std::string_view type, const nlohmann::json& xs) {
  nlohmann::json result = nlohmann::json::array();
  std::copy_if(
      xs.begin(),
      xs.end(),
      std::back_inserter(result),
      [type](const nlohmann::json& x) {
        return x.contains("type") && x["type"].get<std::string>() == type;
      }
  );
  return result;
}

TEST_CASE("dd_rum resource trace context", "[unit][rum][c-api]") {
  const bool provide_context = GENERATE(false, true);
  const bool provide_parent = GENERATE(false, true);
  const bool finish_with_error = GENERATE(false, true);
  bool override_on_stop = false;
  SECTION("M preserve typed context W resource is stopped") {}
  SECTION("M prefer stop attributes W they override typed context") {
    override_on_stop = true;
  }

  auto test = CoreTestHarness::Init();
  test.clock.FreezeAtMilliseconds(1700000000000);
  dd_core_t* core = CoreTestHarness::WrapForC(test);
  dd_rum_config_t* config =
      dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef");
  dd_rum_t* rum = dd_rum_init(core, config);
  dd_rum_config_destroy(config);
  REQUIRE(dd_core_start(core));
  dd_rum_start_view(rum, "view", "", nullptr);

  std::optional<dd_resource_trace_context> trace_context{
      CoreTestHarness::CreateResourceTraceContext(
          "00112233445566778899aabbccddeeff",
          "123456789",
          provide_parent ? std::optional<std::string>{"987654321"} : std::nullopt,
          0.5
      )
  };
  dd_attribute_t attributes = dd_attribute_object(1);
  dd_attribute_t value = dd_attribute_int(42);
  dd_attribute_object_property_set(&attributes, "foo", &value);
  dd_rum_start_resource_with_trace_context(
      rum,
      "resource",
      DD_RUM_RESOURCE_METHOD_GET,
      "https://example.com",
      &attributes,
      provide_context ? &*trace_context : nullptr
  );
  dd_attribute_free(&value);
  dd_attribute_free(&attributes);
  trace_context.reset();

  dd_attribute_t stop_attributes = dd_attribute_null();
  if (override_on_stop) {
    stop_attributes = dd_attribute_object(4);
    value = dd_attribute_string("abcdef");
    dd_attribute_object_property_set(&stop_attributes, "_dd.trace_id", &value);
    dd_attribute_set_string(&value, "456");
    dd_attribute_object_property_set(&stop_attributes, "_dd.span_id", &value);
    dd_attribute_set_string(&value, "789");
    dd_attribute_object_property_set(&stop_attributes, "_dd.parent_span_id", &value);
    dd_attribute_set_double(&value, 0.25);
    dd_attribute_object_property_set(&stop_attributes, "_dd.rule_psr", &value);
    dd_attribute_free(&value);
  }
  if (finish_with_error) {
    dd_rum_stop_resource_with_error(
        rum, "resource", "failed", "", "", true, 0, &stop_attributes
    );
  } else {
    dd_rum_stop_resource(
        rum, "resource", 200, 10, DD_RUM_RESOURCE_TYPE_FETCH, &stop_attributes
    );
  }
  dd_attribute_free(&stop_attributes);
  dd_core_stop(core);
  const auto events = MergeNdjson(test.client.requests);
  dd_rum_destroy(rum);
  dd_core_destroy(core);

  const auto resources =
      filter_events(finish_with_error ? "error" : "resource", events);
  REQUIRE(resources.size() == 1);
  const auto& event = resources[0];
  const auto& dd = event["_dd"];
  if (override_on_stop || provide_context) {
    REQUIRE(
        dd["trace_id"] ==
        (override_on_stop ? "abcdef" : "00112233445566778899aabbccddeeff")
    );
    REQUIRE(dd["span_id"] == (override_on_stop ? "456" : "123456789"));
    REQUIRE(dd["rule_psr"] == (override_on_stop ? 0.25 : 0.5));
    if (override_on_stop || provide_parent) {
      REQUIRE(dd["parent_span_id"] == (override_on_stop ? "789" : "987654321"));
    } else {
      REQUIRE_FALSE(dd.contains("parent_span_id"));
    }
  } else {
    REQUIRE_FALSE(dd.contains("trace_id"));
    REQUIRE_FALSE(dd.contains("span_id"));
    REQUIRE_FALSE(dd.contains("parent_span_id"));
    REQUIRE_FALSE(dd.contains("rule_psr"));
  }
  REQUIRE(event["context"] == nlohmann::json{{"foo", 42}});
}

TEST_CASE("dd_rum stop resource trace context precedence", "[unit][rum][c-api]") {
  const auto [provide_start, provide_stop, stop_parent] = GENERATE(
      Catch::Generators::table<bool, bool, bool>({
          {false, false, false},
          {true, false, false},
          {false, true, false},
          {false, true, true},
          {true, true, false},
          {true, true, true},
      })
  );
  const bool finish_with_error = GENERATE(false, true);
  const std::string_view overrides = GENERATE("none", "start", "stop", "both");
  CAPTURE(provide_start, provide_stop, stop_parent, finish_with_error, overrides);

  auto test = CoreTestHarness::Init();
  test.clock.FreezeAtMilliseconds(1700000000000);
  dd_core_t* core = CoreTestHarness::WrapForC(test);
  dd_rum_config_t* config =
      dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef");
  dd_rum_t* rum = dd_rum_init(core, config);
  dd_rum_config_destroy(config);
  REQUIRE(dd_core_start(core));
  dd_rum_start_view(rum, "view", "", nullptr);

  std::optional<dd_resource_trace_context> start_context{
      CoreTestHarness::CreateResourceTraceContext(
          "00112233445566778899aabbccddeeff", "123456789", "987654321", 0.5
      )
  };
  std::optional<dd_resource_trace_context> stop_context{
      CoreTestHarness::CreateResourceTraceContext(
          "ffeeddccbbaa99887766554433221100",
          "9876543210",
          stop_parent ? std::optional<std::string>{"11223344"} : std::nullopt,
          0.75
      )
  };

  auto expected = nlohmann::json::object();
  if (provide_stop) {
    expected = {
        {"trace_id", "ffeeddccbbaa99887766554433221100"},
        {"span_id", "9876543210"},
        {"rule_psr", 0.75}
    };
    if (stop_parent) expected["parent_span_id"] = "11223344";
  } else if (provide_start) {
    expected = {
        {"trace_id", "00112233445566778899aabbccddeeff"},
        {"span_id", "123456789"},
        {"parent_span_id", "987654321"},
        {"rule_psr", 0.5}
    };
  }

  dd_attribute_t start_attributes = dd_attribute_object(3);
  dd_attribute_t value = dd_attribute_int(42);
  dd_attribute_object_property_set(&start_attributes, "foo", &value);
  if (overrides == "start" || overrides == "both") {
    dd_attribute_set_string(&value, "feedface");
    dd_attribute_object_property_set(&start_attributes, "_dd.trace_id", &value);
    dd_attribute_set_string(&value, "111");
    dd_attribute_object_property_set(&start_attributes, "_dd.parent_span_id", &value);
    expected["trace_id"] = "feedface";
    expected["parent_span_id"] = "111";
  }
  dd_rum_start_resource_with_trace_context(
      rum,
      "resource",
      DD_RUM_RESOURCE_METHOD_GET,
      "https://example.com",
      &start_attributes,
      provide_start ? &*start_context : nullptr
  );
  dd_attribute_free(&start_attributes);
  start_context.reset();

  dd_attribute_t stop_attributes = dd_attribute_null();
  if (overrides == "stop" || overrides == "both") {
    stop_attributes = dd_attribute_object(4);
    dd_attribute_set_string(&value, "abcdef");
    dd_attribute_object_property_set(&stop_attributes, "_dd.trace_id", &value);
    dd_attribute_set_double(&value, 0.25);
    dd_attribute_object_property_set(&stop_attributes, "_dd.rule_psr", &value);
    expected["trace_id"] = "abcdef";
    expected["rule_psr"] = 0.25;
    if (overrides == "stop") {
      dd_attribute_set_string(&value, "456");
      dd_attribute_object_property_set(&stop_attributes, "_dd.span_id", &value);
      dd_attribute_set_string(&value, "789");
      dd_attribute_object_property_set(&stop_attributes, "_dd.parent_span_id", &value);
      expected["span_id"] = "456";
      expected["parent_span_id"] = "789";
    }
  }
  dd_attribute_free(&value);
  if (finish_with_error) {
    dd_rum_stop_resource_with_error_and_trace_context(
        rum,
        "resource",
        "failed",
        "",
        "",
        true,
        0,
        &stop_attributes,
        provide_stop ? &*stop_context : nullptr
    );
  } else {
    dd_rum_stop_resource_with_trace_context(
        rum,
        "resource",
        200,
        10,
        DD_RUM_RESOURCE_TYPE_FETCH,
        &stop_attributes,
        provide_stop ? &*stop_context : nullptr
    );
  }
  dd_attribute_free(&stop_attributes);
  stop_context.reset();
  dd_core_stop(core);
  const auto events = MergeNdjson(test.client.requests);
  dd_rum_destroy(rum);
  dd_core_destroy(core);

  const auto resources =
      filter_events(finish_with_error ? "error" : "resource", events);
  REQUIRE(resources.size() == 1);
  for (const auto* key : {"trace_id", "span_id", "parent_span_id", "rule_psr"}) {
    if (expected.contains(key)) {
      REQUIRE(resources[0]["_dd"][key] == expected[key]);
    } else {
      REQUIRE_FALSE(resources[0]["_dd"].contains(key));
    }
  }
  REQUIRE(resources[0]["context"] == nlohmann::json{{"foo", 42}});
}

TEST_CASE("dd_rum events", "[unit][rum][c-api]") {
  struct TestParams {
    std::string_view name;
    std::function<void(dd_rum_config_t*)> config_func;
    std::function<void(dd_rum_t*, MockClock&)> func;
    std::function<void(const nlohmann::json&)> assert_func;
  };
  std::vector<TestParams> tests = {

      // === Basic view event validation ===

      {"M send initial view event W new view is started",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock&) {
         // When we create a RUM view
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
       },
       [](const nlohmann::json& events) {
         // Then RUM produces exactly one view event
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 1);
         RequireEventMatch(events[0], DATADOG_RUM_EVENT_LITERAL(R"({
            "type": "view",
            "date": 1700000000000,
            "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
            "os": {
              "name": "MockOS",
              "version": "1.0.0",
              "build": "12345",
              "version_major": "1"
            },
            "device": {
              "type": "desktop",
              "name": "MockDevice",
              "model": "MockModel",
              "brand": "MockBrand",
              "architecture": "x86_64",
              "locale": "en-US",
              "time_zone": "UTC"
            },
            "application": {
              "id": "a991ca10-4004-4004-4004-beefbeefbeef"
            },
            "session": {
              "id": "${__NONZERO_UUID__}",
              "type": "user",
              "is_active": true
            },
            "view": {
              "id": "${__NONZERO_UUID__}",
              "url": "my-view",
              "name": "My View",
              "is_active": true,
              "time_spent": 0,
              "action": {"count": 0},
              "error": {"count": 0},
              "resource": {"count": 0}
            },
            "_dd": {
              "format_version": 2,
              "document_version": 0
            }
          })"));
       }},

      {"M send final view event W view is stopped",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and then later stop it
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         clock.Tick(std::chrono::seconds(15));
         dd_rum_stop_view(rum, "my-view", nullptr);
       },
       [](const nlohmann::json& events) {
         // Then RUM produces two events
         REQUIRE(events.size() == 2);
         // And the first describes the state of the view upon creation
         RequireEventMatch(events[0], DATADOG_RUM_EVENT_LITERAL(R"({
            "type": "view",
            "date": 1700000000000,
            "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
            "os": {
              "name": "MockOS",
              "version": "1.0.0",
              "build": "12345",
              "version_major": "1"
            },
            "device": {
              "type": "desktop",
              "name": "MockDevice",
              "model": "MockModel",
              "brand": "MockBrand",
              "architecture": "x86_64",
              "locale": "en-US",
              "time_zone": "UTC"
            },
            "application": {
              "id": "a991ca10-4004-4004-4004-beefbeefbeef"
            },
            "session": {
              "id": "${__NONZERO_UUID__}",
              "type": "user",
              "is_active": true
            },
            "view": {
              "id": "${__NONZERO_UUID__}",
              "url": "my-view",
              "name": "My View",
              "is_active": true,
              "time_spent": 0,
              "action": {"count": 0},
              "error": {"count": 0},
              "resource": {"count": 0}
            },
            "_dd": {
              "format_version": 2,
              "document_version": 0
            }
          })"));
         // And the second describes the state of the view at its end, with 'is_active'
         // false, 'time_spent' reflecting the passage of 15 seconds, and
         // '_dd.document_version' incremented; while 'date' remains stable
         RequireEventMatch(events[1], DATADOG_RUM_EVENT_LITERAL(R"({
            "type": "view",
            "date": 1700000000000,
            "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
            "os": {
              "name": "MockOS",
              "version": "1.0.0",
              "build": "12345",
              "version_major": "1"
            },
            "device": {
              "type": "desktop",
              "name": "MockDevice",
              "model": "MockModel",
              "brand": "MockBrand",
              "architecture": "x86_64",
              "locale": "en-US",
              "time_zone": "UTC"
            },
            "application": {
              "id": "a991ca10-4004-4004-4004-beefbeefbeef"
            },
            "session": {
              "id": "${__NONZERO_UUID__}",
              "type": "user",
              "is_active": true
            },
            "view": {
              "id": "${__NONZERO_UUID__}",
              "url": "my-view",
              "name": "My View",
              "is_active": false,
              "time_spent": 15000000000,
              "action": {"count": 0},
              "error": {"count": 0},
              "resource": {"count": 0}
            },
            "_dd": {
              "format_version": 2,
              "document_version": 1
            }
          })"));
         // And the session and view IDs are identical between those two events
         REQUIRE(events[0]["session"]["id"] == events[1]["session"]["id"]);
         REQUIRE(events[0]["view"]["id"] == events[1]["view"]["id"]);
       }},

      {"M send final view event with session.is_active false W session is stopped",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and then later stop the session
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         clock.Tick(std::chrono::seconds(15));
         dd_rum_stop_session(rum);
       },
       [](const nlohmann::json& events) {
         // Then RUM produces two view events
         REQUIRE(events.size() == 2);

         // The first reflects the still-active session
         REQUIRE(events[0]["session"]["is_active"] == true);

         // And the second, final view event reflects that the session was stopped
         REQUIRE(events[1]["session"]["is_active"] == false);
         REQUIRE(events[0]["session"]["id"] == events[1]["session"]["id"]);
       }},

      {"M send final + initial event W new view replaces previous view",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and then later replace it with a different view
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         clock.Tick(std::chrono::seconds(15));
         dd_rum_start_view(rum, "my-other-view", "My Other View", nullptr);
       },
       [](const nlohmann::json& events) {
         // Then RUM produces three events: a start and stop for 'my-view', and a start
         // for 'my-other-view'
         REQUIRE(events.size() == 3);
         REQUIRE(events[0]["type"] == "view");
         REQUIRE(events[1]["type"] == "view");
         REQUIRE(events[2]["type"] == "view");

         // All three events belong to the same session
         REQUIRE(events[0]["session"]["id"] == events[1]["session"]["id"]);
         REQUIRE(events[0]["session"]["id"] == events[2]["session"]["id"]);

         // The first two events are for the same view
         REQUIRE(events[0]["view"]["id"] == events[1]["view"]["id"]);

         // The last event represents the start of a distinct view
         REQUIRE(events[0]["view"]["id"] != events[2]["view"]["id"]);
       }},

      {"M send 200 view events W 100 views are started and stopped",
       [](dd_rum_config_t*) {
         // Given a RUM config with the default sample rate of 100%
       },
       [](dd_rum_t* rum, MockClock&) {
         // When we start and stop 100 views
         for (int i = 0; i < 100; i++) {
           std::string view_key = "view-" + std::to_string(i);
           dd_rum_start_view(rum, view_key.c_str(), "", nullptr);
           dd_rum_stop_view(rum, view_key.c_str(), nullptr);
         }
       },
       [](const nlohmann::json& events) {
         // Then RUM sends exactly 200 view events: a start and a stop for each
         REQUIRE(events.size() == 200);
       }},

      // === Session sampling ===

      {"M send roughly 2/3 of view events W session sample rate is 66%",
       [](dd_rum_config_t* config) {
         // Given a RUM config with a 66% session sample rate
         dd_rum_config_set_session_sample_rate(config, 66.0f);
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create 1000 views, using StopSession (which will emit a final view
         // event) to ensure that we create an independent session for each view
         for (int i = 0; i < 1000; i++) {
           std::string view_key = "view-" + std::to_string(i);
           dd_rum_start_view(rum, view_key.c_str(), "", nullptr);
           clock.Tick(std::chrono::seconds(1));
           dd_rum_stop_session(rum);
         }
       },
       [](const nlohmann::json& events) {
         // Then RUM produces roughly 1320 events: 2 for each sampled session, with
         // approximately 660 sessions sampled
         REQUIRE(events.size() > 1320 - 200);
         REQUIRE(events.size() < 1320 + 200);
       }},

      // === Inclusion of view attributes via StartView/StopView ===

      {"M include view attributes in view event W set via dd_rum_start_view",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock&) {
         // When we start a new view with {"foo":100}
         dd_attribute_t start_view_attributes = dd_attribute_object(4);
         dd_attribute_t int_100 = dd_attribute_int(100);
         dd_attribute_object_property_set(&start_view_attributes, "foo", &int_100);
         dd_attribute_free(&int_100);
         dd_rum_start_view(rum, "my-view", "My View", &start_view_attributes);
         dd_attribute_free(&start_view_attributes);
       },
       [](const nlohmann::json& events) {
         // Then our initial view event should have {"foo":100}
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 1);
         REQUIRE(events[0]["context"] == nlohmann::json{{"foo", 100}});
       }},

      {"M isolate view attributes to target view W dd_rum_start_view starts new view",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock& clock) {
         // When we start a new view "my-view" with {"foo":100}
         dd_attribute_t my_view_attributes = dd_attribute_object(4);
         dd_attribute_t int_100 = dd_attribute_int(100);
         dd_attribute_object_property_set(&my_view_attributes, "foo", &int_100);
         dd_attribute_free(&int_100);
         dd_rum_start_view(rum, "my-view", "My View", &my_view_attributes);
         dd_attribute_free(&my_view_attributes);

         // And 15 seconds passes
         clock.Tick(std::chrono::seconds(15));

         // And we start another view "other-view" with {"bar":200}
         dd_attribute_t other_view_attributes = dd_attribute_object(4);
         dd_attribute_t int_200 = dd_attribute_int(200);
         dd_attribute_object_property_set(&other_view_attributes, "bar", &int_200);
         dd_attribute_free(&int_200);
         dd_rum_start_view(rum, "other-view", "Other View", &other_view_attributes);
         dd_attribute_free(&other_view_attributes);
       },
       [](const nlohmann::json& events) {
         // Then 'my-view' is started and stopped, producing view events both times, and
         // 'other-view' produces a single event on creation
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 3);
         REQUIRE(events[0]["view"]["url"] == "my-view");
         REQUIRE(events[0]["view"]["is_active"] == true);
         REQUIRE(events[1]["view"]["url"] == "my-view");
         REQUIRE(events[1]["view"]["is_active"] == false);
         REQUIRE(events[2]["view"]["url"] == "other-view");
         REQUIRE(events[2]["view"]["is_active"] == true);

         // And both events for 'my-view' have {"foo":100}: they do _not_ adopt the
         // attributes in the second StartView command, as those values are intended for
         // another view
         REQUIRE(events[0]["context"] == nlohmann::json{{"foo", 100}});
         REQUIRE(events[1]["context"] == nlohmann::json{{"foo", 100}});

         // And the event for 'other-view' has {"bar":200}: prior attributes were
         // targeted only to the previous view
         REQUIRE(events[2]["context"] == nlohmann::json{{"bar", 200}});
       }},

      {"M isolate view attributes to target view W dd_rum_start_view starts new view "
       "{with identical key}",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock& clock) {
         // When we start a new view "my-view" with {"foo":100}
         dd_attribute_t my_view_attributes = dd_attribute_object(4);
         dd_attribute_t int_100 = dd_attribute_int(100);
         dd_attribute_object_property_set(&my_view_attributes, "foo", &int_100);
         dd_attribute_free(&int_100);
         dd_rum_start_view(rum, "my-view", "My View", &my_view_attributes);
         dd_attribute_free(&my_view_attributes);

         // And 15 seconds passes
         clock.Tick(std::chrono::seconds(15));

         // And we start another view, also using the key "my-view", with {"bar":200}
         dd_attribute_t my_view_2_attributes = dd_attribute_object(4);
         dd_attribute_t int_200 = dd_attribute_int(200);
         dd_attribute_object_property_set(&my_view_2_attributes, "bar", &int_200);
         dd_attribute_free(&int_200);
         dd_rum_start_view(rum, "my-view", "My View", &my_view_2_attributes);
         dd_attribute_free(&my_view_2_attributes);
       },
       [](const nlohmann::json& events) {
         // Then we still have two distinct views, both labeled 'my-view': the first one
         // starts and ends, and the second one starts
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 3);
         REQUIRE(events[0]["view"]["url"] == "my-view");
         REQUIRE(events[0]["view"]["is_active"] == true);
         REQUIRE(events[1]["view"]["url"] == "my-view");
         REQUIRE(events[1]["view"]["is_active"] == false);
         REQUIRE(events[2]["view"]["url"] == "my-view");
         REQUIRE(events[2]["view"]["id"] != events[0]["view"]["id"]);
         REQUIRE(events[2]["view"]["is_active"] == true);

         // And both events for the first 'my-view' have {"foo":100}: they do _not_
         // adopt the attributes in the second StartView command, regardless of the fact
         // that the target view key is identical: the second StartView command still
         // targets an entirely separate view
         REQUIRE(events[0]["context"] == nlohmann::json{{"foo", 100}});
         REQUIRE(events[1]["context"] == nlohmann::json{{"foo", 100}});

         // And the second 'my-view' has {"bar":200}: view-level attributes are limited
         // to the lifetime of a single view scope; they are _not_ stored persistently
         // and reused for later views with the same key
         REQUIRE(events[2]["context"] == nlohmann::json{{"bar", 200}});
       }},

      {"M include view attributes in view event W set via dd_rum_stop_view",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock& clock) {
         // When we start a new view with {"foo":100,"bar":200}
         dd_attribute_t start_view_attributes = dd_attribute_object(4);
         dd_attribute_t int_100 = dd_attribute_int(100);
         dd_attribute_t int_200 = dd_attribute_int(200);
         dd_attribute_object_property_set(&start_view_attributes, "foo", &int_100);
         dd_attribute_object_property_set(&start_view_attributes, "bar", &int_200);
         dd_attribute_free(&int_100);
         dd_attribute_free(&int_200);
         dd_rum_start_view(rum, "my-view", "My View", &start_view_attributes);
         dd_attribute_free(&start_view_attributes);

         // And 15 seconds passes
         clock.Tick(std::chrono::seconds(15));

         // And we issue a StopView call for that same view, with {"bar":300,"baz":400}
         dd_attribute_t stop_view_attributes = dd_attribute_object(4);
         dd_attribute_t int_300 = dd_attribute_int(300);
         dd_attribute_t int_400 = dd_attribute_int(400);
         dd_attribute_object_property_set(&stop_view_attributes, "bar", &int_300);
         dd_attribute_object_property_set(&stop_view_attributes, "baz", &int_400);
         dd_attribute_free(&int_300);
         dd_attribute_free(&int_400);
         dd_rum_stop_view(rum, "my-view", &stop_view_attributes);
         dd_attribute_free(&stop_view_attributes);
       },
       [](const nlohmann::json& events) {
         // Then our view has two events, one for start and one for stop
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 2);
         REQUIRE(events[0]["view"]["is_active"] == true);
         REQUIRE(events[1]["view"]["is_active"] == false);

         // And the first event reflects the attributes that were applied to the view at
         // its birth: {"foo":100,"bar":200}
         REQUIRE(events[0]["context"] == nlohmann::json{{"foo", 100}, {"bar", 200}});

         // And the second event has {"foo":100,"bar":300,"baz":400}, since attributes
         // supplied on StopView are merged into the existing set of view-level
         // attributes
         REQUIRE(
             events[1]["context"] ==
             nlohmann::json{{"foo", 100}, {"bar", 300}, {"baz", 400}}
         );
       }},

      // === Inclusion of view attributes via AddViewAtribute/RemoveViewAttribute ===

      {"M include view attributes in view event W set via dd_rum_add_view_attribute",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock& clock) {
         // When we start a new view with no attributes
         dd_rum_start_view(rum, "my-view", "My View", nullptr);

         // And we then set {"foo":100} on the view after its creation
         dd_attribute_t int_100 = dd_attribute_int(100);
         dd_rum_add_view_attribute(rum, "foo", &int_100);
         dd_attribute_free(&int_100);

         // And 15 seconds passes
         clock.Tick(std::chrono::seconds(15));

         // And we issue a StopView call to produce another view event
         dd_rum_stop_view(rum, "my-view", nullptr);
       },
       [](const nlohmann::json& events) {
         // Then we get two view events, one at start and one at stop
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 2);

         // And the first has no user attributes since it occured before our call
         REQUIRE(!events[0].contains("context"));

         // And the second has {"foo":100} since it occurred after our call
         REQUIRE(events[1].contains("context"));
         REQUIRE(events[1]["context"] == nlohmann::json{{"foo", 100}});
       }},

      {"M modify existing view attribute value W dd_rum_add_view_attribute called for "
       "existing attribute",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock& clock) {
         // When we start a new view with no attributes
         dd_rum_start_view(rum, "my-view", "My View", nullptr);

         // And we then set {"foo":100} on the view after its creation
         dd_attribute_t int_100 = dd_attribute_int(100);
         dd_rum_add_view_attribute(rum, "foo", &int_100);
         dd_attribute_free(&int_100);

         // And we then set {"foo":200} immediately thereafter
         dd_attribute_t int_200 = dd_attribute_int(200);
         dd_rum_add_view_attribute(rum, "foo", &int_200);
         dd_attribute_free(&int_200);

         // And we stop the view 15 seconds later
         clock.Tick(std::chrono::seconds(15));
         dd_rum_stop_view(rum, "my-view", nullptr);
       },
       [](const nlohmann::json& events) {
         // Then our final view event has {"foo":200}
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 2);
         REQUIRE(events[1]["context"] == nlohmann::json{{"foo", 200}});
       }},

      {"M remove existing view attribute value W dd_rum_remove_view_attribute called "
       "for existing attribute",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock& clock) {
         // When we start a new view with no attributes
         dd_rum_start_view(rum, "my-view", "My View", nullptr);

         // And we then set {"foo":100,"bar":200} on the view after its creation
         dd_attribute_t int_100 = dd_attribute_int(100);
         dd_attribute_t int_200 = dd_attribute_int(200);
         dd_rum_add_view_attribute(rum, "foo", &int_100);
         dd_rum_add_view_attribute(rum, "bar", &int_200);
         dd_attribute_free(&int_100);
         dd_attribute_free(&int_200);

         // And we then delete "foo" immediately thereafter
         dd_rum_remove_view_attribute(rum, "foo");

         // And we stop the view 15 seconds later
         clock.Tick(std::chrono::seconds(15));
         dd_rum_stop_view(rum, "my-view", nullptr);
       },
       [](const nlohmann::json& events) {
         // Then our final view event has {"bar":200}
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 2);
         REQUIRE(events[1]["context"] == nlohmann::json{{"bar", 200}});
       }},

      {"M do nothing W dd_rum_remove_view_attribute called for nonexistent attribute",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock& clock) {
         // When we start a new view with no attributes
         dd_rum_start_view(rum, "my-view", "My View", nullptr);

         // And we then attempt to delete an attribute called "foo", which doens't exist
         dd_rum_remove_view_attribute(rum, "foo");

         // And we stop the view 15 seconds later
         clock.Tick(std::chrono::seconds(15));
         dd_rum_stop_view(rum, "my-view", nullptr);
       },
       [](const nlohmann::json& events) {
         // Then our final view event has no user attributes
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 2);
         REQUIRE(!events[1].contains("context"));
       }},

      {"M mutate view attributes W start/attr/stop funcs are called successively",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock& clock) {
         dd_attribute_t int_val = dd_attribute_int(0);

         // When we start a new view with {"able":1,"baker":2,"charlie":3,"dog":4}
         dd_attribute_t start_view_obj = dd_attribute_object(4);
         dd_attribute_set_int(&int_val, 1);
         dd_attribute_object_property_set(&start_view_obj, "able", &int_val);
         dd_attribute_set_int(&int_val, 2);
         dd_attribute_object_property_set(&start_view_obj, "baker", &int_val);
         dd_attribute_set_int(&int_val, 3);
         dd_attribute_object_property_set(&start_view_obj, "charlie", &int_val);
         dd_attribute_set_int(&int_val, 4);
         dd_attribute_object_property_set(&start_view_obj, "dog", &int_val);
         dd_rum_start_view(rum, "my-view", "My View", &start_view_obj);
         dd_attribute_free(&start_view_obj);

         // And we then delete "baker" and set {"charlie":"modified"} and {"dog":444}
         dd_rum_remove_view_attribute(rum, "baker");
         dd_attribute_t str_modified = dd_attribute_string("modified");
         dd_rum_add_view_attribute(rum, "charlie", &str_modified);
         dd_attribute_free(&str_modified);
         dd_attribute_set_int(&int_val, 444);
         dd_rum_add_view_attribute(rum, "dog", &int_val);

         // And 15 seconds passes
         clock.Tick(std::chrono::seconds(15));

         // And we then stop the view, supplying {"dog":98,"easy":99}
         dd_attribute_t stop_view_obj = dd_attribute_object(2);
         dd_attribute_set_int(&int_val, 98);
         dd_attribute_object_property_set(&stop_view_obj, "dog", &int_val);
         dd_attribute_set_int(&int_val, 99);
         dd_attribute_object_property_set(&stop_view_obj, "easy", &int_val);
         dd_rum_stop_view(rum, "my-view", &stop_view_obj);
         dd_attribute_free(&stop_view_obj);

         // Cleanup
         dd_attribute_free(&int_val);
       },
       [](const nlohmann::json& events) {
         // Then we get two view events, one at start and one at stop
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 2);

         // And the first has {"able":1,"baker":2,"charlie":3,"dog":4}, reflecting our
         // initial set of attributes at view creation
         REQUIRE(
             events[0]["context"] ==
             nlohmann::json{{"able", 1}, {"baker", 2}, {"charlie", 3}, {"dog", 4}}
         );

         // And the second has {"able":1,"charlie":"modified","dog:98,"easy":99},
         // reflecting the deletion of baker, the modification of charlie, the final
         // prevailing value of dog, and the addition of easy
         REQUIRE(
             events[1]["context"] ==
             nlohmann::json{
                 {"able", 1}, {"charlie", "modified"}, {"dog", 98}, {"easy", 99}
             }
         );
       }},

      // === Inclusion of global attributes; merging of global and view attributes ===

      {"M include global attributes in view events W dd_rum_add_attribute called",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock&) {
         // When we add a global attribute {"x":"hello"}
         dd_attribute_t str_hello = dd_attribute_string("hello");
         dd_rum_add_attribute(rum, "x", &str_hello);
         dd_attribute_free(&str_hello);

         // And we start a new view with {"foo":100}
         dd_attribute_t start_view_attributes = dd_attribute_object(4);
         dd_attribute_t int_100 = dd_attribute_int(100);
         dd_attribute_object_property_set(&start_view_attributes, "foo", &int_100);
         dd_attribute_free(&int_100);
         dd_rum_start_view(rum, "my-view", "My View", &start_view_attributes);
         dd_attribute_free(&start_view_attributes);
       },
       [](const nlohmann::json& events) {
         // Then our initial view event should have {"x":"hello","foo":100}
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 1);
         REQUIRE(events[0]["context"] == nlohmann::json{{"x", "hello"}, {"foo", 100}});
       }},

      {"M modify global attribute value W dd_rum_add_attribute called for existing "
       "attribute",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock& clock) {
         // When we add a global attribute {"x":"hello"}
         dd_attribute_t str_hello = dd_attribute_string("hello");
         dd_rum_add_attribute(rum, "x", &str_hello);
         dd_attribute_free(&str_hello);

         // And we start a new view with {"foo":100}
         dd_attribute_t start_view_attributes = dd_attribute_object(4);
         dd_attribute_t int_100 = dd_attribute_int(100);
         dd_attribute_object_property_set(&start_view_attributes, "foo", &int_100);
         dd_attribute_free(&int_100);
         dd_rum_start_view(rum, "my-view", "My View", &start_view_attributes);
         dd_attribute_free(&start_view_attributes);

         // And we update our global attribute to {"x":"world"}
         dd_attribute_t str_world = dd_attribute_string("world");
         dd_rum_add_attribute(rum, "x", &str_world);
         dd_attribute_free(&str_world);

         // And we stop the view 15 seconds later
         clock.Tick(std::chrono::seconds(15));
         dd_rum_stop_view(rum, "my-view", nullptr);
       },
       [](const nlohmann::json& events) {
         // Then we get two view events
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 2);

         // And the first has {"x":"hello","foo":100}
         REQUIRE(events[0]["context"] == nlohmann::json{{"x", "hello"}, {"foo", 100}});

         // And the last has {"x":"world","foo":100}
         REQUIRE(events[1]["context"] == nlohmann::json{{"x", "world"}, {"foo", 100}});
       }},

      {"M remove global attribute value W dd_rum_remove_attribute called for existing "
       "attribute",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock& clock) {
         // When we set global attributes {"x":"hello","y":"world"}
         dd_attribute_t str_hello = dd_attribute_string("hello");
         dd_attribute_t str_world = dd_attribute_string("world");
         dd_rum_add_attribute(rum, "x", &str_hello);
         dd_rum_add_attribute(rum, "y", &str_world);
         dd_attribute_free(&str_hello);
         dd_attribute_free(&str_world);

         // And we start a new view with {"foo":100}
         dd_attribute_t start_view_attributes = dd_attribute_object(4);
         dd_attribute_t int_100 = dd_attribute_int(100);
         dd_attribute_object_property_set(&start_view_attributes, "foo", &int_100);
         dd_attribute_free(&int_100);
         dd_rum_start_view(rum, "my-view", "My View", &start_view_attributes);
         dd_attribute_free(&start_view_attributes);

         // And we then delete the global attribute "x"
         dd_rum_remove_attribute(rum, "x");

         // And we stop the view 15 seconds later
         clock.Tick(std::chrono::seconds(15));
         dd_rum_stop_view(rum, "my-view", nullptr);
       },
       [](const nlohmann::json& events) {
         // Then we get two view events
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 2);

         // And the first has {"x":"hello","y":"world","foo":100}
         REQUIRE(
             events[0]["context"] ==
             nlohmann::json{{"x", "hello"}, {"y", "world"}, {"foo", 100}}
         );

         // And the last has {"y":"world","foo":100}
         REQUIRE(events[1]["context"] == nlohmann::json{{"y", "world"}, {"foo", 100}});
       }},

      {"M do nothing W dd_rum_remove_attribute called for nonexistent attribute",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock&) {
         // When we attempt to remove a global attribute that doesn't exist
         dd_rum_remove_attribute(rum, "foo");
       },
       [](const nlohmann::json& events) {
         // Then nothing happens
         REQUIRE(events.is_null());
       }},

      {"M merge view attributes into global attributes",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock& clock) {
         dd_attribute_t int_val = dd_attribute_int(0);

         // When we add global attributes {"alpha":1,"bravo":2,"charlie":3}
         dd_attribute_set_int(&int_val, 1);
         dd_rum_add_attribute(rum, "alpha", &int_val);
         dd_attribute_set_int(&int_val, 2);
         dd_rum_add_attribute(rum, "bravo", &int_val);
         dd_attribute_set_int(&int_val, 3);
         dd_rum_add_attribute(rum, "charlie", &int_val);

         // And we start a new view with {"able":100,"baker":200,"charlie":300}
         dd_attribute_t start_view_obj = dd_attribute_object(3);
         dd_attribute_set_int(&int_val, 100);
         dd_attribute_object_property_set(&start_view_obj, "able", &int_val);
         dd_attribute_set_int(&int_val, 200);
         dd_attribute_object_property_set(&start_view_obj, "baker", &int_val);
         dd_attribute_set_int(&int_val, 300);
         dd_attribute_object_property_set(&start_view_obj, "charlie", &int_val);
         dd_rum_start_view(rum, "my-view", "My View", &start_view_obj);
         dd_attribute_free(&start_view_obj);

         // And we then remove the global "alpha"
         dd_rum_remove_attribute(rum, "alpha");

         // And we update the global "bravo" to "modified"
         dd_attribute_t str_modified = dd_attribute_string("modified");
         dd_rum_add_attribute(rum, "bravo", &str_modified);
         dd_attribute_free(&str_modified);

         // And we remove the view-level "charlie"
         dd_rum_remove_view_attribute(rum, "charlie");

         // And we stop the view 15 seconds later
         clock.Tick(std::chrono::seconds(15));
         dd_rum_stop_view(rum, "my-view", nullptr);

         // Cleanup
         dd_attribute_free(&int_val);
       },
       [](const nlohmann::json& events) {
         // Then we get two view events
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 2);

         // And the first has {"alpha":1,"bravo":2,"able":100,"baker":200,"charlie":300}
         REQUIRE(
             events[0]["context"] == nlohmann::json{
                                         {"alpha", 1},
                                         {"bravo", 2},
                                         {"able", 100},
                                         {"baker", 200},
                                         {"charlie", 300}
                                     }
         );

         // And the last has {"bravo":"modified","able":100,"baker":200,"charlie":3},
         // reflecting the deletion of alpha, the mutation of bravo, and the return to
         // the global value of charlie after the deletion of the view-level attribute
         // that was shadowing it
         REQUIRE(
             events[1]["context"] ==
             nlohmann::json{
                 {"bravo", "modified"}, {"able", 100}, {"baker", 200}, {"charlie", 3}
             }
         );
       }},

      // === Freezing of attribute values upon view inactivity ===

      {"M freeze attribute values W view is stopped while scope remains open due to "
       "pending resources",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock& clock) {
         dd_attribute_t int_val = dd_attribute_int(0);

         // When we set global attributes {"alpha":1,"bravo":2,"charlie":3}
         dd_attribute_set_int(&int_val, 1);
         dd_rum_add_attribute(rum, "alpha", &int_val);
         dd_attribute_set_int(&int_val, 2);
         dd_rum_add_attribute(rum, "bravo", &int_val);
         dd_attribute_set_int(&int_val, 3);
         dd_rum_add_attribute(rum, "charlie", &int_val);

         // And we start a view with {"able":100,"baker":200,"charlie":300}
         dd_attribute_t start_view_obj = dd_attribute_object(3);
         dd_attribute_set_int(&int_val, 100);
         dd_attribute_object_property_set(&start_view_obj, "able", &int_val);
         dd_attribute_set_int(&int_val, 200);
         dd_attribute_object_property_set(&start_view_obj, "baker", &int_val);
         dd_attribute_set_int(&int_val, 300);
         dd_attribute_object_property_set(&start_view_obj, "charlie", &int_val);
         dd_rum_start_view(rum, "my-view", "My View", &start_view_obj);
         dd_attribute_free(&start_view_obj);

         // And we start a resource within the active view
         dd_rum_start_resource(
             rum,
             "get-profile-123",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/123",
             NULL
         );

         // And 15 seconds later, we create a new view with the same key, thereby
         // stopping the original view while it still has pending resources
         clock.Tick(std::chrono::seconds(15));
         dd_rum_start_view(rum, "my-view", "My View", nullptr);

         // And we modify global attributes after the original view has stopped,
         // deleting "alpha" and adding {"delta":4}
         dd_rum_remove_attribute(rum, "alpha");
         dd_attribute_set_int(&int_val, 4);
         dd_rum_add_attribute(rum, "delta", &int_val);

         // And we attempt to modify view attributes after the view has stopped, trying
         // to delete "able" and trying to add {"dog":400}
         dd_rum_remove_view_attribute(rum, "able");
         dd_attribute_set_int(&int_val, 400);
         dd_rum_add_view_attribute(rum, "dog", &int_val);

         // And 1 second later, we stop the resource, allowing our original view scope
         // to close
         clock.Tick(std::chrono::seconds(1));
         dd_rum_stop_resource(
             rum, "get-profile-123", 200, 12345, DD_RUM_RESOURCE_TYPE_XHR, NULL
         );

         // And finally, 5 seconds after that, we close the new view
         clock.Tick(std::chrono::seconds(5));
         dd_rum_stop_view(rum, "my-view", nullptr);

         // Cleanup
         dd_attribute_free(&int_val);
       },
       [](const nlohmann::json& events) {
         // Then we get the following sequence of RUM events:
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 6);

         // - At T+0: a `view` with:
         //   - _dd.document_version: 0
         //   - view.is_active: true
         //   - context: {"alpha":1,"bravo":2,"able":100,"baker":200,"charlie":300}
         REQUIRE(events[0]["type"] == "view");
         REQUIRE(events[0]["_dd"]["document_version"] == 0);
         REQUIRE(events[0]["view"]["is_active"] == true);
         REQUIRE(
             events[0]["context"] == nlohmann::json{
                                         {"alpha", 1},
                                         {"bravo", 2},
                                         {"able", 100},
                                         {"baker", 200},
                                         {"charlie", 300}
                                     }
         );
         const std::string& first_view_id_str =
             events[0]["view"]["id"].get_ref<const std::string&>();

         // - At T+15: a `view` with:
         //   - view.id: <same as previous event>
         //   - _dd.document_version: 1
         //   - view.is_active: true
         //   - context: {"alpha":1,"bravo":2,"able":100,"baker":200,"charlie":300}
         REQUIRE(events[1]["type"] == "view");
         REQUIRE(events[1]["view"]["id"] == first_view_id_str);
         REQUIRE(events[1]["_dd"]["document_version"] == 1);
         REQUIRE(events[1]["view"]["is_active"] == true);
         REQUIRE(events[1]["context"] == events[0]["context"]);

         // - At T+15: a `view` with:
         //   - view.id: <different from prior view events>
         //   - _dd.document_version: 0
         //   - view.is_active: true
         //   - context: {"alpha":1,"bravo":2,"charlie":3}
         REQUIRE(events[2]["type"] == "view");
         REQUIRE(events[2]["view"]["id"] != first_view_id_str);
         REQUIRE(events[2]["_dd"]["document_version"] == 0);
         REQUIRE(events[2]["view"]["is_active"] == true);
         REQUIRE(
             events[2]["context"] ==
             nlohmann::json{{"alpha", 1}, {"bravo", 2}, {"charlie", 3}}
         );
         const std::string& second_view_id_str =
             events[2]["view"]["id"].get_ref<const std::string&>();

         // - At T+16: a `resource` recording successful completion, with:
         //   - view.id: <matching first view>
         //   - context: {"alpha":1,"bravo":2,"able":100,"baker":200,"charlie":300}
         REQUIRE(events[3]["type"] == "resource");
         REQUIRE(events[3]["view"]["id"] == first_view_id_str);
         REQUIRE(events[3]["resource"]["method"] == "GET");
         REQUIRE(
             events[3]["resource"]["url"] ==
             "https://my-cool-website.biz/api/profile/123"
         );
         REQUIRE(events[3]["resource"]["duration"] == 16000000000);
         REQUIRE(events[3]["resource"]["type"] == "xhr");
         REQUIRE(events[3]["resource"]["status_code"] == 200);

         // - At T+16: a `view` with:
         //   - view.id: <matching first view>
         //   - _dd.document_version: 2
         //   - view.is_active: false
         //   - view.resource.count: 1
         //   - context: {"alpha":1,"bravo":2,"able":100,"baker":200,"charlie":300}
         REQUIRE(events[4]["type"] == "view");
         REQUIRE(events[4]["view"]["id"] == first_view_id_str);
         REQUIRE(events[4]["_dd"]["document_version"] == 2);
         REQUIRE(events[4]["view"]["is_active"] == false);
         REQUIRE(events[4]["view"]["resource"]["count"] == 1);
         REQUIRE(events[4]["context"] == events[0]["context"]);

         // - At T+21: a `view` with:
         //   - view.id: <matching second view>
         //   - _dd.document_version: 1
         //   - view.is_active: false
         //   - context: {"bravo":2,"charlie":3,"delta":4,"dog":400}
         REQUIRE(events[5]["type"] == "view");
         REQUIRE(events[5]["view"]["id"] == second_view_id_str);
         REQUIRE(events[5]["_dd"]["document_version"] == 1);
         REQUIRE(events[5]["view"]["is_active"] == false);
         REQUIRE(
             events[5]["context"] ==
             nlohmann::json{{"bravo", 2}, {"charlie", 3}, {"delta", 4}, {"dog", 400}}
         );
       }},

      // === Retention of view attributes on session refresh ===

      {"M retain view attributes W last-active view is recreated after session refresh",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock& clock) {
         dd_attribute_t int_val = dd_attribute_int(0);

         // When we set global attributes {"bravo":2,"charlie":3}
         dd_attribute_set_int(&int_val, 2);
         dd_rum_add_attribute(rum, "bravo", &int_val);
         dd_attribute_set_int(&int_val, 3);
         dd_rum_add_attribute(rum, "charlie", &int_val);

         // And we start a view with {"baker":200,"charlie":300}
         dd_attribute_t start_view_obj = dd_attribute_object(3);
         dd_attribute_set_int(&int_val, 200);
         dd_attribute_object_property_set(&start_view_obj, "baker", &int_val);
         dd_attribute_set_int(&int_val, 300);
         dd_attribute_object_property_set(&start_view_obj, "charlie", &int_val);
         dd_rum_start_view(rum, "my-view", "My View", &start_view_obj);
         dd_attribute_free(&start_view_obj);

         // And we allow 30 minutes to pass without user activity, such that on the next
         // user action we record, the initial session will be considered expired and a
         // new session will be created to replace it, with our original view being
         // recreated in that new session
         clock.Tick(std::chrono::minutes(30));

         // And we subsequently record a user interaction to trigger session refresh and
         // view transfer, making it a discrete custom attribute so it'll send an event
         // immediately, and providing {"baker":22,"dog":44} as action attributes
         dd_attribute_t add_action_obj = dd_attribute_object(2);
         dd_attribute_set_int(&int_val, 22);
         dd_attribute_object_property_set(&add_action_obj, "baker", &int_val);
         dd_attribute_set_int(&int_val, 44);
         dd_attribute_object_property_set(&add_action_obj, "dog", &int_val);
         dd_rum_add_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, "instant!", &add_action_obj);
         dd_attribute_free(&add_action_obj);

         // Cleanup
         dd_attribute_free(&int_val);
       },
       [](const nlohmann::json& events) {
         // Then we get the following sequence of RUM events:
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 4);
         // - At T+0: a `view` with:
         //   - _dd.document_version: 0
         //   - view.is_active: true
         //   - view.name: "My View"
         //   - context: {"bravo":2,"baker":200,"charlie":300}
         REQUIRE(events[0]["type"] == "view");
         REQUIRE(events[0]["_dd"]["document_version"] == 0);
         REQUIRE(events[0]["view"]["is_active"] == true);
         REQUIRE(events[0]["view"]["name"] == "My View");
         REQUIRE(
             events[0]["context"] ==
             nlohmann::json{{"bravo", 2}, {"baker", 200}, {"charlie", 300}}
         );
         // - At T+1800: a `view` with:
         //   - _dd.document_version: 0
         //   - session.id: <distinct from the session.id value in the preceding event>
         //   - view.id: <distinct from the view.id value in the preceding event>
         //   - view.is_active: true
         //   - view.name: "My View"
         //   - context: {"bravo":2,"baker":200,"charlie":300}
         // TODO(RUM-12546): After view event deduplication, this event will be omitted
         REQUIRE(events[1]["type"] == "view");
         REQUIRE(events[1]["_dd"]["document_version"] == 0);
         REQUIRE(events[1]["session"]["id"] != events[0]["session"]["id"]);
         REQUIRE(events[1]["view"]["id"] != events[0]["view"]["id"]);
         REQUIRE(events[1]["view"]["is_active"] == true);
         REQUIRE(events[1]["view"]["action"]["count"] == 0);
         REQUIRE(events[1]["view"]["name"] == "My View");
         REQUIRE(
             events[1]["context"] ==
             nlohmann::json{{"bravo", 2}, {"baker", 200}, {"charlie", 300}}
         );
         // - At T+1800: an `action` with:
         //   - session.id: <equal to the session.id value in the latest view event>
         //   - view.id: <equal to the view.id value in the latest view event>
         //   - context: {"bravo":2,"baker":22,"charlie":300,"dog":44}
         REQUIRE(events[2]["type"] == "action");
         REQUIRE(events[2]["session"]["id"] == events[1]["session"]["id"]);
         REQUIRE(events[2]["view"]["id"] == events[1]["view"]["id"]);
         REQUIRE(
             events[2]["context"] ==
             nlohmann::json{{"bravo", 2}, {"baker", 22}, {"charlie", 300}, {"dog", 44}}
         );
         // - At T+1800: a duplicate `view` event with an incremented view.action.count
         // TODO(RUM-12546): After view event deduplication, this will be the only event
         // for the second view
         REQUIRE(events[3]["type"] == "view");
         REQUIRE(events[3]["view"]["action"]["count"] == 1);
         REQUIRE(events[3]["view"]["id"] == events[1]["view"]["id"]);
       }},

      // === Actions (continuous: start_action(), stop_action()) ===

      // === Feature flags ===

      {"M send view update with feature_flags W dd_rum_add_feature_flag_evaluation "
       "is called",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we start a view and then record a feature flag evaluation 5ms later
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         clock.TickMilliseconds(5);
         add_string_flag(rum, "flag-a", "on");
       },
       [](const nlohmann::json& events) {
         // Then we get the initial view event, with no feature flags
         REQUIRE(events.size() == 2);
         REQUIRE(!events[0].contains("feature_flags"));

         // And a view update that carries the evaluated flag
         RequireEventMatch(events[1], DATADOG_RUM_EVENT_LITERAL(R"({
            "type": "view",
            "date": 1700000000000,
            "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
            "os": {
              "name": "MockOS",
              "version": "1.0.0",
              "build": "12345",
              "version_major": "1"
            },
            "device": {
              "type": "desktop",
              "name": "MockDevice",
              "model": "MockModel",
              "brand": "MockBrand",
              "architecture": "x86_64",
              "locale": "en-US",
              "time_zone": "UTC"
            },
            "application": {
              "id": "a991ca10-4004-4004-4004-beefbeefbeef"
            },
            "session": {
              "id": "${__NONZERO_UUID__}",
              "type": "user",
              "is_active": true
            },
            "view": {
              "id": "${__NONZERO_UUID__}",
              "url": "my-view",
              "name": "My View",
              "is_active": true,
              "time_spent": 5000000,
              "action": {"count": 0},
              "error": {"count": 0},
              "resource": {"count": 0}
            },
            "_dd": {
              "format_version": 2,
              "document_version": 1
            },
            "feature_flags": {
              "flag-a": "on"
            }
          })"));
       }},

      {"M send a single view update W dd_rum_add_feature_flag_evaluations is called",
       [](dd_rum_config_t*) {},
       [](dd_rum_t* rum, MockClock&) {
         // When we start a view and record two evaluations in a batch
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_feature_flag_evaluations_t* evaluations =
             dd_rum_feature_flag_evaluations_create();
         set_string_flag(evaluations, "flag-a", "on");
         set_string_flag(evaluations, "flag-b", "variant-2");
         dd_rum_add_feature_flag_evaluations(rum, evaluations);

         // And then modify the set after the call
         set_string_flag(evaluations, "flag-a", "off");
         dd_rum_feature_flag_evaluations_destroy(evaluations);
       },
       [](const nlohmann::json& events) {
         // Then we get the initial view event and a single view update, carrying both
         // flags with the values they had when the call was made
         REQUIRE(events.size() == 2);
         REQUIRE(
             events[1]["feature_flags"] ==
             nlohmann::json{{"flag-a", "on"}, {"flag-b", "variant-2"}}
         );
       }},

      {"M retain value types W feature flags are evaluated to non-string values",
       [](dd_rum_config_t*) {},
       [](dd_rum_t* rum, MockClock&) {
         // When we record flags evaluating to a boolean, an integer, and an object,
         // both singly and in a batch
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_attribute_t bool_val = dd_attribute_bool(true);
         dd_rum_add_feature_flag_evaluation(rum, "flag-bool", &bool_val);

         dd_attribute_t int_val = dd_attribute_int(1);
         dd_attribute_t str_val = dd_attribute_string("blue");
         dd_attribute_t obj_val = dd_attribute_object(1);
         dd_attribute_object_property_set(&obj_val, "color", &str_val);
         dd_rum_feature_flag_evaluations_t* evaluations =
             dd_rum_feature_flag_evaluations_create();
         dd_rum_feature_flag_evaluations_set(evaluations, "flag-int", &int_val);
         dd_rum_feature_flag_evaluations_set(evaluations, "flag-obj", &obj_val);
         dd_rum_add_feature_flag_evaluations(rum, evaluations);
         dd_rum_feature_flag_evaluations_destroy(evaluations);

         dd_attribute_free(&bool_val);
         dd_attribute_free(&int_val);
         dd_attribute_free(&str_val);
         dd_attribute_free(&obj_val);
       },
       [](const nlohmann::json& events) {
         // Then the latest view update carries each value with its original type
         auto views = filter_events("view", events);
         REQUIRE(views.size() == 3);
         REQUIRE(
             views[2]["feature_flags"] ==
             nlohmann::json{
                 {"flag-bool", true}, {"flag-int", 1}, {"flag-obj", {{"color", "blue"}}}
             }
         );
       }},

      {"M ignore entry W dd_rum_feature_flag_evaluations_set is called with empty name",
       [](dd_rum_config_t*) {},
       [](dd_rum_t* rum, MockClock&) {
         // When we build a set with one valid entry and one entry with an empty name
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_feature_flag_evaluations_t* evaluations =
             dd_rum_feature_flag_evaluations_create();
         set_string_flag(evaluations, "flag-a", "on");
         set_string_flag(evaluations, "", "on");
         dd_rum_add_feature_flag_evaluations(rum, evaluations);
         dd_rum_feature_flag_evaluations_destroy(evaluations);
       },
       [](const nlohmann::json& events) {
         // Then the view update carries only the valid entry
         REQUIRE(events.size() == 2);
         REQUIRE(events[1]["feature_flags"] == nlohmann::json{{"flag-a", "on"}});
       }},

      {"M send no view update W dd_rum_add_feature_flag_evaluations is called with an "
       "empty set",
       [](dd_rum_config_t*) {},
       [](dd_rum_t* rum, MockClock&) {
         // When we start a view and record an empty set of evaluations
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_feature_flag_evaluations_t* evaluations =
             dd_rum_feature_flag_evaluations_create();
         dd_rum_add_feature_flag_evaluations(rum, evaluations);
         dd_rum_feature_flag_evaluations_destroy(evaluations);
       },
       [](const nlohmann::json& events) {
         // Then only the initial view event is sent
         REQUIRE(events.size() == 1);
       }},

      {"M keep latest value per flag W a flag is evaluated more than once",
       [](dd_rum_config_t*) {},
       [](dd_rum_t* rum, MockClock&) {
         // When we record two flags, then re-evaluate the first of them
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         add_string_flag(rum, "flag-a", "on");
         add_string_flag(rum, "flag-b", "variant-2");
         add_string_flag(rum, "flag-a", "off");
         dd_rum_stop_view(rum, "my-view", nullptr);
       },
       [](const nlohmann::json& events) {
         // Then the final view event has the latest value for each flag
         auto views = filter_events("view", events);
         REQUIRE(views.size() == 5);
         REQUIRE(
             views[4]["feature_flags"] ==
             nlohmann::json{{"flag-a", "off"}, {"flag-b", "variant-2"}}
         );
       }},

      {"M reset feature flags W a new view is started",
       [](dd_rum_config_t*) {},
       [](dd_rum_t* rum, MockClock&) {
         // When we record a flag in one view, then start another view
         dd_rum_start_view(rum, "first-view", "First View", nullptr);
         add_string_flag(rum, "flag-a", "on");
         dd_rum_start_view(rum, "second-view", "Second View", nullptr);
       },
       [](const nlohmann::json& events) {
         // Then the first view's final event keeps its flags
         auto views = filter_events("view", events);
         REQUIRE(views.size() == 4);
         REQUIRE(views[2]["view"]["url"] == "first-view");
         REQUIRE(views[2]["feature_flags"] == nlohmann::json{{"flag-a", "on"}});

         // And the second view starts with no flags
         REQUIRE(views[3]["view"]["url"] == "second-view");
         REQUIRE(!views[3].contains("feature_flags"));
       }},

      {"M drop evaluation W no view is active",
       [](dd_rum_config_t*) {},
       [](dd_rum_t* rum, MockClock&) {
         // When we record a flag before any view exists, then start a view
         add_string_flag(rum, "flag-a", "on");
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
       },
       [](const nlohmann::json& events) {
         // Then the view has no feature flags
         REQUIRE(events.size() == 1);
         REQUIRE(!events[0].contains("feature_flags"));
       }},

      {"M include feature_flags in error event W dd_rum_add_error is called",
       [](dd_rum_config_t*) {},
       [](dd_rum_t* rum, MockClock& clock) {
         // When we record a flag in a view and then record an error at T+5ms
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         add_string_flag(rum, "flag-a", "on");
         clock.TickMilliseconds(5);
         dd_rum_add_error(
             rum,
             DD_RUM_ERROR_SOURCE_SOURCE,
             "Something went wrong",
             "AssertionError",
             "stack\ntrace",
             NULL
         );
       },
       [](const nlohmann::json& events) {
         // Then the error event carries the view's feature flags
         auto errors = filter_events("error", events);
         REQUIRE(errors.size() == 1);
         RequireEventMatch(errors[0], DATADOG_RUM_EVENT_LITERAL(R"({
            "type": "error",
            "date": 1700000000005,
            "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
            "os": {
              "name": "MockOS",
              "version": "1.0.0",
              "build": "12345",
              "version_major": "1"
            },
            "device": {
              "type": "desktop",
              "name": "MockDevice",
              "model": "MockModel",
              "brand": "MockBrand",
              "architecture": "x86_64",
              "locale": "en-US",
              "time_zone": "UTC"
            },
            "application": {
              "id": "a991ca10-4004-4004-4004-beefbeefbeef"
            },
            "session": {
              "id": "${__NONZERO_UUID__}",
              "type": "user"
            },
            "view": {
              "id": "${__NONZERO_UUID__}",
              "url": "my-view",
              "name": "My View"
            },
            "error": {
              "message": "Something went wrong",
              "type": "AssertionError",
              "stack": "stack\ntrace",
              "source": "source",
              "category": "Exception"
            },
            "_dd": {
              "format_version": 2
            },
            "feature_flags": {
              "flag-a": "on"
            }
          })"));
       }},

      {"M include feature_flags in error event W resource is ended via "
       "dd_rum_stop_resource_with_error",
       [](dd_rum_config_t*) {},
       [](dd_rum_t* rum, MockClock&) {
         // When we record a flag in a view, then a resource in that view fails
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         add_string_flag(rum, "flag-a", "on");
         dd_rum_start_resource(
             rum, "res1", DD_RUM_RESOURCE_METHOD_GET, "http://api/foo", NULL
         );
         dd_rum_stop_resource_with_error(
             rum, "res1", "Timed out", "TimeoutError", NULL, true, 0, NULL
         );
       },
       [](const nlohmann::json& events) {
         // Then the resource's error event carries the view's feature flags
         auto errors = filter_events("error", events);
         REQUIRE(errors.size() == 1);
         REQUIRE(errors[0]["feature_flags"] == nlohmann::json{{"flag-a", "on"}});
       }},

      {"M not send action event W action remains active",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock&) {
         // When we create a RUM view and record an action
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_SCROLL, "scroll1", NULL);
       },
       [](const nlohmann::json& events) {
         // Then we don't end up with any action events, because an action scope only
         // sends a single event upon being closed
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 1);
         REQUIRE(events[0]["type"] == "view");
       }},

      {"M send action event W continuous action is stopped immediately",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock&) {
         // When we create a RUM view and record an action
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_SCROLL, "scroll1", NULL);

         // And we then stop that action explicitly
         dd_rum_stop_action(rum, DD_RUM_ACTION_TYPE_SCROLL, "scroll1", NULL);
       },
       [](const nlohmann::json& events) {
         // Then RUM produces a single action event, along with at least one view event
         REQUIRE(events.is_array());
         REQUIRE(events.size() > 1);
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);

         // And the action event has all expected properties
         RequireEventMatch(actions[0], DATADOG_RUM_EVENT_LITERAL(R"({
            "type": "action",
            "date": 1700000000000,
            "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
            "os": {
              "name": "MockOS",
              "version": "1.0.0",
              "build": "12345",
              "version_major": "1"
            },
            "device": {
              "type": "desktop",
              "name": "MockDevice",
              "model": "MockModel",
              "brand": "MockBrand",
              "architecture": "x86_64",
              "locale": "en-US",
              "time_zone": "UTC"
            },
            "application": {
              "id": "a991ca10-4004-4004-4004-beefbeefbeef"
            },
            "session": {
              "id": "${__NONZERO_UUID__}",
              "type": "user"
            },
            "view": {
              "id": "${__NONZERO_UUID__}",
              "url": "my-view",
              "name": "My View"
            },
            "action": {
              "id": "${__NONZERO_UUID__}",
              "type": "scroll",
              "target": {"name": "scroll1"},
              "loading_time": 0
            },
            "_dd": {
              "format_version": 2
            }
          })"));

         // And the last of our view events has an incremented action count
         auto last = events.back();
         REQUIRE(last["type"] == "view");
         REQUIRE(last["view"]["id"] == actions[0]["view"]["id"]);
         REQUIRE(last["view"]["action"]["count"] == 1);
       }},

      {"M send action event W continuous action is stopped after a delay",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and record an action
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_SCROLL, "scroll1", NULL);

         // And we then stop that action explicitly after a 2-second delay
         clock.Tick(std::chrono::seconds(2));
         dd_rum_stop_action(rum, DD_RUM_ACTION_TYPE_SCROLL, "scroll1", NULL);
       },
       [](const nlohmann::json& events) {
         // Then RUM produces a single action event where the 'date' value reflects the
         // time at which the action started, and 'action.loading_time' is the count of
         // nanoseconds reflecting our action's 2-second lifetime
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(actions[0]["action"]["loading_time"] == 2000000000);
       }},

      {"M send action event W command is processed >=10s after continuous action start",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and record an action
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_SCROLL, "scroll1", NULL);

         // And we wait 15 seconds and initiate any RUM operation that will result in a
         // command being processed by the active action scope
         clock.Tick(std::chrono::seconds(15));
         dd_rum_remove_view_attribute(rum, "nonexistent");
       },
       [](const nlohmann::json& events) {
         // Then an action event gets sent, and its duration is clamped at 10s
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(actions[0]["action"]["loading_time"] == 10000000000);
       }},

      {"M not send action event W command is processed <10s after continuous action "
       "start",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and record an action
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_SCROLL, "scroll1", NULL);

         // And then 4s later, we initiate any RUM operation that will result in a
         // command being processed by the active action scope
         clock.Tick(std::chrono::seconds(4));
         dd_rum_remove_view_attribute(rum, "nonexistent");
       },
       [](const nlohmann::json& events) {
         // Then we don't end up with any action events, because at T+4s, the scope for
         // our continuous action is still active
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 1);
         REQUIRE(events[0]["type"] == "view");
       }},

      // === Actions (discrete: add_action()) ===

      {"M send immediate action event W discrete action has a type of custom",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock&) {
         // When we create a RUM view and add a custom discrete action
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_add_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, "custom1", NULL);
       },
       [](const nlohmann::json& events) {
         // Then an action event is sent immediately
         REQUIRE(events.is_array());
         REQUIRE(events.size() > 1);
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);

         // And the action event has all expected properties
         RequireEventMatch(actions[0], DATADOG_RUM_EVENT_LITERAL(R"({
            "type": "action",
            "date": 1700000000000,
            "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
            "os": {
              "name": "MockOS",
              "version": "1.0.0",
              "build": "12345",
              "version_major": "1"
            },
            "device": {
              "type": "desktop",
              "name": "MockDevice",
              "model": "MockModel",
              "brand": "MockBrand",
              "architecture": "x86_64",
              "locale": "en-US",
              "time_zone": "UTC"
            },
            "application": {
              "id": "a991ca10-4004-4004-4004-beefbeefbeef"
            },
            "session": {
              "id": "${__NONZERO_UUID__}",
              "type": "user"
            },
            "view": {
              "id": "${__NONZERO_UUID__}",
              "url": "my-view",
              "name": "My View"
            },
            "action": {
              "id": "${__NONZERO_UUID__}",
              "type": "custom",
              "target": {"name": "custom1"},
              "loading_time": 0
            },
            "_dd": {
              "format_version": 2
            }
          })"));
       }},

      {"M not send immediate action event W discrete action has a type other than "
       "custom",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock&) {
         // When we create a RUM view and add a discrete action whose type is not custom
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_add_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);
       },
       [](const nlohmann::json& events) {
         // Then we don't end up with any action events, because an action scope only
         // sends a single event upon being closed, and even a discrete action has a
         // brief lifetime
         REQUIRE(events.is_array());
         REQUIRE(events.size() == 1);
         REQUIRE(events[0]["type"] == "view");
       }},

      {"M send action event W any command is processed >=100ms after discrete action",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and add a discrete action whose type is not custom
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_add_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);

         // And then 150ms later, we initiate any RUM operation that will result in a
         // command being processed by the active action scope
         clock.Tick(std::chrono::milliseconds(150));
         dd_rum_remove_view_attribute(rum, "nonexistent");
       },
       [](const nlohmann::json& events) {
         // Then an action event gets sent, and its duration is clamped at 100ms
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(actions[0]["action"]["loading_time"] == 100000000);
       }},

      {"M send action event W discrete action is explicitly stopped",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and add a discrete action whose type is not custom
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_add_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);

         // And then 50ms later, we explicitly stop the current action
         clock.Tick(std::chrono::milliseconds(50));
         dd_rum_stop_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);
       },
       [](const nlohmann::json& events) {
         // Then an action event gets sent, and its duration is 50ms: discrete actions
         // are subject to StopAction calls just the same continuous actions
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(actions[0]["action"]["loading_time"] == 50000000);
       }},

      {"M send discrete custom action event immediately W another action is active",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and start a continuous custom action
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, "long-custom", NULL);

         // And then at T+2s, we add a discrete custom action
         clock.Tick(std::chrono::seconds(2));
         dd_rum_add_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, "instant-custom", NULL);

         // And then at T+4s, we stop our original continuous action
         clock.Tick(std::chrono::seconds(2));
         dd_rum_stop_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, "long-custom", NULL);
       },
       [](const nlohmann::json& events) {
         // Then we end up with two action events
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 2);

         // And the first event to be sent describes our discrete action (since it
         // "ended" first), with a timestamp of T+2s and a duration of 0
         REQUIRE(actions[0]["action"]["target"]["name"] == "instant-custom");
         REQUIRE(actions[0]["date"] == 1700000002000);
         REQUIRE(actions[0]["action"]["loading_time"] == 0);

         // And the second event describes our continuous action, with an earlier
         // timestamp of T+0 and a duration of 4 seconds
         REQUIRE(actions[1]["action"]["target"]["name"] == "long-custom");
         REQUIRE(actions[1]["date"] == 1700000000000);
         REQUIRE(actions[1]["action"]["loading_time"] == 4000000000);
       }},

      // === Parameters passed to dd_rum_stop_action() ===

      {"M stop current action W dd_rum_stop_action is called, regardless of type",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and start an action with type 'click'
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);

         // And then 50ms later, we explicitly stop the current action, passing a
         // different action type of 'swipe'
         clock.Tick(std::chrono::milliseconds(50));
         dd_rum_stop_action(rum, DD_RUM_ACTION_TYPE_SWIPE, "button1", NULL);
       },
       [](const nlohmann::json& events) {
         // Then the action is stopped and an action event gets sent, with the original
         // action type of 'click' retained: the 'type' parameter accepted by StopAction
         // serves no actual purpose
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(actions[0]["action"]["loading_time"] == 50000000);
         REQUIRE(actions[0]["action"]["type"] == "click");
         REQUIRE(actions[0]["action"]["target"]["name"] == "button1");
       }},

      {"M stop current action W dd_rum_stop_action is called with null name",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and start an action with name "button1"
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);

         // And then 50ms later, we explicitly stop the current action, passing no name
         clock.Tick(std::chrono::milliseconds(50));
         dd_rum_stop_action(rum, DD_RUM_ACTION_TYPE_CLICK, NULL, NULL);
       },
       [](const nlohmann::json& events) {
         // Then the action is stopped and an action event gets sent, with the
         // original name of 'button1'
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(actions[0]["action"]["loading_time"] == 50000000);
         REQUIRE(actions[0]["action"]["type"] == "click");
         REQUIRE(actions[0]["action"]["target"]["name"] == "button1");
       }},

      {"M stop current action W dd_rum_stop_action is called with empty name",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and start an action with name "button1"
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);

         // And then 50ms later, we explicitly stop the current action, passing no name
         clock.Tick(std::chrono::milliseconds(50));
         dd_rum_stop_action(rum, DD_RUM_ACTION_TYPE_CLICK, "", NULL);
       },
       [](const nlohmann::json& events) {
         // Then the action is stopped and an action event gets sent, with the
         // original name of 'button1'
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(actions[0]["action"]["loading_time"] == 50000000);
         REQUIRE(actions[0]["action"]["type"] == "click");
         REQUIRE(actions[0]["action"]["target"]["name"] == "button1");
       }},

      {"M rename and stop current action W dd_rum_stop_action is called with different "
       "name",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and start an action with name "button1"
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);

         // And then 50ms later, we explicitly stop the current action, passing a
         // different name of "boton2"
         clock.Tick(std::chrono::milliseconds(50));
         dd_rum_stop_action(rum, DD_RUM_ACTION_TYPE_CLICK, "boton2", NULL);
       },
       [](const nlohmann::json& events) {
         // Then the action is stopped and an action event gets sent, with the
         // newly-provided name of 'boton2' used in place of the original 'button1': the
         // 'name' parameter accepted by StopAction does _not_ describe the intended
         // target; it's applied to whatever action is active
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(actions[0]["action"]["loading_time"] == 50000000);
         REQUIRE(actions[0]["action"]["type"] == "click");
         REQUIRE(actions[0]["action"]["target"]["name"] == "boton2");
       }},

      // === Action events at view/session stop ===

      {"M stop current action W dd_rum_stop_view is called",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and start an action
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);

         // And then 50ms later, we explicitly stop the current view
         clock.Tick(std::chrono::milliseconds(50));
         dd_rum_stop_view(rum, "my-view", nullptr);
       },
       [](const nlohmann::json& events) {
         // Then we end up with a single action event, as our action is cleanly stopped
         // as a side effect of the view being stopped
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(actions[0]["action"]["loading_time"] == 50000000);
         REQUIRE(actions[0]["action"]["type"] == "click");
         REQUIRE(actions[0]["action"]["target"]["name"] == "button1");

         // And the last of our view events has an incremented action count
         auto last = events.back();
         REQUIRE(last["type"] == "view");
         REQUIRE(last["view"]["id"] == actions[0]["view"]["id"]);
         REQUIRE(last["view"]["action"]["count"] == 1);
       }},

      {"M stop current action W dd_rum_start_view is called",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and start an action
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);

         // And then 50ms later, we start a new view, effectively ending the current one
         clock.Tick(std::chrono::milliseconds(50));
         dd_rum_start_view(rum, "another-view", "Another View", nullptr);
       },
       [](const nlohmann::json& events) {
         // Then we end up with a single action event, as our action is cleanly stopped
         // as a side effect of the view being stopped
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(actions[0]["action"]["loading_time"] == 50000000);
         REQUIRE(actions[0]["action"]["type"] == "click");
         REQUIRE(actions[0]["action"]["target"]["name"] == "button1");

         // And final view event for our original view has an incremented view count
         const nlohmann::json* last_event_for_original_view;
         for (const auto& event : events) {
           if (event["type"] == "view" &&
               event["view"]["id"] == actions[0]["view"]["id"]) {
             last_event_for_original_view = &event;
           }
         }
         REQUIRE(last_event_for_original_view);
         REQUIRE((*last_event_for_original_view)["view"]["name"] == "My View");
         REQUIRE((*last_event_for_original_view)["view"]["action"]["count"] == 1);

         // And we also have a view event for the newly-created view
         auto last = events.back();
         REQUIRE(last["type"] == "view");
         REQUIRE(last["view"]["id"] != actions[0]["view"]["id"]);
         REQUIRE(last["view"]["action"]["count"] == 0);
       }},

      {"M stop current action W dd_rum_stop_session is called",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and start an action
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);

         // And then 50ms later, we explicitly stop the session
         clock.Tick(std::chrono::milliseconds(50));
         dd_rum_stop_session(rum);
       },
       [](const nlohmann::json& events) {
         // Then we end up with a single action event, as our action is cleanly stopped
         // as a side effect of the view being stopped
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(actions[0]["action"]["loading_time"] == 50000000);
         REQUIRE(actions[0]["action"]["type"] == "click");
         REQUIRE(actions[0]["action"]["target"]["name"] == "button1");

         // And the last of our view events has an incremented action count
         auto last = events.back();
         REQUIRE(last["type"] == "view");
         REQUIRE(last["view"]["id"] == actions[0]["view"]["id"]);
         REQUIRE(last["view"]["action"]["count"] == 1);
       }},

      {"M drop current action W session expires",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and start an action
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);

         // And then 7h later, we attempt to stop the action
         clock.Tick(std::chrono::hours(7));
         dd_rum_stop_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);
       },
       [](const nlohmann::json& events) {
         // Then we get no action events: when a session expires with an action still
         // active, that action is simply dropped
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 0);
       }},

      // === Resources send 'resource' or 'error' on StopResource[WithError] ===

      {"M send no event W resource remains open",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock&) {
         // When we create a RUM view and record the start of a resource, without
         // recording the end of that resource
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_resource(
             rum,
             "get-profile-123",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/123",
             NULL
         );
       },
       [](const nlohmann::json& events) {
         // Then no resource or error events are sent; only view events
         REQUIRE(filter_events("resource", events).size() == 0);
         REQUIRE(filter_events("error", events).size() == 0);
         REQUIRE(filter_events("view", events).size() == events.size());
       }},

      {"M send resource event W resource is ended via StopResource",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and record the start of a resource
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_resource(
             rum,
             "get-profile-123",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/123",
             NULL
         );

         // And 2.4s later, we end that resource
         clock.Tick(std::chrono::milliseconds(2400));
         dd_rum_stop_resource(
             rum, "get-profile-123", 200, 12345, DD_RUM_RESOURCE_TYPE_XHR, NULL
         );
       },
       [](const nlohmann::json& events) {
         // Then a resource event is sent to describe our finished resource
         REQUIRE(filter_events("error", events).size() == 0);
         auto resources = filter_events("resource", events);

         // And the resource event has all expected properties
         RequireEventMatch(resources[0], DATADOG_RUM_EVENT_LITERAL(R"({
            "type": "resource",
            "date": 1700000000000,
            "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
            "os": {
              "name": "MockOS",
              "version": "1.0.0",
              "build": "12345",
              "version_major": "1"
            },
            "device": {
              "type": "desktop",
              "name": "MockDevice",
              "model": "MockModel",
              "brand": "MockBrand",
              "architecture": "x86_64",
              "locale": "en-US",
              "time_zone": "UTC"
            },
            "application": {
              "id": "a991ca10-4004-4004-4004-beefbeefbeef"
            },
            "session": {
              "id": "${__NONZERO_UUID__}",
              "type": "user"
            },
            "view": {
              "id": "${__NONZERO_UUID__}",
              "url": "my-view",
              "name": "My View"
            },
            "resource": {
              "id": "${__NONZERO_UUID__}",
              "method": "GET",
              "url": "https://my-cool-website.biz/api/profile/123",
              "duration": 2400000000,
              "status_code": 200,
              "size": 12345,
              "type": "xhr"
            },
            "_dd": {
              "format_version": 2
            }
          })"));
       }},

      {"M send error event W resource is ended via StopResourceWithError",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and record the start of a resource
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_resource(
             rum,
             "get-profile-123",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/123",
             NULL
         );

         // And 2.4s later, we end that resource with an error
         clock.Tick(std::chrono::milliseconds(2400));
         dd_rum_stop_resource_with_error(
             rum,
             "get-profile-123",
             "Invalid format",
             "ParseError",
             "this\nis\na\nstack\ntrace\n",
             false,
             200,
             NULL
         );
       },
       [](const nlohmann::json& events) {
         // Then an error event is sent to describe our finished resource
         REQUIRE(filter_events("resource", events).size() == 0);
         auto errors = filter_events("error", events);

         // And the error event has all expected error properties, plus relevant context
         // describing the resource, and its 'date' timestamp reflects error time, not
         // resource start time
         RequireEventMatch(errors[0], DATADOG_RUM_EVENT_LITERAL(R"({
            "type": "error",
            "date": 1700000002400,
            "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
            "os": {
              "name": "MockOS",
              "version": "1.0.0",
              "build": "12345",
              "version_major": "1"
            },
            "device": {
              "type": "desktop",
              "name": "MockDevice",
              "model": "MockModel",
              "brand": "MockBrand",
              "architecture": "x86_64",
              "locale": "en-US",
              "time_zone": "UTC"
            },
            "application": {
              "id": "a991ca10-4004-4004-4004-beefbeefbeef"
            },
            "session": {
              "id": "${__NONZERO_UUID__}",
              "type": "user"
            },
            "view": {
              "id": "${__NONZERO_UUID__}",
              "url": "my-view",
              "name": "My View"
            },
            "error": {
              "resource": {
                "method": "GET",
                "url": "https://my-cool-website.biz/api/profile/123",
                "status_code": 200
              },
              "message": "Invalid format",
              "type": "ParseError",
              "stack": "this\nis\na\nstack\ntrace\n",
              "source": "network",
              "category": "Exception"
            },
            "_dd": {
              "format_version": 2
            }
          })"));
       }},

      {"M report error.category = Network W StopResourceWithError is called with "
       "is_network_error",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and record the start of a resource
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_resource(
             rum,
             "get-profile-123",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/123",
             NULL
         );

         // And 2.4s later, we end that resource with an error
         clock.Tick(std::chrono::milliseconds(2400));
         dd_rum_stop_resource_with_error(
             rum,
             "get-profile-123",
             "DNS lookup failed [CURLE_COULDNT_RESOLVE_HOST]",
             "6",
             NULL,
             true,
             0,
             NULL
         );
       },
       [](const nlohmann::json& events) {
         // Then an error event is sent to describe our finished resource
         REQUIRE(filter_events("resource", events).size() == 0);
         auto errors = filter_events("error", events);

         // And the error event has all expected error properties, plus relevant context
         // describing the resource, and its 'date' timestamp reflects error time, not
         // resource start time
         RequireEventMatch(errors[0], DATADOG_RUM_EVENT_LITERAL(R"({
            "type": "error",
            "date": 1700000002400,
            "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
            "os": {
              "name": "MockOS",
              "version": "1.0.0",
              "build": "12345",
              "version_major": "1"
            },
            "device": {
              "type": "desktop",
              "name": "MockDevice",
              "model": "MockModel",
              "brand": "MockBrand",
              "architecture": "x86_64",
              "locale": "en-US",
              "time_zone": "UTC"
            },
            "application": {
              "id": "a991ca10-4004-4004-4004-beefbeefbeef"
            },
            "session": {
              "id": "${__NONZERO_UUID__}",
              "type": "user"
            },
            "view": {
              "id": "${__NONZERO_UUID__}",
              "url": "my-view",
              "name": "My View"
            },
            "error": {
              "resource": {
                "method": "GET",
                "url": "https://my-cool-website.biz/api/profile/123",
                "status_code": 0
              },
              "message": "DNS lookup failed [CURLE_COULDNT_RESOLVE_HOST]",
              "type": "6",
              "source": "network",
              "category": "Network"
            },
            "_dd": {
              "format_version": 2
            }
          })"));
       }},

      // === dd_rum_add_error() ===

      {"M send error event W AddError is called",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and then record an error at T+5ms
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         clock.TickMilliseconds(5);
         dd_rum_add_error(
             rum,
             DD_RUM_ERROR_SOURCE_SOURCE,
             "Something went wrong",
             "AssertionError",
             "stack\ntrace",
             NULL
         );
       },
       [](const nlohmann::json& events) {
         // Then we get an error event that contains our error details
         auto errors = filter_events("error", events);
         REQUIRE(errors.size() == 1);
         RequireEventMatch(errors[0], DATADOG_RUM_EVENT_LITERAL(R"({
            "type": "error",
            "date": 1700000000005,
            "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
            "os": {
              "name": "MockOS",
              "version": "1.0.0",
              "build": "12345",
              "version_major": "1"
            },
            "device": {
              "type": "desktop",
              "name": "MockDevice",
              "model": "MockModel",
              "brand": "MockBrand",
              "architecture": "x86_64",
              "locale": "en-US",
              "time_zone": "UTC"
            },
            "application": {
              "id": "a991ca10-4004-4004-4004-beefbeefbeef"
            },
            "session": {
              "id": "${__NONZERO_UUID__}",
              "type": "user"
            },
            "view": {
              "id": "${__NONZERO_UUID__}",
              "url": "my-view",
              "name": "My View"
            },
            "error": {
              "message": "Something went wrong",
              "type": "AssertionError",
              "stack": "stack\ntrace",
              "source": "source",
              "category": "Exception"
            },
            "_dd": {
              "format_version": 2
            }
          })"));

         // And we also get a view event with an incremented error count
         auto views = filter_events("view", events);
         REQUIRE(views.size() == 2);
         REQUIRE(views[0]["view"]["id"] == errors[0]["view"]["id"]);
         REQUIRE(views[0]["date"] == 1700000000000);
         REQUIRE(views[0]["view"]["time_spent"] == 0);
         REQUIRE(views[0]["view"]["is_active"] == true);
         REQUIRE(views[0]["view"]["error"]["count"] == 0);
         REQUIRE(views[1]["view"]["id"] == errors[0]["view"]["id"]);
         REQUIRE(views[1]["date"] == 1700000000000);
         REQUIRE(views[1]["view"]["time_spent"] == 5000000);
         REQUIRE(views[1]["view"]["is_active"] == true);
         REQUIRE(views[1]["view"]["error"]["count"] == 1);
       }},

      {"M set error.fingerprint W AddError is called with the fingerprint attribute "
       "key",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and record an error carrying the
         // DD_RUM_ERROR_CUSTOM_FINGERPRINT_ATTRIBUTE_KEY attribute
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         clock.TickMilliseconds(5);
         dd_attribute_t error_attributes = dd_attribute_object(1);
         dd_attribute_t fingerprint_val = dd_attribute_string("my-fingerprint");
         dd_attribute_object_property_set(
             &error_attributes,
             DD_RUM_ERROR_CUSTOM_FINGERPRINT_ATTRIBUTE_KEY,
             &fingerprint_val
         );
         dd_rum_add_error(
             rum,
             DD_RUM_ERROR_SOURCE_SOURCE,
             "Something went wrong",
             "AssertionError",
             "",
             &error_attributes
         );
         dd_attribute_free(&fingerprint_val);
         dd_attribute_free(&error_attributes);
       },
       [](const nlohmann::json& events) {
         // Then the error event has error.fingerprint set, and the attribute is
         // excluded from context
         auto errors = filter_events("error", events);
         REQUIRE(errors.size() == 1);
         REQUIRE(errors[0]["error"]["fingerprint"] == "my-fingerprint");
         REQUIRE(!errors[0].contains("context"));
       }},

      {"M send error event with action.id W AddError is called with active action",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and a RUM action, and then record an error at
         // T+5ms
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_add_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);
         clock.TickMilliseconds(5);
         dd_rum_add_error(
             rum,
             DD_RUM_ERROR_SOURCE_CONSOLE,
             "This is an error",
             "SomeErrorType",
             NULL,
             NULL
         );
       },
       [](const nlohmann::json& events) {
         // Then we get an error event that contains our error details, along with the
         // context for the active action
         auto errors = filter_events("error", events);
         REQUIRE(errors.size() == 1);
         RequireEventMatch(errors[0], DATADOG_RUM_EVENT_LITERAL(R"({
            "type": "error",
            "date": 1700000000005,
            "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
            "os": {
              "name": "MockOS",
              "version": "1.0.0",
              "build": "12345",
              "version_major": "1"
            },
            "device": {
              "type": "desktop",
              "name": "MockDevice",
              "model": "MockModel",
              "brand": "MockBrand",
              "architecture": "x86_64",
              "locale": "en-US",
              "time_zone": "UTC"
            },
            "application": {
              "id": "a991ca10-4004-4004-4004-beefbeefbeef"
            },
            "session": {
              "id": "${__NONZERO_UUID__}",
              "type": "user"
            },
            "view": {
              "id": "${__NONZERO_UUID__}",
              "url": "my-view",
              "name": "My View"
            },
            "action": {
              "id": "${__NONZERO_UUID__}"
            },
            "error": {
              "message": "This is an error",
              "type": "SomeErrorType",
              "source": "console",
              "category": "Exception"
            },
            "_dd": {
              "format_version": 2
            }
          })"));
       }},

      // === dd_rum_add_long_task() ===

      {"M send long_task event W dd_rum_add_long_task is called",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and then record a long task at T+5ms
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         clock.TickMilliseconds(5);
         dd_rum_add_long_task(rum, 5000000, NULL);
       },
       [](const nlohmann::json& events) {
         // Then we get a long_task event with the task's duration and, since it did not
         // exceed the frozen-frame threshold, is_frozen_frame is false; its date is
         // computed as the report time minus the task's duration
         auto long_tasks = filter_events("long_task", events);
         REQUIRE(long_tasks.size() == 1);
         RequireEventMatch(long_tasks[0], DATADOG_RUM_EVENT_LITERAL(R"({
            "type": "long_task",
            "date": 1700000000000,
            "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
            "os": {
              "name": "MockOS",
              "version": "1.0.0",
              "build": "12345",
              "version_major": "1"
            },
            "device": {
              "type": "desktop",
              "name": "MockDevice",
              "model": "MockModel",
              "brand": "MockBrand",
              "architecture": "x86_64",
              "locale": "en-US",
              "time_zone": "UTC"
            },
            "application": {
              "id": "a991ca10-4004-4004-4004-beefbeefbeef"
            },
            "session": {
              "id": "${__NONZERO_UUID__}",
              "type": "user"
            },
            "view": {
              "id": "${__NONZERO_UUID__}",
              "url": "my-view",
              "name": "My View"
            },
            "long_task": {
              "id": "${__NONZERO_UUID__}",
              "duration": 5000000,
              "is_frozen_frame": false
            },
            "_dd": {
              "format_version": 2
            }
          })"));

         // And we also get a view event with an incremented long_task count and no
         // frozen_frame count
         auto views = filter_events("view", events);
         REQUIRE(views.size() == 2);
         REQUIRE(views[0]["view"]["id"] == long_tasks[0]["view"]["id"]);
         REQUIRE(!views[0]["view"].contains("long_task"));
         REQUIRE(!views[0]["view"].contains("frozen_frame"));
         REQUIRE(views[1]["view"]["id"] == long_tasks[0]["view"]["id"]);
         REQUIRE(views[1]["view"]["long_task"]["count"] == 1);
         REQUIRE(!views[1]["view"].contains("frozen_frame"));
       }},

      {"M send frozen_frame long_task event with action.id W dd_rum_add_long_task "
       "exceeds the frozen-frame threshold with an active action",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and a RUM action, and then record a long task that
         // exceeds the 700ms frozen-frame threshold at T+5ms
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_add_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);
         clock.TickMilliseconds(5);
         dd_rum_add_long_task(rum, 800000000, NULL);
       },
       [](const nlohmann::json& events) {
         // Then we get a long_task event marked as a frozen frame, correlated with the
         // active action
         auto long_tasks = filter_events("long_task", events);
         REQUIRE(long_tasks.size() == 1);
         RequireEventMatch(long_tasks[0], DATADOG_RUM_EVENT_LITERAL(R"({
            "type": "long_task",
            "date": 1699999999205,
            "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
            "os": {
              "name": "MockOS",
              "version": "1.0.0",
              "build": "12345",
              "version_major": "1"
            },
            "device": {
              "type": "desktop",
              "name": "MockDevice",
              "model": "MockModel",
              "brand": "MockBrand",
              "architecture": "x86_64",
              "locale": "en-US",
              "time_zone": "UTC"
            },
            "application": {
              "id": "a991ca10-4004-4004-4004-beefbeefbeef"
            },
            "session": {
              "id": "${__NONZERO_UUID__}",
              "type": "user"
            },
            "view": {
              "id": "${__NONZERO_UUID__}",
              "url": "my-view",
              "name": "My View"
            },
            "action": {
              "id": "${__NONZERO_UUID__}"
            },
            "long_task": {
              "id": "${__NONZERO_UUID__}",
              "duration": 800000000,
              "is_frozen_frame": true
            },
            "_dd": {
              "format_version": 2
            }
          })"));

         // And we get a view event with both long_task and frozen_frame counts of 1
         auto views = filter_events("view", events);
         REQUIRE(views.back()["view"]["id"] == long_tasks[0]["view"]["id"]);
         REQUIRE(views.back()["view"]["long_task"]["count"] == 1);
         REQUIRE(views.back()["view"]["frozen_frame"]["count"] == 1);
       }},

      // === Action lifetime vis-a-vis resources ===

      {"M extend discrete action lifetime W concurrent resource remains active",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and add an action with a type other than custom
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_add_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);

         // And then at T+50ms, a resource begins
         clock.Tick(std::chrono::milliseconds(50));
         dd_rum_start_resource(
             rum,
             "get-profile-123",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/123",
             NULL
         );

         // And then at T+150ms, the resource ends
         clock.Tick(std::chrono::milliseconds(100));
         dd_rum_stop_resource(
             rum, "get-profile-123", 200, 12345, DD_RUM_RESOURCE_TYPE_XHR, NULL
         );
       },
       [](const nlohmann::json& events) {
         // Then:
         // - We have no error events
         REQUIRE(filter_events("error", events).size() == 0);

         // - Our action event is sent, its resource count is 1, and its duration is
         //   clamped at 100ms despite the fact that the scope persisted for 150ms
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(actions[0]["action"]["type"] == "click");
         REQUIRE(actions[0]["action"]["target"]["name"] == "button1");
         REQUIRE(!actions[0]["action"].contains("error"));
         REQUIRE(actions[0]["action"]["resource"]["count"] == 1);
         REQUIRE(actions[0]["action"]["loading_time"] == 100000000);

         // - We get a resource event, and its action.id matches the action event
         auto resources = filter_events("resource", events);
         REQUIRE(resources.size() == 1);
         REQUIRE(resources[0]["date"] == 1700000000050);
         REQUIRE(resources[0]["resource"]["duration"] == 100000000);
         REQUIRE(resources[0]["resource"]["method"] == "GET");
         REQUIRE(
             resources[0]["resource"]["url"] ==
             "https://my-cool-website.biz/api/profile/123"
         );
         REQUIRE(resources[0]["resource"]["size"] == 12345);
         REQUIRE(resources[0]["resource"]["status_code"] == 200);
         REQUIRE(resources[0]["resource"]["type"] == "xhr");
         REQUIRE(resources[0]["action"]["id"] == actions[0]["action"]["id"]);
       }},

      {"M extend continuous action lifetime W concurrent resource remains active",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and start a RUM action
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_SCROLL, "scroll1", NULL);

         // And then at T+9.8s, a resource begins
         clock.Tick(std::chrono::milliseconds(9800));
         dd_rum_start_resource(
             rum,
             "get-profile-123",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/123",
             NULL
         );

         // And then at T+14.8s, the resource ends
         clock.Tick(std::chrono::seconds(5));
         dd_rum_stop_resource(
             rum, "get-profile-123", 200, 12345, DD_RUM_RESOURCE_TYPE_XHR, NULL
         );
       },
       [](const nlohmann::json& events) {
         // Then:
         // - We have no error events
         REQUIRE(filter_events("error", events).size() == 0);

         // - Our action event is sent, its resource count is 1, and its duration is
         //   clamped at 10s despite the fact that the scope persisted for 14.8s
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(!actions[0]["action"].contains("error"));
         REQUIRE(actions[0]["action"]["resource"]["count"] == 1);
         REQUIRE(actions[0]["action"]["loading_time"] == 10000000000);

         // - We get a resource event, and its action.id matches the action event
         auto resources = filter_events("resource", events);
         REQUIRE(resources.size() == 1);
         REQUIRE(resources[0]["date"] == 1700000009800);
         REQUIRE(resources[0]["resource"]["duration"] == 5000000000);
         REQUIRE(resources[0]["action"]["id"] == actions[0]["action"]["id"]);
       }},

      {"M stop action W pending resource is stopped due to error",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and start a RUM action
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_SCROLL, "scroll1", NULL);

         // And then at T+9.8s, a resource begins
         clock.Tick(std::chrono::milliseconds(9800));
         dd_rum_start_resource(
             rum,
             "get-profile-123",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/123",
             NULL
         );

         // And then at T+14.8s, the resource ends due to an error
         clock.Tick(std::chrono::seconds(5));
         dd_rum_stop_resource_with_error(
             rum,
             "get-profile-123",
             "Invalid format",
             "ParseError",
             "stack-trace-here",
             false,
             200,
             NULL
         );
       },
       [](const nlohmann::json& events) {
         // Then:
         // - We have no resource events
         REQUIRE(filter_events("resource", events).size() == 0);

         // - Our action event is sent, its resource and error counts are both 1, and
         //   its duration is clamped at 10s despite the fact that the scope persisted
         //   for 14.8s
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(actions[0]["action"]["error"]["count"] == 1);
         REQUIRE(actions[0]["action"]["resource"]["count"] == 1);
         REQUIRE(actions[0]["action"]["loading_time"] == 10000000000);

         // - We get an error event describing the resource, and its action.id matches
         //   the action event
         auto errors = filter_events("error", events);
         REQUIRE(errors.size() == 1);
         REQUIRE(errors[0]["date"] == 1700000014800);
         REQUIRE(errors[0]["error"]["message"] == "Invalid format");
         REQUIRE(errors[0]["error"]["type"] == "ParseError");
         REQUIRE(errors[0]["error"]["stack"] == "stack-trace-here");
         REQUIRE(errors[0]["error"]["source"] == "network");
         REQUIRE(errors[0]["error"]["resource"]["method"] == "GET");
         REQUIRE(
             errors[0]["error"]["resource"]["url"] ==
             "https://my-cool-website.biz/api/profile/123"
         );
         REQUIRE(errors[0]["error"]["resource"]["status_code"] == 200);
         REQUIRE(errors[0]["action"]["id"] == actions[0]["action"]["id"]);
       }},

      {"M not extend action lifetime W resource is started after action timeout",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and add an action with a type other than
         // custom
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_add_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);

         // And then at T+150ms, a resource begins
         clock.Tick(std::chrono::milliseconds(150));
         dd_rum_start_resource(
             rum,
             "get-profile-123",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/123",
             NULL
         );

         // And then at T+200ms, the resource ends
         clock.Tick(std::chrono::milliseconds(50));
         dd_rum_stop_resource(
             rum, "get-profile-123", 200, 12345, DD_RUM_RESOURCE_TYPE_XHR, NULL
         );
       },
       [](const nlohmann::json& events) {
         // Then:
         // - We have no error events
         REQUIRE(filter_events("error", events).size() == 0);

         // - Our action event is sent, its resource count is 0, and its duration is
         //   clamped at 100ms
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(!actions[0]["action"].contains("error"));
         REQUIRE(!actions[0]["action"].contains("resource"));
         REQUIRE(actions[0]["action"]["loading_time"] == 100000000);

         // - We get a resource event, and it has no action.id
         auto resources = filter_events("resource", events);
         REQUIRE(resources.size() == 1);
         REQUIRE(resources[0]["date"] == 1700000000150);
         REQUIRE(resources[0]["resource"]["duration"] == 50000000);
         REQUIRE(!resources[0].contains("action"));
       }},

      {"M continually extend action lifetime W concurrent resources overlap",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and add an action with a type other than custom
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_add_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);

         // And then at T+50ms, a resource begins
         clock.Tick(std::chrono::milliseconds(50));
         dd_rum_start_resource(
             rum,
             "get-profile-123",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/123",
             NULL
         );

         // And then at T+150ms, another resource begins
         clock.Tick(std::chrono::milliseconds(100));
         dd_rum_start_resource(
             rum,
             "get-profile-456",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/456",
             NULL
         );

         // And then at T+200ms, our first resource is stopped
         clock.Tick(std::chrono::milliseconds(50));
         dd_rum_stop_resource(
             rum, "get-profile-123", 200, 12345, DD_RUM_RESOURCE_TYPE_XHR, NULL
         );
       },
       [](const nlohmann::json& events) {
         // Then:
         // - We have no error events
         REQUIRE(filter_events("error", events).size() == 0);

         // - Our action event is not sent because our second resource call is still
         //   pending
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 0);

         // - We get a single resource event, and it has a valid action.id
         auto resources = filter_events("resource", events);
         REQUIRE(resources.size() == 1);
         REQUIRE(resources[0]["date"] == 1700000000050);
         REQUIRE(resources[0]["resource"]["duration"] == 150000000);
         REQUIRE(resources[0]["action"]["id"].get_ref<const std::string&>() != "");
       }},

      {"M respect StopAction even W concurrent resource remains actives",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         // When we create a RUM view and add an action with a type other than custom
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_add_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);

         // And then at T+50ms, a resource begins
         clock.Tick(std::chrono::milliseconds(50));
         dd_rum_start_resource(
             rum,
             "get-profile-123",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/123",
             NULL
         );

         // And then at T+70ms, we explicitly stop the action
         clock.Tick(std::chrono::milliseconds(20));
         dd_rum_stop_action(rum, DD_RUM_ACTION_TYPE_CLICK, "button1", NULL);
       },
       [](const nlohmann::json& events) {
         // Then:
         // - We have no error events
         REQUIRE(filter_events("error", events).size() == 0);

         // - Our action event is sent, its duration is 70ms, and its resource count is
         //   zero
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["date"] == 1700000000000);
         REQUIRE(!actions[0]["action"].contains("error"));
         REQUIRE(!actions[0]["action"].contains("resource"));
         REQUIRE(actions[0]["action"]["loading_time"] == 70000000);

         // - We get no resource events
         auto resources = filter_events("resource", events);
         REQUIRE(resources.size() == 0);
       }},

      // === Action attributes, merging with view and global attributes ===

      {"M include action-level attributes as context W provided on start",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         dd_attribute_t int_val = dd_attribute_int(1);

         // When we create a RUM view and start an action with {"alpha":1,"bravo":2}
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_attribute_t start_action_obj = dd_attribute_object(2);
         dd_attribute_object_property_set(&start_action_obj, "alpha", &int_val);
         dd_attribute_set_int(&int_val, 2);
         dd_attribute_object_property_set(&start_action_obj, "bravo", &int_val);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, "foo", &start_action_obj);
         dd_attribute_free(&start_action_obj);

         // And then at T+2s, we explicitly stop the action
         clock.Tick(std::chrono::seconds(2));
         dd_rum_stop_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, "foo", NULL);

         // Cleanup
         dd_attribute_free(&int_val);
       },
       [](const nlohmann::json& events) {
         // Then the RUM event produced for our action has {"alpha":1,"bravo":2}
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["context"] == nlohmann::json{{"alpha", 1}, {"bravo", 2}});
       }},

      {"M merge command attributes into action-level attributes W command is "
       "StopAction",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         dd_attribute_t int_val = dd_attribute_int(1);

         // When we create a RUM view and start an action with {"alpha":1,"bravo":2}
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_attribute_t start_action_obj = dd_attribute_object(2);
         dd_attribute_object_property_set(&start_action_obj, "alpha", &int_val);
         dd_attribute_set_int(&int_val, 2);
         dd_attribute_object_property_set(&start_action_obj, "bravo", &int_val);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, "foo", &start_action_obj);
         dd_attribute_free(&start_action_obj);

         // And then at T+2s, we stop the action with {"bravo":22,"charlie":33}
         clock.Tick(std::chrono::seconds(2));
         dd_attribute_t stop_action_obj = dd_attribute_object(2);
         dd_attribute_set_int(&int_val, 22);
         dd_attribute_object_property_set(&stop_action_obj, "bravo", &int_val);
         dd_attribute_set_int(&int_val, 33);
         dd_attribute_object_property_set(&stop_action_obj, "charlie", &int_val);
         dd_rum_stop_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, "foo", &stop_action_obj);
         dd_attribute_free(&stop_action_obj);

         // Cleanup
         dd_attribute_free(&int_val);
       },
       [](const nlohmann::json& events) {
         // Then the RUM event produced for our action has
         // {"alpha":1,"bravo":22,"charlie":33}
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(
             actions[0]["context"] ==
             nlohmann::json{{"alpha", 1}, {"bravo", 22}, {"charlie", 33}}
         );
       }},

      {"M not merge command attributes into action-level attributes W command is not "
       "StopAction",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         dd_attribute_t int_val = dd_attribute_int(1);

         // When we create a RUM view and start an action with {"alpha":1,"bravo":2}
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_attribute_t start_action_obj = dd_attribute_object(2);
         dd_attribute_object_property_set(&start_action_obj, "alpha", &int_val);
         dd_attribute_set_int(&int_val, 2);
         dd_attribute_object_property_set(&start_action_obj, "bravo", &int_val);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, "foo", &start_action_obj);
         dd_attribute_free(&start_action_obj);

         // And then at T+2s, we stop the _view_ with {"bravo":22,"charlie":33}
         clock.Tick(std::chrono::seconds(2));
         dd_attribute_t stop_view_obj = dd_attribute_object(2);
         dd_attribute_set_int(&int_val, 22);
         dd_attribute_object_property_set(&stop_view_obj, "bravo", &int_val);
         dd_attribute_set_int(&int_val, 33);
         dd_attribute_object_property_set(&stop_view_obj, "charlie", &int_val);
         dd_rum_stop_view(rum, "my-view", nullptr);
         dd_attribute_free(&stop_view_obj);

         // Cleanup
         dd_attribute_free(&int_val);
       },
       [](const nlohmann::json& events) {
         // Then the RUM event produced for our action has {"alpha":1,"bravo":2}: even
         // though the command that ends the action carries attributes, they are not
         // intended as action attributes, so they're ignored.
         // (...or should we have {"alpha":1,"bravo":2,"charlie":33}?)
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(actions[0]["context"] == nlohmann::json{{"alpha", 1}, {"bravo", 2}});
       }},

      {"M merge global <- view <- action attributes",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         dd_attribute_t int_val = dd_attribute_int(1);

         // Given global RUM attributes {"able":100,"baker":200}
         dd_attribute_set_int(&int_val, 100);
         dd_rum_add_attribute(rum, "able", &int_val);
         dd_attribute_set_int(&int_val, 200);
         dd_rum_add_attribute(rum, "baker", &int_val);

         // And a view with attributes {"baker":222,"charlie":333,"dog":444}
         dd_attribute_t start_view_obj = dd_attribute_object(3);
         dd_attribute_set_int(&int_val, 222);
         dd_attribute_object_property_set(&start_view_obj, "baker", &int_val);
         dd_attribute_set_int(&int_val, 333);
         dd_attribute_object_property_set(&start_view_obj, "charlie", &int_val);
         dd_attribute_set_int(&int_val, 444);
         dd_attribute_object_property_set(&start_view_obj, "dog", &int_val);
         dd_rum_start_view(rum, "my-view", "My View", &start_view_obj);
         dd_attribute_free(&start_view_obj);

         // When we start an action with {"alpha":1,"bravo":2,"dog":"good"}
         dd_attribute_t start_action_obj = dd_attribute_object(3);
         dd_attribute_set_int(&int_val, 1);
         dd_attribute_object_property_set(&start_action_obj, "alpha", &int_val);
         dd_attribute_set_int(&int_val, 2);
         dd_attribute_object_property_set(&start_action_obj, "bravo", &int_val);
         dd_attribute_t str_good = dd_attribute_string("good");
         dd_attribute_object_property_set(&start_action_obj, "dog", &str_good);
         dd_attribute_free(&str_good);
         dd_rum_start_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, "foo", &start_action_obj);
         dd_attribute_free(&start_action_obj);

         // And then at T+2s, we explicitly stop the action
         clock.Tick(std::chrono::seconds(2));
         dd_rum_stop_action(rum, DD_RUM_ACTION_TYPE_CUSTOM, "foo", NULL);

         // Cleanup
         dd_attribute_free(&int_val);
       },
       [](const nlohmann::json& events) {
         // Then the RUM event produced for our action has
         // {"able":100,"baker":222,"charlie":333,"alpha":1,"bravo":2,"dog":"good"}
         auto actions = filter_events("action", events);
         REQUIRE(actions.size() == 1);
         REQUIRE(
             actions[0]["context"] == nlohmann::json{
                                          {"able", 100},
                                          {"baker", 222},
                                          {"charlie", 333},
                                          {"alpha", 1},
                                          {"bravo", 2},
                                          {"dog", "good"},
                                      }
         );
       }},

      // === Resource attributes, merging with view and global attributes ===

      {"M include resource-level attributes as context W provided on start",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         dd_attribute_t int_val = dd_attribute_int(1);

         // When we create a RUM view and start a resource with {"alpha":1,"bravo":2}
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_attribute_t start_resource_obj = dd_attribute_object(2);
         dd_attribute_object_property_set(&start_resource_obj, "alpha", &int_val);
         dd_attribute_set_int(&int_val, 2);
         dd_attribute_object_property_set(&start_resource_obj, "bravo", &int_val);
         dd_rum_start_resource(
             rum,
             "get-profile-123",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/123",
             &start_resource_obj
         );
         dd_attribute_free(&start_resource_obj);

         // And then at T+2s, we stop the resource
         clock.Tick(std::chrono::seconds(2));
         dd_rum_stop_resource(
             rum, "get-profile-123", 200, 12345, DD_RUM_RESOURCE_TYPE_XHR, NULL
         );

         // Cleanup
         dd_attribute_free(&int_val);
       },
       [](const nlohmann::json& events) {
         // Then the RUM event produced for our resource has {"alpha":1,"bravo":2}
         auto resources = filter_events("resource", events);
         REQUIRE(resources.size() == 1);
         REQUIRE(resources[0]["context"] == nlohmann::json{{"alpha", 1}, {"bravo", 2}});
       }},

      {"M merge attributes into resource-level attributes W StopResource is called "
       "with custom attributes",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         dd_attribute_t int_val = dd_attribute_int(1);

         // When we create a RUM view and start a resource with {"alpha":1,"bravo":2}
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_attribute_t start_resource_obj = dd_attribute_object(2);
         dd_attribute_object_property_set(&start_resource_obj, "alpha", &int_val);
         dd_attribute_set_int(&int_val, 2);
         dd_attribute_object_property_set(&start_resource_obj, "bravo", &int_val);
         dd_rum_start_resource(
             rum,
             "get-profile-123",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/123",
             &start_resource_obj
         );
         dd_attribute_free(&start_resource_obj);

         // And then at T+2s, we stop the resource with {"bravo":22,"charlie":33}
         clock.Tick(std::chrono::seconds(2));
         dd_attribute_t stop_resource_obj = dd_attribute_object(2);
         dd_attribute_set_int(&int_val, 22);
         dd_attribute_object_property_set(&stop_resource_obj, "bravo", &int_val);
         dd_attribute_set_int(&int_val, 33);
         dd_attribute_object_property_set(&stop_resource_obj, "charlie", &int_val);
         dd_rum_stop_resource(
             rum,
             "get-profile-123",
             200,
             12345,
             DD_RUM_RESOURCE_TYPE_XHR,
             &stop_resource_obj
         );
         dd_attribute_free(&stop_resource_obj);

         // Cleanup
         dd_attribute_free(&int_val);
       },
       [](const nlohmann::json& events) {
         // Then the RUM event produced for our resource has
         // {"alpha":1,"bravo":22,"charlie":33}
         auto resources = filter_events("resource", events);
         REQUIRE(resources.size() == 1);
         REQUIRE(
             resources[0]["context"] ==
             nlohmann::json{{"alpha", 1}, {"bravo", 22}, {"charlie", 33}}
         );
       }},

      {"M merge attributes into resource-level attributes W StopResourceWithError is "
       "called with custom attributes",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         dd_attribute_t int_val = dd_attribute_int(1);

         // When we create a RUM view and start a resource with {"alpha":1,"bravo":2}
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_attribute_t start_resource_obj = dd_attribute_object(2);
         dd_attribute_object_property_set(&start_resource_obj, "alpha", &int_val);
         dd_attribute_set_int(&int_val, 2);
         dd_attribute_object_property_set(&start_resource_obj, "bravo", &int_val);
         dd_rum_start_resource(
             rum,
             "get-profile-123",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/123",
             &start_resource_obj
         );
         dd_attribute_free(&start_resource_obj);

         // And then at T+2s, we stop the resource with {"bravo":22,"charlie":33}
         clock.Tick(std::chrono::seconds(2));
         dd_attribute_t stop_resource_obj = dd_attribute_object(2);
         dd_attribute_set_int(&int_val, 22);
         dd_attribute_object_property_set(&stop_resource_obj, "bravo", &int_val);
         dd_attribute_set_int(&int_val, 33);
         dd_attribute_object_property_set(&stop_resource_obj, "charlie", &int_val);
         dd_rum_stop_resource_with_error(
             rum,
             "get-profile-123",
             "Invalid format",
             "ParseError",
             "this\nis\na\nstack\ntrace\n",
             false,
             200,
             &stop_resource_obj
         );
         dd_attribute_free(&stop_resource_obj);

         // Cleanup
         dd_attribute_free(&int_val);
       },
       [](const nlohmann::json& events) {
         // Then the resulting RUM error event has {"alpha":1,"bravo":22,"charlie":33}
         auto errors = filter_events("error", events);
         REQUIRE(errors.size() == 1);
         REQUIRE(
             errors[0]["context"] ==
             nlohmann::json{{"alpha", 1}, {"bravo", 22}, {"charlie", 33}}
         );
       }},

      {"M merge global <- view <- resource attributes",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock& clock) {
         dd_attribute_t int_val = dd_attribute_int(1);

         // Given global RUM attributes {"able":100,"baker":200}
         dd_attribute_set_int(&int_val, 100);
         dd_rum_add_attribute(rum, "able", &int_val);
         dd_attribute_set_int(&int_val, 200);
         dd_rum_add_attribute(rum, "baker", &int_val);

         // And a view with attributes {"baker":222,"charlie":333,"dog":444}
         dd_attribute_t start_view_obj = dd_attribute_object(3);
         dd_attribute_set_int(&int_val, 222);
         dd_attribute_object_property_set(&start_view_obj, "baker", &int_val);
         dd_attribute_set_int(&int_val, 333);
         dd_attribute_object_property_set(&start_view_obj, "charlie", &int_val);
         dd_attribute_set_int(&int_val, 444);
         dd_attribute_object_property_set(&start_view_obj, "dog", &int_val);
         dd_rum_start_view(rum, "my-view", "My View", &start_view_obj);
         dd_attribute_free(&start_view_obj);

         // When we start a resource with {"alpha":1,"bravo":2,"dog":"good"}
         dd_attribute_t start_resource_obj = dd_attribute_object(3);
         dd_attribute_set_int(&int_val, 1);
         dd_attribute_object_property_set(&start_resource_obj, "alpha", &int_val);
         dd_attribute_set_int(&int_val, 2);
         dd_attribute_object_property_set(&start_resource_obj, "bravo", &int_val);
         dd_attribute_t str_good = dd_attribute_string("good");
         dd_attribute_object_property_set(&start_resource_obj, "dog", &str_good);
         dd_attribute_free(&str_good);
         dd_rum_start_resource(
             rum,
             "get-profile-123",
             DD_RUM_RESOURCE_METHOD_GET,
             "https://my-cool-website.biz/api/profile/123",
             &start_resource_obj
         );
         dd_attribute_free(&start_resource_obj);

         // And then at T+2s, we stop the resource
         clock.Tick(std::chrono::seconds(2));
         dd_rum_stop_resource(
             rum, "get-profile-123", 200, 12345, DD_RUM_RESOURCE_TYPE_XHR, NULL
         );

         // Cleanup
         dd_attribute_free(&int_val);
       },
       [](const nlohmann::json& events) {
         // Then the RUM event produced for our resource has
         // {"able":100,"baker":222,"charlie":333,"alpha":1,"bravo":2,"dog":"good"}
         auto resources = filter_events("resource", events);
         REQUIRE(resources.size() == 1);
         REQUIRE(
             resources[0]["context"] == nlohmann::json{
                                            {"able", 100},
                                            {"baker", 222},
                                            {"charlie", 333},
                                            {"alpha", 1},
                                            {"bravo", 2},
                                            {"dog", "good"},
                                        }
         );
       }},

      // === Error attributes ===

      {"M include custom attributes as context W provided on AddError",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock&) {
         dd_attribute_t int_val = dd_attribute_int(1);

         // When we create a RUM view and add an error with {"alpha":1,"bravo":2}
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_attribute_t add_error_obj = dd_attribute_object(2);
         dd_attribute_object_property_set(&add_error_obj, "alpha", &int_val);
         dd_attribute_set_int(&int_val, 2);
         dd_attribute_object_property_set(&add_error_obj, "bravo", &int_val);
         dd_rum_add_error(
             rum,
             DD_RUM_ERROR_SOURCE_SOURCE,
             "Something went wrong",
             "AssertionError",
             "stack\ntrace",
             &add_error_obj
         );
         dd_attribute_free(&add_error_obj);

         // Cleanup
         dd_attribute_free(&int_val);
       },
       [](const nlohmann::json& events) {
         // Then the RUM event produced for our error has {"alpha":1,"bravo":2}
         auto errors = filter_events("error", events);
         REQUIRE(errors.size() == 1);
         REQUIRE(errors[0]["context"] == nlohmann::json{{"alpha", 1}, {"bravo", 2}});
       }},

      {"M merge global <- view <- error attributes",
       [](dd_rum_config_t*) {
         // Given an ordinary RUM config
       },
       [](dd_rum_t* rum, MockClock&) {
         dd_attribute_t int_val = dd_attribute_int(1);

         // Given global RUM attributes {"able":100,"baker":200}
         dd_attribute_set_int(&int_val, 100);
         dd_rum_add_attribute(rum, "able", &int_val);
         dd_attribute_set_int(&int_val, 200);
         dd_rum_add_attribute(rum, "baker", &int_val);

         // And a view with attributes {"baker":222,"charlie":333,"dog":444}
         dd_attribute_t start_view_obj = dd_attribute_object(3);
         dd_attribute_set_int(&int_val, 222);
         dd_attribute_object_property_set(&start_view_obj, "baker", &int_val);
         dd_attribute_set_int(&int_val, 333);
         dd_attribute_object_property_set(&start_view_obj, "charlie", &int_val);
         dd_attribute_set_int(&int_val, 444);
         dd_attribute_object_property_set(&start_view_obj, "dog", &int_val);
         dd_rum_start_view(rum, "my-view", "My View", &start_view_obj);
         dd_attribute_free(&start_view_obj);

         // When we add an error with {"alpha":1,"bravo":2,"dog":"good"}
         dd_attribute_t add_error_obj = dd_attribute_object(3);
         dd_attribute_set_int(&int_val, 1);
         dd_attribute_object_property_set(&add_error_obj, "alpha", &int_val);
         dd_attribute_set_int(&int_val, 2);
         dd_attribute_object_property_set(&add_error_obj, "bravo", &int_val);
         dd_attribute_t str_good = dd_attribute_string("good");
         dd_attribute_object_property_set(&add_error_obj, "dog", &str_good);
         dd_attribute_free(&str_good);
         dd_rum_add_error(
             rum,
             DD_RUM_ERROR_SOURCE_SOURCE,
             "Something went wrong",
             "AssertionError",
             "stack\ntrace",
             &add_error_obj
         );
         dd_attribute_free(&add_error_obj);

         // Cleanup
         dd_attribute_free(&int_val);
       },
       [](const nlohmann::json& events) {
         // Then the RUM event produced for our error has
         // {"able":100,"baker":222,"charlie":333,"alpha":1,"bravo":2,"dog":"good"}
         auto errors = filter_events("error", events);
         REQUIRE(errors.size() == 1);
         REQUIRE(
             errors[0]["context"] == nlohmann::json{
                                         {"able", 100},
                                         {"baker", 222},
                                         {"charlie", 333},
                                         {"alpha", 1},
                                         {"bravo", 2},
                                         {"dog", "good"},
                                     }
         );
       }},

      // === Operations ===

      {"M emit start and end vital events W operation succeeds",
       [](dd_rum_config_t*) {},
       [](dd_rum_t* rum, MockClock& clock) {
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_operation(rum, "checkout", nullptr, nullptr);
         clock.Tick(std::chrono::milliseconds(500));
         dd_rum_succeed_operation(rum, "checkout", nullptr, nullptr);
       },
       [](const nlohmann::json& events) {
         auto vitals = filter_events("vital", events);
         REQUIRE(vitals.size() == 2);

         RequireEventMatch(vitals[0], DATADOG_RUM_EVENT_LITERAL(R"({
           "type": "vital",
           "date": 1700000000000,
           "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
           "os": {
             "name": "MockOS",
             "version": "1.0.0",
             "build": "12345",
             "version_major": "1"
           },
           "device": {
             "type": "desktop",
             "name": "MockDevice",
             "model": "MockModel",
             "brand": "MockBrand",
             "architecture": "x86_64",
             "locale": "en-US",
             "time_zone": "UTC"
           },
           "application": {"id": "a991ca10-4004-4004-4004-beefbeefbeef"},
           "session": {"id": "${__NONZERO_UUID__}", "type": "user"},
           "view": {
             "id": "${__NONZERO_UUID__}",
             "url": "my-view",
             "name": "My View"
           },
           "vital": {
             "name": "checkout",
             "type": "operation_step",
             "step_type": "start",
             "id": "${__NONZERO_UUID__}"
           },
           "_dd": {"format_version": 2}
         })"));

         RequireEventMatch(vitals[1], DATADOG_RUM_EVENT_LITERAL(R"({
           "type": "vital",
           "date": 1700000000500,
           "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
           "os": {
             "name": "MockOS",
             "version": "1.0.0",
             "build": "12345",
             "version_major": "1"
           },
           "device": {
             "type": "desktop",
             "name": "MockDevice",
             "model": "MockModel",
             "brand": "MockBrand",
             "architecture": "x86_64",
             "locale": "en-US",
             "time_zone": "UTC"
           },
           "application": {"id": "a991ca10-4004-4004-4004-beefbeefbeef"},
           "session": {"id": "${__NONZERO_UUID__}", "type": "user"},
           "view": {
             "id": "${__NONZERO_UUID__}",
             "url": "my-view",
             "name": "My View"
           },
           "vital": {
             "name": "checkout",
             "type": "operation_step",
             "step_type": "end",
             "id": "${__NONZERO_UUID__}"
           },
           "_dd": {"format_version": 2}
         })"));

         REQUIRE(vitals[1]["vital"].count("failure_reason") == 0);
       }},

      {"M emit end vital with failure_reason W operation fails with error",
       [](dd_rum_config_t*) {},
       [](dd_rum_t* rum, MockClock&) {
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_operation(rum, "upload", nullptr, nullptr);
         dd_rum_fail_operation(
             rum, "upload", DD_RUM_FAILURE_REASON_ERROR, nullptr, nullptr
         );
       },
       [](const nlohmann::json& events) {
         auto vitals = filter_events("vital", events);
         REQUIRE(vitals.size() == 2);

         RequireEventMatch(vitals[1], DATADOG_RUM_EVENT_LITERAL(R"({
           "type": "vital",
           "date": 1700000000000,
           "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
           "os": {
             "name": "MockOS",
             "version": "1.0.0",
             "build": "12345",
             "version_major": "1"
           },
           "device": {
             "type": "desktop",
             "name": "MockDevice",
             "model": "MockModel",
             "brand": "MockBrand",
             "architecture": "x86_64",
             "locale": "en-US",
             "time_zone": "UTC"
           },
           "application": {"id": "a991ca10-4004-4004-4004-beefbeefbeef"},
           "session": {"id": "${__NONZERO_UUID__}", "type": "user"},
           "view": {
             "id": "${__NONZERO_UUID__}",
             "url": "my-view",
             "name": "My View"
           },
           "vital": {
             "name": "upload",
             "type": "operation_step",
             "step_type": "end",
             "id": "${__NONZERO_UUID__}",
             "failure_reason": "error"
           },
           "_dd": {"format_version": 2}
         })"));
       }},

      {"M include operation_key in vital events W operation started with key",
       [](dd_rum_config_t*) {},
       [](dd_rum_t* rum, MockClock&) {
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_operation(rum, "checkout", "cart-42", nullptr);
         dd_rum_succeed_operation(rum, "checkout", "cart-42", nullptr);
       },
       [](const nlohmann::json& events) {
         auto vitals = filter_events("vital", events);
         REQUIRE(vitals.size() == 2);

         RequireEventMatch(vitals[0], DATADOG_RUM_EVENT_LITERAL(R"({
           "type": "vital",
           "date": 1700000000000,
           "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
           "os": {
             "name": "MockOS",
             "version": "1.0.0",
             "build": "12345",
             "version_major": "1"
           },
           "device": {
             "type": "desktop",
             "name": "MockDevice",
             "model": "MockModel",
             "brand": "MockBrand",
             "architecture": "x86_64",
             "locale": "en-US",
             "time_zone": "UTC"
           },
           "application": {"id": "a991ca10-4004-4004-4004-beefbeefbeef"},
           "session": {"id": "${__NONZERO_UUID__}", "type": "user"},
           "view": {
             "id": "${__NONZERO_UUID__}",
             "url": "my-view",
             "name": "My View"
           },
           "vital": {
             "name": "checkout",
             "type": "operation_step",
             "step_type": "start",
             "id": "${__NONZERO_UUID__}",
             "operation_key": "cart-42"
           },
           "_dd": {"format_version": 2}
         })"));

         RequireEventMatch(vitals[1], DATADOG_RUM_EVENT_LITERAL(R"({
           "type": "vital",
           "date": 1700000000000,
           "ddtags": "service:mock-service,version:mock-application-version,env:mock-env,sdk_version:1.2.3",
           "os": {
             "name": "MockOS",
             "version": "1.0.0",
             "build": "12345",
             "version_major": "1"
           },
           "device": {
             "type": "desktop",
             "name": "MockDevice",
             "model": "MockModel",
             "brand": "MockBrand",
             "architecture": "x86_64",
             "locale": "en-US",
             "time_zone": "UTC"
           },
           "application": {"id": "a991ca10-4004-4004-4004-beefbeefbeef"},
           "session": {"id": "${__NONZERO_UUID__}", "type": "user"},
           "view": {
             "id": "${__NONZERO_UUID__}",
             "url": "my-view",
             "name": "My View"
           },
           "vital": {
             "name": "checkout",
             "type": "operation_step",
             "step_type": "end",
             "id": "${__NONZERO_UUID__}",
             "operation_key": "cart-42"
           },
           "_dd": {"format_version": 2}
         })"));
       }},

      // Attribute merging tests for operations
      {"M include command attributes in start vital W StartOperation with "
       "attributes",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock&) {
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_attribute_t attrs = dd_attribute_object(2);
         dd_attribute_t cart_id = dd_attribute_string("cart-123");
         dd_attribute_t item_count = dd_attribute_int(3);
         dd_attribute_object_property_set(&attrs, "checkout.cart_id", &cart_id);
         dd_attribute_object_property_set(&attrs, "checkout.item_count", &item_count);
         dd_rum_start_operation(rum, "checkout", "", &attrs);
         dd_attribute_free(&cart_id);
         dd_attribute_free(&item_count);
         dd_attribute_free(&attrs);
       },
       [](const nlohmann::json& events) {
         auto vitals = filter_events("vital", events);
         REQUIRE(vitals.size() == 1);
         REQUIRE(vitals[0]["vital"]["step_type"] == "start");
         REQUIRE(
             vitals[0]["context"] ==
             nlohmann::json{
                 {"checkout.cart_id", "cart-123"}, {"checkout.item_count", 3}
             }
         );
       }},

      {"M include command attributes in end vital W SucceedOperation with "
       "attributes",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock&) {
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_operation(rum, "upload", nullptr, nullptr);
         dd_attribute_t attrs = dd_attribute_object(1);
         dd_attribute_t bytes = dd_attribute_int(1024000);
         dd_attribute_object_property_set(&attrs, "upload.bytes", &bytes);
         dd_rum_succeed_operation(rum, "upload", "", &attrs);
         dd_attribute_free(&bytes);
         dd_attribute_free(&attrs);
       },
       [](const nlohmann::json& events) {
         auto vitals = filter_events("vital", events);
         REQUIRE(vitals.size() == 2);
         REQUIRE(vitals[1]["vital"]["step_type"] == "end");
         REQUIRE(vitals[1]["context"] == nlohmann::json{{"upload.bytes", 1024000}});
       }},

      {"M include command attributes in end vital W FailOperation with "
       "attributes",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock&) {
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_operation(rum, "login", nullptr, nullptr);
         dd_attribute_t attrs = dd_attribute_object(2);
         dd_attribute_t error_code = dd_attribute_string("INVALID_CREDS");
         dd_attribute_t attempt_count = dd_attribute_int(3);
         dd_attribute_object_property_set(&attrs, "error.code", &error_code);
         dd_attribute_object_property_set(&attrs, "attempt.count", &attempt_count);
         dd_rum_fail_operation(rum, "login", DD_RUM_FAILURE_REASON_ERROR, "", &attrs);
         dd_attribute_free(&error_code);
         dd_attribute_free(&attempt_count);
         dd_attribute_free(&attrs);
       },
       [](const nlohmann::json& events) {
         auto vitals = filter_events("vital", events);
         REQUIRE(vitals.size() == 2);
         REQUIRE(vitals[1]["vital"]["step_type"] == "end");
         REQUIRE(vitals[1]["vital"]["failure_reason"] == "error");
         REQUIRE(
             vitals[1]["context"] ==
             nlohmann::json{{"error.code", "INVALID_CREDS"}, {"attempt.count", 3}}
         );
       }},

      {"M merge global <- view <- command attributes in vital events",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock&) {
         // Global: {"able":100, "baker":200}
         dd_attribute_t able = dd_attribute_int(100);
         dd_attribute_t baker = dd_attribute_int(200);
         dd_rum_add_attribute(rum, "able", &able);
         dd_rum_add_attribute(rum, "baker", &baker);
         dd_attribute_free(&able);
         dd_attribute_free(&baker);

         // View: {"baker":222, "charlie":333, "dog":444}
         dd_attribute_t view_attrs = dd_attribute_object(3);
         dd_attribute_t baker_view = dd_attribute_int(222);  // shadows global
         dd_attribute_t charlie = dd_attribute_int(333);
         dd_attribute_t dog_view = dd_attribute_int(444);
         dd_attribute_object_property_set(&view_attrs, "baker", &baker_view);
         dd_attribute_object_property_set(&view_attrs, "charlie", &charlie);
         dd_attribute_object_property_set(&view_attrs, "dog", &dog_view);
         dd_rum_start_view(rum, "my-view", "My View", &view_attrs);
         dd_attribute_free(&baker_view);
         dd_attribute_free(&charlie);
         dd_attribute_free(&dog_view);
         dd_attribute_free(&view_attrs);

         // Operation: {"alpha":1, "bravo":2, "dog":"good"}
         dd_attribute_t op_attrs = dd_attribute_object(3);
         dd_attribute_t alpha = dd_attribute_int(1);
         dd_attribute_t bravo = dd_attribute_int(2);
         dd_attribute_t dog_op = dd_attribute_string("good");  // shadows view
         dd_attribute_object_property_set(&op_attrs, "alpha", &alpha);
         dd_attribute_object_property_set(&op_attrs, "bravo", &bravo);
         dd_attribute_object_property_set(&op_attrs, "dog", &dog_op);
         dd_rum_start_operation(rum, "checkout", "", &op_attrs);
         dd_attribute_free(&alpha);
         dd_attribute_free(&bravo);
         dd_attribute_free(&dog_op);
         dd_attribute_free(&op_attrs);
       },
       [](const nlohmann::json& events) {
         auto vitals = filter_events("vital", events);
         REQUIRE(vitals.size() == 1);
         // Result: global + view + operation, with operation > view > global precedence
         REQUIRE(
             vitals[0]["context"] == nlohmann::json{
                                         {"able", 100},   // from global
                                         {"baker", 222},  // from view (shadowed global)
                                         {"charlie", 333},  // from view
                                         {"alpha", 1},      // from operation
                                         {"bravo", 2},      // from operation
                                         {"dog", "good"}
                                         // from operation (shadowed view and global)
                                     }
         );
       }},

      {"M merge global <- command attributes W operation emitted without active view",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock&) {
         // Global: {"env":"production", "version":"1.2.3"}
         dd_attribute_t env = dd_attribute_string("production");
         dd_attribute_t version = dd_attribute_string("1.2.3");
         dd_rum_add_attribute(rum, "env", &env);
         dd_rum_add_attribute(rum, "version", &version);
         dd_attribute_free(&env);
         dd_attribute_free(&version);

         // No view started - operation runs in background
         dd_attribute_t op_attrs = dd_attribute_object(2);
         dd_attribute_t task_name = dd_attribute_string("sync");
         dd_attribute_t env_op = dd_attribute_string("staging");  // shadows global
         dd_attribute_object_property_set(&op_attrs, "task.name", &task_name);
         dd_attribute_object_property_set(&op_attrs, "env", &env_op);
         dd_rum_start_operation(rum, "background-sync", "", &op_attrs);
         dd_attribute_free(&task_name);
         dd_attribute_free(&env_op);
         dd_attribute_free(&op_attrs);
       },
       [](const nlohmann::json& events) {
         auto vitals = filter_events("vital", events);
         REQUIRE(vitals.size() == 1);
         REQUIRE(vitals[0]["view"]["id"] == "00000000-0000-0000-0000-000000000000");
         REQUIRE(
             vitals[0]["context"] ==
             nlohmann::json{
                 {"env", "staging"},    // from operation (shadowed global)
                 {"version", "1.2.3"},  // from global
                 {"task.name", "sync"}  // from operation
             }
         );
       }},

      {"M not merge StartOperation and SucceedOperation attributes "
       "together",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock&) {
         dd_rum_start_view(rum, "my-view", "My View", nullptr);

         // StartOperation with {"start.timestamp":"2024-01-01"}
         dd_attribute_t start_attrs = dd_attribute_object(1);
         dd_attribute_t start_ts = dd_attribute_string("2024-01-01");
         dd_attribute_object_property_set(&start_attrs, "start.timestamp", &start_ts);
         dd_rum_start_operation(rum, "upload", "", &start_attrs);
         dd_attribute_free(&start_ts);
         dd_attribute_free(&start_attrs);

         // SucceedOperation with {"end.timestamp":"2024-01-02", "bytes":5000}
         dd_attribute_t succeed_attrs = dd_attribute_object(2);
         dd_attribute_t end_ts = dd_attribute_string("2024-01-02");
         dd_attribute_t bytes = dd_attribute_int(5000);
         dd_attribute_object_property_set(&succeed_attrs, "end.timestamp", &end_ts);
         dd_attribute_object_property_set(&succeed_attrs, "bytes", &bytes);
         dd_rum_succeed_operation(rum, "upload", "", &succeed_attrs);
         dd_attribute_free(&end_ts);
         dd_attribute_free(&bytes);
         dd_attribute_free(&succeed_attrs);
       },
       [](const nlohmann::json& events) {
         auto vitals = filter_events("vital", events);
         REQUIRE(vitals.size() == 2);

         // Start event has only start attributes
         REQUIRE(vitals[0]["vital"]["step_type"] == "start");
         REQUIRE(
             vitals[0]["context"] == nlohmann::json{{"start.timestamp", "2024-01-01"}}
         );

         // End event has only end attributes (not merged with start)
         REQUIRE(vitals[1]["vital"]["step_type"] == "end");
         REQUIRE(
             vitals[1]["context"] ==
             nlohmann::json{{"end.timestamp", "2024-01-02"}, {"bytes", 5000}}
         );
       }},

      {"M omit context field in vital event W no attributes provided",
       [](dd_rum_config*) {},
       [](dd_rum_t* rum, MockClock&) {
         dd_rum_start_view(rum, "my-view", "My View", nullptr);
         dd_rum_start_operation(rum, "checkout", nullptr, nullptr);    // no attributes
         dd_rum_succeed_operation(rum, "checkout", nullptr, nullptr);  // no attributes
       },
       [](const nlohmann::json& events) {
         auto vitals = filter_events("vital", events);
         REQUIRE(vitals.size() == 2);
         REQUIRE(vitals[0].count("context") == 0);
         REQUIRE(vitals[1].count("context") == 0);
       }},
  };
  for (const auto& tt : tests) {
    DYNAMIC_SECTION(tt.name) {
      // Given a RUM config modified as our test case demands. Default
      // track_anonymous_user to false here so that unrelated test cases' event
      // assertions aren't disrupted by a usr.anonymous_id value they don't expect.
      dd_rum_config_t* config =
          dd_rum_config_create("a991ca10-4004-4004-4004-beefbeefbeef");
      dd_rum_config_set_track_anonymous_user(config, false);
      tt.config_func(config);

      // And a started SDK with RUM initialized from that config
      auto test = CoreTestHarness::Init();
      test.clock.FreezeAtMilliseconds(1700000000000);
      dd_core_t* core = CoreTestHarness::WrapForC(test);
      dd_rum_t* rum = dd_rum_init(core, config);
      dd_rum_config_destroy(config);
      REQUIRE(rum);
      REQUIRE(dd_core_start(core));

      // When we perform the actions in our test case's callback
      tt.func(rum, test.clock);

      // And stop the core to flush all events and HTTP requests
      dd_core_stop(core);

      // Then RUM sends 0 or more JSON events, as newline-delimited JSON
      for (const MockHttpRequest& req : test.client.requests) {
        REQUIRE(
            req.headers.find("Content-Type: text/plain;charset=UTF-8") !=
            std::string::npos
        );
      }
      nlohmann::json events;
      if (!test.client.requests.empty()) {
        events = MergeNdjson(test.client.requests);
      }

      // And the SDK produces no diagnostic errors or warnings
      REQUIRE(test.diagnostics.warning.size() == 0);
      REQUIRE(test.diagnostics.error.size() == 0);

      // And the assertions in our test case's assert callback hold true
      tt.assert_func(events);

      // Cleanup
      dd_rum_destroy(rum);
      dd_core_destroy(core);
    }
  }
}

namespace {
constexpr const char* TIMESERIES_APPLICATION_ID =
    "a991ca10-4004-4004-4004-beefbeefbeef";

bool TimeseriesEnabled(const dd_rum_config_t& c_config) {
  MockClock clock;
  return RumTestAccess::IsTimeseriesEnabled(impl::Rum(c_config.config, clock, {}));
}

bool AppForeground(const dd_rum_config_t& c_config) {
  MockClock clock;
  return RumTestAccess::IsAppForeground(impl::Rum(c_config.config, clock, {}));
}

void SetTimeseriesTypes(dd_rum_config_t* config, uint32_t types) {
  dd_rum_timeseries_config_t ts{};
  dd_rum_timeseries_config_init(&ts, true);
  ts.types = types;
  dd_rum_config_set_timeseries_config(config, &ts);
}
}  // namespace

TEST_CASE("dd_rum_timeseries_config_init", "[unit][rum][c-api]") {
  SECTION("M collect all types with the given initial state W initialized") {
    const bool initial_is_foreground = GENERATE(true, false);
    dd_rum_timeseries_config_t config{};
    dd_rum_timeseries_config_init(&config, initial_is_foreground);
    REQUIRE(
        config.types == (DD_RUM_TIMESERIES_TYPE_CPU | DD_RUM_TIMESERIES_TYPE_MEMORY)
    );
    REQUIRE(config.initial_is_foreground == initial_is_foreground);
  }

  SECTION("M safely do nothing W config is null") {
    dd_rum_timeseries_config_init(nullptr, true);
  }
}

TEST_CASE("dd_rum_config timeseries", "[unit][rum][c-api]") {
  dd_rum_config_t* config = dd_rum_config_create(TIMESERIES_APPLICATION_ID);
  REQUIRE(config != nullptr);

  SECTION("M be disabled W created") { REQUIRE_FALSE(TimeseriesEnabled(*config)); }

  SECTION(
      "M pass the initial foreground state on W dd_rum_config_set_timeseries_config"
  ) {
    const bool initial_is_foreground = GENERATE(true, false);
    dd_rum_timeseries_config_t ts{};
    dd_rum_timeseries_config_init(&ts, initial_is_foreground);
    dd_rum_config_set_timeseries_config(config, &ts);
    REQUIRE(TimeseriesEnabled(*config));
    REQUIRE(AppForeground(*config) == initial_is_foreground);
  }

  SECTION("M safely do nothing W setter arguments are null") {
    dd_rum_timeseries_config_t ts{};
    dd_rum_timeseries_config_init(&ts, true);
    dd_rum_config_set_timeseries_config(nullptr, &ts);
    dd_rum_config_set_timeseries_config(config, nullptr);
    REQUIRE_FALSE(TimeseriesEnabled(*config));
  }

  SECTION("M enable timeseries W types are valid") {
    const uint32_t mask = GENERATE(
        static_cast<uint32_t>(DD_RUM_TIMESERIES_TYPE_CPU),
        static_cast<uint32_t>(DD_RUM_TIMESERIES_TYPE_MEMORY),
        static_cast<uint32_t>(
            DD_RUM_TIMESERIES_TYPE_CPU | DD_RUM_TIMESERIES_TYPE_MEMORY
        ),
        static_cast<uint32_t>(DD_RUM_TIMESERIES_TYPE_CPU | 0x80u)
    );
    SetTimeseriesTypes(config, mask);
    REQUIRE(TimeseriesEnabled(*config));
  }

  SECTION("M keep timeseries disabled W mask is zero or has only unknown bits") {
    SetTimeseriesTypes(config, GENERATE(0u, 0x80u, 0xFFFFFFFCu));
    REQUIRE_FALSE(TimeseriesEnabled(*config));
    MockClock clock;
    REQUIRE(
        impl::RumScopeDependencies(config->config, clock, {})
            .collected_sessions_registry == nullptr
    );
  }

  SECTION("M disable timeseries W set again with no types") {
    SetTimeseriesTypes(config, DD_RUM_TIMESERIES_TYPE_CPU);
    REQUIRE(TimeseriesEnabled(*config));
    SetTimeseriesTypes(config, 0u);
    REQUIRE_FALSE(TimeseriesEnabled(*config));
  }

  dd_rum_config_destroy(config);
}

TEST_CASE("dd_rum_on_app_foreground / dd_rum_on_app_background", "[unit][rum][c-api]") {
  SECTION("M safely do nothing W rum is null") {
    dd_rum_on_app_foreground(nullptr);
    dd_rum_on_app_background(nullptr);
  }

  SECTION("M accept reports before, during and after the SDK runs") {
    auto test = CoreTestHarness::Init();
    dd_core_t* core = CoreTestHarness::WrapForC(test);
    dd_rum_config_t* config = dd_rum_config_create(TIMESERIES_APPLICATION_ID);
    dd_rum_timeseries_config_t ts{};
    dd_rum_timeseries_config_init(&ts, false);
    dd_rum_config_set_timeseries_config(config, &ts);

    dd_rum_t* rum = dd_rum_init(core, config);
    dd_rum_config_destroy(config);
    REQUIRE(rum != nullptr);
    dd_rum_on_app_foreground(rum);
    REQUIRE(dd_core_start(core));
    dd_rum_on_app_background(rum);
    dd_rum_on_app_foreground(rum);
    dd_core_stop(core);
    dd_rum_on_app_background(rum);

    REQUIRE(test.diagnostics.error.empty());
    dd_rum_destroy(rum);
    dd_core_destroy(core);
  }
}
