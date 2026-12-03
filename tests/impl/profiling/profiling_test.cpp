// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/profiling/profiling.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "datadog/impl/core/feature_message.hpp"
#include "datadog/impl/core/feature_read.hpp"
#include "datadog/impl/core/http/body_writer.hpp"
#include "datadog/impl/core/http/request_builder.hpp"
#include "datadog/impl/profiling/profile_frame.hpp"

#include "mock/filesystem.hpp"
#include "mock/profiler_backend.hpp"
#include "mock/tlv.hpp"
#include "support/catch.hpp"
#include "support/context.hpp"
#include "support/core.hpp"
#include "support/diagnostics.hpp"
#include "support/feature.hpp"

using namespace datadog::impl;

TEST_CASE("Profiling storage config", "[unit][profiling]") {
  auto profiling = std::make_shared<impl::Profiling>(
      std::make_unique<MockProfilerBackend>(), ProfilerBackendSettings{}
  );
  const FeatureStorageConfig config = profiling->GetStorageConfig();

  // Each profile is stored in a batch file of its own, since an upload takes one
  // profile
  REQUIRE(config.max_writes_per_file == 1);

  // The limits leave room for a profile of 10 MB, which the default of 512 KB per event
  // would not, along with what is stored with it
  const size_t ten_mb = static_cast<size_t>(10) * 1024 * 1024;
  REQUIRE(config.max_event_size.has_value());
  REQUIRE(config.max_file_size.has_value());
  REQUIRE(*config.max_event_size > ten_mb);
  REQUIRE(*config.max_file_size >= *config.max_event_size);
}

namespace {

/** The mock Core context, with the given tracking consent. */
static CoreContext make_context(datadog::TrackingConsent consent) {
  CoreContext context = MOCK_CONTEXT;
  context.tracking_consent = consent;
  return context;
}

/**
 * A Profiling feature that owns a mock profiler, and a Core context that starts with a
 * tracking consent. It has a harness that operates the feature as a running Core would,
 * and functions that change the consent as the Core does: one that delivers a context
 * update with a tracking consent while the Core runs, and one that changes it while the
 * Core is stopped.
 */
class ProfilingFixture {
 public:
  MockProfilerBackend& profiler;
  std::shared_ptr<impl::Profiling> profiling;
  CoreContext context;
  FeatureTest test;

  explicit ProfilingFixture(datadog::TrackingConsent initial_consent)
      : ProfilingFixture(std::make_unique<MockProfilerBackend>(), initial_consent) {}

  void Start() { test.Start(profiling); }

  void Stop() { test.Stop(profiling); }

  void SendConsent(datadog::TrackingConsent consent) {
    context.tracking_consent = consent;
    _handle_message(ContextChangedMessage{context});
  }

  // Like Core::SetTrackingConsent() when the Core is not running: the Core's context
  // changes at once, but the message bus is detached, so no message reaches the feature
  void ChangeConsentWhileStopped(datadog::TrackingConsent consent) {
    context.tracking_consent = consent;
    test.UpdateContext([consent](CoreContext& ctx) { ctx.tracking_consent = consent; });
  }

 private:
  // Keeps a reference to the profiler before the feature takes ownership of it
  ProfilingFixture(
      std::unique_ptr<MockProfilerBackend> mock_profiler,
      datadog::TrackingConsent initial_consent
  )
      : profiler(*mock_profiler),
        profiling(
            std::make_shared<impl::Profiling>(
                std::move(mock_profiler),
                ProfilerBackendSettings{"my-service", "staging", "1.2.3"}
            )
        ),
        context(make_context(initial_consent)),
        test(context),
        _handle_message(*profiling->MakeMessageHandler()) {}

  std::function<void(const FeatureMessage&)> _handle_message;
};

}  // namespace

