// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#include "datadog/impl/core/tracing/network_adapter.hpp"

#include <utility>

#include "datadog/network_instrumentation.h"

#include "datadog/c/network_adapter_glue.hpp"
#include "datadog/c/network_instrumentation_glue.hpp"

// NOLINTBEGIN(cppcoreguidelines-owning-memory)

extern "C" {

dd_request_trace_t* dd_network_adapter_trace_for_url(
    const dd_network_adapter_t* adapter, const char* url
) {
  if (!adapter || !adapter->impl || !url) {
    return nullptr;
  }
  auto request_trace = adapter->impl->TraceForUrl(url);
  if (!request_trace) {
    return nullptr;
  }
  return new dd_request_trace(std::move(*request_trace));
}

dd_request_trace_t* dd_network_adapter_trace_for_hostname(
    const dd_network_adapter_t* adapter, const char* hostname
) {
  if (!adapter || !adapter->impl || !hostname) {
    return nullptr;
  }
  return new dd_request_trace(adapter->impl->TraceForHostname(hostname));
}

void dd_network_adapter_destroy(dd_network_adapter_t* adapter) { delete adapter; }
}

// NOLINTEND(cppcoreguidelines-owning-memory)
