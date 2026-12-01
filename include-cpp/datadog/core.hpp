// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2024-Present Datadog, Inc.

#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "datadog/api.hpp"
#include "datadog/attribute.hpp"
#include "datadog/network_instrumentation.hpp"

struct CoreTestHarness;

namespace datadog {

// === Forward declarations ===

namespace impl {
class Core;
struct ImmutableContext;
struct CoreSubsystems;
}  // namespace impl

// === Diagnostic logging ===

/**
 * Severity of a diagnostic message emitted by the SDK.
 */
enum class DiagnosticLevel : uint8_t { Debug, Status, Warning, Error };

/**
 * A single message emitted by the SDK to signal an error or status update. By default,
 * diagnostic messages with a status of 'warning' or 'error' will be printed to stderr.
 *
 * Use CoreConfig::SetDiagnosticThreshold() to change the threshold for diagnostic
 * messages: at DiagnosticLevel::Status, all messages will be emitted; at
 * DiagnosticLevel::Error, only errors will be emitted.
 *
 * Use CoreConfig::SetDiagnosticHandler() to specify how emitted messages should be
 * handled. Supply your own callback to override the default behavior of printing to
 * stderr; supply nullptr to entirely suppress all diagnostic output.
 *
 * Note that message.text is only valid during the handler invocation. If you need to
 * store the text of message persistently, you must make a copy.
 */
struct DiagnosticMessage {
  DiagnosticLevel level;
  const char* text;
};

/**
 * Callback function used to handle a single diagnostic message emitted by the SDK.
 */
using DiagnosticHandler = std::function<void(const DiagnosticMessage& message)>;

/**
 * Default DiagnosticHandler implementation: prints all messages to stderr, prefixed
 * with '[DATADOG <level>]'.
 */
extern void StderrDiagnosticHandler(const DiagnosticMessage& message);

// === SDK configuration ===

/**
 * Indicates whether the end user has consented to tracking, as determined by your
 * application.
 *
 * If consent is pending (the default state), the SDK will store data locally but will
 * not upload it until consent is granted. If consent is explicitly revoked (i.e. set to
 * 'not granted'), the SDK will cease storing data locally.
 */
enum class TrackingConsent : uint8_t {
  Granted,
  NotGranted,
  Pending,
};

/**
 * The Datadog datacenter in which your organization's data is stored.
 *
 * See: https://docs.datadoghq.com/getting_started/site/#access-the-datadog-site
 */
enum class Site : uint8_t {
  us1,
  us3,
  us5,
  eu1,
  ap1,
  ap2,
  us1_fed,
  us2_fed,
  uk1,
};

/**
 * Determines how long the SDK will accumulate events in a single batch before releasing
 * that batch to be processed in the next upload cycle.
 *
 * As events are produced by individual features, a storage thread flushes them to
 * persistent storage, batching multiple events together in the same file. Separately,
 * an upload thread periodically runs upload cycles, which check for files that are
 * ready to be processed and uploaded for a given feature.
 *
 * Storage and upload threads are synchronized using a time-based mechanism: the storage
 * thread will not write to a file past a certain age, and the upload thread will not
 * read from a file until it exceeds a certain age. This value controls that timing
 * threshold.
 *
 * With a value of 'small', the storage thread will stop writing to batches sooner,
 * allowing the upload thread to process them more expediently. As a result, the SDK
 * will make smaller but more frequent HTTP requests. With a value of 'large', the SDK
 * will make larger but less frequent HTTP requests, and the worst-case lead time
 * between an event being recorded and the resulting data being sent to Datadog will be
 * higher.
 *
 * This value only controls the timing of storage and upload threads; it does not impose
 * a direct, hard limit on the size of files or requests. The SDK imposes such limits
 * internally.
 */
enum class BatchSize : uint8_t {
  Small,
  Medium,
  Large,
};

/**
 * Determines how often upload cycles occur for any given feature.
 *
 * Upload cycles are scheduled periodically, becoming more frequent when network
 * conditions are good and HTTP requests are reliably succeeding for the associated
 * feature, and becoming less frequent in response to adverse conditions.
 *
 * With a value of 'frequent', the best-case and worst-case delay between upload cycles
 * will be shorter, reducing the lead time between storage and upload for any given
 * batch of events. With a value of 'rare', the SDK will make HTTP requests less
 * frequently, but each burst of requests will tend to be larger.
 *
 * This value only controls the frequency with which upload cycles are initiated; it
 * does not restrict the timing of uploads within a single cycle. If multiple batches
 * are available for a given feature when an upload cycle runs, the upload thread will
 * process those batches sequentially, without delay, up to a limit determined by
 * BatchProcessingLevel.
 */
enum class UploadFrequency : uint8_t {
  Frequent,
  Average,
  Rare,
};

/**
 * Determines the maximum number of batches that may be processed and uploaded for a
 * given feature within a single upload cycle.
 *
 * Lower values reduce HTTP request burstiness at the cost of throughput. Higher values
 * maximize throughput by processing more batches per cycle, potentially creating bursts
 * of HTTP requests.
 */
enum class BatchProcessingLevel : uint8_t {
  Low,
  Medium,
  High,
};

/**
 * Top-level configuration options for the Datadog SDK.
 */
struct CoreConfig {
  friend class Core;
  friend class impl::Core;
  friend struct impl::ImmutableContext;
  friend struct impl::CoreSubsystems;
  friend struct ::CoreTestHarness;