TEST_CASE("Profiling feature lifecycle", "[unit][profiling]") {
  using datadog::TrackingConsent;

  SECTION("M configure and start the profiler W the core starts with consent granted") {
    ProfilingFixture f(TrackingConsent::Granted);

    // When the core starts
    f.Start();

    // Then the profiler is configured with the app's identity, then started
    REQUIRE(f.profiler.CountCalls("init") == 1);
    REQUIRE(f.profiler.CountCalls("start") == 1);
    REQUIRE(f.profiler.last_settings.service == "my-service");
    REQUIRE(f.profiler.last_settings.env == "staging");
    REQUIRE(f.profiler.last_settings.version == "1.2.3");
    REQUIRE(f.test.diagnostic_messages.empty());
  }

  SECTION("M start the profiler W the core starts with consent pending") {
    // Given consent that is pending: the profiles are held, until consent is granted,
    // by the storage that they are written to
    ProfilingFixture f(TrackingConsent::Pending);

    f.Start();

    REQUIRE(f.profiler.CountCalls("init") == 1);
    REQUIRE(f.profiler.CountCalls("start") == 1);
    REQUIRE(f.test.diagnostic_messages.empty());
  }

  SECTION("M not start the profiler W the core starts with consent not granted") {
    ProfilingFixture f(TrackingConsent::NotGranted);

    f.Start();

    // Then the profiler is never touched, including when the core stops
    f.Stop();
    REQUIRE(f.profiler.CountCalls("init") == 0);
    REQUIRE(f.profiler.CountCalls("start") == 0);
    REQUIRE(f.profiler.CountCalls("stop") == 0);
  }

  SECTION("M start the profiler W consent is granted after the core starts") {
    ProfilingFixture f(TrackingConsent::NotGranted);
    f.Start();
    REQUIRE(f.profiler.CountCalls("start") == 0);

    // When consent is granted
    f.SendConsent(TrackingConsent::Granted);

    // Then the profiler is configured and started
    REQUIRE(f.profiler.CountCalls("init") == 1);
    REQUIRE(f.profiler.CountCalls("start") == 1);
  }

  SECTION("M keep the profiler running W consent changes between pending and granted") {
    ProfilingFixture f(TrackingConsent::Pending);

    // When consent is granted, then pending again
    f.Start();
    f.SendConsent(TrackingConsent::Granted);
    f.SendConsent(TrackingConsent::Pending);

    // Then the profiler is set up and started once, and never stopped
    REQUIRE(f.profiler.CountCalls("init") == 1);
    REQUIRE(f.profiler.CountCalls("start") == 1);
    REQUIRE(f.profiler.CountCalls("stop") == 0);
  }

  SECTION("M stop the profiler W consent is withdrawn") {
    ProfilingFixture f(TrackingConsent::Granted);

    // When consent is revoked
    f.Start();
    f.SendConsent(TrackingConsent::NotGranted);

    // Then the profiler is stopped
    REQUIRE(f.profiler.CountCalls("stop") == 1);
  }

  SECTION("M stop the profiler W consent is refused while pending") {
    ProfilingFixture f(TrackingConsent::Pending);

    f.Start();
    f.SendConsent(TrackingConsent::NotGranted);

    REQUIRE(f.profiler.CountCalls("stop") == 1);
  }

  SECTION("M restart the profiler W consent is granted again") {
    ProfilingFixture f(TrackingConsent::Granted);

    // When consent is revoked, then granted again
    f.Start();
    f.SendConsent(TrackingConsent::NotGranted);
    f.SendConsent(TrackingConsent::Granted);

    // Then the profiler has been set up and started twice, and stopped once
    REQUIRE(f.profiler.CountCalls("init") == 2);
    REQUIRE(f.profiler.CountCalls("start") == 2);
    REQUIRE(f.profiler.CountCalls("stop") == 1);
  }

  SECTION("M stop the profiler W the core stops") {
    ProfilingFixture f(TrackingConsent::Granted);

    f.Start();
    f.Stop();

    REQUIRE(f.profiler.CountCalls("stop") == 1);
  }

  SECTION("M not start the profiler W consent arrives after the core stops") {
    // When a late context update arrives after the core has stopped
    ProfilingFixture f(TrackingConsent::NotGranted);
    f.Start();
    f.Stop();
    f.SendConsent(TrackingConsent::Granted);

    // Then the profiler is not started
    REQUIRE(f.profiler.CountCalls("init") == 0);
    REQUIRE(f.profiler.CountCalls("start") == 0);
  }

  SECTION("M start and stop the profiler for each run W the core is restarted") {
    ProfilingFixture f(TrackingConsent::Granted);

    // When the core runs twice
    f.Start();
    f.Stop();
    f.Start();
    f.Stop();

    // Then the profiler has been set up, started, and stopped once per run
    REQUIRE(f.profiler.CountCalls("init") == 2);
    REQUIRE(f.profiler.CountCalls("start") == 2);
    REQUIRE(f.profiler.CountCalls("stop") == 2);
    REQUIRE(f.test.diagnostic_messages.empty());
  }

  SECTION("M start the profiler W the core is restarted with consent unchanged") {
    ProfilingFixture f(TrackingConsent::Granted);

    // When the core is restarted
    f.Start();
    f.Stop();
    f.Start();

    // Then the profiler starts again at once, with the consent that the core has
    REQUIRE(f.profiler.CountCalls("start") == 2);
  }

  SECTION("M not start the profiler W consent was refused while the core was stopped") {
    ProfilingFixture f(TrackingConsent::Granted);

    // When consent is refused after the core stops, which the feature is not told of
    // because the message bus is detached, and the core is started again
    f.Start();
    f.Stop();
    f.ChangeConsentWhileStopped(TrackingConsent::NotGranted);
    f.Start();

    // Then the profiler is not started for the second run, not even briefly
    REQUIRE(f.profiler.CountCalls("start") == 1);
    REQUIRE(f.profiler.CountCalls("stop") == 1);
  }

  SECTION(
      "M not start the profiler W consent was refused before the core first started"
  ) {
    ProfilingFixture f(TrackingConsent::Granted);

    // When consent is refused after the feature is created, but before the core starts
    f.ChangeConsentWhileStopped(TrackingConsent::NotGranted);
    f.Start();

    // Then the profiler is never touched
    REQUIRE(f.profiler.CountCalls("init") == 0);
    REQUIRE(f.profiler.CountCalls("start") == 0);
  }

  SECTION("M start the profiler W consent was granted while the core was stopped") {
    ProfilingFixture f(TrackingConsent::NotGranted);

    // When consent is granted before the core starts
    f.ChangeConsentWhileStopped(TrackingConsent::Granted);
    f.Start();

    // Then the profiler starts with the run, without waiting for a context update
    REQUIRE(f.profiler.CountCalls("start") == 1);
  }

  SECTION("M warn and not start W init fails") {
    ProfilingFixture f(TrackingConsent::Granted);
    f.profiler.init_result = false;

    // When the profiler can't be configured
    f.Start();

    // Then a warning is logged and the profiler is not started
    REQUIRE(f.profiler.CountCalls("start") == 0);
    REQUIRE(f.test.diagnostic_messages.size() == 1);
    REQUIRE(f.test.diagnostic_messages[0].level == datadog::DiagnosticLevel::Warning);
    REQUIRE(
        f.test.diagnostic_messages[0].text ==
        "Profiling is not running: the profiler could not be configured, so no "
        "profiles "
        "will be collected or uploaded"
    );

    // And a later stop doesn't touch a profiler that never started
    f.Stop();
    REQUIRE(f.profiler.CountCalls("stop") == 0);
  }

  SECTION("M warn and not stop W start fails") {
    ProfilingFixture f(TrackingConsent::Granted);
    f.profiler.start_result = false;

    // When the profiler can't be started
    f.Start();
    f.Stop();

    // Then a warning is logged and the profiler is never stopped
    REQUIRE(f.profiler.CountCalls("init") == 1);
    REQUIRE(f.profiler.CountCalls("start") == 1);
    REQUIRE(f.test.diagnostic_messages.size() == 1);
    REQUIRE(f.test.diagnostic_messages[0].level == datadog::DiagnosticLevel::Warning);
    REQUIRE(
        f.test.diagnostic_messages[0].text ==
        "Profiling is not running: the profiler could not be started, so no profiles "
        "will be collected or uploaded"
    );
    REQUIRE(f.profiler.CountCalls("stop") == 0);
  }

  SECTION(
      "M not retry the profiler W unrelated context updates follow a failed start"
  ) {
    ProfilingFixture f(TrackingConsent::Granted);
    f.profiler.start_result = false;

    // When a start fails, then further context updates arrive with unchanged consent
    f.Start();
    f.SendConsent(TrackingConsent::Granted);
    f.SendConsent(TrackingConsent::Granted);
    f.SendConsent(TrackingConsent::Granted);

    // Then the start isn't retried and the warning isn't repeated
    REQUIRE(f.profiler.CountCalls("start") == 1);
    REQUIRE(f.test.diagnostic_messages.size() == 1);
  }
}

