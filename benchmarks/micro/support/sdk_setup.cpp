// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "micro/support/sdk_setup.hpp"

#include <cstdint>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>

#include "datadog/core.hpp"

// Benchmarks start the SDK with tracking consent pending, so it never uploads. This
// endpoint is configured anyway so that no benchmark could send data to a real intake.
static const char* const BENCHMARK_CUSTOM_ENDPOINT = "http://127.0.0.1:9";

namespace datadog::bench {

TempDirectory::TempDirectory() {
  // Name the directory with a random suffix, so that concurrent benchmark processes
  // don't collide
  std::random_device random;
  const uint64_t suffix = (static_cast<uint64_t>(random()) << 32U) | random();
  _path = std::filesystem::temp_directory_path() /
          ("dd-sdk-cpp-benchmark-" + std::to_string(suffix));
  std::filesystem::create_directories(_path);
}

TempDirectory::~TempDirectory() {
  // Cleanup is best-effort: a leftover directory doesn't affect results
  std::error_code ec;
  std::filesystem::remove_all(_path, ec);
}

std::string PathToUtf8(const std::filesystem::path& path) {
  // On Windows, path::string() converts to the active code page rather than UTF-8.
  // u8string() returns std::string before C++20 and std::u8string after.
  const auto utf8_path = path.u8string();
  return std::string(utf8_path.begin(), utf8_path.end());
}

CoreConfig MakeBenchmarkConfig(const std::filesystem::path& storage_path) {
  CoreConfig config("benchmark-client-token", "benchmark-service", "benchmark");
  config.SetApplicationStoragePath(PathToUtf8(storage_path));
  config.SetDiagnosticHandler(nullptr);
  config.Internal_UseCustomEndpoint(BENCHMARK_CUSTOM_ENDPOINT);
  return config;
}

}  // namespace datadog::bench