 private:
  DiagnosticHandler diagnostic_handler{StderrDiagnosticHandler};
  DiagnosticLevel diagnostic_threshold{DiagnosticLevel::Warning};
  std::string application_storage_path;
  Site site{Site::us1};
  std::string client_token;
  std::string service;
  std::string env;
  std::string application_version;
  std::string variant;
  std::optional<FirstPartyHosts> first_party_hosts;
  BatchSize batch_size{BatchSize::Medium};
  UploadFrequency upload_frequency{UploadFrequency::Average};
  BatchProcessingLevel batch_processing_level{BatchProcessingLevel::Medium};

  struct InternalOptions {
    size_t num_http_requests_per_feature_to_flush_on_stop{0};
    std::string custom_endpoint_url;
    std::string source;
    std::string sdk_version;
    std::string ca_certificates;
  } internal_options;

 public:
  /**
   * Initializes a new CoreConfig with the set of values that are required for the SDK
   * to function. Use setter functions to configure optional values.
   *
   * @param in_client_token The client token associated with your application. This
   *  value can be found under RUM Applications (https://app.datadoghq.com/rum/list), in
   *  the "SDK Configuration" settings for your Application, or in your Organization
   *  Settings, under "Client Tokens"
   *  (https://app.datadoghq.com/organization-settings/client-tokens).
   * @param in_service The name of the application, service, or component being
   *  monitored.
   * @param in_env The environment in which this application is running, e.g. 'prod',
   *  'dev', 'staging', 'testing', etc.
   */
  DATADOG_API CoreConfig(
      std::string_view in_client_token,
      std::string_view in_service,
      std::string_view in_env
  );

  // CoreConfig is copyable and movable
  DATADOG_API ~CoreConfig();
  DATADOG_API CoreConfig(const CoreConfig&);
  DATADOG_API CoreConfig& operator=(const CoreConfig&);
  DATADOG_API CoreConfig(CoreConfig&&);
  DATADOG_API CoreConfig& operator=(CoreConfig&&);

  /**
   * Supplies a callback function that will be invoked whenever the SDK emits a
   * diagnostic message whose level meets or exceeds the configured diagnostic
   * threshold.
   *
   * The default handler is StderrDiagnosticHandler, which prints to stderr. If this
   * value is set to nullptr, all diagnostic messages will be silently dropped.
   *
   * The SDK may call the provided handler function from any thread, without
   * synchronization.
   */
  DATADOG_API CoreConfig& SetDiagnosticHandler(DiagnosticHandler value);

  /**
   * Sets the threshold for diagnostic logging: any message whose level meets or exceeds
   * this value will be passed to the configured diagnostic handler callback.
   */
  DATADOG_API CoreConfig& SetDiagnosticThreshold(DiagnosticLevel value);

  /**
   * Sets the directory path where the Datadog SDK will create a subdirectory to store
   * all of the transient data it creates during normal operation.
   *
   * The directory you provide must be a location that is unique to your application,
   * where the current process will be permitted to create directories, write files, and
   * delete files. No shell expansions (e.g. ~, environment variables) are performed.
   *
   * Upon SDK start, the SDK will attempt to create a .datadog/ subdirectory within the
   * application storage path you provided. If unsuccessful, the SDK will print a
   * diagnostic error and fail to start.
   *
   * During normal operation, the SDK will assume exclusive ownership of all files
   * within the .datadog/ directory; freely creating and deleting files as needed. It
   * will NOT read or modify any other path within the application storage path.
   *
   * It is highly recommended that you explicitly specify an application storage path
   * when configuring an instance of the SDK. If you do not, the SDK will print a
   * warning, but it will attempt to create a .datadog/ subdirectory within the working
   * directory for the current process. If you prefer to use the current working
   * directory, explicitly configure the SDK with config.SetApplicationStoragePath(".").
   */
  DATADOG_API CoreConfig& SetApplicationStoragePath(std::string_view value);