TEST_CASE("Profiling feature profile metadata", "[unit][profiling]") {
  // Given a Profiling feature that owns a mock profiler
  auto profiling = std::make_shared<impl::Profiling>(
      std::make_unique<MockProfilerBackend>(),
      ProfilerBackendSettings{"my-service", "staging", "1.2.3"}
  );
  auto message_handler_func = *profiling->MakeMessageHandler();

  // And helpers that deliver consent, and RUM events, as the Core and RUM do, with a
  // Core whose consent starts out refused
  CoreContext context = make_context(datadog::TrackingConsent::NotGranted);
  auto send_consent = [&](datadog::TrackingConsent consent) {
    context.tracking_consent = consent;
    message_handler_func(ContextChangedMessage{context});
  };
  const UUID long_task_id = UUID::Random();
  auto send_long_task = [&] {
    RumLongTaskGeneratedMessage message;
    message.context.view_id = UUID::Random();
    message.long_task_id = long_task_id;
    message.start = datadog::Timestamp{std::chrono::seconds{1700000000}};
    message.duration = std::chrono::milliseconds{60};
    message_handler_func(message);
  };
  const ProfileTimeRange range{
      datadog::Timestamp{std::chrono::seconds{1700000000}},
      datadog::Timestamp{std::chrono::seconds{1700000060}}
  };

  FeatureTest test(context);
  test.Start(profiling);

  SECTION("M describe the RUM events seen W the profiler is running") {
    // Given a running profiler that has seen a long task
    send_consent(datadog::TrackingConsent::Granted);
    send_long_task();

    // When the profiler asks for the metadata of a profile
    const ProfileMetadata metadata = profiling->BuildProfileMetadata(range);

    // Then it describes the application and the long task, and says that there were
    // RUM events
    REQUIRE(metadata.has_rum_events);
    const auto event = nlohmann::json::parse(metadata.event_json);
    REQUIRE(
        event["tags_profiler"].get<std::string>().find("service:mock-service") !=
        std::string::npos
    );
    REQUIRE(event["long_task.id"][0] == long_task_id.ToString());
    REQUIRE(nlohmann::json::parse(metadata.rum_events_json).size() == 1);
  }

  SECTION("M not record RUM events W the profiler is not running") {
    // When a long task is seen while consent is refused, so the profiler is not running
    send_consent(datadog::TrackingConsent::NotGranted);
    send_long_task();
    send_consent(datadog::TrackingConsent::Granted);

    // Then the profile does not describe it, and says that there were no RUM events
    const ProfileMetadata metadata = profiling->BuildProfileMetadata(range);
    REQUIRE_FALSE(metadata.has_rum_events);
    REQUIRE_FALSE(nlohmann::json::parse(metadata.event_json).contains("long_task.id"));
  }

  SECTION("M forget the RUM events seen W the profiler stops") {
    // Given a running profiler that has seen a long task
    send_consent(datadog::TrackingConsent::Granted);
    send_long_task();

    // When consent is withdrawn, then granted again
    send_consent(datadog::TrackingConsent::NotGranted);
    send_consent(datadog::TrackingConsent::Granted);

    // Then the long task is not described in the next profile
    const ProfileMetadata metadata = profiling->BuildProfileMetadata(range);
    REQUIRE_FALSE(nlohmann::json::parse(metadata.event_json).contains("long_task.id"));
  }
}

namespace {

static datadog::Timestamp timestamp_at(int64_t ms) {
  return datadog::Timestamp{
      std::chrono::duration_cast<datadog::Duration>(std::chrono::milliseconds{ms})
  };
}

/** A profile as the profiler delivers it, covering the minute after 1700000000000. */
static MockProfile make_profile(std::vector<uint8_t> pprof = {1, 2, 3, 4}) {
  MockProfile profile;
  profile.pprof = std::move(pprof);
  profile.start = timestamp_at(1700000000000);
  profile.end = timestamp_at(1700000060000);
  return profile;
}

/** What is logged, at debug level, when a profile is dropped as unusable. */
const std::string DROPPED_PROFILE_MESSAGE =
    "Dropped a profile because it was missing, empty, or too large; profiling "
    "continues";

/** What is logged, at debug level, when a profile has no RUM events to correlate it. */
const std::string NO_RUM_EVENTS_MESSAGE =
    "Dropped a profile because there were no RUM events to correlate it with; "
    "profiling continues";

/** Reports a long task to the feature, as RUM does, for a profile to be correlated
 * with. */
static void send_long_task(
    const std::function<void(const FeatureMessage&)>& handle_message
) {
  RumLongTaskGeneratedMessage message;
  message.context.view_id = UUID::Random();
  message.long_task_id = UUID::Random();
  message.start = datadog::Timestamp{std::chrono::seconds{1700000000}};
  message.duration = std::chrono::milliseconds{60};
  handle_message(message);
}

/** A vital that has completed, as RUM reports it: here, the time to initial display. */
static RumVitalGeneratedMessage make_vital() {
  return RumVitalGeneratedMessage{
      RumEventContext{},
      UUID::Random(),
      "time_to_initial_display",
      std::nullopt,
      std::nullopt,
      timestamp_at(1700000000000),
      std::chrono::duration_cast<datadog::Duration>(std::chrono::milliseconds{500})
  };
}

}  // namespace

