// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/core/core.hpp"

#include <atomic>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "datadog/uuid.hpp"

#include "datadog/impl/core/feature_message.hpp"
#include "datadog/impl/core/tracing/network_adapter.hpp"

#include "mock/clock.hpp"
#include "mock/feature.hpp"
#include "mock/filesystem.hpp"
#include "mock/http_client.hpp"
#include "mock/system_info.hpp"
#include "mock/tlv.hpp"
#include "support/catch.hpp"
#include "support/core.hpp"
#include "support/diagnostics.hpp"
#include "support/request_trace.hpp"
#include "support/threading.hpp"

using namespace datadog;
using namespace datadog::impl;

static impl::Core _make_core(
    DiagnosticMessageBuffer& diagnostics,
    TrackingConsent initial_tracking_consent = TrackingConsent::Granted
) {
  auto fs = std::make_unique<MockFilesystem>();
  fs->Mkdirs("app");
  return impl::Core(
      CoreConfig("test-client-token", "initial-service", "initial-env")
          .SetApplicationStoragePath("app")
          .SetDiagnosticHandler(diagnostics.CreateHandler())
          .SetDiagnosticThreshold(datadog::DiagnosticLevel::Debug)
          .SetVersion("1.0.0")
          .SetBatchSize(BatchSize::Small)
          .SetUploadFrequency(UploadFrequency::Frequent)
          .SetBatchProcessingLevel(BatchProcessingLevel::Low),
      initial_tracking_consent,
      CoreSubsystems(
          std::make_shared<MockClock>(),
          std::move(fs),
          std::make_unique<MockHttpSubsystem>(),
          std::make_unique<MockSystemInfo>(),
          std::make_shared<MockTraceIDGenerator>(),
          std::make_shared<MockSpanIDGenerator>()
      )
  );
}

class TestFeature : public MockFeature {
 public:
  TestFeature() : MockFeature(CreateFeatureId("TEST"), "testfeature") {}
};

class NameConflictFeature : public MockFeature {
 public:
  NameConflictFeature()
      : MockFeature(CreateFeatureId("NAME"), "testfeature")  // same name as above
  {}
};

TEST_CASE("Core network adapters", "[unit][core][tracing]") {
  auto test = CoreTestHarness::Init();

  SECTION("M destroy adapters W callers release references") {
    std::weak_ptr<impl::NetworkAdapter> first;
    std::weak_ptr<impl::NetworkAdapter> second;
    {
      auto first_adapter =
          test.core.CreateNetworkAdapter(TraceInjectionPolicy::All, 50.0F);
      auto second_adapter = test.core.CreateNetworkAdapter(
          TraceInjectionPolicy::Sampled,
          75.0F,
          FirstPartyHosts(std::vector<std::string>{"example.com"})
      );
      REQUIRE(first_adapter);
      REQUIRE(second_adapter);
      REQUIRE(first_adapter != second_adapter);
      first = first_adapter;
      second = second_adapter;
    }

    REQUIRE(first.expired());
    REQUIRE(second.expired());
  }

  SECTION("M share generators W adapters are created") {
    REQUIRE(test.core.RegisterFeature(std::make_shared<TestFeature>()));
    REQUIRE(test.core.Start());
    auto create_adapter = [&] {
      return test.core.CreateNetworkAdapter(
          TraceInjectionPolicy::All,
          100.0F,
          FirstPartyHosts(std::vector<std::string>{"example.com"})
      );
    };
    auto first = create_adapter();
    auto second = create_adapter();
    RequireRequestTrace(
        first->TraceForHostname("example.com"), ExpectedMockRequestTrace()
    );
    RequireRequestTrace(
        first->TraceForHostname("example.com"), ExpectedMockRequestTrace(1)
    );
    RequireRequestTrace(
        second->TraceForHostname("example.com"), ExpectedMockRequestTrace(2)
    );
    RequireRequestTrace(
        first->TraceForHostname("example.com"), ExpectedMockRequestTrace(3)
    );
  }

  SECTION("M release sampling provider W an adapter outlives Core") {
    auto provider = test.core.GetSamplingDecisionProvider();
    auto adapter = test.core.CreateNetworkAdapter(TraceInjectionPolicy::All, 50.0F);

    REQUIRE(!provider.expired());
    test._core.reset();
    REQUIRE(adapter);
    REQUIRE(provider.expired());
  }

  SECTION("M keep adapters alive W concurrent callers outlive Core") {
    std::vector<std::shared_ptr<impl::NetworkAdapter>> adapters(16);
    auto threads = RunParallel(adapters.size(), [&](size_t i) {
      adapters[i] = test.core.CreateNetworkAdapter(TraceInjectionPolicy::All, 50.0F);
    });
    for (auto& thread : threads) {
      thread.join();
    }

    std::vector<std::weak_ptr<impl::NetworkAdapter>> weak_adapters;
    for (const auto& adapter : adapters) {
      REQUIRE(adapter);
      weak_adapters.push_back(adapter);
    }
    test._core.reset();
    for (const auto& adapter : weak_adapters) {
      REQUIRE(!adapter.expired());
    }
    adapters.clear();
    for (const auto& adapter : weak_adapters) {
      REQUIRE(adapter.expired());
    }
  }
}

