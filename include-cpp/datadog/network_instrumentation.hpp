// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <cinttypes>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "datadog/api.hpp"

struct CoreTestHarness;

namespace datadog {

// Forward declarations
class Core;

namespace impl {
class FirstPartyHostsMatcher;
class HttpHeaderWriter;
class NetworkAdapter;
}  // namespace impl

/**
 * Types of HTTP headers used for trace context injection.
 *
 * See
 * https://docs.datadoghq.com/tracing/other_telemetry/rum/?tab=browserrum#opentelemetry-support
 */
enum class TracingHeaderTypes : uint8_t {
  None = 0,
  /** Datadog's propagator header type. */
  Datadog = (1 << 0),
  /**
   * Open Telemetry B3 single header type.
   *
   * See: https://github.com/openzipkin/b3-propagation#single-header
   */
  B3 = (1 << 1),
  /**
   * Open Telemetry B3 multiple headers type.
   *
   * See: https://github.com/openzipkin/b3-propagation#multiple-headers
   */
  B3multi = (1 << 2),
  /**
   * W3C trace context header type.
   *
   * See: https://www.w3.org/TR/trace-context/
   */
  Tracecontext = (1 << 3),
  /**
   * Default header types (Datadog + W3C trace context).
   */
  Default = (1 << 0) | (1 << 3)
};

/**
 * Returns an union of the two given `TracingHeaderTypes`.
 */
constexpr TracingHeaderTypes operator|(TracingHeaderTypes lhs, TracingHeaderTypes rhs) {
  // Flag combinations need not match a named enumerator.
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
  return static_cast<TracingHeaderTypes>(
      static_cast<std::underlying_type_t<TracingHeaderTypes>>(lhs) |
      static_cast<std::underlying_type_t<TracingHeaderTypes>>(rhs)
  );
}

/**
 * Returns an intersection of the two given `TracingHeaderTypes`.
 */
constexpr TracingHeaderTypes operator&(TracingHeaderTypes lhs, TracingHeaderTypes rhs) {
  // Flag combinations need not match a named enumerator.
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
  return static_cast<TracingHeaderTypes>(
      static_cast<std::underlying_type_t<TracingHeaderTypes>>(lhs) &
      static_cast<std::underlying_type_t<TracingHeaderTypes>>(rhs)
  );
}

/**
 * A host for which requests should propagate tracing information using
 * HTTP headers defined by one or more `TracingHeaderTypes`.
 */
struct FirstPartyHost {
  /** The host name. Do not include the URL schema (https://, etc) nor a port. */
  std::string host;

  /**
   * The required header types. Can be a value of `TracingHeaderTypes` or
   * an union of them.
   */
  TracingHeaderTypes header_types;
};

/**
 * Holds one or more `FirstPartyHost` representing the hosts for which requests
 * may have trace propagation headers.
 *
 * A configured host will match any hostname that is either equal to itself,
 * and any subdomain. As an example, a configured host `example.com` matches itself,
 * but also `store.example.com` or `cds.example.com`. Note the matching is based on
 * subdomains, not just string prefix. This means the same configured host
 * `example.com` does _not_ match `myexample.com`, but matches `my.example.com`.
 *
 * If a given host matches multiple `FirstPartyHost` entries in a `FirstPartyHosts`,
 * the first match will be used to decide which header types may be included. This
 * means more specific hosts should come before more generic ones. As an example,
 * suppose `store.example.com` should propagate B3 single headers, while all other
 * hosts under `example.com` should use the default headers. The resulting
 * configuration would be:
 *
 * const FirstPartyHosts hosts{{
 *        {"store.example.com", TracingHeaderTypes::B3},
 *        {"example.com", TracingHeaderTypes::Default}
 *      }};
 *
 * If the order of the hosts is inverted, `store.example.com` will match the more
 * generic rule first, and use the default header types.
 */
struct FirstPartyHosts {
  /**
   * Creates a `FirstPartyHosts` from the given vector of `FirstPartyHost`.
   *
   * Copies all host entries and their strings. The input vector does not need to
   * outlive this object.
   */
  DATADOG_API explicit FirstPartyHosts(const std::vector<FirstPartyHost>& in_hosts);

  /**
   * Creates a `FirstPartyHosts` from a list of hosts.
   *
   * All hosts will use the default tracing header types. Provide only the hostnames,
   * without including the URL schema (https://, etc) nor a port.
   *
   * Copies all host entries and their strings. The input vector does not need to
   * outlive this object.
   */
  DATADOG_API explicit FirstPartyHosts(const std::vector<std::string>& in_hosts);

  FirstPartyHosts(const FirstPartyHosts&) = default;
  FirstPartyHosts(FirstPartyHosts&&) = default;
  FirstPartyHosts& operator=(const FirstPartyHosts&) = default;
  FirstPartyHosts& operator=(FirstPartyHosts&&) = default;