  /**
   * Sets the site (i.e. Datadog datacenter) where data for your organization is stored.
   * Defaults to us1.
   */
  DATADOG_API CoreConfig& SetSite(Site value);

  /**
   * Sets the client token value, overriding the value passed in the constructor.
   */
  DATADOG_API CoreConfig& SetClientToken(std::string_view value);

  /**
   * Sets the 'service' value, overriding the value passed in the constructor.
   */
  DATADOG_API CoreConfig& SetService(std::string_view value);

  /**
   * Sets the 'env' value, overriding the value passed in the constructor.
   */
  DATADOG_API CoreConfig& SetEnv(std::string_view value);

  /**
   * Set the 'version' value, identifying the version of your applicating that's being
   * monitored.
   */
  DATADOG_API CoreConfig& SetVersion(std::string_view value);

  /**
   * Set the 'variant' value, identifying the flavor or build configuration of the
   * application that's currently running.
   */
  DATADOG_API CoreConfig& SetVariant(std::string_view value);

  /**
   * Sets the first party hosts used for network instrumentation.
   *
   * The config keeps its own copy of all the host entries and their strings. The caller
   * may release `value` and its referenced data as soon as this call returns.
   */
  DATADOG_API CoreConfig& SetFirstPartyHosts(const FirstPartyHosts& value);

  /**
   * Configures the SDK's batch size, which informs how quickly it will consider a batch
   * of event data ready for upload.
   *
   * @see @ref datadog::BatchSize
   */
  DATADOG_API CoreConfig& SetBatchSize(BatchSize value);

  /**
   * Configures the SDK's upload frequency, which informs how frequently it will check
   * for new batches of events to upload.
   *
   * @see @ref datadog::UploadFrequency
   */
  DATADOG_API CoreConfig& SetUploadFrequency(UploadFrequency value);

  /**
   * Configures the SDK's batch processing level, which limits the number of batches
   * that will be uploaded in a given upload cycle.
   *
   * @see @ref datadog::BatchProcessingLevel
   */
  DATADOG_API CoreConfig& SetBatchProcessingLevel(BatchProcessingLevel value);

  /**
   * FOR INTERNAL USE ONLY - This function is not part of the public API and may change
   * without notice. Do not use in production code.
   */
  DATADOG_API CoreConfig& Internal_FlushHttpRequestsOnStop();

  /**
   * FOR INTERNAL USE ONLY - This function is not part of the public API and may change
   * without notice. Do not use in production code.
   */
  DATADOG_API CoreConfig& Internal_UseCustomEndpoint(std::string_view value);

  /**
   * FOR INTERNAL USE ONLY - This function is not part of the public API and may change
   * without notice. Do not use in production code.
   *
   * Overrides the source identifier sent in HTTP requests (e.g. `ddsource=` URL
   * parameter and `DD-EVP-ORIGIN` header). Defaults to `"cpp"`.
   */
  DATADOG_API CoreConfig& Internal_SetSource(std::string_view value);

  /**
   * FOR INTERNAL USE ONLY - This function is not part of the public API and may change
   * without notice. Do not use in production code.
   *
   * Overrides the SDK version sent in the `DD-EVP-ORIGIN-VERSION` header. Defaults to
   * the version of this SDK at build time.
   */
  DATADOG_API CoreConfig& Internal_SetSdkVersion(std::string_view value);

