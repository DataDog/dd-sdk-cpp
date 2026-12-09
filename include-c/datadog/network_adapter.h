// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#ifndef DATADOG_INCLUDE_NETWORK_ADAPTER_H
#define DATADOG_INCLUDE_NETWORK_ADAPTER_H

#include "datadog/api.h"
#include "datadog/network_instrumentation.h"

#ifdef __cplusplus
extern "C" {
#endif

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

#endif  // DATADOG_INCLUDE_NETWORK_ADAPTER_H