TEST_CASE("Profiling profile collection", "[unit][profiling]") {
  // Given a Profiling feature that owns a mock profiler
  auto mock_profiler = std::make_unique<MockProfilerBackend>();
  MockProfilerBackend& profiler = *mock_profiler;
  auto profiling = std::make_shared<impl::Profiling>(
      std::move(mock_profiler),
      ProfilerBackendSettings{"my-service", "staging", "1.2.3"}
  );
  auto message_handler_func = *profiling->MakeMessageHandler();

  // And helpers that deliver consent, and a long task, as the Core and RUM do, with a
  // Core whose consent starts out granted
  CoreContext context = make_context(datadog::TrackingConsent::Granted);
  auto send_consent = [&](datadog::TrackingConsent consent) {
    context.tracking_consent = consent;
    message_handler_func(ContextChangedMessage{context});
  };
  const UUID long_task_id = UUID::Random();
  auto send_long_task = [&] {
    RumLongTaskGeneratedMessage message;
    message.context.view_id = UUID::Random();
    message.long_task_id = long_task_id;
    message.start = datadog::Timestamp{std::chrono::seconds{1700000000}};
    message.duration = std::chrono::milliseconds{60};
    message_handler_func(message);
  };

  // And a function that lists the text of the messages logged so far at a level. The
  // text of a message ends with its attributes, as JSON, after a space: leave those
  // off.
  FeatureTest test(context);
  auto messages = [&](datadog::DiagnosticLevel level) {
    std::vector<std::string> texts;
    for (const auto& message : test.diagnostic_messages) {
      if (message.level == level) {
        texts.push_back(message.text.substr(0, message.text.find(" {")));
      }
    }
    return texts;
  };

  SECTION("M give the profiler its callback before configuring it W the core starts") {
    test.Start(profiling);
    send_consent(datadog::TrackingConsent::Granted);

    REQUIRE(profiler.CountCalls("register") == 1);
    REQUIRE(profiler.CountCalls("init") == 1);
    REQUIRE(profiler.callback_set_at_init);
  }

  SECTION("M not run the profiler W it cannot be given its callback") {
    // Given a profiler that cannot take a callback
    profiler.set_callback_result = false;

    // When the core starts and consent is granted
    test.Start(profiling);
    send_consent(datadog::TrackingConsent::Granted);

    // Then the profiler is not configured or started, since it has nowhere to deliver
    // profiles, and a warning says what that means for the application
    REQUIRE(profiler.CountCalls("init") == 0);
    REQUIRE(profiler.CountCalls("start") == 0);
    REQUIRE(
        messages(datadog::DiagnosticLevel::Warning) ==
        std::vector<std::string>{
            "Profiling is not running: the profiler could not be set up to deliver "
            "profiles to the SDK, so no profiles will be collected or uploaded"
        }
    );
  }

  SECTION("M store the profile as one event W the profiler delivers it") {
    test.Start(profiling);
    send_consent(datadog::TrackingConsent::Granted);

    // When the profiler delivers a profile, after RUM has reported a long task for it
    // to be correlated with
    send_long_task();
    REQUIRE(profiler.DeliverProfile(make_profile()));

    // Then it is stored as a single event, with no separate metadata block
    REQUIRE(test.events.size() == 1);
    REQUIRE(test.events[0].metadata.empty());

    // And it is stored according to the consent in effect, like any other feature's
    // events: held while consent is pending, available for upload once it is granted
    REQUIRE_FALSE(test.events[0].bypass_tracking_consent);

    // And the event holds the profile, with the event JSON that describes it
    const auto frame = DecodeProfileFrame(test.events[0].data);
    REQUIRE(frame.has_value());
    REQUIRE(frame->pprof == std::string_view("\x01\x02\x03\x04", 4));
    const auto event = nlohmann::json::parse(frame->event_json);
    REQUIRE(event["start"] == "2023-11-14T22:13:20.000Z");
    REQUIRE(event["end"] == "2023-11-14T22:14:20.000Z");
    REQUIRE(event["family"] == "windows");
    REQUIRE(
        event["tags_profiler"].get<std::string>().find("service:mock-service") !=
        std::string::npos
    );
    REQUIRE(test.diagnostic_messages.empty());
  }

  SECTION("M describe the RUM events seen W a profile is stored") {
    test.Start(profiling);
    send_consent(datadog::TrackingConsent::Granted);
    send_long_task();

    REQUIRE(profiler.DeliverProfile(make_profile()));

    // Then the profile's metadata describes the long task
    REQUIRE(test.events.size() == 1);
    const auto frame = DecodeProfileFrame(test.events[0].data);
    REQUIRE(frame.has_value());
    const auto event = nlohmann::json::parse(frame->event_json);
    REQUIRE(event["long_task.id"][0] == long_task_id.ToString());
    REQUIRE(nlohmann::json::parse(frame->rum_events_json).size() == 1);
  }

  SECTION("M store each profile W the profiler delivers several") {
    test.Start(profiling);
    send_consent(datadog::TrackingConsent::Granted);

    // Each profile needs a RUM event of its own: a profile takes the events seen so far
    send_long_task();
    REQUIRE(profiler.DeliverProfile(make_profile({1})));
    send_long_task();
    REQUIRE(profiler.DeliverProfile(make_profile({2, 2})));

    REQUIRE(test.events.size() == 2);
    const auto first = DecodeProfileFrame(test.events[0].data);
    const auto second = DecodeProfileFrame(test.events[1].data);
    REQUIRE(first.has_value());
    REQUIRE(second.has_value());
    REQUIRE(first->pprof == std::string_view("\x01", 1));
    REQUIRE(second->pprof == std::string_view("\x02\x02", 2));
  }

  SECTION("M drop the profile and log W the profiler reports an error") {
    test.Start(profiling);
    send_consent(datadog::TrackingConsent::Granted);

    MockProfile failed;
    failed.error = "profile bytes unavailable";
    REQUIRE(profiler.DeliverProfile(std::move(failed)));

    // Then nothing is stored, and the profile's loss is logged for debugging, not as a
    // warning: profiling continues, and there is nothing for the application to fix
    REQUIRE(test.events.empty());
    REQUIRE(
        messages(datadog::DiagnosticLevel::Debug) ==
        std::vector<std::string>{DROPPED_PROFILE_MESSAGE}
    );
    REQUIRE(messages(datadog::DiagnosticLevel::Warning).empty());

    // And the message's attributes hold the reason
    REQUIRE(
        test.diagnostic_messages.back().text.find("profile bytes unavailable") !=
        std::string::npos
    );
  }

  SECTION("M drop the profile and log W the profile is empty") {
    test.Start(profiling);
    send_consent(datadog::TrackingConsent::Granted);

    REQUIRE(profiler.DeliverProfile(make_profile({})));

    REQUIRE(test.events.empty());
    REQUIRE(
        messages(datadog::DiagnosticLevel::Debug) ==
        std::vector<std::string>{DROPPED_PROFILE_MESSAGE}
    );
    REQUIRE(messages(datadog::DiagnosticLevel::Warning).empty());

    // And the message's attributes hold the profile's size
    REQUIRE(
        test.diagnostic_messages.back().text.find("\"profile_size\":0") !=
        std::string::npos
    );
  }

  SECTION("M drop the profile and log W the profile is over 10 MB") {
    test.Start(profiling);
    send_consent(datadog::TrackingConsent::Granted);
    const size_t ten_mb = static_cast<size_t>(10) * 1024 * 1024;

    // When the profiler delivers a profile one byte over the limit
    REQUIRE(profiler.DeliverProfile(make_profile(std::vector<uint8_t>(ten_mb + 1, 7))));

    // Then it is dropped
    REQUIRE(test.events.empty());
    REQUIRE(
        messages(datadog::DiagnosticLevel::Debug) ==
        std::vector<std::string>{DROPPED_PROFILE_MESSAGE}
    );
    REQUIRE(messages(datadog::DiagnosticLevel::Warning).empty());

    // And the message's attributes hold the profile's size, and the most allowed
    const std::string& text = test.diagnostic_messages.back().text;
    REQUIRE(text.find(std::to_string(ten_mb + 1)) != std::string::npos);
    REQUIRE(text.find(std::to_string(ten_mb)) != std::string::npos);
  }

  SECTION("M store the profile W it is exactly 10 MB") {
    test.Start(profiling);
    send_consent(datadog::TrackingConsent::Granted);
    const size_t ten_mb = static_cast<size_t>(10) * 1024 * 1024;

    send_long_task();
    REQUIRE(profiler.DeliverProfile(make_profile(std::vector<uint8_t>(ten_mb, 7))));

    REQUIRE(test.events.size() == 1);
    const auto frame = DecodeProfileFrame(test.events[0].data);
    REQUIRE(frame.has_value());
    REQUIRE(frame->pprof.size() == ten_mb);
    REQUIRE(test.diagnostic_messages.empty());
  }

  SECTION("M forget the RUM events of a dropped profile W the next one has none") {
    test.Start(profiling);
    send_consent(datadog::TrackingConsent::Granted);

    // Given a long task seen during a profile that the profiler fails to produce
    send_long_task();
    MockProfile failed;
    failed.error = "serialization failed";
    REQUIRE(profiler.DeliverProfile(std::move(failed)));

    // When the next profile is delivered, with no RUM events of its own
    REQUIRE(profiler.DeliverProfile(make_profile()));

    // Then the long task was forgotten, and not carried over to it: with nothing to
    // correlate it with, it is dropped as well
    REQUIRE(test.events.empty());
    REQUIRE(messages(datadog::DiagnosticLevel::Debug).back() == NO_RUM_EVENTS_MESSAGE);
  }

  SECTION("M drop the profile and log W there are no RUM events to correlate it with") {
    test.Start(profiling);
    send_consent(datadog::TrackingConsent::Granted);

    // When the profiler delivers a profile and RUM has reported nothing
    REQUIRE(profiler.DeliverProfile(make_profile()));

    // Then it is not kept, and the reason is logged for debugging, not as a warning:
    // profiling continues, and there is nothing for the application to fix
    REQUIRE(test.events.empty());
    REQUIRE(
        messages(datadog::DiagnosticLevel::Debug) ==
        std::vector<std::string>{NO_RUM_EVENTS_MESSAGE}
    );
    REQUIRE(messages(datadog::DiagnosticLevel::Warning).empty());
  }

  SECTION("M store the profile W RUM reported a vital") {
    test.Start(profiling);
    send_consent(datadog::TrackingConsent::Granted);

    // When RUM reports a vital, and then the profiler delivers a profile
    message_handler_func(make_vital());
    REQUIRE(profiler.DeliverProfile(make_profile()));

    // Then the profile is kept, with the vital to correlate it with
    REQUIRE(test.events.size() == 1);
    const auto frame = DecodeProfileFrame(test.events[0].data);
    REQUIRE(frame.has_value());
    REQUIRE(nlohmann::json::parse(frame->event_json).contains("vital.id"));
  }

  SECTION("M drop the next profile W the one before took the RUM events") {
    test.Start(profiling);
    send_consent(datadog::TrackingConsent::Granted);

    // When one long task is followed by two profiles
    send_long_task();
    REQUIRE(profiler.DeliverProfile(make_profile({1})));
    REQUIRE(profiler.DeliverProfile(make_profile({2})));

    // Then only the first has the long task to correlate it with, so only it is kept
    REQUIRE(test.events.size() == 1);
    const auto frame = DecodeProfileFrame(test.events[0].data);
    REQUIRE(frame.has_value());
    REQUIRE(frame->pprof == std::string_view("\x01", 1));
  }

  SECTION("M leave the profiler no callback W the core stops") {
    // Given a core that has started, and then stopped
    test.Start(profiling);
    send_consent(datadog::TrackingConsent::Granted);
    REQUIRE(profiler.HasCallback());
    test.Stop(profiling);

    // Then the profiler has no callback to deliver a profile to, which the feature
    // could not store, so nothing is stored
    REQUIRE_FALSE(profiler.HasCallback());
    REQUIRE_FALSE(profiler.DeliverProfile(make_profile()));
    REQUIRE(test.events.empty());
  }
}

