// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#include "datadog/network_adapter.hpp"

#include "datadog/impl/core/tracing/network_adapter.hpp"

namespace datadog {

NetworkAdapter::NetworkAdapter(PrivateCtorTag) {}

NetworkAdapter::NetworkAdapter(
    const std::shared_ptr<impl::NetworkAdapter>& impl, PrivateCtorTag
)
    : _impl(impl) {}

NetworkAdapter::~NetworkAdapter() = default;

std::optional<NetworkInstrumentation> NetworkAdapter::InstrumentationForUrl(
    std::string_view url
) {
  if (!_impl) {
    return std::nullopt;
  }
  return _impl->InstrumentationForUrl(url);
}

NetworkInstrumentation NetworkAdapter::InstrumentationForHostname(
    std::string_view hostname
) {
  if (!_impl) {
    return {};
  }
  return _impl->InstrumentationForHostname(hostname);
}

}  // namespace datadog
