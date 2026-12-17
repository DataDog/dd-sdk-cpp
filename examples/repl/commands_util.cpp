// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <charconv>
#include <chrono>
#include <iostream>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "datadog.hpp"

#include "repl/buffer.hpp"
#include "repl/commands.hpp"
#include "repl/state.hpp"

namespace {

std::optional<datadog::TracingHeaderTypes> ParseTracingHeaderTypes(std::string_view s) {
  if (s == "none") {
    return datadog::TracingHeaderTypes::None;
  }

  auto types = datadog::TracingHeaderTypes::None;
  while (true) {
    const size_t delimiter = s.find(',');
    const auto type = s.substr(0, delimiter);
    if (type == "datadog") {
      types = types | datadog::TracingHeaderTypes::Datadog;
    } else if (type == "b3") {
      types = types | datadog::TracingHeaderTypes::B3;
    } else if (type == "b3multi") {
      types = types | datadog::TracingHeaderTypes::B3multi;
    } else if (type == "tracecontext") {
      types = types | datadog::TracingHeaderTypes::Tracecontext;
    } else if (type == "default") {
      types = types | datadog::TracingHeaderTypes::Default;
    } else {
      return std::nullopt;
    }

    if (delimiter == std::string_view::npos) {
      return types;
    }
    s.remove_prefix(delimiter + 1);
  }
}

}  // namespace

CommandResult HandleSource(State& state, const CommandInput& args) {
  auto pos = args.Positional();
  auto filename = pos[0];
  if (filename.empty()) {
    return CommandResult::Error("First argument to 'source' must be a filename!");
  }
  if (state.num_files >= state.files.max_size()) {
    return CommandResult::Error("Exceeded stack size limit for sourced files!");
  }

  // NOLINTBEGIN(cppcoreguidelines-pro-bounds-constant-array-index)

  // While libc++ allows passing std::string_view to std::ifstream::open as a C++17
  // extension, libstdc++ does not: so we need to copy the input filename into a buffer
  // to ensure it's null-terminated
  char filename_buf[260];
  if (filename.size() >= std::size(filename_buf)) {
    return CommandResult::Error("Exceeded character limit for filename!");
  }
  filename.copy(static_cast<char*>(filename_buf), filename.size());
  filename_buf[filename.size()] = '\0';

  const size_t i = state.num_files;
  state.files[i].open(static_cast<const char*>(filename_buf));
  if (!state.files[i].is_open()) {
    return CommandResult::Error("Failed to open sourced file!");
  }
  state.num_files++;

  // NOLINTEND(cppcoreguidelines-pro-bounds-constant-array-index)

  return CommandResult::OK("std::ifstream::open()");
}

CommandResult HandleSleep(State&, const CommandInput& args) {
  auto pos = args.Positional();
  int interval_ms = 0;
  if (!pos[0].empty()) {
    std::string_view s = pos[0];
    auto res = std::from_chars(s.data(), s.data() + s.size(), interval_ms);
    if (res.ec != std::errc{} || interval_ms < 0) {
      return CommandResult::Error(
          "First argument to 'sleep' must be a non-negative integer"
      );
    }
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms));
  return CommandResult::OK("std::this_thread::sleep_for()");
}

CommandResult HandleUrl(State& state, const CommandInput& args) {
  if (!state.has_rum_application_id || state.application_id == datadog::UUID::Zero) {
    return CommandResult::Error("RUM Application ID has not been configured!");
  }

  std::string_view subdomain = "app";
  if (!args.Peek().empty()) {
    subdomain = args.Peek();
  }

  char encoded_uuid_bytes[36];
  state.application_id.ToBytes(static_cast<char*>(encoded_uuid_bytes), 36);

  Buffer buffer;
  std::string_view url = buffer.Writef(  // NOLINT(cppcoreguidelines-pro-type-vararg)
      "https://%.*s.datadoghq.com/rum/"
      "sessions?query=%%40type%%3Asession%%20%%40application.id%%3A%.*s",
      subdomain.size(),
      subdomain.data(),
      36,
      static_cast<const char*>(encoded_uuid_bytes)
  );
  std::cout << url << "\n";
  return CommandResult::OK("URL printed.");
}

CommandResult HandleNop(State&, const CommandInput& args) {
  auto message = Unquote(args[0]);
  return CommandResult::OK(message.empty() ? "nop" : message);
}

std::optional<datadog::FirstPartyHosts> ParseFirstPartyHosts(const CommandInput& args) {
  std::vector<datadog::FirstPartyHost> hosts;
  hosts.reserve(args.n);

  for (size_t i = 0; i < args.n; ++i) {
    const auto entry = args[i];
    const size_t delimiter = entry.find('=');
    const auto host = entry.substr(0, delimiter);
    if (host.empty()) {
      return std::nullopt;
    }

    auto types = datadog::TracingHeaderTypes::Default;
    if (delimiter != std::string_view::npos) {
      const auto parsed_types = ParseTracingHeaderTypes(entry.substr(delimiter + 1));
      if (!parsed_types) {
        // If we have the `=` delimiter but no valid types after it, we consider
        // malformed
        return std::nullopt;
      }
      types = *parsed_types;
    }
    hosts.push_back({std::string(host), types});
  }
  return datadog::FirstPartyHosts(hosts);
}
