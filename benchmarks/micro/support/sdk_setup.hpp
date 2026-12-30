// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <filesystem>
#include <string>

#include "datadog/core.hpp"

namespace datadog::bench {

/**
 * A directory under the system's temporary directory, with a unique name, that is
 * deleted along with its contents when the TempDirectory is destroyed.
 */
class TempDirectory {
 public:
  TempDirectory();
  ~TempDirectory();

  TempDirectory(const TempDirectory&) = delete;
  TempDirectory& operator=(const TempDirectory&) = delete;
  TempDirectory(TempDirectory&&) = delete;
  TempDirectory& operator=(TempDirectory&&) = delete;

  const std::filesystem::path& Path() const { return _path; }

 private:
  std::filesystem::path _path;
};

/**
 * Returns `path` as a UTF-8 string, which is the encoding the SDK expects for paths on
 * every platform.
 */
std::string PathToUtf8(const std::filesystem::path& path);

/**
 * Returns the CoreConfig that benchmarks of the public API use, storing data in
 * `storage_path`. Diagnostic messages are discarded, so that printing them doesn't add
 * to the cost being measured.
 */
CoreConfig MakeBenchmarkConfig(const std::filesystem::path& storage_path);

}  // namespace datadog::bench
