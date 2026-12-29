// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#ifndef DATADOG_INCLUDE_NETWORK_INSTRUMENTATION_H
#define DATADOG_INCLUDE_NETWORK_INSTRUMENTATION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "datadog/api.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Types of HTTP headers used for trace context injection.
 *
 * See
 * https://docs.datadoghq.com/tracing/other_telemetry/rum/?tab=browserrum#opentelemetry-support
 */
typedef enum {
  /** No tracing headers. */
  DD_TRACING_HEADER_TYPES_NONE = 0,
  /** Datadog's propagator header type. */
  DD_TRACING_HEADER_TYPES_DATADOG = 1U << 0,
  /**
   * Open Telemetry B3 single header type.
   *
   * See: https://github.com/openzipkin/b3-propagation#single-header
   */
  DD_TRACING_HEADER_TYPES_B3 = 1U << 1,
  /**
   * Open Telemetry B3 multiple headers type.
   *
   * See: https://github.com/openzipkin/b3-propagation#multiple-headers
   */
  DD_TRACING_HEADER_TYPES_B3_MULTI = 1U << 2,
  /**
   * W3C trace context header type.
   *
   * See: https://www.w3.org/TR/trace-context/
   */
  DD_TRACING_HEADER_TYPES_TRACE_CONTEXT = 1U << 3,
  /**
   * Default header types (Datadog + W3C trace context).
   */
  DD_TRACING_HEADER_TYPES_DEFAULT =
      DD_TRACING_HEADER_TYPES_DATADOG | DD_TRACING_HEADER_TYPES_TRACE_CONTEXT
} dd_tracing_header_types_t;

/**
 * A host for which requests should propagate tracing information using
 * HTTP headers defined by one or more `dd_tracing_header_types_t`.
 */
typedef struct dd_first_party_host {
  /** The host name. Do not include the URL schema (https://, etc) nor a port. */
  const char* host;
  /**
   * The required header types. Can be a value of `dd_tracing_header_types_t` or
   * an union of them.
   */
  dd_tracing_header_types_t header_types;
} dd_first_party_host_t;

/**
 * Holds one or more `dd_first_party_host_t` representing the hosts for which requests
 * may have trace propagation headers.
 *
 * A configured host will match any hostname that is either equal to itself,
 * and any subdomain. As an example, a configured host `example.com` matches itself,
 * but also `store.example.com` or `cds.example.com`. Note the matching is based on
 * subdomains, not just string prefix. This means the same configured host
 * `example.com` does _not_ match `myexample.com`, but matches `my.example.com`.
 *
 * If a given host matches multiple `dd_first_party_host_t` entries in a
 * `dd_first_party_hosts_t`, the first match will be used to decide which header types
 * may be included. This means more specific hosts should come before more generic ones.
 * As an example, suppose `store.example.com` should propagate B3 single headers, while
 * all other hosts under `example.com` should use the default headers. The resulting
 * configuration would be:
 *
 * const dd_first_party_host_t entries[] = {
 *     {"store.example.com", DD_TRACING_HEADER_TYPES_B3},
 *     {"example.com", DD_TRACING_HEADER_TYPES_DEFAULT}
 * };
 * const dd_first_party_hosts_t hosts = {entries, 2};
 *
 * If the order of the hosts is inverted, `store.example.com` will match the more
 * generic rule first, and use the default header types.
 */
typedef struct dd_first_party_hosts {
  /**
   * Array of `dd_first_party_host_t` as described above.
   */
  const dd_first_party_host_t* entries;
  /**
   * The number of entries in `entries`.
   */
  size_t count;
} dd_first_party_hosts_t;

/**
 * Borrowed view of an HTTP header used for distributed tracing. Both strings are
 * null-terminated and remain valid until the owning `dd_request_trace_t` is destroyed.
 * Do not modify or free the strings.
 */
typedef struct dd_http_header {
  const char* name;
  const char* value;
} dd_http_header_t;

/**
 * Immutable collection of HTTP headers borrowed from a `dd_request_trace_t`. The
 * collection and its entries remain valid until the owning request trace is destroyed.
 * Do not free the collection or its strings.
 */
typedef struct dd_http_headers dd_http_headers_t;

/**
 * Returns the number of entries in `headers`. If `headers` is NULL, returns zero.
 */
DATADOG_API size_t dd_http_headers_count(const dd_http_headers_t* headers);

