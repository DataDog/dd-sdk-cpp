// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#ifndef DATADOG_INCLUDE_CORE_H
#define DATADOG_INCLUDE_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "datadog/api.h"
#include "datadog/attribute.h"
#include "datadog/network_instrumentation.h"

#ifdef __cplusplus
extern "C" {
#endif

// === Diagnostic logging ===

/**
 * Severity of a diagnostic message emitted by the SDK.
 */
typedef enum {
  DD_DIAGNOSTIC_LEVEL_DEBUG,
  DD_DIAGNOSTIC_LEVEL_STATUS,
  DD_DIAGNOSTIC_LEVEL_WARNING,
  DD_DIAGNOSTIC_LEVEL_ERROR
} dd_diagnostic_level_t;

/**
 * A single message emitted by the SDK to signal an error or status update. By default,
 * diagnostic messages with a status of 'warning' or 'error' will be printed to stderr.
 *
 * Use dd_core_config_set_diagnostic_threshold() to change the threshold for diagnostic
 * messages: at DD_DIAGNOSTIC_LEVEL_DEBUG, all messages will be emitted; at
 * DD_DIAGNOSTIC_LEVEL_ERROR, only errors will be emitted.
 *
 * Use dd_core_config_set_diagnostic_handler() to specify how emitted messages should be
 * handled. Supply your own callback to override the default behavior of printing to
 * stderr; supply NULL to entirely suppress all diagnostic output.
 *
 * Note that message->text is only valid during the handler invocation. If you need to
 * store the text of message persistently, you must make a copy.
 */
typedef struct dd_diagnostic_message {
  dd_diagnostic_level_t level;
  const char* text;
} dd_diagnostic_message_t;

/**
 * Callback function used to handle a single diagnostic message emitted by the SDK. If
 * you supply a value to dd_core_config_set_diagnostic_handler_userdata(), that value
 * will be passed as `userdata`; otherwise `userdata` will be NULL.
 */
typedef void (*dd_diagnostic_handler_t)(
    const dd_diagnostic_message_t* message, void* userdata
);

/**
 * Default dd_diagnostic_handler_t implementation: prints all messages to stderr,
 * prefixed with '[DATADOG <level>]'.
 */
extern void dd_stderr_diagnostic_handler(const dd_diagnostic_message_t* message, void*);

// === SDK configuration ===

/**
 * Indicates whether the end user has consented to tracking, as determined by your
 * application.
 */
typedef enum {
  DD_TRACKING_CONSENT_GRANTED,
  DD_TRACKING_CONSENT_NOT_GRANTED,
  DD_TRACKING_CONSENT_PENDING,
} dd_tracking_consent_t;

/**
 * The Datadog datacenter in which your organization's data is stored.
 */
typedef enum {
  DD_SITE_US1,
  DD_SITE_US3,
  DD_SITE_US5,
  DD_SITE_EU1,
  DD_SITE_AP1,
  DD_SITE_AP2,
  DD_SITE_US1_FED,
  DD_SITE_US2_FED,
  DD_SITE_UK1,
} dd_site_t;

/**
 * Determines how long the SDK will accumulate events in a single batch before releasing
 * that batch to be processed in the next upload cycle.
 */
typedef enum {
  DD_BATCH_SIZE_SMALL,
  DD_BATCH_SIZE_MEDIUM,
  DD_BATCH_SIZE_LARGE,
} dd_batch_size_t;

/**
 * Determines how often upload cycles occur for any given feature.
 */
typedef enum {
  DD_UPLOAD_FREQUENCY_FREQUENT,
  DD_UPLOAD_FREQUENCY_AVERAGE,
  DD_UPLOAD_FREQUENCY_RARE,
} dd_upload_frequency_t;

/**
 * Determines the maximum number of batches that may be processed and uploaded for a
 * given feature within a single upload cycle.
 */
typedef enum {
  DD_BATCH_PROCESSING_LEVEL_LOW,
  DD_BATCH_PROCESSING_LEVEL_MEDIUM,
  DD_BATCH_PROCESSING_LEVEL_HIGH,
} dd_batch_processing_level_t;

/**
 * Top-level configuration options for the Datadog SDK. Create a config with
 * dd_core_config_create(), set optional values with dd_core_config_set_<value>(), pass
 * it to dd_core_create(), and then release it with dd_core_config_destroy().
 *
 * Setters copy any string or byte arguments, so the caller needs to keep those
 * arguments valid only for the duration of the call. Passing NULL for a string has the
 * same effect as passing "". Setters have no effect when given a NULL config.
 */
typedef struct dd_core_config dd_core_config_t;

/**
 * Creates a new config with the set of values that are required for the SDK to
 * function. You MUST call dd_core_config_destroy() when finished with the config.
 *
 * @param client_token The client token associated with your application.
 * @param service The name of the application, service, or component being monitored.
 * @param env The environment in which this application is running, e.g. 'prod',
 *  'dev', 'staging', 'testing', etc.
 *
 * If any argument is NULL, returns NULL.
 */
DATADOG_API dd_core_config_t* dd_core_config_create(
    const char* client_token, const char* service, const char* env
);

/**
 * Frees all memory allocated for the given config. A core created from this config is
 * unaffected. Has no effect if `config` is NULL.
 */
DATADOG_API void dd_core_config_destroy(dd_core_config_t* config);

/**
 * Supplies a callback function that will be invoked whenever the SDK emits a diagnostic
 * message whose level meets or exceeds the configured diagnostic threshold.
 *
 * The default handler is dd_stderr_diagnostic_handler, which prints to stderr. If this
 * value is set to NULL, all diagnostic messages will be silently dropped.
 *
 * The SDK may call the provided handler function from any thread, without
 * synchronization.
 */
DATADOG_API void dd_core_config_set_diagnostic_handler(
    dd_core_config_t* config, dd_diagnostic_handler_t value
);

/**
 * Sets an arbitrary value that will be supplied to all invocations of the diagnostic
 * handler callback. The default handler (dd_stderr_diagnostic_handler) will never read
 * this value.
 */
DATADOG_API void dd_core_config_set_diagnostic_handler_userdata(
    dd_core_config_t* config, void* value
);

/**
 * Sets the threshold for diagnostic logging: any message whose level meets or exceeds
 * this value will be passed to the configured diagnostic handler callback.
 */
DATADOG_API void dd_core_config_set_diagnostic_threshold(
    dd_core_config_t* config, dd_diagnostic_level_t value
);

/**
 * Sets the directory path where the Datadog SDK will create a subdirectory to store all
 * of the transient data it creates during normal operation.
 *
 * The directory you provide must be a location that is unique to your application,
 * where the current process will be permitted to create directories, write files, and
 * delete files. No shell expansions (e.g. ~, environment variables) are performed.
 *
 * Upon SDK start, the SDK will attempt to create a .datadog/ subdirectory within the
 * application storage path you provided. If unsuccessful, the SDK will print a
 * diagnostic error and fail to start.
 *
 * During normal operation, the SDK will assume exclusive ownership of all files within
 * the .datadog/ directory; freely creating and deleting files as needed. It will NOT
 * read or modify any other path within the application storage path.
 *
 * It is highly recommended that you explicitly specify an application storage path when
 * configuring an instance of the SDK. If you do not, the SDK will print a warning, but
 * it will attempt to create a .datadog/ subdirectory within the working directory for
 * the current process. If you prefer to use the current working directory, explicitly
 * configure the SDK with dd_core_config_set_application_storage_path(config, ".").
 */
DATADOG_API void dd_core_config_set_application_storage_path(
    dd_core_config_t* config, const char* value
);

/**
 * Sets the site (i.e. Datadog datacenter) where data for your organization is stored.
 * Defaults to us1.
 */
DATADOG_API void dd_core_config_set_site(dd_core_config_t* config, dd_site_t value);

/**
 * Sets the client token value, overriding the value passed to dd_core_config_create().
 */
DATADOG_API void dd_core_config_set_client_token(
    dd_core_config_t* config, const char* value
);

/**
 * Sets the 'service' value, overriding the value passed to dd_core_config_create().
 */
DATADOG_API void dd_core_config_set_service(
    dd_core_config_t* config, const char* value
);

/**
 * Sets the 'env' value, overriding the value passed to dd_core_config_create().
 */
DATADOG_API void dd_core_config_set_env(dd_core_config_t* config, const char* value);

/**
 * Sets the 'version' value, identifying the version of your applicating that's being
 * monitored.
 */
DATADOG_API void dd_core_config_set_version(
    dd_core_config_t* config, const char* value
);

/**
 * Set the 'variant' value, identifying the flavor or build configuration of the
 * application that's currently running.
 */
DATADOG_API void dd_core_config_set_variant(
    dd_core_config_t* config, const char* value
);

/**
 * Sets the first party hosts used for network instrumentation.
 *
 * The config keeps its own copy of all the host entries and their strings. The caller
 * may release `value` and its referenced data as soon as this call returns.
 */
DATADOG_API void dd_core_config_set_first_party_hosts(
    dd_core_config_t* config, const dd_first_party_hosts_t* value
);

/**
 * Configures the SDK's batch size, which informs how quickly it will consider a batch
 * of event data ready for upload.
 */
DATADOG_API void dd_core_config_set_batch_size(
    dd_core_config_t* config, dd_batch_size_t value
);

/**
 * Configures the SDK's upload frequency, which informs how frequently it will check for
 * new batches of events to upload.
 */
DATADOG_API void dd_core_config_set_upload_frequency(
    dd_core_config_t* config, dd_upload_frequency_t value
);

/**
 * Configures the SDK's batch processing level, which limits the number of batches that
 * will be uploaded in a given upload cycle.
 */
DATADOG_API void dd_core_config_set_batch_processing_level(
    dd_core_config_t* config, dd_batch_processing_level_t value
);

/**
 * FOR INTERNAL USE ONLY - This function is not part of the public API and may change
 * without notice. Do not use in production code.
 */
DATADOG_API void dd_core_config_internal_flush_http_requests_on_stop(
    dd_core_config_t* config
);

/**
 * FOR INTERNAL USE ONLY - This function is not part of the public API and may change
 * without notice. Do not use in production code.
 */
DATADOG_API void dd_core_config_internal_set_custom_endpoint_url(
    dd_core_config_t* config, const char* value
);

/**
 * FOR INTERNAL USE ONLY - This function is not part of the public API and may change
 * without notice. Do not use in production code.
 */
DATADOG_API void dd_core_config_internal_set_source(
    dd_core_config_t* config, const char* value
);

/**
 * FOR INTERNAL USE ONLY - This function is not part of the public API and may change
 * without notice. Do not use in production code.
 */
DATADOG_API void dd_core_config_internal_set_sdk_version(
    dd_core_config_t* config, const char* value
);

/**
 * FOR INTERNAL USE ONLY - This function is not part of the public API and may change
 * without notice. Do not use in production code.
 *
 * Supplies the root CA certificates that the libcurl HTTP client trusts when it
 * verifies the intake server's TLS certificate. `data` points to `size` bytes holding
 * one or more certificates in PEM format, concatenated; the data need not be
 * null-terminated. Passing NULL or a `size` of 0 restores the default, in which libcurl
 * uses the CA bundle or directory it was built with.
 *
 * The config keeps its own copy of the data, so the caller may release `data` as soon
 * as this call returns.
 *
 * Use this option when the SDK is linked against a libcurl that has no default CA
 * location. If libcurl rejects the data, the SDK reports an error through diagnostic
 * logging, and requests use libcurl's default CA location. The option has no effect
 * with the WinHTTP client, or in builds with no HTTP client (`DD_HTTP_CLIENT=none`).
 */
DATADOG_API void dd_core_config_internal_set_ca_certificates(
    dd_core_config_t* config, const char* data, size_t size
);

// === SDK Core ===

/**
 * Top-level interface to the Datadog SDK.
 *
 * Call dd_core_create() to create a new core, register your desired set of features on
 * that core (e.g. dd_logging_init(core)), and then call dd_core_start() to begin the
 * SDK's background processing.
 */
typedef struct dd_core dd_core_t;

/**
 * Creates a new instance of the Datadog SDK, with the provided configuration and
 * initial tracking consent. The resulting core is used as a top-level handle to the
 * SDK. You MUST call dd_core_destroy() when finished with the core.
 *
 * The core keeps its own copy of the configuration, so the caller may destroy `config`
 * as soon as this call returns.
 *
 * Returns NULL if `config` is NULL, if it's missing a required value, or if the SDK
 * fails to initialize. NULL is safe to pass to all other dd_core functions.
 */
DATADOG_API dd_core_t* dd_core_create(
    const dd_core_config_t* config, dd_tracking_consent_t tracking_consent
);

DATADOG_API void dd_core_destroy(dd_core_t* core);

/**
 * Creates a network adapter for the given policy and sample rate.
 *
 * The `sample_rate` should be a value between 0 and 100 representing the rate at which
 * requests are sampled. If RUM is running, this will be a deterministic decision, based
 * on the current session ID, where the sample rate is combined with the RUM session
 * sample rate one. For example, if RUM is configured to sample 20% of the sessions, and
 * 50 is passed as `sample_rate` to this function, 10% of the requests (20% * 50%) are
 * sampled. This also means for the same RUM session, either all requests are traced, or
 * none are. Otherwise, when RUM is not running, the provided sample rate is used as the
 * probability of a random decision made for each request.
 *
 * If `custom_first_party_hosts` is NULL, the first party hosts configured in the core
 * (through @ref `dd_core_config_set_first_party_hosts`) will be used. Otherwise, both
 * the custom and the core first party hosts are used, with custom ones taking
 * precedence. If the same host is defined in both, the resulting header types are the
 * ones defined in `custom_first_party_hosts`. The header types are not merged with the
 * ones defined in the core for the same host, instead, they override them.
 * Additionally, if the custom first party hosts return `DD_TRACING_HEADER_TYPES_NONE`
 * for a given hostname, it also overrides the core hosts, and indicates the host should
 * not be traced.
 *
 * Copies `custom_first_party_hosts` and its strings if supplied. You may release the
 * host data as soon as this function returns.
 *
 * The caller owns the returned handle and must release it with
 * `dd_network_adapter_destroy()`. The handle does not keep the Core alive and may be
 * safely destroyed after the Core.
 *
 * @param core The core form which to obtain the network adapter.
 * @param policy The header injection policy.
 * @param sample_rate A value between 0 and 100 as described above.
 * @param custom_first_party_hosts A pointer to an optional `dd_first_party_hosts_t` as
 *  described above, or NULL to use the first party hosts configured in the core.
 *
 * @returns A pointer to an adapter, owned by the caller, or `NULL` if `core` is NULL.
 */
DATADOG_API dd_network_adapter_t* dd_core_create_network_adapter(
    dd_core_t* core,
    dd_trace_injection_policy_t policy,
    float sample_rate,
    const dd_first_party_hosts_t* custom_first_party_hosts
);

/**
 * Informs the SDK of a change in the user's consent to tracking. This function may be
 * called at any point during the lifetime of the core. Changing to
 * DD_TRACKING_CONSENT_GRANTED will allow data to be uploaded to Datadog intake via
 * HTTP; changing to DD_TRACKING_CONSENT_NOT_GRANTED will drop all pending data and
 * disable storage and upload of event data.
 */
DATADOG_API void dd_core_set_tracking_consent(
    dd_core_t* core, dd_tracking_consent_t value
);

/**
 * Supplies the SDK with information about the end user, which will be included in
 * events sent to Datadog.
 *
 * A call to dd_core_set_user_info() entirely replaces any user info previously stored,
 * including custom attributes added via dd_core_add_user_extra_info().
 *
 * dd_core_set_user_info() may be called before or after dd_core_start().
 *
 * @param id An arbitrary "user ID" string identifying the user; should be set to a
 *  non-empty value.
 * @param name An arbitrary "username" value; may be omitted.
 * @param email An email address for this user; may be omitted.
 * @param extra_info An object containing an arbitrary set of extra attributes
 *  describing the user, in the form of a value created with `dd_attribute_object()`
 *  that contains one or more property values. May be NULL to omit extra attributes.
 *  Extra attributes with property names of "id", "name", or "email" will be ignored.
 */
DATADOG_API void dd_core_set_user_info(
    dd_core_t* core,
    const char* id,
    const char* name,
    const char* email,
    const dd_attribute_t* extra_info
);

/**
 * Supplies the SDK with additional attributes that will be included when the user is
 * identified in events.
 *
 * The property values in `extra_info` will be merged into any existing extra attributes
 * supplied in prior calls to dd_core_set_user_info() or dd_core_add_user_extra_info().
 * If a property in `extra_info` matches the name of a property that was already set in
 * a previous call, that property will have its value updated.
 *
 * dd_core_add_user_extra_info() may be called before or after dd_core_start().
 *
 * @param extra_info An attribute value with DD_VALUE_TYPE_OBJECT, containing property
 *  values describing the user. If NULL, or if not an object with one or more
 *  properties, has no effect. Extra attributes with property names of "id", "name", or
 *  "email" will be ignored.
 */
DATADOG_API void dd_core_add_user_extra_info(
    dd_core_t* core, const dd_attribute_t* extra_info
);

/**
 * Clears all user info previously supplied to the SDK.
 *
 * dd_core_clear_user_info() may be called before or after dd_core_start().
 */
DATADOG_API void dd_core_clear_user_info(dd_core_t* core);

/**
 * Supplies the SDK with information about the account associated with the current user
 * session, which will be included in events sent to Datadog.
 *
 * A call to dd_core_set_account_info() entirely replaces any account info previously
 * stored, including custom attributes added via dd_core_add_account_extra_info().
 *
 * dd_core_set_account_info() may be called before or after dd_core_start().
 *
 * @param id An arbitrary "account ID" string identifying the account; should be set to
 * a non-empty value.
 * @param name An arbitrary "account name" value; may be omitted.
 * @param extra_info An object containing an arbitrary set of extra attributes
 * describing the account, in the form of a value created with `dd_attribute_object()`
 * that contains one or more property values. May be NULL to omit extra attributes.
 * Extra attributes with property names of "id" or "name" will be ignored.
 */
DATADOG_API void dd_core_set_account_info(
    dd_core_t* core, const char* id, const char* name, const dd_attribute_t* extra_info
);

/**
 * Supplies the SDK with additional attributes that will be included when the account is
 * identified in events.
 *
 * The property values in `extra_info` will be merged into any existing extra attributes
 * supplied in prior calls to dd_core_set_account_info() or
 * dd_core_add_account_extra_info(). If a property in `extra_info` matches the name of a
 * property that was already set in a previous call, that property will have its value
 * updated.
 *
 * dd_core_add_account_extra_info() may be called before or after dd_core_start().
 *
 * @param extra_info An attribute value with DD_VALUE_TYPE_OBJECT, containing property
 *  values describing the account. If NULL, or if not an object with one or more
 *  properties, has no effect. Extra attributes with property names of "id" or "name"
 *  will be ignored.
 */
DATADOG_API void dd_core_add_account_extra_info(
    dd_core_t* core, const dd_attribute_t* extra_info
);

/**
 * Clears all account info previously supplied to the SDK.
 *
 * dd_core_clear_account_info() may be called before or after dd_core_start().
 */
DATADOG_API void dd_core_clear_account_info(dd_core_t* core);

DATADOG_API bool dd_core_start(dd_core_t* core);
DATADOG_API void dd_core_stop(dd_core_t* core);

/**
 * FOR INTERNAL USE ONLY - This function is not part of the public API and may change
 * without notice. Do not use in production code.
 *
 * Blocks until the SDK has finished the work that earlier API calls queued, without
 * stopping the SDK: events from those calls have been written to storage, and the
 * messages they triggered between features have been handled. Pending batches are not
 * uploaded. Intended for tests and benchmarks that need to wait for SDK work.
 *
 * Has no effect if `core` is NULL or not started. Must not be called from a callback
 * that the SDK invokes, such as a diagnostic handler, or concurrently with
 * dd_core_start() or dd_core_stop().
 */
DATADOG_API void dd_core_internal_flush_work(dd_core_t* core);

#ifdef __cplusplus
}
#endif

#endif  // DATADOG_INCLUDE_CORE_H
