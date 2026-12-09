// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#pragma once

#include <memory>

#include "datadog/network_instrumentation.h"

namespace datadog::impl {
class NetworkAdapter;
}  // namespace datadog::impl

struct dd_network_adapter {
  std::shared_ptr<datadog::impl::NetworkAdapter> impl;

  explicit dd_network_adapter(
      const std::shared_ptr<datadog::impl::NetworkAdapter>& in_impl
  )
      : impl(in_impl) {}
};
