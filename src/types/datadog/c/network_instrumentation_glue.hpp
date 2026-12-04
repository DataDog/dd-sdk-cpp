// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#pragma once

#include <optional>
#include <utility>
#include <vector>

#include "datadog/network_instrumentation.h"
#include "datadog/network_instrumentation.hpp"

struct dd_http_headers {
  const std::vector<datadog::HttpHeader> headers;

  explicit dd_http_headers(std::vector<datadog::HttpHeader>&& in_headers)
      : headers(std::move(in_headers)) {}
};

struct dd_resource_trace_context {
  const datadog::ResourceTraceContext value;

  explicit dd_resource_trace_context(datadog::ResourceTraceContext context)
      : value(std::move(context)) {}
};

struct dd_request_trace {
  const dd_http_headers headers;
  const std::optional<dd_resource_trace_context> trace_context;

  explicit dd_request_trace(datadog::RequestTrace&& request_trace)
      : headers(std::move(request_trace.headers)),
        trace_context(std::move(request_trace.trace_context)) {}
};