TEST_CASE("Core Lifecycle", "[unit]") {
  // Given a buffer where we'll accumulate all diagnostic messages emitted
  DiagnosticMessageBuffer diagnostics;

  SECTION("M create Core in Uninitialized state W constructor called") {
    // When Core is constructed
    impl::Core core = _make_core(diagnostics);

    // Then the core should be in Uninitialized state
    // Note: We can't directly access _state, but we can infer state from behavior
    // Init() should succeed only from Uninitialized state
    REQUIRE(core.Init());
  }

  SECTION("M transition to Initialized state W Init called on Uninitialized core") {
    // Given an uninitialized core
    impl::Core core = _make_core(diagnostics);

    // When Init() is called
    bool result = core.Init();

    // Then Init should succeed
    REQUIRE(result);

    // And core should be in Initialized state (can register features)
    auto feature = std::make_shared<TestFeature>();
    REQUIRE(core.RegisterFeature(feature));
  }

  SECTION("M register feature successfully W core is Initialized") {
    // Given an initialized core
    impl::Core core = _make_core(diagnostics);
    REQUIRE(core.Init());

    // When a feature is registered
    auto feature = std::make_shared<TestFeature>();
    bool result = core.RegisterFeature(feature);

    // Then registration should succeed
    REQUIRE(result);
  }

  SECTION("M reject feature registration W core is Uninitialized") {
    // Given an uninitialized core
    impl::Core core = _make_core(diagnostics);

    // When a feature is registered
    auto feature = std::make_shared<TestFeature>();
    bool result = core.RegisterFeature(feature);

    // Then registration should fail
    REQUIRE_FALSE(result);
  }

  SECTION("M reject feature registration W same feature ID registered twice") {
    // Given an initialized core with one feature
    impl::Core core = _make_core(diagnostics);
    REQUIRE(core.Init());

    auto feature1 = std::make_shared<TestFeature>();
    REQUIRE(core.RegisterFeature(feature1));

    // When another feature with the same ID is registered
    auto feature2 = std::make_shared<TestFeature>();
    bool result = core.RegisterFeature(feature2);

    // Then registration should fail
    REQUIRE_FALSE(result);
  }

  SECTION("M reject feature registration W same feature name registered twice") {
    // Given an initialized core with one feature
    impl::Core core = _make_core(diagnostics);
    REQUIRE(core.Init());

    auto feature1 = std::make_shared<TestFeature>();
    REQUIRE(core.RegisterFeature(feature1));

    // When another feature with the same name is registered
    auto feature2 = std::make_shared<NameConflictFeature>();
    bool result = core.RegisterFeature(feature2);

    // Then registration should fail
    REQUIRE_FALSE(result);
  }

  SECTION("M start successfully W core is Initialized with registered features") {
    // Given an initialized core with a registered feature
    impl::Core core = _make_core(diagnostics);
    REQUIRE(core.Init());

    auto feature = std::make_shared<TestFeature>();
    REQUIRE(core.RegisterFeature(feature));

    // When Start() is called
    bool result = core.Start();

    // Then Start should succeed
    REQUIRE(result);

    // And core should be in Started state (features can't be registered)
    auto another_feature = std::make_shared<TestFeature>();
    REQUIRE_FALSE(core.RegisterFeature(another_feature));

    // Clean up
    core.Stop();
  }

  SECTION("M fail to start W core is Uninitialized") {
    // Given an uninitialized core
    impl::Core core = _make_core(diagnostics);

    // When Start() is called
    bool result = core.Start();

    // Then Start should fail
    REQUIRE_FALSE(result);
  }

  SECTION("M fail to start W no features registered") {
    // Given an initialized core with no features
    impl::Core core = _make_core(diagnostics);
    REQUIRE(core.Init());

    // When Start() is called
    bool result = core.Start();

    // Then Start should fail
    REQUIRE_FALSE(result);
  }

  SECTION("M return to Initialized state W Stop called on Started core") {
    // Given a started core
    impl::Core core = _make_core(diagnostics);
    REQUIRE(core.Init());

    auto feature = std::make_shared<TestFeature>();
    REQUIRE(core.RegisterFeature(feature));
    REQUIRE(core.Start());

    // When Stop() is called
    core.Stop();

    // Then core should return to Initialized state (can start again)
    REQUIRE(core.Start());
    core.Stop();
  }

  SECTION("M handle multiple Stop calls safely W Stop called repeatedly") {
    // Given a stopped core
    impl::Core core = _make_core(diagnostics);
    REQUIRE(core.Init());

    auto feature = std::make_shared<TestFeature>();
    REQUIRE(core.RegisterFeature(feature));
    REQUIRE(core.Start());
    core.Stop();

    // When Stop() is called again
    core.Stop();

    // Then it should have no effect and not crash
    // (This is documented behavior in the header)
  }

  SECTION("M handle Stop safely W called before Start") {
    // Given an initialized core that was never started
    impl::Core core = _make_core(diagnostics);
    REQUIRE(core.Init());

    // When Stop() is called
    core.Stop();

    // Then it should have no effect and not crash
  }

  SECTION("M accept tracking consent changes W called in any state") {
    // Given a core in various states
    impl::Core core = _make_core(diagnostics);

    // When SetTrackingConsent is called before Init
    core.SetTrackingConsent(TrackingConsent::NotGranted);
    // Then it should not crash

    REQUIRE(core.Init());

    // When SetTrackingConsent is called after Init
    core.SetTrackingConsent(TrackingConsent::Pending);
    // Then it should not crash

    auto feature = std::make_shared<TestFeature>();
    REQUIRE(core.RegisterFeature(feature));
    REQUIRE(core.Start());

    // When SetTrackingConsent is called while running
    core.SetTrackingConsent(TrackingConsent::Granted);
    // Then it should not crash

    core.Stop();
  }

  SECTION("M call Stop automatically W destructor invoked") {
    // Given a started core in a scope
    {
      impl::Core core = _make_core(diagnostics);
      REQUIRE(core.Init());

      auto feature = std::make_shared<TestFeature>();
      REQUIRE(core.RegisterFeature(feature));
      REQUIRE(core.Start());

      // When the core goes out of scope, destructor should call Stop()
      // This should not hang or crash
    }

    // Then we reach this point without issues
    REQUIRE(true);
  }

  SECTION("M notify registered features W starting and stopping") {
    // Given a core with a registered feature
    impl::Core core = _make_core(diagnostics);
    REQUIRE(core.Init());
    auto feature = std::make_shared<TestFeature>();
    REQUIRE(core.RegisterFeature(feature));

    REQUIRE(feature->num_start_calls == 0);
    REQUIRE(feature->num_stop_calls == 0);

    // When the core is started
    REQUIRE(core.Start());

    // Then OnCoreStarted() should be called
    REQUIRE(feature->num_start_calls == 1);
    REQUIRE(feature->num_stop_calls == 0);

    // Next: When the core is stopped
    core.Stop();

    // Then OnCoreStopping() should be called
    REQUIRE(feature->num_start_calls == 1);
    REQUIRE(feature->num_stop_calls == 1);
  }
}

