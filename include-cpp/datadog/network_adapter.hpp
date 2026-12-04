// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#pragma once

#include <memory>
#include <optional>
#include <string_view>

#include "datadog/api.hpp"
#include "datadog/network_instrumentation.hpp"

namespace datadog {

class Core;

namespace impl {
class NetworkAdapter;
}  // namespace impl

/**
 * Builds the data necessary for distributing tracing.
 *
 * You create NetworkAdapter instances by calling `CreateNetworkAdapter` on the core.
 * For example:
 *
 * ```
 * auto adapter = core->CreateNetworkAdapter(
 *  TraceInjectionPolicy::All, 20.0F
 * );
 * ```
 *
 * Then, you use `TraceForUrl` or `TraceForHostname` to obtain the necessary information
 * for distributing tracing. The returned `RequestTrace` contains the headers that must
 * be appended to the request, and a `ResourceTraceContext` that must be passed to the
 * start command creation API (you may also choose to pass it on the stop commands).
 *
 * ```cpp
 * const std::string url = "https://api.example.com/products";
 * const std::string resource_key = "products-request-1"; // Unique per request.
 *
 * const auto request_trace = adapter->TraceForUrl(url);
 *
 * if (request_trace) {
 *   for (const auto& header : request_trace->headers) {
 *     const auto name = header.GetName();
 *     const auto& value = header.GetValue();
 *
 *     // <append header with this name and value to your HTTP request>
 *   }
 * }
 *
 * rum->StartResource(
 *     resource_key,
 *     datadog::RumResourceMethod::Get,
 *     url,
 *     datadog::Attribute(),
 *     request_trace ? request_trace->trace_context : std::nullopt
 * );
 *
 * // <send the HTTP request using your preferred network stack>
 *
 * // When the response arrives, report its status code and decoded body size.
 * rum->StopResource(
 *     resource_key,
 *     200,
 *     1024,
 *     datadog::RumResourceType::Native
 * );
 * ```
 *
 * If the request fails, call `StopResourceWithError()` instead of `StopResource()`,
 * using the same resource key. The trace context supplied at resource start is
 * retained; there is no need to supply it again at stop.
 */
class NetworkAdapter {
 private:
  struct PrivateCtorTag {};

 public:
  explicit NetworkAdapter(PrivateCtorTag);
  explicit NetworkAdapter(
      const std::shared_ptr<impl::NetworkAdapter>& impl, PrivateCtorTag
  );

  DATADOG_API ~NetworkAdapter();

  /**
   * Obtains an optional `RequestTrace` containing the distributed tracing information
   * for the given URL.
   *
   * @param url An abolute URL, including schema and hostname.
   * @return A `RequestTrace` with the distributed tracing data, or `std::nullopt` if
   *  `url` is invalid or a hostname could not be obtained from it.
   *
   * @see @ref NetworkAdapter class documentation for an usage example, and @ref
   *  RequestTrace for details on its contents.
   */
  DATADOG_API std::optional<RequestTrace> TraceForUrl(std::string_view url);

  /**
   * Obtains a `RequestTrace` containing the distributed tracing information for the
   * given hostname.
   *
   * @param hostname - A hostname (ex: "www.example.com").
   * @return A `RequestTrace` with the distributed tracing data.
   *
   * @see @ref NetworkAdapter class documentation for an usage example, and @ref
   *  RequestTrace for details on its contents.
   */
  DATADOG_API RequestTrace TraceForHostname(std::string_view hostname);

 private:
  NetworkAdapter(const NetworkAdapter&) = delete;
  NetworkAdapter& operator=(const NetworkAdapter&) = delete;
  NetworkAdapter(NetworkAdapter&&) = delete;
  NetworkAdapter& operator=(NetworkAdapter&&) = delete;

  std::shared_ptr<impl::NetworkAdapter> _impl;

  friend class Core;
};

}  // namespace datadog