 private:
  std::vector<FirstPartyHost> _hosts;

  friend class impl::FirstPartyHostsMatcher;
  friend struct ::CoreTestHarness;
};

/**
 * HTTP header used for distributed tracing.
 */
class HttpHeader {
 public:
  HttpHeader(const HttpHeader&) = default;
  HttpHeader(HttpHeader&&) noexcept = default;
  HttpHeader& operator=(const HttpHeader&) = default;
  HttpHeader& operator=(HttpHeader&&) noexcept = default;

  /**
   * Obtains the header name.
   *
   * The returned `string_view` is based on a null-terminated string guaranteed to
   * exist throughout the lifetime of the program.
   */
  std::string_view GetName() const noexcept { return _name; }

  /**
   * Obtains the header value.
   */
  const std::string& GetValue() const noexcept { return _value; }

 private:
  HttpHeader(std::string_view name, std::string value)
      : _name(name), _value(std::move(value)) {}

  std::string_view _name;
  std::string _value;

  friend class impl::HttpHeaderWriter;
};

/**
 * Context object that must be passed to the `StartResource` or
 * `StopResource`/`StopResourceWithError`.
 *
 * Contains the necessary information to link a RUM Resource to a request trace.
 */
class ResourceTraceContext {
 public:
  ResourceTraceContext(const ResourceTraceContext&) = default;
  ResourceTraceContext(ResourceTraceContext&&) noexcept = default;
  ResourceTraceContext& operator=(const ResourceTraceContext&) = default;
  ResourceTraceContext& operator=(ResourceTraceContext&&) noexcept = default;

  /**
   * Obtains the distributed Trace ID from the trace context.
   *
   * You don't usually need to call this function since `StartResource`, `StopResource`
   * and `StopResourceWithError` automatically obtain the required information from this
   * conext. Use it if you need to inspect or use the data outside of the scope of this
   * SDK.
   */
  const std::string& GetTraceID() const noexcept { return _trace_id; }

  /**
   * Obtains the distributed Span ID from the trace context.
   *
   * You don't usually need to call this function since `StartResource`, `StopResource`
   * and `StopResourceWithError` automatically obtain the required information from this
   * conext. Use it if you need to inspect or use the data outside of the scope of this
   * SDK.
   */
  const std::string& GetSpanID() const noexcept { return _span_id; }

  /**
   * Obtains an optional parent Span ID from the trace context.
   *
   * You don't usually need to call this function since `StartResource`, `StopResource`
   * and `StopResourceWithError` automatically obtain the required information from this
   * conext. Use it if you need to inspect or use the data outside of the scope of this
   * SDK.
   */
  const std::optional<std::string>& GetParentSpanID() const noexcept {
    return _parent_span_id;
  }

  /**
   * Obtains the value of the `_rule_psr` header. This is the effective sampling rate,
   * between 0 and 1.
   *
   * You don't usually need to call this function since `StartResource`, `StopResource`
   * and `StopResourceWithError` automatically obtain the required information from this
   * conext. Use it if you need to inspect or use the data outside of the scope of this
   * SDK.
   */
  double GetRulePSR() const noexcept { return _rule_psr; }

 private:
  ResourceTraceContext(
      std::string trace_id,
      std::string span_id,
      std::optional<std::string> parent_span_id,
      double rule_psr
  )
      : _trace_id(std::move(trace_id)),
        _span_id(std::move(span_id)),
        _parent_span_id(std::move(parent_span_id)),
        _rule_psr(rule_psr) {}

  std::string _trace_id;
  std::string _span_id;
  std::optional<std::string> _parent_span_id;
  double _rule_psr;

  friend class impl::NetworkAdapter;
  friend struct ::CoreTestHarness;
};

/**
 * Contains the distributed tracing information returned by a Network Adapter.
 */
struct RequestTrace {
  /**
   * Headers that should be appended to the request with the necessary distributed
   * tracing information.
   *
   * @see @ref NetworkAdapter class documentation for an usage example.
   */
  std::vector<HttpHeader> headers;
  /**
   * Context object that must be passed to the `StartResource` or
   * `StopResource`/`StopResourceWithError` functions.
   *
   * @see @ref NetworkAdapter class documentation for an usage example.
   */
  std::optional<ResourceTraceContext> trace_context;
};

/**
 * Policy for trace injection HTTP headers.
 */
enum class TraceInjectionPolicy : uint8_t {
  /// Inject headers on all requests, sampled or not.
  All,
  /// Only inject headers on sampled requests.
  Sampled
};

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
   * @param hostname A hostname (ex: "www.example.com").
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