/**
 * Feature that records PrepareToStop() calls and posts work to the context thread
 * from inside it, as a feature flushing buffered data would.
 */
class PrepareToStopFeature : public MockFeature {
 public:
  std::atomic<int> num_prepare_to_stop_calls{0};
  int num_stop_calls_at_prepare_to_stop{-1};
  bool prepare_to_stop_post_accepted{false};
  std::atomic<bool> posted_func_ran{false};
  std::atomic<bool> posted_event_written{false};

  PrepareToStopFeature(const char (&id_fourcc)[5], std::string_view feature_name)
      : MockFeature(CreateFeatureId(id_fourcc), feature_name) {}

 protected:
  void PrepareToStop() override {
    num_prepare_to_stop_calls++;
    num_stop_calls_at_prepare_to_stop = num_stop_calls;
    prepare_to_stop_post_accepted = _scope->ExecuteOnContextThread(
        [this](const CoreContext&, const EventWriter& writer, const MessagePublisher&) {
          posted_func_ran = true;
          posted_event_written = writer.WriteCopy("final-flush", {}, false);
        }
    );
  }
};

TEST_CASE("Core PrepareToStop", "[unit][core]") {
  DiagnosticMessageBuffer diagnostics;

  SECTION("M call PrepareToStop on each feature before Stop W core is stopped") {
    impl::Core core = _make_core(diagnostics);
    REQUIRE(core.Init());
    auto first = std::make_shared<PrepareToStopFeature>("FRST", "first");
    auto second = std::make_shared<PrepareToStopFeature>("SCND", "second");
    REQUIRE(core.RegisterFeature(first));
    REQUIRE(core.RegisterFeature(second));
    REQUIRE(core.Start());
    REQUIRE(first->num_prepare_to_stop_calls == 0);
    REQUIRE(second->num_prepare_to_stop_calls == 0);

    core.Stop();

    for (const auto& feature : {first, second}) {
      CHECK(feature->num_prepare_to_stop_calls == 1);
      // PrepareToStop() ran before Stop()
      CHECK(feature->num_stop_calls_at_prepare_to_stop == 0);
      CHECK(feature->num_stop_calls == 1);
    }
  }

  SECTION("M run work posted from PrepareToStop W core is stopped") {
    impl::Core core = _make_core(diagnostics);
    REQUIRE(core.Init());
    auto feature = std::make_shared<PrepareToStopFeature>("FRST", "first");
    REQUIRE(core.RegisterFeature(feature));
    REQUIRE(core.Start());

    core.Stop();

    // The post was accepted, and the context thread drained it before exiting
    CHECK(feature->prepare_to_stop_post_accepted);
    CHECK(feature->posted_func_ran);
    CHECK(feature->posted_event_written);
  }

  SECTION("M not call PrepareToStop W core was never started") {
    impl::Core core = _make_core(diagnostics);
    REQUIRE(core.Init());
    auto feature = std::make_shared<PrepareToStopFeature>("FRST", "first");
    REQUIRE(core.RegisterFeature(feature));

    core.Stop();

    CHECK(feature->num_prepare_to_stop_calls == 0);
  }

  SECTION("M not call PrepareToStop again W Stop is called twice") {
    impl::Core core = _make_core(diagnostics);
    REQUIRE(core.Init());
    auto feature = std::make_shared<PrepareToStopFeature>("FRST", "first");
    REQUIRE(core.RegisterFeature(feature));
    REQUIRE(core.Start());

    core.Stop();
    core.Stop();

    CHECK(feature->num_prepare_to_stop_calls == 1);
  }
}

