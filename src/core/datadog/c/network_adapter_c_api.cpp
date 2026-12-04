// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#include "datadog/network_adapter.h"

#include <utility>

#include "datadog/c/network_adapter_glue.hpp"
#include "datadog/c/network_instrumentation_glue.hpp"
#include "datadog/impl/core/tracing/network_adapter.hpp"

// NOLINTBEGIN(cppcoreguidelines-owning-memory)

extern "C" {

dd_network_instrumentation_t* dd_network_adapter_instrumentation_for_url(
    const dd_network_adapter_t* adapter, const char* url
) {
  if (!adapter || !adapter->impl || !url) {
    return nullptr;
  }
  auto instrumentation = adapter->impl->InstrumentationForUrl(url);
  if (!instrumentation) {
    return nullptr;
  }
  return new dd_network_instrumentation(std::move(*instrumentation));
}

dd_network_instrumentation_t* dd_network_adapter_instrumentation_for_hostname(
    const dd_network_adapter_t* adapter, const char* hostname
) {
  if (!adapter || !adapter->impl || !hostname) {
    return nullptr;
  }
  return new dd_network_instrumentation(
      adapter->impl->InstrumentationForHostname(hostname)
  );
}

void dd_network_adapter_destroy(dd_network_adapter_t* adapter) { delete adapter; }
}

// NOLINTEND(cppcoreguidelines-owning-memory)
