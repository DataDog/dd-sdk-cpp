// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "micro/support/attributes.hpp"

#include <cstdint>
#include <string>

namespace datadog::bench {

Attribute MakeCustomAttributes(size_t count, std::string_view key_prefix) {
  Attribute attributes = Attribute::Object(count);
  for (size_t i = 0; i < count; i++) {
    const std::string key = std::string(key_prefix) + "_" + std::to_string(i);

    // Cycle through the value types that applications commonly attach
    switch (i % 5) {
      case 0:
        attributes.SetObjectProperty(key, Attribute::String("checkout-screen"));
        break;
      case 1:
        attributes.SetObjectProperty(
            key, Attribute::Int(static_cast<int64_t>(i) * 1000)
        );
        break;
      case 2:
        attributes.SetObjectProperty(
            key, Attribute::Double(0.25 * static_cast<double>(i))
        );
        break;
      case 3:
        attributes.SetObjectProperty(key, Attribute::Bool(i % 2 == 0));
        break;
      default:
        attributes.SetObjectProperty(
            key, Attribute::String("item \"A\" added\tto cart\nfrom C:\\store")
        );
        break;
    }
  }
  return attributes;
}

}  // namespace datadog::bench