// Like _make_core, but also hands back a raw pointer to the underlying MockFilesystem
// (owned by the returned Core's CoreSubsystems) so tests can inspect the resulting
// on-disk state.
static impl::Core _make_core_with_fs(
    DiagnosticMessageBuffer& diagnostics, MockFilesystem*& out_fs
) {
  auto fs = std::make_unique<MockFilesystem>();
  fs->Mkdirs("app");
  out_fs = fs.get();
  return impl::Core(
      CoreConfig("test-client-token", "initial-service", "initial-env")
          .SetApplicationStoragePath("app")
          .SetDiagnosticHandler(diagnostics.CreateHandler())
          .SetDiagnosticThreshold(datadog::DiagnosticLevel::Debug)
          .SetVersion("1.0.0")
          .SetBatchSize(BatchSize::Small)
          .SetUploadFrequency(UploadFrequency::Frequent)
          .SetBatchProcessingLevel(BatchProcessingLevel::Low),
      TrackingConsent::Granted,
      CoreSubsystems(
          std::make_shared<MockClock>(),
          std::move(fs),
          std::make_unique<MockHttpSubsystem>(),
          std::make_unique<MockSystemInfo>(),
          std::make_shared<MockTraceIDGenerator>(),
          std::make_shared<MockSpanIDGenerator>()
      )
  );
}