/**
 * Writes a borrowed view of the entry at `index` into `out_header`, preserving entry
 * order and duplicate header names. On success, returns true. If `headers` or
 * `out_header` is NULL, or `index` is out of bounds, returns false and clears both
 * pointers in `out_header` when it is not NULL.
 */
DATADOG_API bool dd_http_headers_get(
    const dd_http_headers_t* headers, size_t index, dd_http_header_t* out_header
);

/**
 * Context object that must be passed to the `dd_rum_start_resource_with_trace_context`
 * or
 * `dd_rum_stop_resource_with_trace_context`/`dd_rum_stop_resource_with_error_and_trace_context`.
 *
 * Contains the necessary information to link a RUM Resource to a request trace.
 */
typedef struct dd_resource_trace_context dd_resource_trace_context_t;

/**
 * Obtains the distributed Trace ID from the trace context.
 *
 * You don't usually need to call this function since
 * `dd_rum_start_resource_with_trace_context`, `dd_rum_stop_resource_with_trace_context`
 * and `dd_rum_stop_resource_with_error_and_trace_context` automatically obtain the
 * required information from this conext. Use it if you need to inspect or use the data
 * outside of the scope of this SDK.
 */
DATADOG_API const char* dd_resource_trace_context_get_trace_id(
    const dd_resource_trace_context_t* context
);

/**
 * Obtains the distributed Span ID from the trace context.
 *
 * You don't usually need to call this function since
 * `dd_rum_start_resource_with_trace_context`, `dd_rum_stop_resource_with_trace_context`
 * and `dd_rum_stop_resource_with_error_and_trace_context` automatically obtain the
 * required information from this conext. Use it if you need to inspect or use the data
 * outside of the scope of this SDK.
 */
DATADOG_API const char* dd_resource_trace_context_get_span_id(
    const dd_resource_trace_context_t* context
);

/**
 * Obtains the distributed parent Span ID from the trace context.
 *
 * You don't usually need to call this function since
 * `dd_rum_start_resource_with_trace_context`, `dd_rum_stop_resource_with_trace_context`
 * and `dd_rum_stop_resource_with_error_and_trace_context` automatically obtain the
 * required information from this conext. Use it if you need to inspect or use the data
 * outside of the scope of this SDK.
 */
DATADOG_API const char* dd_resource_trace_context_get_parent_span_id(
    const dd_resource_trace_context_t* context
);

/**
 * Obtains the value of the `_rule_psr` header. This is the effective sampling rate,
 * between 0 and 1.
 *
 * You don't usually need to call this function since
 * `dd_rum_start_resource_with_trace_context`, `dd_rum_stop_resource_with_trace_context`
 * and `dd_rum_stop_resource_with_error_and_trace_context` automatically obtain the
 * required information from this conext. Use it if you need to inspect or use the data
 * outside of the scope of this SDK.
 */
DATADOG_API double dd_resource_trace_context_get_rule_psr(
    const dd_resource_trace_context_t* context
);

/**
 * Contains the distributed tracing information returned by a Network Adapter.
 */
typedef struct dd_request_trace dd_request_trace_t;

/**
 * Obtains the headers that should be appended to the request with the necessary
 * distributed tracing information. The collection and its header strings are borrowed
 * from `request_trace` and remain valid until `dd_request_trace_destroy()` is called
 * on it. If `request_trace` is NULL, returns NULL.
 *
 * @see @ref `dd_network_adapter_t` type documentation for an usage example.
 */
DATADOG_API const dd_http_headers_t* dd_request_trace_get_headers(
    const dd_request_trace_t* request_trace
);

/**
 * Obtains the context object that must be passed to the
 * `dd_rum_start_resource_with_trace_context` or
 * `dd_rum_stop_resource_with_trace_context`/`dd_rum_stop_resource_with_error_and_trace_context`
 * functions.
 *
 * @see @ref `dd_network_adapter_t` type documentation for an usage example.
 */
DATADOG_API const dd_resource_trace_context_t* dd_request_trace_get_trace_context(
    const dd_request_trace_t* request_trace
);

/**
 * Disposes of a `dd_request_trace_t`.
 */
DATADOG_API void dd_request_trace_destroy(dd_request_trace_t* request_trace);

/**
 * Policy for trace injection HTTP headers.
 */
typedef enum {
  /** Inject headers on all requests, sampled or not. */
  DD_TRACE_INJECTION_POLICY_ALL,
  /** Only inject headers on sampled requests. */
  DD_TRACE_INJECTION_POLICY_SAMPLED
} dd_trace_injection_policy_t;