  /**
   * FOR INTERNAL USE ONLY - This function is not part of the public API and may change
   * without notice. Do not use in production code.
   *
   * Supplies the root CA certificates that the libcurl HTTP client trusts when it
   * verifies the intake server's TLS certificate. `pem` holds one or more certificates
   * in PEM format, concatenated. The SDK keeps its own copy of the data, so the caller
   * may release `pem` as soon as this call returns. An empty value restores the
   * default, in which libcurl uses the CA bundle or directory it was built with.
   *
   * Use this option when the SDK is linked against a libcurl that has no default CA
   * location. If libcurl rejects the data, the SDK reports an error through diagnostic
   * logging, and requests use libcurl's default CA location. The option has no effect
   * with the WinHTTP client, or in builds with no HTTP client (`DD_HTTP_CLIENT=none`).
   */
  DATADOG_API CoreConfig& Internal_SetCaCertificates(std::string_view pem);
};

// === SDK Core ===

/**
 * Top-level interface to the Datadog SDK.
 *
 * Call Core::Create() to create a new core, register your desired set of features on
 * that core (e.g. Logging::Register(core)), and then call Start() to begin the SDK's
 * background processing.
 */
class Core {
 private:
  struct PrivateCtorTag {};

 public:
  // Callers should use Core::Create
  explicit Core(PrivateCtorTag);
  explicit Core(
      std::unique_ptr<impl::Core>&& impl,
      DiagnosticHandler diagnostic_handler,
      DiagnosticLevel diagnostic_threshold,
      PrivateCtorTag
  );
  DATADOG_API ~Core();

  /**
   * Creates a new instance of the Datadog SDK, with the provided configuration and
   * initial tracking consent. The resulting Core is used as a top-level handle to the
   * SDK.
   */
  DATADOG_API static std::shared_ptr<Core> Create(
      const CoreConfig& config, TrackingConsent tracking_consent
  );

  /**
   * Creates a network adapter for the given policy and sample rate.
   *
   * The `sample_rate` should be a value between 0 and 100 representing the rate at
   * which requests are sampled. If RUM is running, this will be a deterministic
   * decision, based on the current session ID, where the sample rate is combined with
   * the RUM session sample rate one. For example, if RUM is configured to sample 20% of
   * the sessions, and 50 is passed as `sample_rate` to this function, 10% of the
   * requests (20% * 50%) are sampled. This also means for the same RUM session, either
   * all requests are traced, or none are. Otherwise, when RUM is not running, the
   * provided sample rate is used as the probability of a random decision made for each
   * request.
   *
   * If `custom_first_party_hosts` is `std::nullopt`, the first party hosts configured
   * in the core (through @ref CoreConfig::SetFirstPartyHosts) will be used. Otherwise,
   * both the custom and the core first party hosts are used, with custom ones taking
   * precedence. If the same host is defined in both, the resulting header types are the
   * ones defined in `custom_first_party_hosts`. The header types are not merged with
   * the ones defined in the core for the same host, instead, they override them.
   * Additionally, if the custom first party hosts return `TracingHeaderTypes::None` for
   * a given hostname, it also overrides the core hosts, and indicates the host should
   * not be traced.
   *
   * Copies `custom_first_party_hosts` and its strings if supplied. You may release the
   * host data as soon as this function returns.
   *
   * The returned adapter is owned through a `std::shared_ptr` and is destroyed when the
   * last shared pointer to it is released. The adapter does not keep the Core alive and
   * may be safely destroyed after the Core.
   *
   * @param policy The header injection policy.
   * @param sample_rate A value between 0 and 100 as described above.
   * @param custom_first_party_hosts An optional `FirstPartyHosts` as described above,
   *  or std::nullopt to use the first party hosts configured in the core.
   *
   * @returns A `std::shared_ptr<NetworkAdapter>` owning the adapter.
   */
  DATADOG_API std::shared_ptr<NetworkAdapter> CreateNetworkAdapter(
      TraceInjectionPolicy policy,
      float sample_rate,
      std::optional<FirstPartyHosts> custom_first_party_hosts = std::nullopt
  );

  /**
   * Informs the SDK of a change in the user's consent to tracking. This function may be
   * called at any point during the lifetime of the Core. Changing to
   * TrackingConsent::Granted will allow data to be uploaded to Datadog intake via HTTP;
   * changing to TrackingConsent::NotGranted will drop all pending data and disable
   * storage and upload of event data.
   */
  DATADOG_API void SetTrackingConsent(TrackingConsent value);

  /**
   * Supplies the SDK with information about the end user, which will be included in
   * events sent to Datadog.
   *
   * A call to SetUserInfo() entirely replaces any user info previously stored,
   * including custom attributes added via AddUserExtraInfo().
   *
   * SetUserInfo() may be called before or after Start().
   *
   * @param id An arbitrary "user ID" string identifying the user; should be set to a
   *  non-empty value.
   * @param name An arbitrary "username" value; may be omitted.
   * @param email An email address for this user; may be omitted.
   * @param extra_info An object containing an arbitrary set of extra attributes
   *  describing the user, in the form of a value created with `Attribute::Object()`
   *  that contains one or more property values. Extra attributes with property names of
   *  "id", "name", or "email" will be ignored.
   */
  DATADOG_API void SetUserInfo(
      std::string_view id,
      std::string_view name = {},
      std::string_view email = {},
      const Attribute& extra_info = Attribute::Object(0)
  );