TEST_CASE("Core anonymous_id", "[unit]") {
  // Core::Init() unconditionally resolves (or generates and persists) an anonymous
  // user id, storing it in a '.core' artifact directory beneath application storage.
  // Whether that id is ever exposed on events is a decision made later by RUM (see
  // cpp/rum_cpp_api_test.cpp); these tests only cover the underlying persistence.
  DiagnosticMessageBuffer diagnostics;
  static const char* ID_FILE_PATH = "app/.datadog/.core/id";

  SECTION("M generate and persist a new id W Init is called and none exists") {
    // Given a core with no anonymous_id file yet
    MockFilesystem* fs = nullptr;
    impl::Core core = _make_core_with_fs(diagnostics, fs);

    // When Init() is called
    REQUIRE(core.Init());

    // Then a valid, persisted UUID text value now exists on disk
    REQUIRE(fs->IsFile(ID_FILE_PATH));
    std::string id = fs->Cat(ID_FILE_PATH);
    REQUIRE(id.size() == 36);
    REQUIRE(UUID::Parse(id).has_value());
  }

  SECTION("M reuse the existing id W Init is called and a valid id file exists") {
    // Given a core with an existing, valid anonymous_id file
    MockFilesystem* fs = nullptr;
    impl::Core core = _make_core_with_fs(diagnostics, fs);
    const UUID existing = UUID::Random();
    fs->Mkdirs("app/.datadog/.core");
    fs->Touch(ID_FILE_PATH, existing.ToString());

    // When Init() is called
    REQUIRE(core.Init());

    // Then the persisted value is left unchanged
    REQUIRE(fs->Cat(ID_FILE_PATH) == existing.ToString());
  }

  SECTION("M regenerate the id W Init is called and the existing id file is corrupt") {
    // Given a core with a corrupt (non-UUID) anonymous_id file
    MockFilesystem* fs = nullptr;
    impl::Core core = _make_core_with_fs(diagnostics, fs);
    fs->Mkdirs("app/.datadog/.core");
    fs->Touch(ID_FILE_PATH, "not-a-valid-uuid");

    // When Init() is called
    REQUIRE(core.Init());

    // Then the corrupt file is overwritten with a newly-generated, valid id
    std::string id = fs->Cat(ID_FILE_PATH);
    REQUIRE(UUID::Parse(id).has_value());
  }

  SECTION("M still succeed W Init is called and the id file can't be written") {
    // Given a core whose '.core' artifact directory exists, but where opening files
    // within it is simulated to fail
    MockFilesystem* fs = nullptr;
    impl::Core core = _make_core_with_fs(diagnostics, fs);
    fs->Mkdirs("app/.datadog/.core");
    fs->SimulateFailure(
        "app/.datadog/.core",
        FilesystemResult::PermissionDenied,
        MockFilesystem::FailureFlags::Open
    );

    // When Init() is called, it should still succeed overall
    REQUIRE(core.Init());

    // But no anonymous_id file is ever produced
    REQUIRE_FALSE(fs->IsFile(ID_FILE_PATH));
  }
}

