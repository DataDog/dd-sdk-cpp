// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/core/tracing/network_adapter.hpp"

#include <uriparser/Uri.h>

#include <memory>
#include <utility>

namespace datadog::impl {

NetworkAdapter::NetworkAdapter(
    TraceInjectionPolicy policy,
    float sample_rate,
    std::optional<FirstPartyHosts> custom_first_party_hosts,
    std::weak_ptr<NetworkAdapterState> state,
    DiagnosticLogger logger
)
    : _policy(policy),
      _sample_rate(sample_rate),
      _custom_first_party_hosts(std::move(custom_first_party_hosts)),
      _state(std::move(state)),
      _logger(std::move(logger)) {
  (void)_policy;
  (void)_sample_rate;
}

std::optional<std::string> NetworkAdapter::ExtractHostname(std::string_view url) {
  // Parse the URL.
  UriUriA parsed_uri{};
  if (uriParseSingleUriExA(&parsed_uri, url.data(), url.data() + url.size(), nullptr) !=
      URI_SUCCESS) {
    return std::nullopt;
  }

  // Make sure the contents of the UriUriA struct are deallocated when leaving this
  // function scope. Note the struct itself is not deallocated by uriFreeUriMembersA.
  const std::unique_ptr<UriUriA, decltype(&uriFreeUriMembersA)> uri(
      &parsed_uri, uriFreeUriMembersA
  );
  if (uri->hostText.first == nullptr ||
      uri->hostText.first == uri->hostText.afterLast) {
    return std::nullopt;
  }

  // Return a copy of the hostname.
  return std::string(uri->hostText.first, uri->hostText.afterLast);
}

}  // namespace datadog::impl
