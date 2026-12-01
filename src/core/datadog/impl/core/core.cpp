// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/core/core.hpp"

#include <algorithm>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <sstream>
#include <thread>

#include "datadog/uuid.hpp"

#include "datadog/impl/core/context_thread.hpp"
#include "datadog/impl/core/http/client.hpp"
#include "datadog/impl/core/messaging_thread.hpp"
#include "datadog/impl/core/platform/clock.hpp"
#include "datadog/impl/core/platform/system_info.hpp"
#include "datadog/impl/core/storage/filesystem_wrapper.hpp"
#include "datadog/impl/core/storage/util.hpp"
#include "datadog/impl/core/storage_thread.hpp"
#include "datadog/impl/core/tracing/network_adapter.hpp"
#include "datadog/impl/core/tracing/network_adapter_state.hpp"
#include "datadog/impl/core/tracing/span_id_generator.hpp"
#include "datadog/impl/core/tracing/trace_id_generator.hpp"
#include "datadog/impl/core/types.hpp"
#include "datadog/impl/types/assert.hpp"
#include "datadog/impl/types/attribute/merge.hpp"
#include "datadog/impl/types/version.hpp"

namespace datadog::impl {

// Length, in bytes, of a UUID's standard text form; used as the fixed size of the
// persisted anonymous_id file
static const size_t ANONYMOUS_ID_FILE_SIZE = 36;

// How many times FlushWork() drains the context thread and the message bus. Each pass
// covers one more level of work that message handlers queue on the context thread.
static const int FLUSH_WORK_PASSES = 5;

static UUID _read_existing_anonymous_id(FilesystemWrapper& fsw, const char* path) {
  const bool hold_advisory_lock = true;
  auto [open_result, file] = fsw.OpenForRead(path, hold_advisory_lock);
  if (open_result != FilesystemResult::OK) {
    return UUID::Zero;
  }

  char buf[ANONYMOUS_ID_FILE_SIZE];
  auto read_result = file.Read(static_cast<char*>(buf), sizeof(buf));
  if (read_result.value != FilesystemResult::OK ||
      read_result.bytes_read != sizeof(buf)) {
    return UUID::Zero;
  }

  return UUID::Parse(std::string_view(static_cast<const char*>(buf), sizeof(buf)))
      .value_or(UUID::Zero);
}

static UUID _create_and_persist_anonymous_id(FilesystemWrapper& fsw, const char* path) {
  UUID id = UUID::Random();

  // Write the UUID's text form directly into a stack buffer; no heap allocation needed
  char buf[ANONYMOUS_ID_FILE_SIZE];
  id.ToBytes(static_cast<char*>(buf), sizeof(buf));

  const bool append = false;
  const bool hold_advisory_lock = true;
  auto [open_result, file] = fsw.OpenForWrite(path, append, hold_advisory_lock);
  if (open_result != FilesystemResult::OK) {
    return UUID::Zero;
  }

  auto write_result = file.Write(static_cast<const char*>(buf), sizeof(buf));
  if (write_result.value != FilesystemResult::OK) {
    return UUID::Zero;
  }
  return id;
}

/**
 * Reads a persisted anonymous user id from `<artifact_dir>/id`, or generates and
 * persists a new one (as a standard UUID text form) if no valid id is currently
 * present.
 *
 * Returns the resolved id, or UUID::Zero if any filesystem operation fails (e.g. the
 * directory or file couldn't be read/written): callers should treat UUID::Zero as
 * "anonymous id unavailable for this process" rather than falling back to a
 * non-persisted value.
 */
static UUID _resolve_or_create_anonymous_id(
    IFilesystem& fs, const StoragePath& artifact_dir, const DiagnosticLogger& logger
) {
  StoragePath file_path;
  if (!JoinPaths(
          file_path,
          artifact_dir.Get(),
          "id",
          logger,
          "could not resolve anonymous_id file path"
      )) {
    return UUID::Zero;
  }

  FilesystemWrapper fsw(fs);

  if (UUID existing = _read_existing_anonymous_id(fsw, file_path.CStr());
      existing != UUID::Zero) {
    return existing;
  }

  return _create_and_persist_anonymous_id(fsw, file_path.CStr());
}

std::optional<CoreSubsystems> CoreSubsystems::Init(const DiagnosticLogger& logger) {
  // Prepare a wrapper object that can read from the system clock
  std::shared_ptr<platform::IClock> clock = platform::Clock::Init();
  if (!clock) {
    logger.Error("Failed to initialize IClock");
    return std::nullopt;
  }

  // Create an instance of IFilesystem, which wraps platform-specific APIs for examining
  // and modifying directories and files, performing file I/O, and managing advisory
  // locks on files
  std::unique_ptr<IFilesystem> fs = CreateFilesystem();
  if (!fs) {
    logger.Error("Failed to initialize IFilesystem");
    return std::nullopt;
  }

  // Prepare whatever HTTP client library we'll use to create HTTP clients
  std::unique_ptr<IHttpSubsystem> http = Http::Init(logger);
  if (!http) {
    return std::nullopt;
  }

  // Initialize system information collection
  std::unique_ptr<platform::ISystemInfo> system_info =
      platform::SystemInfo::Init(logger);

  auto trace_id_generator = std::make_shared<DefaultTraceIDGenerator>(clock);
  auto span_id_generator = std::make_shared<DefaultSpanIDGenerator>();

  // Return our newly-created subsystems, to be transferred into the Core
  return CoreSubsystems(
      std::move(clock),
      std::move(fs),
      std::move(http),
      std::move(system_info),
      std::move(trace_id_generator),
      std::move(span_id_generator)
  );
}

Core::Core(
    const CoreConfig& config,
    TrackingConsent tracking_consent,
    CoreSubsystems&& subsystems
)
    : _config(config),
      _tracking_consent(tracking_consent),
      _immutable_context(
          _config,
          subsystems.system_info->GetOsInfo(),
          subsystems.system_info->GetDeviceInfo(),
          subsystems.system_info->GetProcessLaunchTime(),
          subsystems.http->GetName(),
          subsystems.http->GetVersion()
      ),
      _diagnostic_logger(_config.diagnostic_handler, _config.diagnostic_threshold),
      _context_provider(
          std::make_unique<CoreContextProvider>(
              CoreContext(_immutable_context, _tracking_consent)
          )
      ),
      _network_adapter_state(
          std::make_shared<NetworkAdapterState>(
              false, false, _tracking_consent, std::string{}, std::string{}
          )
      ),
      _subsystems(std::move(subsystems)) {
  DATADOG_ASSERT(_subsystems.fs, "Core created with no filesystem interface");
  DATADOG_ASSERT(_subsystems.http, "Core created with no HTTP subsystem");
  DATADOG_ASSERT(_subsystems.system_info, "Core created with no system info subsystem");

  DATADOG_ASSERT(
      _subsystems.trace_id_generator, "Core created with no trace ID generator"
  );
  DATADOG_ASSERT(
      _subsystems.span_id_generator, "Core created with no span ID generator"
  );

  _features.reserve(16);
}

Core::~Core() { Stop(); }

std::unique_ptr<Core> Core::Create(
    const CoreConfig& config, TrackingConsent tracking_consent
) {
  // Prepare a diagnostic logger that will allow us to emit errors for invalid API usage
  const DiagnosticLogger diagnostic_logger{
      config.diagnostic_handler, config.diagnostic_threshold
  };

  // Validate the config: if we don't have all required parameters, create no core
  if (config.client_token.empty()) {
    diagnostic_logger.Error(
        "SDK initialization failed: application must supply a non-empty 'client_token' "
        "value in the core config"
    );
    return nullptr;
  }
  if (config.service.empty()) {
    diagnostic_logger.Error(
        "SDK initialization failed: application must supply a non-empty 'service' "
        "value in the core config"
    );
    return nullptr;
  }
  if (config.env.empty()) {
    diagnostic_logger.Error(
        "SDK initialization failed: application must supply a non-empty 'env' value in "
        "the core config"
    );
    return nullptr;
  }

  // Create core subsystems using the platform-specific implementations compiled in this
  // build
  auto subsystems = CoreSubsystems::Init(diagnostic_logger);
  if (!subsystems.has_value()) {
    return nullptr;
  }

  // Perform mandatory initialization routines that might fail: this may include
  // migration of event data from <old-pid>/ to <new-pid>/
  auto core = std::make_unique<Core>(config, tracking_consent, std::move(*subsystems));
  if (!core->Init()) {
    return nullptr;
  }
  return core;
}

std::shared_ptr<NetworkAdapter> Core::CreateNetworkAdapter(
    TraceInjectionPolicy policy,
    float sample_rate,
    std::optional<FirstPartyHosts> custom_first_party_hosts
) {
  return std::make_shared<NetworkAdapter>(
      policy,
      sample_rate,
      _config.first_party_hosts,
      std::move(custom_first_party_hosts),
      _network_adapter_state,
      _diagnostic_logger,
      _subsystems.trace_id_generator,
      _subsystems.span_id_generator
  );
}

void Core::SetTrackingConsent(TrackingConsent value) {
  if (_tracking_consent != value) {
    // Store the updated consent value, which we use to initialize storage-thread state
    // on core start
    _tracking_consent = value;
    _network_adapter_state->SetTrackingConsent(value);

    // If we're already started, send a message to the storage thread so it can handle
    // the state change
    if (_state == CoreState::Started) {
      // If the core is running, send a message using the storage queue
      DATADOG_ASSERT(
          _storage_queue,
          "_storage_queue is invalid with CoreState::Started on SetTrackingConsent"
      );
      _storage_queue->Push(StorageMessage::TrackingConsentChanged(value));
    } else {
      // Otherwise, notify each feature directly, since BatchWriter is initialized from
      // config on RegisterFeature(), not on Start()
      for (auto& feature : _features) {
        if (!feature.batch_writer->SetTrackingConsent(value)) {
          _diagnostic_logger.Warning("Failed to set tracking consent synchronously");
        }
      }
    }

    // Update our CoreContext value to reflect the latest tracking consent value, so
    // that feature implementations which need to know our tracking-consent state (like
    // CrashReporting) will be notified via ContextChangedMessage
    UpdateContext([value](CoreContext& ctx) { ctx.tracking_consent = value; });
  }
}

void Core::SetUserInfo(
    std::string_view id,
    std::string_view name,
    std::string_view email,
    const Attribute& extra
) {
  // Construct a UserInfo value to hold copies of all the application-provided values,
  // preemptively rejecting any non-object value supplied as extra attributes
  UserInfo user_info{
      std::string{id},
      std::string{name},
      std::string{email},
      extra.GetType() == ValueType::Object ? extra : Attribute::Object(0)
  };

  // Updates the network adapter state synchronously, and enqueues a context-thread
  // callback that will write our UserInfo value into the CoreContext, moving the value
  // in the process
  _network_adapter_state->SetUserId(id, [this, &user_info]() {
    UpdateContext([user_info = std::move(user_info)](CoreContext& ctx) mutable {
      ctx.user_info = std::move(user_info);
    });
  });
}

void Core::AddUserExtraInfo(const Attribute& extra) {
  // If the provided value is not an object with 1 or more named properties, ignore the
  // call: there are no values to merge
  if (extra.GetObjectPropertyCount() == 0) {
    return;
  }

  // Enqueue a context-thread callback that will merge the new set of attributes into
  // CoreContext::user_info
  UpdateContext([extra](CoreContext& ctx) {
    Attribute merged = Attribute::Object(0);
    AttributeMerge::AssembleObject(merged, {ctx.user_info.extra, extra});
    ctx.user_info.extra = std::move(merged);
  });
}

void Core::ClearUserInfo() {
  // Updates the network adapter state synchronously, and enqueues a context-thread
  // callback that will reset CoreContext::user_info to its initial set of empty values
  _network_adapter_state->SetUserId("", [this]() {
    UpdateContext([](CoreContext& ctx) { ctx.user_info = UserInfo{}; });
  });
}

void Core::SetAccountInfo(
    std::string_view id, std::string_view name, const Attribute& extra
) {
  // Construct an AccountInfo value to hold copies of all the application-provided
  // values, preemptively rejecting any non-object value supplied as extra attributes
  AccountInfo account_info{
      std::string{id},
      std::string{name},
      extra.GetType() == ValueType::Object ? extra : Attribute::Object(0)
  };

  // Updates the network adapter state synchronously, and enqueues a context-thread
  // callback that will write our AccountInfo value into the CoreContext, moving the
  // value in the process
  _network_adapter_state->SetAccountId(id, [this, &account_info]() {
    UpdateContext([account_info = std::move(account_info)](CoreContext& ctx) mutable {
      ctx.account_info = std::move(account_info);
    });
  });
}

void Core::AddAccountExtraInfo(const Attribute& extra) {
  if (extra.GetObjectPropertyCount() == 0) {
    return;
  }
  UpdateContext([extra](CoreContext& ctx) {
    Attribute merged = Attribute::Object(0);
    AttributeMerge::AssembleObject(merged, {ctx.account_info.extra, extra});
    ctx.account_info.extra = std::move(merged);
  });
}

void Core::ClearAccountInfo() {
  // Updates the network adapter state synchronously, and enqueues a context-thread
  // callback that will reset CoreContext::account_info to its initial set of empty
  // values
  _network_adapter_state->SetAccountId("", [this]() {
    UpdateContext([](CoreContext& ctx) { ctx.account_info = AccountInfo{}; });
  });
}

bool Core::Init() {
  // We call Init() internally at the API binding layer; users should not be able to
  // attempt initialization of the same core twice
  DATADOG_ASSERT(
      _state == CoreState::Uninitialized, "Core::Init called multiple times"
  );

  // Required subsystems are injected on construction; they should all be present
  DATADOG_ASSERT(_subsystems.system_info != nullptr, "Core has no ISystemInfo on Init");
  DATADOG_ASSERT(_subsystems.http != nullptr, "Core has no IHttpSubsystem on Init");
  DATADOG_ASSERT(_subsystems.fs != nullptr, "Core has no IFilesystem on Init");

  // Get the PID value for the process in which we're running
  const int64_t pid = _subsystems.system_info->GetPid();
  if (pid <= 0) {
    // In practice, getpid() and GetCurrentProcessId() are guaranteed to return a
    // positive nonzero value
    _diagnostic_logger.Error(
        "Core initialization failed: got invalid PID", {{"pid", pid}}
    );
    return false;
  }

  // Create a single HTTP client. Its options may reference data in _config, which
  // outlives the client because _http_client is declared after _config.
  HttpClientOptions http_options;
  http_options.ca_certificates = _config.internal_options.ca_certificates;
  _http_client = _subsystems.http->CreateClient(http_options, _diagnostic_logger);
  if (!_http_client) {
    _diagnostic_logger.Error(
        "Core initialization failed: could not create HTTP client"
    );
    return false;
  }

  // Initialize a storage directory for this SDK instance, beneath the configured
  // application storage directory
  // TODO(RUM-15284): SdkStorage::Initialize migrates old processes' event data into our
  // new storage directory- this may scale with the amount of leftover data, and could
  // potentially be offloaded to the storage thread to avoid blocking SDK init.
  _storage.emplace(*_subsystems.fs, _diagnostic_logger, pid);
  if (!_storage->Initialize(_config.application_storage_path, "main")) {
    _diagnostic_logger.Error(
        "Core initialization failed: could not initialize SDK storage"
    );
    return false;
  }

  // Resolve (or generate and persist) an anonymous user id, shared across all SDK
  // instances/features. This is best-effort: any failure here just leaves
  // CoreContext::anonymous_id as UUID::Zero, and does not fail Core initialization
  // overall. Whether the resolved id is actually exposed on events is decided later, by
  // whichever feature (e.g. RUM) is configured to do so.
  if (auto artifact_storage = InitializeArtifactStorage(".core")) {
    const UUID anonymous_id = _resolve_or_create_anonymous_id(
        *_subsystems.fs, artifact_storage->GetPath(), _diagnostic_logger
    );
    if (anonymous_id != UUID::Zero) {
      UpdateContext([anonymous_id](CoreContext& ctx) {
        ctx.anonymous_id = anonymous_id;
      });
    }
  }

  // Core is initialized; ready to register features and start
  _state = CoreState::Initialized;
  _diagnostic_logger.Debug("Core initialization complete");
  return true;
}

std::unique_ptr<ArtifactStorage> Core::InitializeArtifactStorage(
    std::string_view directory_name
) {
  if (!_storage) {
    // This method is only used by the API implementation (it's not exposed publicly),
    // and we only support initializing artifact storage during feature registration
    DATADOG_ASSERT(
        false, "InitializeArtifactStorage called when no SdkStorage is present"
    );
    return nullptr;
  }
  return _storage->InitializeArtifactStorage(directory_name);
}

bool Core::RegisterFeature(const std::shared_ptr<Feature>& impl) {
  // Interrogate the feature to get its identifying details: FourCC ID for quick
  // comparison internally; short, lowercase feature name for logs, event storage
  // directory, etc.
  const FeatureId id = impl->GetId();
  const std::string_view name = impl->GetName();

  // Features may only be registered after init but before the core is started
  if (_state != CoreState::Initialized) {
    if (_state == CoreState::Started) {
      _diagnostic_logger.Warning(
          "Ignoring request to register feature: Core is already running",
          {{"feature", name}, {"feature_id", static_cast<int64_t>(id)}}
      );
    } else {
      _diagnostic_logger.Warning(
          "Ignoring request to register feature: Core is uninitialized",
          {{"feature", name}, {"feature_id", static_cast<int64_t>(id)}}
      );
    }
    return false;
  }

  // Successful SdkStorage initialization is a precondition of successful Core::Init():
  // since State == Initialized, SdkStorage must be valid
  DATADOG_ASSERT(_subsystems.fs, "IFilesystem uninitialized on feature registration");
  DATADOG_ASSERT(
      _storage.has_value(), "SdkStorage uninitialized on feature registration"
  );

  // Don't allow a feature to be registered with a duplicate ID (each feature must have
  // a unique ID, and each feature may only be registered once), and don't alllow two
  // features to have the same name, either, as this would cause filesystem contention
  const auto existing =
      std::find_if(_features.begin(), _features.end(), [&](const RegisteredFeature& f) {
        return f.id == id || f.name == name;
      });
  if (existing != _features.end()) {
    _diagnostic_logger.Warning(
        "Ignoring request to register feature: a feature is already registered with "
        "that name or id",
        {{"feature", name}, {"feature_id", static_cast<int64_t>(id)}}
    );
    return false;
  }

  // Prepare a FeatureEventStorage interface, creating the requisite storage directories
  // on disk for this feature's events
  auto events = _storage->InitializeFeatureEventStorage(name);
  if (!events) {
    // FeatureEventStorage will log more descriptive diagnostic messages in the event of
    // failure; just log the practical result for us (can't register feature) and abort
    _diagnostic_logger.Error(
        "Failed to register feature: could not initialize event storage",
        {{"feature", name}, {"feature_id", static_cast<int64_t>(id)}}
    );
    return false;
  }

  // Initialize the BatchWriter object that the storage thread will use to persist
  // events to disk as they're generated by this feature implementation, applying any
  // storage limits that this feature overrides
  auto writer_config =
      BatchWriterConfig::FromBatchSize(_config.batch_size, impl->GetStorageConfig());
  auto batch_writer = std::make_unique<BatchWriter>(
      _diagnostic_logger, *_subsystems.fs, *events, *_subsystems.clock, writer_config
  );

  // Explicitly set the tracking consent state for this new BatchWriter, triggering
  // deletion or migration of existing event data if the SDK has been configured with
  // NotGranted or Granted prior to the registration of this feature.
  batch_writer->SetTrackingConsent(_tracking_consent);

  // Initialize the feature-specific state used by the upload thread
  DATADOG_ASSERT(_context_provider, "_context_provider is null on RegisterFeature()");
  auto upload_state = std::make_unique<UploadThreadState>(
      _context_provider->Get(), _config.upload_frequency
  );

  _features.emplace_back(
      id,
      name,
      std::move(events),
      impl,
      std::move(batch_writer),
      std::move(upload_state)
  );

  _diagnostic_logger.Debug(
      "Feature registered",
      {{"feature", name}, {"feature_id", static_cast<int64_t>(id)}}
  );
  return true;
}

bool Core::Start() {
  // Start() may only be called after Init(), and while the core is not yet started
  if (_state != CoreState::Initialized) {
    if (_state == CoreState::Started) {
      _diagnostic_logger.Warning(
          "Ignoring request to start Core: Core is already running"
      );
    } else {
      _diagnostic_logger.Warning(
          "Ignoring request to start Core: Core is uninitialized"
      );
    }
    return false;
  }

  _diagnostic_logger.Debug("Beginning Core startup");

  // At least one feature must have been registered
  if (_features.empty()) {
    _diagnostic_logger.Error(
        "Failed to start SDK: application must successfully register at least one "
        "feature"
    );
    return false;
  }

  // Reset any feature-specific context left over from a previous run, so that features
  // start clean rather than inheriting stale state from the prior session
  DATADOG_ASSERT(_context_provider, "_context_provider is null on Start()");
  _context_provider->Update([](CoreContext& ctx) { ctx.Reset(); });

  // Initialize a thread-safe queue that features can write to whenever they produce
  // events that need to be written to disk
  DATADOG_ASSERT(!_storage_queue, "_storage_queue already exists on Start()");
  _storage_queue = std::make_unique<StorageQueue>();

  // Start a thread that will read those events from the queue and write them to
  // persistent storage: the thread accepts non-owning references to the queue and the
  // vector of features, as both are stable for the lifetime of the thread
  DATADOG_ASSERT(!_storage_thread, "_storage_thread already exists on Start()");
  _storage_thread = std::thread(
      StorageThreadMain,
      std::ref(_diagnostic_logger),
      std::ref(*_storage_queue),
      std::ref(_features)
  );

  // Iterate through all registered features and call MakeMessageHandler(), allowing
  // features to register their intent to be notified when messages are sent on the
  // message bus
  std::vector<std::function<void(const FeatureMessage&)>> handlers;
  handlers.reserve(_features.size());
  for (const auto& f : _features) {
    if (auto h = f.impl->MakeMessageHandler()) {
      handlers.push_back(std::move(*h));
    }
  }

  // Create the message bus, which will queue all core-to-feature and feature-to-feature
  // messages that need to be handled by interested features
  DATADOG_ASSERT(!_message_bus, "_message_bus already exists on Start()");
  _message_bus = std::make_unique<MessageBus>(std::move(handlers));

  // Install the MessageBus into the CoreContextProvider so that it can send
  // ContextChangedMessage in response to updates: context thread doesn't exist yet, so
  // no synchronization is required here
  _context_provider->SetMessageBus(_message_bus.get());

  // Now that the bus is installed, perform a no-op context update in order to buffer a
  // ContextChangeMessaged, ensuring that all features see an initial CoreContext
  // snapshot prior to the arrival of an feature-specific context updates.  Note that
  // there's no guarantee that features will see this message prior to Feature::Start(),
  // as it's delivered by the messaging thread (see below) without any synchronization.
  _context_provider->Update([](CoreContext&) {});

  // Initialize a thread-safe queue for feature-submitted functions that will execute on
  // the context thread
  DATADOG_ASSERT(!_context_queue, "_context_queue already exists on Start()");
  _context_queue = std::make_unique<Queue<std::function<void()>>>();

  // Start the context thread that will execute functions submitted by features
  DATADOG_ASSERT(!_context_thread, "_context_thread already exists on Start()");
  _context_thread = std::thread(
      ContextThreadMain, std::ref(_diagnostic_logger), std::ref(*_context_queue)
  );

  // Initialize an upload scheduler to manage the timing of upload cycles for each
  // feature
  DATADOG_ASSERT(!_upload_scheduler, "_upload_scheduler already exists on Start()");
  _upload_scheduler = std::make_unique<UploadScheduler>(*_subsystems.clock);

  // Start another thread that will schedule periodic upload cycles on a per-feature
  // basis: each time an upload cycle runs, the thread will check the relevant storage
  // directory for batches of events that are ready for read, processing them via the
  // feature implementation and sending them to intake over HTTP
  DATADOG_ASSERT(!_upload_thread, "_upload_thread already exists on Start()");
  _upload_thread = std::thread(
      UploadThreadMain,
      std::ref(_diagnostic_logger),
      UploadThreadConfig::FromCoreConfig(
          _config.batch_size, _config.batch_processing_level
      ),
      std::ref(*_subsystems.clock),
      std::ref(*_upload_scheduler),
      std::ref(_features),
      std::ref(*_subsystems.fs),
      std::ref(*_http_client)
  );

  _diagnostic_logger.Status(
      "Core started",
      {{"service", _config.service},
       {"start_time", _subsystems.clock->Now()},
       {"env", _config.env},
       {"application_version", _config.application_version},
       {"sdk_version", SDK_VERSION}}
  );
  _state = CoreState::Started;

  // Initialize a callback that will allow each feature to produce FeatureMessage values
  // to the MessageBus in order to notify other features of relevant state changes
  MessagePublisher message_publisher = [this](FeatureMessage message) -> bool {
    if (_message_bus) {
      return _message_bus->Send(std::move(message));
    }
    return false;
  };

  // Notify each registered feature that the core has started, providing it with a
  // FeatureScope interface that it can use to interoperate with the core
  for (const auto& feature : _features) {
    const FeatureId id = feature.id;
    EventWriter event_writer(
        [this,
         id](Block event, Block event_metadata, bool bypass_tracking_consent) -> bool {
          return EnqueueStorageWrite(
              id, event, event_metadata, bypass_tracking_consent
          );
        },
        [this, id](
            std::vector<uint8_t>&& event,
            Block event_metadata,
            bool bypass_tracking_consent
        ) -> bool {
          return EnqueueStorageWrite(
              id, std::move(event), event_metadata, bypass_tracking_consent
          );
        }
    );
    feature.impl->OnCoreStarted(
        FeatureScope::Create(
            *_context_provider,
            event_writer,
            message_publisher,
            _diagnostic_logger,
            *_context_queue
        )
    );
  }

  // Start the messaging thread only after all features have completed OnCoreStarted().
  // This ensures that any ContextChangedMessages dispatched during startup (e.g. from
  // a feature calling UpdateContext in its Start()) are not delivered to a feature's
  // handler before that feature's own OnCoreStarted() has run. Messages enqueued
  // during the loop above are buffered in the queue and will be drained once this
  // thread starts.
  DATADOG_ASSERT(!_message_bus_thread, "_message_bus_thread already exists on Start()");
  _message_bus_thread = std::thread(
      MessagingThreadMain, std::ref(_diagnostic_logger), std::ref(*_message_bus)
  );

  _network_adapter_state->SetIsRunning(true);

  return true;
}

void Core::Stop() {
  // Double-shutdown is fine; just ignore it
  if (_state != CoreState::Started) {
    return;
  }
  _network_adapter_state->SetIsRunning(false);
  _diagnostic_logger.Debug("Beginning Core shutdown");

  // If we were previously started, all background threads should be running
  DATADOG_ASSERT(_context_queue, "_context_queue is invalid on Stop");
  DATADOG_ASSERT(
      _context_thread && _context_thread->joinable(),
      "_context_thread is non-joinable on Stop"
  );
  DATADOG_ASSERT(_storage_queue, "_storage_queue is invalid on Stop");
  DATADOG_ASSERT(
      _storage_thread && _storage_thread->joinable(),
      "_storage_thread is non-joinable on Stop"
  );
  DATADOG_ASSERT(_upload_scheduler, "_upload_scheduler is invalid on Stop");
  DATADOG_ASSERT(
      _upload_thread && _upload_thread->joinable(),
      "_upload_thread is non-joinable on Stop"
  );

  // Tell each feature that we're about to stop, while the context thread is still
  // running: anything that a feature enqueues in response, such as the events that it
  // produces as it winds down, is processed when we drain the context queue below
  for (const auto& feature : _features) {
    feature.impl->OnCoreStopRequested();
  }

  // Stop the context queue, then block until the context thread drains the queue and
  // exits. This ensures all pending feature work completes before we stop the storage
  // thread or tear down feature state.
  // TODO(RUM-15042): Other SDKs abandon the context thread and shut down in a
  // non-blocking fashion, without draining the context queue
  _context_queue->Stop();
  if (_context_thread) {
    _diagnostic_logger.Debug("Joining on context thread");
    _context_thread->join();
  }
  _context_thread.reset();

  // Stop the messaging thread after the context thread exits: the context thread is
  // the primary producer of messages (via Update()), so draining it first prevents new
  // messages from arriving after we signal the messaging thread to stop. After joining,
  // detach the bus from the context provider so any stray Update() calls (which should
  // not happen at this point) do not reference the destroyed bus.
  DATADOG_ASSERT(_message_bus, "_message_bus is invalid on Stop");
  DATADOG_ASSERT(
      _message_bus_thread && _message_bus_thread->joinable(),
      "_message_bus_thread is non-joinable on Stop"
  );
  _message_bus->Stop();
  _diagnostic_logger.Debug("Joining on messaging thread");
  _message_bus_thread->join();
  _message_bus_thread.reset();
  _context_provider->SetMessageBus(nullptr);

  // Notify each registered feature that the core has stopped, now that no more
  // context-thread functions enqueued by those features may be running
  for (const auto& feature : _features) {
    feature.impl->OnCoreStopping();
  }

  // Destroy the context queue and message bus, now that no more features exist
  _context_queue.reset();
  _message_bus.reset();

  // Stop all queue processing, then block until the consumer thread drains the queue
  // and exits, at which point it's safe to release the queue
  _storage_queue->Stop();
  if (_storage_thread) {
    _diagnostic_logger.Debug("Joining on storage thread");
    _storage_thread->join();
  }
  _storage_thread.reset();
  _storage_queue.reset();

  // Once the storage thread is fully shut down, signal to the upload thread (with
  // synchronization) that it should exit, then wait for it to do so
  _upload_scheduler->Stop();
  if (_upload_thread) {
    _diagnostic_logger.Debug("Joining on upload thread");
    _upload_thread->join();
  }
  _upload_thread.reset();
  _upload_scheduler.reset();

  // If we're configured to flush at shutdown, run one final upload cycle for each
  // registered feature, attempting to upload the next N batches, blocking the main
  // thread until done: this is useful for ensuring immediate uploads in unit tests
  if (_config.internal_options.num_http_requests_per_feature_to_flush_on_stop > 0) {
    // Adjust our config to allow reading all files, regardless of age (since we've
    // joined on the storage thread; we now have exclusive access to batch files), and
    // to upload N batches up to our configured per-feature limit
    Duration min_file_age_for_read{0};
    UploadThreadConfig flush_config(
        min_file_age_for_read,
        _config.internal_options.num_http_requests_per_feature_to_flush_on_stop
    );

    // We can't reuse buffers from the upload thread (unless we factor them out and make
    // them owned by the core)
    std::vector<std::string> mut_filenames;
    std::vector<char> mut_read_buffer;

    // Run our upload cycle procedure on the main thread, synchronously: now that
    // we've joined on both threads, all state is synchronized
    for (const auto& feature : _features) {
      Internal_HandleUploadProc(
          _diagnostic_logger,
          flush_config,
          *_subsystems.clock,
          feature.id,
          _features,
          *_subsystems.fs,
          *_http_client,
          mut_filenames,
          mut_read_buffer
      );
    }
  }

  _diagnostic_logger.Status("Core stopped", {{"stop_time", _subsystems.clock->Now()}});

  // Revert to the initialized state; subsequent calls to Start() will restart us
  _state = CoreState::Initialized;
}

/**
 * Creates a promise, passes it to `push` to be queued in a marker, and blocks until the
 * consumer thread reaches the marker and fulfills it. Returns false without waiting if
 * `push` reports that the queue rejected the marker.
 */
static bool push_marker_and_wait(
    const std::function<bool(std::shared_ptr<std::promise<void>>)>& push
) {
  auto done = std::make_shared<std::promise<void>>();
  std::future<void> reached = done->get_future();
  if (!push(std::move(done))) {
    return false;
  }
  reached.wait();
  return true;
}

void Core::FlushWork() {
  // Nothing can be queued for SDK threads unless the core is running
  if (_state != CoreState::Started) {
    return;
  }
  DATADOG_ASSERT(_context_queue, "_context_queue is invalid while core is running");
  DATADOG_ASSERT(_message_bus, "_message_bus is invalid while core is running");
  DATADOG_ASSERT(_storage_queue, "_storage_queue is invalid while core is running");

  // Each wait below needs the thread it waits on to reach a marker, so a call from one
  // of those threads (e.g. from a callback the SDK invokes there) would never return
  const std::thread::id caller = std::this_thread::get_id();
  const bool on_sdk_thread =
      (_context_thread && _context_thread->get_id() == caller) ||
      (_message_bus_thread && _message_bus_thread->get_id() == caller) ||
      (_storage_thread && _storage_thread->get_id() == caller);
  if (on_sdk_thread) {
    DATADOG_ASSERT(!on_sdk_thread, "Core::FlushWork() called from an SDK thread");
    return;
  }

  // The context thread is where API calls do their work: it writes events through the
  // storage queue and sends messages on the bus. Message handlers can queue more work
  // on the context thread, so drain the two in turn several times. A rejected marker
  // means the queue is stopping, and its consumer drains it before exiting.
  for (int pass = 0; pass < FLUSH_WORK_PASSES; pass++) {
    const bool context_drained =
        push_marker_and_wait([this](std::shared_ptr<std::promise<void>> done) {
          return _context_queue->Push([done = std::move(done)]() {
            done->set_value();
          });
        });
    if (!context_drained) {
      // Context queue stopped; the core is shutting down
      return;
    }

    const bool messages_drained =
        push_marker_and_wait([this](std::shared_ptr<std::promise<void>> done) {
          return _message_bus->Send(FlushWorkMessage{std::move(done)});
        });
    if (!messages_drained) {
      // Message bus stopped; the core is shutting down
      return;
    }
  }

  // The storage thread queues no further work, so one pass covers every write queued
  // by the work drained above
  push_marker_and_wait([this](std::shared_ptr<std::promise<void>> done) {
    return _storage_queue->Push(StorageMessage::FlushWork(std::move(done)));
  });
}

bool Core::EnqueueStorageWrite(
    FeatureId feature_id,
    Block event,
    Block event_metadata,
    bool bypass_tracking_consent
) {
  if (!AcceptsStorageWrites(feature_id)) {
    return false;
  }

  DATADOG_ASSERT(_storage_queue, "_storage_queue is invalid while core is running");
  return _storage_queue->Push(
      StorageMessage::EventGenerated(
          feature_id, event, event_metadata, bypass_tracking_consent
      )
  );
}

bool Core::EnqueueStorageWrite(
    FeatureId feature_id,
    std::vector<uint8_t>&& event,
    Block event_metadata,
    bool bypass_tracking_consent
) {
  if (!AcceptsStorageWrites(feature_id)) {
    return false;
  }

  DATADOG_ASSERT(_storage_queue, "_storage_queue is invalid while core is running");
  return _storage_queue->Push(
      StorageMessage::EventGenerated(
          feature_id, std::move(event), event_metadata, bypass_tracking_consent
      )
  );
}

bool Core::AcceptsStorageWrites(FeatureId feature_id) const {
  if (_state != CoreState::Started) {
    _diagnostic_logger.Warning(
        "Ignoring event generated while Core not running",
        {{"feature_id", static_cast<int64_t>(feature_id)}}
    );
    return false;
  }
  return true;
}

void Core::UpdateContext(const std::function<void(CoreContext&)>& callback) {
  if (_context_queue) {
    auto* cp = _context_provider.get();
    // The analyzer reports a leak of the heap-allocated state of the std::function
    // copied into this lambda's capture (reached through libc++'s std::function copy
    // constructor, which clones its target with `new`). The state is owned by the
    // std::function and released by its destructor, whether the item is moved into the
    // queue or rejected by Push(), so this is a false positive.
    // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks)
    _context_queue->Push([cp, callback]() { cp->Update(callback); });
  } else {
    _context_provider->Update(callback);
  }
}

const platform::IClock& Core::GetClock() const {
  DATADOG_ASSERT(_state >= CoreState::Initialized, "GetClock called before Core init");
  DATADOG_ASSERT(_subsystems.clock, "Clock not present after Core init");
  return *_subsystems.clock;
}

IFilesystem& Core::GetFilesystem() const {
  DATADOG_ASSERT(
      _state >= CoreState::Initialized, "GetFilesystem called before Core init"
  );
  DATADOG_ASSERT(_subsystems.fs, "IFilesystem not present after Core init");
  return *_subsystems.fs;
}

std::string_view Core::GetIntakeOrigin() const {
  return _immutable_context.intake_origin;
}

std::string_view Core::GetClientToken() const {
  return _immutable_context.client_token;
}

const ImmutableContext& Core::GetImmutableContext() const { return _immutable_context; }

const DiagnosticLogger& Core::GetDiagnosticLogger() const { return _diagnostic_logger; }

std::weak_ptr<SamplingDecisionProvider> Core::GetSamplingDecisionProvider() const {
  return _network_adapter_state;
}

}  // namespace datadog::impl