/**
 * Feature that counts received ContextChangedMessages via MakeMessageHandler(), and
 * triggers a context update (causing one such message to be dispatched) each time the
 * core starts.
 */
class MessageHandlerFeature : public MockFeature {
 public:
  std::atomic<int> messages_received{0};
  std::optional<CoreContext> initial_context;
  std::optional<CoreContext> final_context;

  MessageHandlerFeature()
      : MockFeature(CreateFeatureId("MHFT"), "message_handler_test") {}

  std::optional<std::function<void(const FeatureMessage&)>>
  MakeMessageHandler() override {
    auto weak = weak_from_this();
    return [weak](const FeatureMessage& msg) {
      if (auto self = std::static_pointer_cast<MessageHandlerFeature>(weak.lock())) {
        self->messages_received.fetch_add(1);

        // On ContextChangedMessage, cache the CoreContext snapshot in our feature state
        const auto* context_changed = std::get_if<ContextChangedMessage>(&msg);
        if (!context_changed) {
          return;
        }
        if (!self->initial_context.has_value()) {
          self->initial_context.emplace(context_changed->context);
        }
        self->final_context.emplace(context_changed->context);
      }
    };
  }

  void Start() override {
    MockFeature::Start();
    // Trigger a context update so that a ContextChangedMessage is dispatched to
    // all registered handlers on each start
    _scope->UpdateContext([](CoreContext& ctx) { ctx.rum.emplace(); });
  }
};

TEST_CASE("Core Messaging", "[unit]") {
  DiagnosticMessageBuffer diagnostics;

  SECTION(
      "M deliver messages to handler after restart W core is stopped and "
      "started again"
  ) {
    impl::Core core = _make_core(diagnostics);
    REQUIRE(core.Init());

    auto feature = std::make_shared<MessageHandlerFeature>();
    REQUIRE(core.RegisterFeature(feature));

    // First run: Core::Start() buffers an initial ContextChangedMessage before
    // OnCoreStarted(); MessageHandlerFeature::Start() enqueues a second via
    // UpdateContext(). Both are delivered before Stop() returns.
    REQUIRE(core.Start());
    core.Stop();
    REQUIRE(feature->messages_received.load() == 2);
    REQUIRE(feature->initial_context.has_value());
    REQUIRE(feature->initial_context->tracking_consent == TrackingConsent::Granted);

    // Second run: both messages repeat; the handler remains registered across restarts
    REQUIRE(core.Start());
    core.Stop();
    REQUIRE(feature->messages_received.load() == 4);
  }

  SECTION("{tracking consent changes}") {
    // Given a variety of scenarios in which the TrackingConsent value meaningfully
    // changes from the initially-configured value
    auto [initial_tracking_consent, new_tracking_consent] = GENERATE(
        std::make_pair(TrackingConsent::Pending, TrackingConsent::Granted),
        std::make_pair(TrackingConsent::Pending, TrackingConsent::NotGranted),
        std::make_pair(TrackingConsent::Granted, TrackingConsent::NotGranted),
        std::make_pair(TrackingConsent::Granted, TrackingConsent::Pending),
        std::make_pair(TrackingConsent::NotGranted, TrackingConsent::Pending),
        std::make_pair(TrackingConsent::NotGranted, TrackingConsent::Granted)
    );

    // And a Core with the initial tracking consent value, and a single Feature
    impl::Core core = _make_core(diagnostics, initial_tracking_consent);
    REQUIRE(core.Init());
    auto feature = std::make_shared<MessageHandlerFeature>();
    REQUIRE(core.RegisterFeature(feature));

    SECTION("M broadcast initially-configured TrackingConsent value upon Start") {
      // When the core is started and then stopped (which flushes the message bus)
      REQUIRE(core.Start());
      core.Stop();

      // Then the feature has received a ContextChangedMessage that reflects the
      // tracking consent value we were originally configured with
      REQUIRE(feature->initial_context.has_value());
      REQUIRE(feature->initial_context->tracking_consent == initial_tracking_consent);
      REQUIRE(feature->final_context.has_value());
      REQUIRE(feature->final_context->tracking_consent == initial_tracking_consent);
    }

    SECTION("M broadcast new TrackingConsent value W changed before Start") {
      // When we call Core::SetTrackingConsent() prior to core start, changing to our
      // new tracking consent value
      core.SetTrackingConsent(new_tracking_consent);

      // And the core is started and then stopped (which flushes the message bus)
      REQUIRE(core.Start());
      core.Stop();

      // Then the feature has received a ContextChangedMessage that reflects the
      // up-to-date tracking consent value
      REQUIRE(feature->final_context.has_value());
      REQUIRE(feature->final_context->tracking_consent == new_tracking_consent);

      // And no prior message was sent with our initially-configured value, as the
      // tracking consent change took place before the core was started
      REQUIRE(feature->initial_context.has_value());
      REQUIRE(feature->initial_context->tracking_consent == new_tracking_consent);
    }

    SECTION("M broadcast new TrackingConsent value W changed after Start") {
      // When we call Core::SetTrackingConsent() after the core has started running
      REQUIRE(core.Start());
      core.SetTrackingConsent(new_tracking_consent);

      // And then stop the core (which flushes the message bus)
      core.Stop();

      // Then the feature has received a ContextChangedMessage that reflects the
      // up-to-date tracking consent value
      REQUIRE(feature->final_context.has_value());
      REQUIRE(feature->final_context->tracking_consent == new_tracking_consent);

      // And that message arrived after the original ContextChangedMessage that
      // signalled our originally-configured TrackingConsent value at SDK start
      REQUIRE(feature->initial_context.has_value());
      REQUIRE(feature->initial_context->tracking_consent == initial_tracking_consent);
    }
  }
}

