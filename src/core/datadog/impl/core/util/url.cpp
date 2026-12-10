// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/core/util/url.hpp"

#include <uriparser/Uri.h>

#include <memory>
#include <optional>

namespace datadog::impl {

std::optional<std::string> ExtractHostname(std::string_view url) {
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