TEST_CASE("Profiling shutdown", "[unit][profiling]") {
  // Given a Profiling feature that owns a mock profiler, and a running core
  auto mock_profiler = std::make_unique<MockProfilerBackend>();
  MockProfilerBackend& profiler = *mock_profiler;
  auto profiling = std::make_shared<impl::Profiling>(
      std::move(mock_profiler),
      ProfilerBackendSettings{"my-service", "staging", "1.2.3"}
  );
  auto message_handler_func = *profiling->MakeMessageHandler();
  CoreContext context = make_context(datadog::TrackingConsent::Granted);
  auto send_consent = [&](datadog::TrackingConsent consent) {
    context.tracking_consent = consent;
    message_handler_func(ContextChangedMessage{context});
  };
  FeatureTest test(context);
  test.Start(profiling);
  send_consent(datadog::TrackingConsent::Granted);
  REQUIRE(profiler.CountCalls("start") == 1);

  SECTION("M store the last profile W the core stops") {
    // Given a long task, for the last profile to be correlated with, and a profiler
    // that delivers that profile as it stops, from inside Stop()
    send_long_task(message_handler_func);
    profiler.profile_on_stop = make_profile({9, 9, 9});

    // When the core stops
    test.Stop(profiling);

    // Then the profiler was stopped once, and the last profile was stored
    REQUIRE(profiler.CountCalls("stop") == 1);
    REQUIRE(test.events.size() == 1);
    const auto frame = DecodeProfileFrame(test.events[0].data);
    REQUIRE(frame.has_value());
    REQUIRE(frame->pprof == std::string_view("\x09\x09\x09", 3));
  }

  SECTION("M drop the last profile W consent is refused") {
    // Given a long task, and a profiler that delivers a last profile as it stops
    send_long_task(message_handler_func);
    profiler.profile_on_stop = make_profile({9, 9, 9});

    // When consent is refused, stopping the profiler
    send_consent(datadog::TrackingConsent::NotGranted);

    // Then the last profile is not stored: if consent were granted again before it
    // reached storage, storage would keep it as granted
    REQUIRE(profiler.CountCalls("stop") == 1);
    REQUIRE(test.events.empty());
  }

  SECTION("M store profiles again W consent is granted after being refused") {
    // Given a profiler that was stopped because consent was refused
    send_consent(datadog::TrackingConsent::NotGranted);

    // When consent is granted again, and the profiler delivers a profile
    send_consent(datadog::TrackingConsent::Granted);
    send_long_task(message_handler_func);
    REQUIRE(profiler.DeliverProfile(make_profile({5})));

    // Then it is stored
    REQUIRE(profiler.CountCalls("start") == 2);
    REQUIRE(test.events.size() == 1);
  }

  SECTION("M stop the profiler W the core is about to stop") {
    // When the feature is told that the core is about to stop, which is before it is
    // stopped
    profiling->OnCoreStopRequested();

    // Then the profiler is already stopped
    REQUIRE(profiler.CountCalls("stop") == 1);
  }

  SECTION("M not restart the profiler W consent is granted as the core stops") {
    // Given a feature that has been told that the core is about to stop
    profiling->OnCoreStopRequested();

    // When context updates arrive before the message bus stops, including one that
    // grants consent again
    send_consent(datadog::TrackingConsent::Pending);
    send_consent(datadog::TrackingConsent::Granted);

    // Then the profiler stays stopped
    REQUIRE(profiler.CountCalls("start") == 1);
    REQUIRE(profiler.CountCalls("stop") == 1);
  }

  SECTION("M run the profiler again W the core starts again after stopping") {
    // Given a core that stopped
    test.Stop(profiling);

    // When it starts again, and consent is granted
    test.Start(profiling);
    send_consent(datadog::TrackingConsent::Granted);

    // Then the profiler is given its callback again, and starts again
    REQUIRE(profiler.CountCalls("register") == 2);
    REQUIRE(profiler.CountCalls("start") == 2);
  }
}