/**
 * Feature that produces a chain of follow-on work, the way RUM's message handler does:
 * Kick() queues a context-thread function that sends a message, and each time the
 * handler receives that message, it queues another context-thread function that writes
 * an event and, until `chain_length` events have been written, sends the message again.
 */
class ChainFeature : public MockFeature {
 public:
  int chain_length;
  std::atomic<int> events_written{0};

  explicit ChainFeature(int in_chain_length)
      : MockFeature(CreateFeatureId("CHAN"), "chainfeature"),
        chain_length(in_chain_length) {}

  void Kick() {
    _scope->ExecuteOnContextThread(
        [](const CoreContext&, const EventWriter&, const MessagePublisher& publisher) {
          publisher(RumActiveViewLostMessage{});
        }
    );
  }

  std::optional<std::function<void(const FeatureMessage&)>>
  MakeMessageHandler() override {
    auto weak = weak_from_this();
    return [weak](const FeatureMessage& msg) {
      auto self = std::static_pointer_cast<ChainFeature>(weak.lock());
      if (!self || !std::holds_alternative<RumActiveViewLostMessage>(msg)) {
        return;
      }
      self->_scope->ExecuteOnContextThread([weak](
                                               const CoreContext&,
                                               const EventWriter& writer,
                                               const MessagePublisher& publisher
                                           ) {
        auto self = std::static_pointer_cast<ChainFeature>(weak.lock());
        if (!self) {
          return;
        }
        const int index = self->events_written.fetch_add(1);
        writer.WriteCopy("event-" + std::to_string(index), {}, false);
        if (index + 1 < self->chain_length) {
          publisher(RumActiveViewLostMessage{});
        }
      });
    };
  }
};