/**
 * A network adapter builds the data necessary for distributing tracing.
 *
 * You create `dd_network_adapter_t` instances by calling
 * `dd_core_create_network_adapter` on the core. For example:
 *
 * ```c
 * dd_network_adapter_t* adapter = dd_core_create_network_adapter(
 *     core, DD_TRACE_INJECTION_POLICY_ALL, 20.0F, NULL
 * );
 * ```
 *
 * Then, you use `dd_network_adapter_trace_for_url` or
 * `dd_network_adapter_trace_for_hostname` to obtain the necessary information for
 * distributing tracing. The returned `dd_request_trace_t` contains the headers that
 * must be appended to the request, and a `dd_resource_trace_context_t` that must be
 * passed to `dd_rum_start_resource_with_trace_context` (you may also choose to pass
 * it on the stop commands).
 *
 * ```c
 * const char* url = "https://api.example.com/products";
 * const char* resource_key = "products-request-1"; // Unique per request.
 *
 * dd_request_trace_t* request_trace =
 *     dd_network_adapter_trace_for_url(adapter, url);
 *
 * if (request_trace) {
 *   const dd_http_headers_t* headers = dd_request_trace_get_headers(request_trace);
 *   for (size_t i = 0; i < dd_http_headers_count(headers); ++i) {
 *     dd_http_header_t header;
 *     if (dd_http_headers_get(headers, i, &header)) {
 *       const char* name = header.name;
 *       const char* value = header.value;
 *
 *       // <append header with this name and value to your HTTP request>
 *     }
 *   }
 * }
 *
 * dd_rum_start_resource_with_trace_context(
 *     rum,
 *     resource_key,
 *     DD_RUM_RESOURCE_METHOD_GET,
 *     url,
 *     NULL,
 *     dd_request_trace_get_trace_context(request_trace)
 * );
 *
 * // <send the HTTP request using your preferred network stack>
 *
 * // When the response arrives, report its status code and decoded body size.
 * dd_rum_stop_resource(
 *     rum,
 *     resource_key,
 *     200,
 *     1024,
 *     DD_RUM_RESOURCE_TYPE_NATIVE,
 *     NULL
 * );
 *
 * dd_request_trace_destroy(request_trace);
 * ```
 *
 * If the request fails, call `dd_rum_stop_resource_with_error()` instead of
 * `dd_rum_stop_resource()`, using the same resource key. The trace context supplied
 * at resource start is retained; there is no need to supply it again at stop.
 *
 * Release the adapter with `dd_network_adapter_destroy()` when it is no longer
 * needed.
 */
typedef struct dd_network_adapter dd_network_adapter_t;

/**
 * Obtains an optional `dd_request_trace_t` containing the distributed tracing
 * information for the given URL.
 *
 * @param adapter A pointer to a `dd_network_adapter_t`.
 * @param url An abolute URL, including schema and hostname.
 * @return A pointer to a `dd_request_trace_t` with the distributed tracing data, or
 * NULL if either `adapter` or `hostname` are NULL, the `url` is invalid or a
 * hostname could not be obtained from it.
 *
 * @see See @ref `dd_network_adapter_t` type documentation for an usage example, and the
 * C++
 * @ref `RequestTrace` class for details on its contents.
 */
DATADOG_API dd_request_trace_t* dd_network_adapter_trace_for_url(
    const dd_network_adapter_t* adapter, const char* url
);

/**
 * Obtains a `dd_request_trace_t` containing the distributed tracing information for the
 * given hostname.
 *
 * @param adapter A pointer to a `dd_network_adapter_t`.
 * @param hostname A hostname (ex: "www.example.com").
 * @return A pointer to a `dd_request_trace_t` with the distributed tracing data, or
 * NULL if either `adapter` or `hostname` are NULL.
 *
 * @see See @ref `dd_network_adapter_t` type documentation for an usage example, and the
 * C++
 * @ref `RequestTrace` class for details on its contents.
 */
DATADOG_API dd_request_trace_t* dd_network_adapter_trace_for_hostname(
    const dd_network_adapter_t* adapter, const char* hostname
);

/**
 * Releases the network adapter handle. If `adapter` is NULL, has no effect.
 */
DATADOG_API void dd_network_adapter_destroy(dd_network_adapter_t* adapter);

#ifdef __cplusplus
}
#endif

#endif  // DATADOG_INCLUDE_NETWORK_INSTRUMENTATION_H