TEST_CASE("Profiling storage location", "[unit][profiling]") {
  const std::string pending_dir = "app/.datadog/main/12345/profiling/intermediate-v1";
  const std::string granted_dir = "app/.datadog/main/12345/profiling/v1";

  // A profile whose bytes are easy to find in the stored file
  const std::string marker = "profile-bytes-for-the-storage-test";
  const std::vector<uint8_t> pprof(marker.begin(), marker.end());

  // A function that runs a real Core, with the given tracking consent, and the
  // Profiling feature registered with it, and has the profiler deliver a profile while
  // the core is running. It stops the core, so that what the storage thread wrote is on
  // the filesystem, then passes the harness to `check` for examining it. (The harness
  // cannot be returned: it cannot be copied or moved.)
  auto run_core_with_profile = [&](datadog::TrackingConsent consent,
                                   const auto& check) {
    const bool flush_http_requests = false;
    CoreTestHarness test =
        CoreTestHarness::Init(MOCK_CORE_CONFIG, consent, flush_http_requests);
    auto mock_profiler = std::make_unique<MockProfilerBackend>();
    MockProfilerBackend& profiler = *mock_profiler;
    auto profiling = std::make_shared<impl::Profiling>(
        std::move(mock_profiler),
        ProfilerBackendSettings{"my-service", "staging", "1.2.3"}
    );
    REQUIRE(test.core.RegisterFeature(profiling));
    REQUIRE(test.core.Start());

    // RUM reports a long task for the profile to be correlated with. It is only
    // recorded while the profiler runs, which it does unless consent is not granted.
    send_long_task(*profiling->MakeMessageHandler());
    // The profiler is given its callback only when it starts, so when consent is not
    // granted there is nothing to deliver the profile to
    const bool profiler_runs = consent != datadog::TrackingConsent::NotGranted;
    REQUIRE(profiler.DeliverProfile(make_profile(pprof)) == profiler_runs);
    test.core.Stop();
    check(test);
  };

  SECTION("M hold the profile in the pending directory W consent is pending") {
    run_core_with_profile(
        datadog::TrackingConsent::Pending, [&](CoreTestHarness& test) {
          // Then the profile is stored where events wait for consent, as one file, and
          // is not yet available for upload
          auto names = test.fs.Ls(pending_dir);
          REQUIRE(names.size() == 1);
          REQUIRE(
              test.fs.Cat(pending_dir + "/" + names.front()).find(marker) !=
              std::string::npos
          );
          REQUIRE(test.fs.Ls(granted_dir).empty());
        }
    );
  }

  SECTION("M store the profile where it can be uploaded W consent is granted") {
    run_core_with_profile(
        datadog::TrackingConsent::Granted, [&](CoreTestHarness& test) {
          auto names = test.fs.Ls(granted_dir);
          REQUIRE(names.size() == 1);
          REQUIRE(
              test.fs.Cat(granted_dir + "/" + names.front()).find(marker) !=
              std::string::npos
          );
          REQUIRE(test.fs.Ls(pending_dir).empty());
        }
    );
  }

  SECTION("M not store the profile W consent is not granted") {
    run_core_with_profile(
        datadog::TrackingConsent::NotGranted, [&](CoreTestHarness& test) {
          // Nothing is stored: the profiler does not run, so it has no RUM events to
          // correlate the profile with, and storage would drop it in any case
          REQUIRE(test.fs.Ls(pending_dir).empty());
          REQUIRE(test.fs.Ls(granted_dir).empty());
        }
    );
  }
}