TEST_CASE("Core FlushWork", "[unit]") {
  DiagnosticMessageBuffer diagnostics;
  const std::string granted_dir = "app/.datadog/main/12345/testfeature/v1";

  SECTION("M write a pending event to disk W called on a running core") {
    // Given a running core with a registered feature
    CoreTestHarness test = CoreTestHarness::Init(/*flush_http_requests=*/false);
    auto feature = std::make_shared<TestFeature>();
    REQUIRE(test.core.RegisterFeature(feature));
    REQUIRE(test.core.Start());

    // When the feature generates an event, and FlushWork() is called
    REQUIRE(feature->GenerateEvent("event-0"));
    test.core.FlushWork();

    // Then the event is on disk before FlushWork() returns, while the core is running
    auto names = test.fs.Ls(granted_dir);
    REQUIRE(names.size() == 1);
    REQUIRE(
        test.fs.Cat(granted_dir + "/" + names.front()) ==
        MockTLVFile().AppendEvent("event-0").ToString()
    );

    test.core.Stop();
  }

  SECTION("M return W called with no pending work") {
    // Given a running core whose startup work has already been flushed
    CoreTestHarness test = CoreTestHarness::Init(/*flush_http_requests=*/false);
    auto feature = std::make_shared<TestFeature>();
    REQUIRE(test.core.RegisterFeature(feature));
    REQUIRE(test.core.Start());
    test.core.FlushWork();

    // When FlushWork() is called again, then it returns, and nothing has been written
    test.core.FlushWork();
    REQUIRE(test.fs.Ls(granted_dir).empty());
    test.core.Stop();
  }

  SECTION("M return W core was never started") {
    // Given a core that was constructed but never started, then once initialized
    impl::Core core = _make_core(diagnostics);
    core.FlushWork();
    REQUIRE(core.Init());

    // When FlushWork() is called, then it returns
    core.FlushWork();
  }

  SECTION("M return W core has been stopped") {
    // Given a core that was started and then stopped
    CoreTestHarness test = CoreTestHarness::Init(/*flush_http_requests=*/false);
    auto feature = std::make_shared<TestFeature>();
    REQUIRE(test.core.RegisterFeature(feature));
    REQUIRE(test.core.Start());
    test.core.Stop();

    // When FlushWork() is called, then it returns
    test.core.FlushWork();
  }

  SECTION("M deliver pending messages W messages were sent before the call") {
    // Given a running core with a feature that counts the messages it receives. Start()
    // sends one ContextChangedMessage, and the feature's Start() causes another.
    impl::Core core = _make_core(diagnostics);
    REQUIRE(core.Init());
    auto feature = std::make_shared<MessageHandlerFeature>();
    REQUIRE(core.RegisterFeature(feature));
    REQUIRE(core.Start());

    // When FlushWork() is called, then both messages have been handled
    core.FlushWork();
    REQUIRE(feature->messages_received.load() == 2);

    // And when the context changes again, the next FlushWork() delivers that message
    core.SetTrackingConsent(TrackingConsent::Pending);
    core.FlushWork();
    REQUIRE(feature->messages_received.load() == 3);
    core.Stop();
  }

  SECTION("M finish follow-on work W message handlers queue more context work") {
    // Given a running core with a feature whose message handler queues context-thread
    // work that writes an event and sends the message again, three times over
    CoreTestHarness test = CoreTestHarness::Init(/*flush_http_requests=*/false);
    auto feature = std::make_shared<ChainFeature>(3);
    REQUIRE(test.core.RegisterFeature(feature));
    REQUIRE(test.core.Start());

    // When the chain is started, and FlushWork() is called
    feature->Kick();
    test.core.FlushWork();

    // Then every event in the chain is on disk before FlushWork() returns
    REQUIRE(feature->events_written.load() == 3);
    const std::string chain_dir = "app/.datadog/main/12345/chainfeature/v1";
    auto names = test.fs.Ls(chain_dir);
    REQUIRE(names.size() == 1);
    REQUIRE(
        test.fs.Cat(chain_dir + "/" + names.front()) == MockTLVFile()
                                                            .AppendEvent("event-0")
                                                            .AppendEvent("event-1")
                                                            .AppendEvent("event-2")
                                                            .ToString()
    );
    test.core.Stop();
  }
}
