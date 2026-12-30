// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/rum.h"

#include <cctype>
#include <memory>
#include <optional>
#include <string>

#include "datadog/core.h"
#include "datadog/uuid.hpp"

#include "datadog/c/core_glue.hpp"
#include "datadog/c/network_instrumentation_glue.hpp"
#include "datadog/c/rum_glue.hpp"
#include "datadog/impl/core/core.hpp"
#include "datadog/impl/core/util/validation.hpp"
#include "datadog/impl/rum/rum.hpp"
#include "datadog/impl/rum/types.hpp"
#include "datadog/impl/types/attribute/types.hpp"

static std::optional<datadog::ResourceTraceContext> resource_trace_context_from_c(
    const dd_resource_trace_context_t* trace_context
) {
  if (!trace_context) {
    return std::nullopt;
  }
  return trace_context->value;
}

// NOLINTBEGIN(cppcoreguidelines-owning-memory)

extern "C" {

const char* const DD_RUM_ERROR_CUSTOM_FINGERPRINT_ATTRIBUTE_KEY =
    "_dd.error.fingerprint";

dd_rum_config_t* dd_rum_config_create(const char* application_id) {
  if (!application_id) {
    return nullptr;
  }
  return new dd_rum_config(application_id);
}

void dd_rum_config_destroy(dd_rum_config_t* config) { delete config; }

void dd_rum_config_set_application_id(dd_rum_config_t* config, const char* value) {
  if (config && value) {
    config->config.SetApplicationId(value);
  }
}

void dd_rum_config_set_session_sample_rate(dd_rum_config_t* config, float value) {
  if (config) {
    config->config.SetSessionSampleRate(value);
  }
}

void dd_rum_config_set_track_anonymous_user(dd_rum_config_t* config, bool value) {
  if (config) {
    config->config.SetTrackAnonymousUser(value);
  }
}

void dd_rum_config_set_context_receiver(
    dd_rum_config_t* config, dd_rum_context_receiver_t receiver
) {
  if (config) {
    config->context_receiver = receiver;
    config->UpdateContextReceiver();
  }
}

void dd_rum_config_set_context_receiver_userdata(
    dd_rum_config_t* config, void* userdata
) {
  if (config) {
    config->context_receiver_userdata = userdata;
    config->UpdateContextReceiver();
  }
}

void dd_rum_timeseries_config_init(
    dd_rum_timeseries_config_t* config, bool initial_is_foreground
) {
  if (config) {
    config->types = static_cast<uint32_t>(
        DD_RUM_TIMESERIES_TYPE_CPU | DD_RUM_TIMESERIES_TYPE_MEMORY
    );
    config->initial_is_foreground = initial_is_foreground;
  }
}

void dd_rum_config_set_timeseries_config(
    dd_rum_config_t* config, const dd_rum_timeseries_config_t* value
) {
  if (config && value) {
    // An empty set of types disables timeseries collection
    config->config.SetTimeseriesConfiguration(
        datadog::TimeseriesConfiguration(value->initial_is_foreground)
            .SetTypes(datadog::TimeseriesTypes_FromC(value->types))
    );
  }
}

dd_rum_t* dd_rum_init(dd_core_t* core, const dd_rum_config_t* config) {
  // Require a valid core: note that in the C API, where we tolerate null arguments to
  // all API functions, returning NULL is effectively returning a no-op implementation
  if (!core || !core->impl) {
    return nullptr;
  }

  // Require a valid config: RUM requires an application ID at the very least, so we
  // can't fall back to defaults
  if (!config) {
    core->diagnostic_logger.Error(
        "RUM initialization failed: application must supply a dd_rum_config_t value to "
        "dd_rum_init"
    );
    return nullptr;
  }

  // Create and register the feature, which logs the reason for any failure
  auto rum_impl = datadog::impl::Rum::CreateAndRegister(
      *core->impl, config->config, core->diagnostic_logger
  );
  if (!rum_impl) {
    return nullptr;
  }

  // Initialize and return the API object that represents our user-facing interface
  // for the RUM feature, injecting a copy of the core's DiagnosticLogger so that future
  // RUM API calls can emit warnings etc.
  return new dd_rum(std::move(rum_impl), core->diagnostic_logger);
}

void dd_rum_destroy(dd_rum_t* rum) { delete rum; }

void dd_rum_add_attribute(
    dd_rum_t* rum, const char* name, const dd_attribute_t* value
) {
  // Permit no-op calls
  if (!rum || !rum->impl) {
    return;
  }

  // Require a valid string, but allow "" as an attribute name
  if (!name) {
    rum->diagnostic_logger.Warning(
        "dd_rum_add_attribute call ignored: application must supply an attribute name"
    );
    return;
  }

  // Require a valid attribute value
  if (!value) {
    rum->diagnostic_logger.Warning(
        "dd_rum_add_attribute call ignored: application must supply an attribute value"
    );
    return;
  }

  // Copy to datadog::Attribute
  rum->impl->AddAttribute(name, datadog::impl::AttributeConversion::CopyFromC(*value));
}

void dd_rum_remove_attribute(dd_rum_t* rum, const char* name) {
  // Permit no-op calls
  if (!rum || !rum->impl) {
    return;
  }

  // Require a valid string, but allow "" as an attribute name
  if (!name) {
    rum->diagnostic_logger.Warning(
        "dd_rum_remove_attribute call ignored: application must supply an attribute "
        "name"
    );
    return;
  }

  rum->impl->RemoveAttribute(name);
}

void dd_rum_stop_session(dd_rum_t* rum) {
  if (!rum || !rum->impl) {
    return;
  }
  rum->impl->StopSession();
}

void dd_rum_start_view(
    dd_rum_t* rum, const char* key, const char* name, const dd_attribute_t* attributes
) {
  // Permit no-op calls
  if (!rum || !rum->impl) {
    return;
  }

  // Require a valid, non-empty string for view key
  if (!key || !key[0]) {
    rum->diagnostic_logger.Warning(
        "dd_rum_start_view call ignored: application must supply a non-empty view key"
    );
    return;
  }

  // Construct a string_view of our name value, leaving it empty if no name string given
  std::string_view cpp_name{};
  if (name) {
    cpp_name = name;
  }

  // If we've been given a valid object attribute, convert it to the equivalent C++ type
  datadog::Attribute cpp_attributes;  // Default-initialized to Attribute::Null()
  if (attributes && attributes->type == DD_VALUE_TYPE_OBJECT) {
    cpp_attributes = datadog::impl::AttributeConversion::CopyFromC(*attributes);
  }

  // Defer to the feature implementation
  rum->impl->StartView(key, cpp_name, cpp_attributes);
}

void dd_rum_add_view_attribute(
    dd_rum_t* rum, const char* name, const dd_attribute_t* value
) {
  // If the underlying feature is NULL, this call is a no-op
  if (!rum || !rum->impl) {
    return;
  }

  // Require a valid string, but allow "" as an attribute name
  if (!name) {
    rum->diagnostic_logger.Warning(
        "dd_rum_add_view_attribute call ignored: application must supply an attribute "
        "name"
    );
    return;
  }

  // Require a valid attribute value
  if (!value) {
    rum->diagnostic_logger.Warning(
        "dd_rum_add_view_attribute call ignored: application must supply an attribute "
        "value"
    );
    return;
  }

  datadog::Attribute cpp_value = datadog::impl::AttributeConversion::CopyFromC(*value);
  rum->impl->AddViewAttribute(name, cpp_value);
}

void dd_rum_remove_view_attribute(dd_rum_t* rum, const char* name) {
  // If the underlying feature is NULL, this call is a no-op
  if (!rum || !rum->impl) {
    return;
  }

  // Require a valid string, but allow "" as an attribute name
  if (!name) {
    rum->diagnostic_logger.Warning(
        "dd_rum_remove_view_attribute call ignored: application must supply an "
        "attribute name"
    );
    return;
  }

  rum->impl->RemoveViewAttribute(name);
}

void dd_rum_add_feature_flag_evaluation(
    dd_rum_t* rum, const char* name, const dd_attribute_t* value
) {
  // If the underlying feature is NULL, this call is a no-op
  if (!rum || !rum->impl) {
    return;
  }

  // Require a valid, non-empty string for flag name
  if (!name || !name[0]) {
    rum->diagnostic_logger.Warning(
        "dd_rum_add_feature_flag_evaluation call ignored: application must supply a "
        "non-empty flag name"
    );
    return;
  }

  // Require a valid flag value
  if (!value) {
    rum->diagnostic_logger.Warning(
        "dd_rum_add_feature_flag_evaluation call ignored: application must supply a "
        "flag value"
    );
    return;
  }

  datadog::Attribute cpp_value = datadog::impl::AttributeConversion::CopyFromC(*value);
  rum->impl->AddFeatureFlagEvaluation(name, cpp_value);
}

dd_rum_feature_flag_evaluations_t* dd_rum_feature_flag_evaluations_create(void) {
  return new dd_rum_feature_flag_evaluations();
}

void dd_rum_feature_flag_evaluations_destroy(
    dd_rum_feature_flag_evaluations_t* evaluations
) {
  delete evaluations;
}

void dd_rum_feature_flag_evaluations_set(
    dd_rum_feature_flag_evaluations_t* evaluations,
    const char* name,
    const dd_attribute_t* value
) {
  // Require a non-empty flag name; there's no logger to warn through, so the entry is
  // ignored silently
  if (evaluations && name && name[0] && value) {
    evaluations->flags.SetObjectProperty(
        name, datadog::impl::AttributeConversion::CopyFromC(*value)
    );
  }
}

void dd_rum_add_feature_flag_evaluations(
    dd_rum_t* rum, const dd_rum_feature_flag_evaluations_t* evaluations
) {
  // If the underlying feature is NULL, this call is a no-op
  if (!rum || !rum->impl) {
    return;
  }

  // Require a set of evaluations
  if (!evaluations) {
    rum->diagnostic_logger.Warning(
        "dd_rum_add_feature_flag_evaluations call ignored: application must supply a "
        "set of feature flag evaluations"
    );
    return;
  }

  rum->impl->AddFeatureFlagEvaluations(evaluations->flags);
}

void dd_rum_stop_view(
    dd_rum_t* rum, const char* key, const dd_attribute_t* attributes
) {
  // Permit no-op calls
  if (!rum || !rum->impl) {
    return;
  }

  // Require a valid, non-empty string for view key
  if (!key || !key[0]) {
    rum->diagnostic_logger.Warning(
        "dd_rum_stop_view call ignored: application must supply a non-empty view key"
    );
    return;
  }

  // If we've been given a valid object attribute, convert it to the equivalent C++ type
  datadog::Attribute cpp_attributes;  // Default-initialized to Attribute::Null()
  if (attributes && attributes->type == DD_VALUE_TYPE_OBJECT) {
    cpp_attributes = datadog::impl::AttributeConversion::CopyFromC(*attributes);
  }

  // Defer to the feature implementation
  rum->impl->StopView(key, cpp_attributes);
}

void dd_rum_add_action(
    dd_rum_t* rum,
    dd_rum_action_type_t type,
    const char* name,
    dd_attribute_t* attributes
) {
  // If the underlying feature is NULL, this call is a no-op
  if (!rum || !rum->impl) {
    return;
  }

  // Require a valid, non-empty action name
  if (!name || !name[0]) {
    rum->diagnostic_logger.Warning(
        "dd_rum_add_action call ignored: application must supply a non-empty action "
        "name"
    );
    return;
  }

  // If we've been given a valid object attribute, convert it to the equivalent C++ type
  datadog::Attribute cpp_attributes;  // Default-initialized to Attribute::Null()
  if (attributes && attributes->type == DD_VALUE_TYPE_OBJECT) {
    cpp_attributes = datadog::impl::AttributeConversion::CopyFromC(*attributes);
  }

  rum->impl->AddAction(datadog::RumActionType_FromC(type), name, cpp_attributes);
}

void dd_rum_start_action(
    dd_rum_t* rum,
    dd_rum_action_type_t type,
    const char* name,
    dd_attribute_t* attributes
) {
  // If the underlying feature is NULL, this call is a no-op
  if (!rum || !rum->impl) {
    return;
  }

  // Require a valid, non-empty action name
  if (!name || !name[0]) {
    rum->diagnostic_logger.Warning(
        "dd_rum_start_action call ignored: application must supply a non-empty action "
        "name"
    );
    return;
  }

  // If we've been given a valid object attribute, convert it to the equivalent C++ type
  datadog::Attribute cpp_attributes;  // Default-initialized to Attribute::Null()
  if (attributes && attributes->type == DD_VALUE_TYPE_OBJECT) {
    cpp_attributes = datadog::impl::AttributeConversion::CopyFromC(*attributes);
  }

  rum->impl->StartAction(datadog::RumActionType_FromC(type), name, cpp_attributes);
}

void dd_rum_stop_action(
    dd_rum_t* rum,
    dd_rum_action_type_t type,
    const char* name,
    dd_attribute_t* attributes
) {
  // If the underlying feature is NULL, this call is a no-op
  if (!rum || !rum->impl) {
    return;
  }

  // If we've been given a name, use it to rename the current action on stop; but allow
  // either NULL or empty-string
  std::string_view cpp_name;
  if (name) {
    cpp_name = name;
  }

  // If we've been given a valid object attribute, convert it to the equivalent C++ type
  datadog::Attribute cpp_attributes;  // Default-initialized to Attribute::Null()
  if (attributes && attributes->type == DD_VALUE_TYPE_OBJECT) {
    cpp_attributes = datadog::impl::AttributeConversion::CopyFromC(*attributes);
  }

  // The RUM implementation doesn't actually use the provided RumActionType value when
  // stopping an action: it just stops the currently-active action without matching on
  // action type. We accept the parameter anyway for consistency.
  (void)type;
  rum->impl->StopAction(cpp_name, cpp_attributes);
}

void dd_rum_start_resource(
    dd_rum_t* rum,
    const char* key,
    dd_rum_resource_method_t method,
    const char* url,
    dd_attribute_t* attributes
) {
  dd_rum_start_resource_with_trace_context(rum, key, method, url, attributes, nullptr);
}

void dd_rum_start_resource_with_trace_context(
    dd_rum_t* rum,
    const char* key,
    dd_rum_resource_method_t method,
    const char* url,
    dd_attribute_t* attributes,
    const dd_resource_trace_context_t* trace_context
) {
  // If the underlying feature is NULL, this call is a no-op
  if (!rum || !rum->impl) {
    return;
  }

  // Require a valid, non-empty resource key and URL
  if (!key || !key[0]) {
    rum->diagnostic_logger.Warning(
        "dd_rum_start_resource call ignored: application must supply a non-empty "
        "resource key"
    );
    return;
  }
  if (!url || !url[0]) {
    rum->diagnostic_logger.Warning(
        "dd_rum_start_resource call ignored: application must supply a non-empty URL"
    );
    return;
  }

  // If we've been given a valid object attribute, convert it to the equivalent C++ type
  datadog::Attribute cpp_attributes;  // Default-initialized to Attribute::Null()
  if (attributes && attributes->type == DD_VALUE_TYPE_OBJECT) {
    cpp_attributes = datadog::impl::AttributeConversion::CopyFromC(*attributes);
  }

  // Call StartResource on our RUM feature implementation, passing HTTP request details
  const datadog::impl::RumRequestDetails request{
      datadog::RumResourceMethod_FromC(method), url
  };
  rum->impl->StartResource(
      key, request, cpp_attributes, resource_trace_context_from_c(trace_context)
  );
}

void dd_rum_stop_resource(
    dd_rum_t* rum,
    const char* key,
    int32_t status_code,
    int64_t size,
    dd_rum_resource_type_t type,
    dd_attribute_t* attributes
) {
  dd_rum_stop_resource_with_trace_context(
      rum, key, status_code, size, type, attributes, nullptr
  );
}

void dd_rum_stop_resource_with_trace_context(
    dd_rum_t* rum,
    const char* key,
    int32_t status_code,
    int64_t size,
    dd_rum_resource_type_t type,
    dd_attribute_t* attributes,
    const dd_resource_trace_context_t* trace_context
) {
  // If the underlying feature is NULL, this call is a no-op
  if (!rum || !rum->impl) {
    return;
  }

  // Require a valid, non-empty resource key
  if (!key || !key[0]) {
    rum->diagnostic_logger.Warning(
        "dd_rum_stop_resource call ignored: application must supply a non-empty "
        "resource key"
    );
    return;
  }

  // If we've been given a valid object attribute, convert it to the equivalent C++ type
  datadog::Attribute cpp_attributes;  // Default-initialized to Attribute::Null()
  if (attributes && attributes->type == DD_VALUE_TYPE_OBJECT) {
    cpp_attributes = datadog::impl::AttributeConversion::CopyFromC(*attributes);
  }

  // Call StopResource on our RUM feature implementation, passing HTTP response details
  const datadog::impl::RumResponseDetails response{
      status_code, size, datadog::RumResourceType_FromC(type)
  };
  rum->impl->StopResource(
      key,
      response,
      std::nullopt,
      cpp_attributes,
      resource_trace_context_from_c(trace_context)
  );
}

void dd_rum_stop_resource_with_error(
    dd_rum_t* rum,
    const char* key,
    const char* error_message,
    const char* error_type,
    const char* error_stack_trace,
    bool is_network_error,
    int32_t status_code,
    dd_attribute_t* attributes
) {
  dd_rum_stop_resource_with_error_and_trace_context(
      rum,
      key,
      error_message,
      error_type,
      error_stack_trace,
      is_network_error,
      status_code,
      attributes,
      nullptr
  );
}

void dd_rum_stop_resource_with_error_and_trace_context(
    dd_rum_t* rum,
    const char* key,
    const char* error_message,
    const char* error_type,
    const char* error_stack_trace,
    bool is_network_error,
    int32_t status_code,
    dd_attribute_t* attributes,
    const dd_resource_trace_context_t* trace_context
) {
  // If the underlying feature is NULL, this call is a no-op
  if (!rum || !rum->impl) {
    return;
  }

  // Require a valid, non-empty resource key
  if (!key || !key[0]) {
    rum->diagnostic_logger.Warning(
        "dd_rum_stop_resource_with_error call ignored: application must supply a "
        "non-empty resource key"
    );
    return;
  }

  // If no error message is given, allow it (as the schema for RUM error events does not
  // forbid empty messages) but log a warning
  if (!error_message || !error_message[0]) {
    rum->diagnostic_logger.Warning(
        "dd_rum_stop_resource_with_error recording an error with no message: "
        "application should supply a non-empty error message"
    );
  }

  // If we've been given a valid object attribute, convert it to the equivalent C++ type
  datadog::Attribute cpp_attributes;  // Default-initialized to Attribute::Null()
  if (attributes && attributes->type == DD_VALUE_TYPE_OBJECT) {
    cpp_attributes = datadog::impl::AttributeConversion::CopyFromC(*attributes);
  }

  // Call StopResource on our RUM feature implementation, passing error details
  const datadog::impl::RumResponseDetails response{status_code};
  const datadog::impl::RumErrorDetails error{
      error_message ? error_message : "",
      error_type ? error_type : "",
      error_stack_trace ? error_stack_trace : "",
      is_network_error
  };
  rum->impl->StopResource(
      key, response, error, cpp_attributes, resource_trace_context_from_c(trace_context)
  );
}

void dd_rum_report_app_display_initialized(dd_rum_t* rum) {
  if (!rum || !rum->impl) {
    return;
  }
  rum->impl->ReportAppDisplayInitialized();
}

void dd_rum_report_app_fully_displayed(dd_rum_t* rum) {
  if (!rum || !rum->impl) {
    return;
  }
  rum->impl->ReportAppFullyDisplayed();
}

void dd_rum_on_app_foreground(dd_rum_t* rum) {
  if (!rum || !rum->impl) {
    return;
  }
  rum->impl->OnEnterForeground();
}

void dd_rum_on_app_background(dd_rum_t* rum) {
  if (!rum || !rum->impl) {
    return;
  }
  rum->impl->OnEnterBackground();
}

void dd_rum_start_operation(
    dd_rum_t* rum,
    const char* name,
    const char* operation_key,
    dd_attribute_t* attributes
) {
  // If the underlying feature is NULL, this call is a no-op
  if (!rum || !rum->impl) {
    return;
  }

  // Backend rejects blank/empty names with its own non-empty precondition;
  // drop client-side to match. Also catches the NULL pointer case.
  if (datadog::impl::IsBlankCString(name)) {
    rum->diagnostic_logger.Error(
        "dd_rum_start_operation call ignored: application must supply a "
        "non-empty operation name"
    );
    return;
  }

  // Warn if the name fails the backend's `[\w.@$-]*` pattern, but always
  // emit: the backend is the source of truth on character-set policy.
  if (!datadog::impl::HasOnlyAllowedOperationNameCharacters(name)) {
    rum->diagnostic_logger.Warning(
        "dd_rum_start_operation: operation name does not match the "
        "backend-accepted pattern [\\w.@$-]* (letters, digits, _ . @ $ -). The event "
        "will still be sent and may be rejected by the backend."
    );
  }

  // If operation_key is provided (non-NULL, non-empty), it must be non-blank
  if (operation_key && operation_key[0] &&
      datadog::impl::IsBlankCString(operation_key)) {
    rum->diagnostic_logger.Error(
        "dd_rum_start_operation call ignored: operation_key, if provided, must "
        "be a non-empty string"
    );
    return;
  }

  // Convert optional operation_key: NULL or empty means no key
  std::optional<std::string_view> opt_key;
  if (operation_key && operation_key[0]) {
    opt_key = operation_key;
  }

  // If we've been given a valid object attribute, convert it to the equivalent C++ type
  datadog::Attribute cpp_attributes;
  if (attributes && attributes->type == DD_VALUE_TYPE_OBJECT) {
    cpp_attributes = datadog::impl::AttributeConversion::CopyFromC(*attributes);
  }

  rum->impl->StartOperation(name, opt_key, cpp_attributes);
}

void dd_rum_succeed_operation(
    dd_rum_t* rum,
    const char* name,
    const char* operation_key,
    dd_attribute_t* attributes
) {
  // If the underlying feature is NULL, this call is a no-op
  if (!rum || !rum->impl) {
    return;
  }

  if (datadog::impl::IsBlankCString(name)) {
    rum->diagnostic_logger.Error(
        "dd_rum_succeed_operation call ignored: application must supply a "
        "non-empty operation name"
    );
    return;
  }
  if (!datadog::impl::HasOnlyAllowedOperationNameCharacters(name)) {
    rum->diagnostic_logger.Warning(
        "dd_rum_succeed_operation: operation name does not match the "
        "backend-accepted pattern [\\w.@$-]* (letters, digits, _ . @ $ -). The event "
        "will still be sent and may be rejected by the backend."
    );
  }

  // If operation_key is provided (non-NULL, non-empty), it must be non-blank
  if (operation_key && operation_key[0] &&
      datadog::impl::IsBlankCString(operation_key)) {
    rum->diagnostic_logger.Error(
        "dd_rum_succeed_operation call ignored: operation_key, if provided, "
        "must be a non-empty string"
    );
    return;
  }

  // Convert optional operation_key: NULL or empty means no key
  std::optional<std::string_view> opt_key;
  if (operation_key && operation_key[0]) {
    opt_key = operation_key;
  }

  // If we've been given a valid object attribute, convert it to the equivalent C++ type
  datadog::Attribute cpp_attributes;
  if (attributes && attributes->type == DD_VALUE_TYPE_OBJECT) {
    cpp_attributes = datadog::impl::AttributeConversion::CopyFromC(*attributes);
  }

  rum->impl->StopOperation(name, opt_key, std::nullopt, cpp_attributes);
}

void dd_rum_fail_operation(
    dd_rum_t* rum,
    const char* name,
    dd_rum_failure_reason_t failure_reason,
    const char* operation_key,
    dd_attribute_t* attributes
) {
  // If the underlying feature is NULL, this call is a no-op
  if (!rum || !rum->impl) {
    return;
  }

  if (datadog::impl::IsBlankCString(name)) {
    rum->diagnostic_logger.Error(
        "dd_rum_fail_operation call ignored: application must supply a "
        "non-empty operation name"
    );
    return;
  }
  if (!datadog::impl::HasOnlyAllowedOperationNameCharacters(name)) {
    rum->diagnostic_logger.Warning(
        "dd_rum_fail_operation: operation name does not match the "
        "backend-accepted pattern [\\w.@$-]* (letters, digits, _ . @ $ -). The event "
        "will still be sent and may be rejected by the backend."
    );
  }

  // If operation_key is provided (non-NULL, non-empty), it must be non-blank
  if (operation_key && operation_key[0] &&
      datadog::impl::IsBlankCString(operation_key)) {
    rum->diagnostic_logger.Error(
        "dd_rum_fail_operation call ignored: operation_key, if provided, must "
        "be a non-empty string"
    );
    return;
  }

  // Convert optional operation_key: NULL or empty means no key
  std::optional<std::string_view> opt_key;
  if (operation_key && operation_key[0]) {
    opt_key = operation_key;
  }

  // If we've been given a valid object attribute, convert it to the equivalent C++ type
  datadog::Attribute cpp_attributes;
  if (attributes && attributes->type == DD_VALUE_TYPE_OBJECT) {
    cpp_attributes = datadog::impl::AttributeConversion::CopyFromC(*attributes);
  }

  rum->impl->StopOperation(
      name,
      opt_key,
      datadog::RumOperationFailureReason_FromC(failure_reason),
      cpp_attributes
  );
}

void dd_rum_add_error(
    dd_rum_t* rum,
    dd_rum_error_source_t source,
    const char* message,
    const char* type,
    const char* stack_trace,
    dd_attribute_t* attributes
) {
  // If the underlying feature is NULL, this call is a no-op
  if (!rum || !rum->impl) {
    return;
  }

  // If no error message is given, allow it (as the schema for RUM error events does not
  // forbid empty messages) but log a warning
  if (!message || !message[0]) {
    rum->diagnostic_logger.Warning(
        "dd_rum_add_error recording an error with no message: application should "
        "supply a non-empty error message"
    );
  }

  // If we've been given a valid object attribute, convert it to the equivalent C++ type
  datadog::Attribute cpp_attributes;  // Default-initialized to Attribute::Null()
  if (attributes && attributes->type == DD_VALUE_TYPE_OBJECT) {
    cpp_attributes = datadog::impl::AttributeConversion::CopyFromC(*attributes);
  }

  // Call AddError on our RUM feature implementation
  const datadog::impl::RumErrorDetails error{
      message ? message : "", type ? type : "", stack_trace ? stack_trace : ""
  };
  rum->impl->AddError(datadog::RumErrorSource_FromC(source), error, cpp_attributes);
}

void dd_rum_add_long_task(
    dd_rum_t* rum, dd_duration_t duration, dd_attribute_t* attributes
) {
  // If the underlying feature is NULL, this call is a no-op
  if (!rum || !rum->impl) {
    return;
  }

  // The schema for RUM long_task events requires a positive duration; reject it,
  // logging a warning
  if (duration <= 0) {
    rum->diagnostic_logger.Warning(
        "dd_rum_add_long_task call ignored: application must supply a positive duration"
    );
    return;
  }

  // If we've been given a valid object attribute, convert it to the equivalent C++ type
  datadog::Attribute cpp_attributes;  // Default-initialized to Attribute::Null()
  if (attributes && attributes->type == DD_VALUE_TYPE_OBJECT) {
    cpp_attributes = datadog::impl::AttributeConversion::CopyFromC(*attributes);
  }

  rum->impl->AddLongTask(datadog::Duration(duration), cpp_attributes);
}
}

// NOLINTEND(cppcoreguidelines-owning-memory)