  /**
   * Supplies the SDK with additional attributes that will be included when the user is
   * identified in events.
   *
   * The property values in `extra_info` will be merged into any existing extra
   * attributes supplied in prior calls to SetUserInfo() or AddUserExtraInfo(). If a
   * property in `extra_info` matches the name of a property that was already set in a
   * previous call, that property will have its value updated.
   *
   * AddUserExtraInfo() may be called before or after Start().
   *
   * @param extra_info An attribute value with ValueType::Object, containing property
   *  values describing the user. If not an object with one or more properties, has no
   *  effect. Extra attributes with property names of "id", "name", or "email" will be
   *  ignored.
   */
  DATADOG_API void AddUserExtraInfo(const Attribute& extra_info);

  /**
   * Clears all user info previously supplied to the SDK.
   *
   * ClearUserInfo() may be called before or after Start().
   */
  DATADOG_API void ClearUserInfo();

  /**
   * Supplies the SDK with information about the account associated with the current
   * user session, which will be included in events sent to Datadog.
   *
   * A call to SetAccountInfo() entirely replaces any account info previously stored,
   * including custom attributes added via AddAccountExtraInfo().
   *
   * SetAccountInfo() may be called before or after Start().
   *
   * @param id An arbitrary "account ID" string identifying the account; should be set
   * to a non-empty value.
   * @param name An arbitrary "account name" value; may be omitted.
   * @param extra_info An object containing an arbitrary set of extra attributes
   *  describing the account, in the form of a value created with `Attribute::Object()`
   *  that contains one or more property values. Extra attributes with property names of
   *  "id" or "name" will be ignored.
   */
  DATADOG_API void SetAccountInfo(
      std::string_view id,
      std::string_view name = {},
      const Attribute& extra_info = Attribute::Object(0)
  );

  /**
   * Supplies the SDK with additional attributes that will be included when the account
   * is identified in events.
   *
   * The property values in `extra_info` will be merged into any existing extra
   * attributes supplied in prior calls to SetAccountInfo() or AddAccountExtraInfo(). If
   * a property in `extra_info` matches the name of a property that was already set in a
   * previous call, that property will have its value updated.
   *
   * AddAccountExtraInfo() may be called before or after Start().
   *
   * @param extra_info An attribute value with ValueType::Object, containing property
   *  values describing the account. If not an object with one or more properties, has
   * no effect. Extra attributes with property names of "id" or "name" will be ignored.
   */
  DATADOG_API void AddAccountExtraInfo(const Attribute& extra_info);

  /**
   * Clears all account info previously supplied to the SDK.
   *
   * ClearAccountInfo() may be called before or after Start().
   */
  DATADOG_API void ClearAccountInfo();

  DATADOG_API bool Start();
  DATADOG_API void Stop();

  /**
   * FOR INTERNAL USE ONLY - This function is not part of the public API and may change
   * without notice. Do not use in production code.
   *
   * Blocks until the SDK has finished the work that earlier API calls queued, without
   * stopping the SDK: events from those calls have been written to storage, and the
   * messages they triggered between features have been handled. Pending batches are
   * not uploaded. Intended for tests and benchmarks that need to wait for SDK work.
   *
   * Has no effect unless the Core is started. Must not be called from a callback that
   * the SDK invokes, such as a diagnostic handler, or concurrently with Start() or
   * Stop().
   */
  DATADOG_API void Internal_FlushWork();

 private:
  // Forbid copying/moving: we use std::shared_ptr<Core> at the API boundary
  Core(const Core&) = delete;
  Core& operator=(const Core&) = delete;
  Core(Core&&) = delete;
  Core& operator=(Core&&) = delete;

  std::unique_ptr<impl::Core> _impl;
  DiagnosticHandler _diagnostic_handler;
  DiagnosticLevel _diagnostic_threshold;

  friend class Logging;
  friend class Rum;
  friend class CrashReporting;
  friend class Profiling;
  friend struct ::CoreTestHarness;
};

}  // namespace datadog
