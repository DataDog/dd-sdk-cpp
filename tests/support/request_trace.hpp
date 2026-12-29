// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#pragma once

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <iomanip>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

#include "datadog/network_instrumentation.h"
#include "datadog/network_instrumentation.hpp"

struct ExpectedRequestTrace {
  uint64_t trace_id_high{0};
  uint64_t trace_id_low{0};
  uint64_t span_id{0};
  bool sampled{true};
  double rule_psr{1.0};
  datadog::TracingHeaderTypes header_types{datadog::TracingHeaderTypes::Default};
  datadog::TraceInjectionPolicy policy{datadog::TraceInjectionPolicy::All};
  std::optional<std::string> origin;
  std::string baggage{"user.id=,account.id="};
};

inline ExpectedRequestTrace ExpectedMockRequestTrace(size_t request_index = 0) {
  ExpectedRequestTrace expected;
  expected.trace_id_high = 0x0123456789abcdefULL;
  expected.trace_id_low = request_index + 1;
  expected.span_id = request_index + 100;
  return expected;
}

inline std::string TraceTestHexID(uint64_t value) {
  std::ostringstream encoded;
  encoded << std::hex << std::setfill('0') << std::setw(16) << value;
  return encoded.str();
}

inline std::map<std::string, std::string> ExpectedTraceHeaders(
    const ExpectedRequestTrace& expected
) {
  using datadog::TraceInjectionPolicy;
  using datadog::TracingHeaderTypes;
  std::map<std::string, std::string> headers;
  if (expected.header_types == TracingHeaderTypes::None ||
      (!expected.sampled && expected.policy == TraceInjectionPolicy::Sampled)) {
    return headers;
  }
  const auto trace_high = TraceTestHexID(expected.trace_id_high);
  const auto trace_id = trace_high + TraceTestHexID(expected.trace_id_low);
  const auto span_hex = TraceTestHexID(expected.span_id);
  const auto priority = expected.sampled ? "1" : "0";
  if ((expected.header_types & TracingHeaderTypes::Datadog) !=
      TracingHeaderTypes::None) {
    headers.emplace("x-datadog-trace-id", std::to_string(expected.trace_id_low));
    headers.emplace("x-datadog-parent-id", std::to_string(expected.span_id));
    headers.emplace("x-datadog-sampling-priority", priority);
    headers.emplace(
        "x-datadog-tags",
        "_dd.p.tid=" + trace_high + (expected.sampled ? ",_dd.p.dm=-1" : "")
    );
    if (expected.origin) headers.emplace("x-datadog-origin", *expected.origin);
  }
  if ((expected.header_types & TracingHeaderTypes::B3) != TracingHeaderTypes::None) {
    headers.emplace("b3", trace_id + "-" + span_hex + "-" + priority);
  }
  if ((expected.header_types & TracingHeaderTypes::B3multi) !=
      TracingHeaderTypes::None) {
    headers.emplace("X-B3-TraceId", trace_id);
    headers.emplace("X-B3-SpanId", span_hex);
    headers.emplace("X-B3-Sampled", priority);
  }
  if ((expected.header_types & TracingHeaderTypes::Tracecontext) !=
      TracingHeaderTypes::None) {
    headers.emplace(
        "traceparent",
        "00-" + trace_id + "-" + span_hex + (expected.sampled ? "-01" : "-00")
    );
    headers.emplace(
        "tracestate",
        "dd=" + (expected.origin ? "o:" + *expected.origin + ";" : "") +
            "p:" + span_hex + ";s:" + priority + (expected.sampled ? ";t.dm:-1" : "")
    );
  }
  if ((expected.header_types & TracingHeaderTypes::Default) !=
          TracingHeaderTypes::None &&
      !expected.baggage.empty()) {
    headers.emplace("baggage", expected.baggage);
  }
  return headers;
}

inline void RequireRequestTrace(
    const datadog::RequestTrace& actual, const ExpectedRequestTrace& expected
) {
  const auto expected_headers = ExpectedTraceHeaders(expected);
  std::map<std::string, std::string> headers;
  for (const auto& header : actual.headers) {
    REQUIRE(headers.emplace(header.GetName(), header.GetValue()).second);
  }
  REQUIRE(actual.headers.size() == expected_headers.size());
  REQUIRE(headers == expected_headers);
  const bool has_context = expected.sampled && !expected_headers.empty();
  REQUIRE(actual.trace_context.has_value() == has_context);
  if (has_context) {
    REQUIRE(
        actual.trace_context->GetTraceID() ==
        TraceTestHexID(expected.trace_id_high) + TraceTestHexID(expected.trace_id_low)
    );
    REQUIRE(actual.trace_context->GetSpanID() == std::to_string(expected.span_id));
    REQUIRE_FALSE(actual.trace_context->GetParentSpanID());
    REQUIRE(actual.trace_context->GetRulePSR() == expected.rule_psr);
  }
}

inline void RequireRequestTrace(
    const dd_request_trace_t* actual, const ExpectedRequestTrace& expected
) {
  REQUIRE(actual);
  const auto* actual_headers = dd_request_trace_get_headers(actual);
  REQUIRE(actual_headers);
  const auto expected_headers = ExpectedTraceHeaders(expected);
  std::map<std::string, std::string> headers;
  for (size_t i = 0; i < dd_http_headers_count(actual_headers); ++i) {
    dd_http_header_t header{};
    REQUIRE(dd_http_headers_get(actual_headers, i, &header));
    REQUIRE(header.name);
    REQUIRE(header.value);
    REQUIRE(headers.emplace(header.name, header.value).second);
  }
  REQUIRE(dd_http_headers_count(actual_headers) == expected_headers.size());
  REQUIRE(headers == expected_headers);
  const auto* context = dd_request_trace_get_trace_context(actual);
  const bool has_context = expected.sampled && !expected_headers.empty();
  REQUIRE((context != nullptr) == has_context);
  if (has_context) {
    REQUIRE(dd_resource_trace_context_get_trace_id(context));
    REQUIRE(dd_resource_trace_context_get_span_id(context));
    REQUIRE(
        std::string_view(dd_resource_trace_context_get_trace_id(context)) ==
        TraceTestHexID(expected.trace_id_high) + TraceTestHexID(expected.trace_id_low)
    );
    REQUIRE(
        std::string_view(dd_resource_trace_context_get_span_id(context)) ==
        std::to_string(expected.span_id)
    );
    REQUIRE(dd_resource_trace_context_get_parent_span_id(context) == nullptr);
    REQUIRE(dd_resource_trace_context_get_rule_psr(context) == expected.rule_psr);
  }
}