TEST_CASE("Profiling consent with a running core", "[unit][profiling]") {
  // Given a real Core that starts with consent granted, and a Profiling feature
  // registered with it
  const bool flush_http_requests = false;
  CoreTestHarness test = CoreTestHarness::Init(
      MOCK_CORE_CONFIG, datadog::TrackingConsent::Granted, flush_http_requests
  );
  auto mock_profiler = std::make_unique<MockProfilerBackend>();
  MockProfilerBackend& profiler = *mock_profiler;
  auto profiling = std::make_shared<impl::Profiling>(
      std::move(mock_profiler),
      ProfilerBackendSettings{"my-service", "staging", "1.2.3"}
  );
  REQUIRE(test.core.RegisterFeature(profiling));

  SECTION("M not start the profiler W consent is refused before the core starts") {
    // When the app refuses consent while the core is stopped, then starts the core
    test.core.SetTrackingConsent(datadog::TrackingConsent::NotGranted);
    REQUIRE(test.core.Start());

    // Then the profiler never starts, not even until the first context update arrives
    test.core.Stop();
    REQUIRE(profiler.CountCalls("init") == 0);
    REQUIRE(profiler.CountCalls("start") == 0);
  }

  SECTION("M not start the profiler W consent is refused while the core is stopped") {
    // When the core runs, stops, and the app refuses consent before it runs again
    REQUIRE(test.core.Start());
    test.core.Stop();
    REQUIRE(profiler.CountCalls("start") == 1);
    test.core.SetTrackingConsent(datadog::TrackingConsent::NotGranted);
    REQUIRE(test.core.Start());
    test.core.Stop();

    // Then the profiler does not start for the second run
    REQUIRE(profiler.CountCalls("start") == 1);
  }
}

// A profile whose parts are easy to tell apart, and whose pprof has every byte value
// that matters to a binary body: zero, and bytes above 0x7F
static const std::string UPLOAD_EVENT_JSON = R"({"family":"windows"})";
static const std::string UPLOAD_RUM_EVENTS_JSON = R"([{"id":"1"}])";
static const std::string UPLOAD_PPROF("\x00\x01\x7F\x80\xFF pprof", 10);

static std::vector<uint8_t> to_byte_vector(std::string_view text) {
  return std::vector<uint8_t>(text.begin(), text.end());
}

/** Encodes a stored profile, which `rum_events_json` is the RUM events of. */
static std::string make_stored_frame(std::string_view rum_events_json) {
  ProfileMetadata metadata;
  metadata.event_json = to_byte_vector(UPLOAD_EVENT_JSON);
  metadata.rum_events_json = to_byte_vector(rum_events_json);
  const std::vector<uint8_t> frame = EncodeProfileFrame(metadata, UPLOAD_PPROF);
  return std::string(frame.begin(), frame.end());
}

/** Reads the whole body of a report, `chunk_size` bytes at a time. */
static std::string read_report_body(const Report& report, size_t chunk_size) {
  HttpBodyWriter writer = report.body_writer;
  std::string body;
  std::vector<char> buffer(chunk_size);
  while (true) {
    const size_t num_bytes_written = writer(buffer.data(), buffer.size());
    REQUIRE(num_bytes_written != HTTP_WRITE_RESULT_ABORT);
    if (num_bytes_written == HTTP_WRITE_RESULT_EOF) {
      return body;
    }
    body.append(buffer.data(), num_bytes_written);
  }
}

/** Returns the boundary that the Content-Type header of a report names. */
static std::string boundary_of(const Report& report) {
  const std::string headers = report.headers;
  const std::string marker = "Content-Type: multipart/form-data; boundary=";
  const size_t start = headers.find(marker);
  REQUIRE(start != std::string::npos);
  const size_t value_start = start + marker.size();
  return headers.substr(value_start, headers.find("\r\n", value_start) - value_start);
}

/** One part of the upload, as the body spells it. */
static std::string expected_part(
    const std::string& boundary,
    std::string_view disposition,
    std::string_view content_type,
    std::string_view data,
    bool is_first
) {
  std::string part = is_first ? "" : "\r\n";
  part += "--" + boundary + "\r\n";
  part += "Content-Disposition: form-data; " + std::string(disposition) + "\r\n";
  part += "Content-Type: " + std::string(content_type) + "\r\n\r\n";
  part += data;
  return part;
}

TEST_CASE("Profiling upload", "[unit][profiling]") {
  // Given a Profiling feature, which has no state that an upload needs
  auto profiling = std::make_shared<impl::Profiling>(
      std::make_unique<MockProfilerBackend>(), ProfilerBackendSettings{}
  );

  // And a logger, a mock filesystem, and the buffer that a BatchReader reads into
  DiagnosticMessageBuffer diagnostics;
  DiagnosticLogger logger = diagnostics.CreateTestLogger();
  MockFilesystem fs;
  std::vector<char> batch_reader_buffer;

  // And a builder for the request, as the upload thread makes one
  HttpRequestBuilder builder(MOCK_CONTEXT);

  // A function that prepares a report from a batch file with the given contents
  auto prepare_report = [&](const MockTLVFile& file) -> std::optional<Report> {
    MockTLVFile(file).WriteTo(fs, "batch.dat");
    auto infile = fs.Wrapper().OpenForRead("batch.dat", false);
    REQUIRE(infile.value == FilesystemResult::OK);
    BatchReader reader{logger, std::move(infile.file), batch_reader_buffer};
    return profiling->UploadThread_PrepareReport(reader, builder);
  };

  SECTION("M upload the event, the profile and the RUM events W a profile is stored") {
    // When a report is prepared for a batch file that holds a stored profile
    const std::string frame = make_stored_frame(UPLOAD_RUM_EVENTS_JSON);
    const auto report = prepare_report(MockTLVFile().AppendEvent(frame));
    REQUIRE(report.has_value());

    // Then the request goes to the profile intake, on the same origin as the requests
    // of other features, with no query parameters, as a multipart form
    HttpRequestBuilder expected_url_builder(MOCK_CONTEXT);
    expected_url_builder.Reset("/api/v2/profile", "multipart/form-data");
    REQUIRE(std::string(report->url) == std::string(expected_url_builder.GetUrl()));
    const std::string boundary = boundary_of(*report);
    REQUIRE_FALSE(boundary.empty());

    // And the standard headers are in place
    REQUIRE_THAT(
        std::string(report->headers), Catch::Matchers::ContainsSubstring("DD-API-KEY: ")
    );

    // And the body is not compressed
    REQUIRE_THAT(
        std::string(report->headers),
        !Catch::Matchers::ContainsSubstring("Content-Encoding")
    );

    // And the body has the three parts that dd-sdk-ios sends, the profile unchanged
    std::string expected = expected_part(
        boundary,
        R"(name="event"; filename="event.json")",
        "application/json",
        UPLOAD_EVENT_JSON,
        true
    );
    expected += expected_part(
        boundary,
        R"(name="profile.pprof"; filename="profile.pprof")",
        "application/octet-stream",
        UPLOAD_PPROF,
        false
    );
    expected += expected_part(
        boundary,
        R"(name="rum-mobile-events.json"; filename="rum-mobile-events.json")",
        "application/json",
        UPLOAD_RUM_EVENTS_JSON,
        false
    );
    expected += "\r\n--" + boundary + "--\r\n";
    REQUIRE(read_report_body(*report, 4096) == expected);

    // And the body is the same however the HTTP client asks for it
    REQUIRE(read_report_body(*report, 1) == expected);
    REQUIRE(read_report_body(*report, 7) == expected);

    // And nothing is logged
    REQUIRE(diagnostics.TotalSize() == 0);
  }

  SECTION("M still upload the RUM events part W the list of events is empty") {
    // The event that is uploaded names this part as an attachment, so it is always sent
    const auto report =
        prepare_report(MockTLVFile().AppendEvent(make_stored_frame("[]")));
    REQUIRE(report.has_value());

    const std::string body = read_report_body(*report, 4096);
    REQUIRE_THAT(body, Catch::Matchers::ContainsSubstring(R"(name="event")"));
    REQUIRE_THAT(body, Catch::Matchers::ContainsSubstring(R"(name="profile.pprof")"));
    REQUIRE_THAT(
        body,
        Catch::Matchers::ContainsSubstring(
            "name=\"rum-mobile-events.json\"; filename=\"rum-mobile-events.json\""
        )
    );
  }

  SECTION("M skip metadata blocks W the batch has them before the profile") {
    const std::string frame = make_stored_frame(UPLOAD_RUM_EVENTS_JSON);
    const auto report = prepare_report(
        MockTLVFile().AppendMetadata("some metadata").AppendEvent(frame)
    );

    REQUIRE(report.has_value());
    REQUIRE_THAT(
        read_report_body(*report, 4096),
        Catch::Matchers::ContainsSubstring(UPLOAD_PPROF)
    );
  }

  SECTION("M use a different boundary W another profile is uploaded") {
    const std::string frame = make_stored_frame(UPLOAD_RUM_EVENTS_JSON);
    const auto first = prepare_report(MockTLVFile().AppendEvent(frame));
    REQUIRE(first.has_value());
    const std::string first_boundary = boundary_of(*first);

    // Preparing another report resets the builder, so `first` is not used after this
    // point: its URL and headers refer to the builder's buffers
    const auto second = prepare_report(MockTLVFile().AppendEvent(frame));
    REQUIRE(second.has_value());
    REQUIRE(boundary_of(*second) != first_boundary);
  }

  SECTION("M upload only the first profile W the batch somehow has more than one") {
    // A batch file holds one profile because of the storage limits, so this is not
    // expected, but the first is the one that is uploaded
    const std::string first = make_stored_frame(R"([{"id":"first"}])");
    const std::string second = make_stored_frame(R"([{"id":"second"}])");
    const auto report =
        prepare_report(MockTLVFile().AppendEvent(first).AppendEvent(second));

    REQUIRE(report.has_value());
    const std::string body = read_report_body(*report, 4096);
    REQUIRE_THAT(body, Catch::Matchers::ContainsSubstring(R"({"id":"first"})"));
    REQUIRE_THAT(body, !Catch::Matchers::ContainsSubstring(R"({"id":"second"})"));
  }

  SECTION("M report nothing and warn W the batch has no profile") {
    // An empty batch file, and one that has only metadata
    REQUIRE_FALSE(prepare_report(MockTLVFile()).has_value());
    REQUIRE_FALSE(
        prepare_report(MockTLVFile().AppendMetadata("some metadata")).has_value()
    );

    // Then each dropped batch is logged
    const std::vector<std::string> expected(
        2, "Dropping a stored profile: its batch file holds no profile event"
    );
    REQUIRE(diagnostics.warning == expected);
  }

  SECTION("M report nothing and warn W the stored event is not a profile frame") {
    // An event that is not a frame at all, and a frame that ends early
    REQUIRE_FALSE(
        prepare_report(MockTLVFile().AppendEvent("not a profile frame")).has_value()
    );

    std::string truncated = make_stored_frame(UPLOAD_RUM_EVENTS_JSON);
    truncated.resize(truncated.size() - 1);
    REQUIRE_FALSE(prepare_report(MockTLVFile().AppendEvent(truncated)).has_value());

    // Then each dropped batch is logged, with the size of its event
    const std::string message =
        "Dropping a stored profile: its event is not a profile frame that can be read";
    const std::vector<std::string> expected = {
        message + R"( {"event_size":19})",
        message + R"( {"event_size":)" + std::to_string(truncated.size()) + "}",
    };
    REQUIRE(diagnostics.warning == expected);
  }

  SECTION("M report nothing W the batch file is not readable") {
    fs.Touch("batch.dat", "hello world");
    auto infile = fs.Wrapper().OpenForRead("batch.dat", false);
    REQUIRE(infile.value == FilesystemResult::OK);
    BatchReader reader{logger, std::move(infile.file), batch_reader_buffer};

    REQUIRE_FALSE(profiling->UploadThread_PrepareReport(reader, builder).has_value());

    // Then the reader logs why it could not read the batch, and the feature adds
    // nothing of its own
    REQUIRE_FALSE(diagnostics.warning.empty());
    for (const std::string& warning : diagnostics.warning) {
      REQUIRE_THAT(warning, !Catch::Matchers::ContainsSubstring("Dropping"));
    }
  }
}
