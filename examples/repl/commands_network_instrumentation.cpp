// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <algorithm>
#include <charconv>
#include <iostream>
#include <iterator>
#include <memory>
#include <utility>
#include <variant>

#include "datadog.hpp"

#include "repl/commands.hpp"
#include "repl/state.hpp"

namespace {

using datadog::RequestTrace;

std::optional<datadog::TraceInjectionPolicy> ParseTraceInjectionPolicy(
    std::string_view s
) {
  if (s == "sampled") {
    return datadog::TraceInjectionPolicy::Sampled;
  }
  if (s == "all") {
    return datadog::TraceInjectionPolicy::All;
  }
  return std::nullopt;
}

std::variant<std::shared_ptr<datadog::NetworkAdapter>, CommandResult> GetNetworkAdapter(
    State& state, const NamedValueList& named
) {
  size_t adapter_index = 0;
  std::string_view adapter_str = named.Get("adapter");
  if (!adapter_str.empty()) {
    auto res = std::from_chars(
        adapter_str.data(), adapter_str.data() + adapter_str.size(), adapter_index
    );
    if (res.ec != std::errc{}) {
      return CommandResult::Error(
          "Value for 'adapter' must specify network adapter index!"
      );
    }
  }
  if (adapter_index >= state.num_network_adapters) {
    return CommandResult::Error("No network adapter at specified index!");
  }
  // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
  return state.network_adapters[adapter_index];
}

}  // namespace

CommandResult HandleCreateNetworkAdapter(State& state, const CommandInput& args) {
  if (!state.core) {
    return CommandResult::Error("Core is not registered!");
  }
  if (state.num_network_adapters >= state.network_adapters.max_size()) {
    return CommandResult::Error("Network adapter limit reached!");
  }

  // Named args for policy and rate
  size_t skip_args = 0;
  auto named = args.Named();
  auto policy = datadog::TraceInjectionPolicy::Sampled;
  if (named.Has("policy")) {
    if (auto parsed_policy = ParseTraceInjectionPolicy(named.Get("policy"))) {
      policy = *parsed_policy;
    } else {
      return CommandResult::Error("Invalid trace injection policy!");
    }
    skip_args++;
  }
  float sample_rate = 100.0;
  if (named.Has("rate")) {
    sample_rate = named.GetFloat("rate");
    skip_args++;
  }

  // Optional position args for custom first party hosts
  std::optional<datadog::FirstPartyHosts> hosts;
  if (args.n > skip_args) {
    hosts = ParseFirstPartyHosts(args.Shift(skip_args));
    if (!hosts) {
      return CommandResult::Error("Invalid first party hosts!");
    }
  }
  auto network_adapter = state.core->CreateNetworkAdapter(policy, sample_rate, hosts);
  if (!network_adapter) {
    return CommandResult::Error("Logging::CreateNetworkAdapter() failed!");
  }
  // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
  state.network_adapters[state.num_network_adapters++] = std::move(network_adapter);
  return CommandResult::OK("Logging::CreateNetworkAdapter()");
}

CommandResult HandleGetTraceForHostname(State& state, const CommandInput& args) {
  if (!state.core) {
    return CommandResult::Error("Core is not registered!");
  }

  // Find a slot to keep this trace
  // NOLINTNEXTLINE(readability-qualified-auto)
  auto trace_slot =
      std::find(state.request_traces.begin(), state.request_traces.end(), std::nullopt);
  if (trace_slot == state.request_traces.end()) {
    return CommandResult::Error("Request trace limit reached!");
  }

  // Grab the network adapter...
  auto named = args.Named();
  auto network_adapter_result = GetNetworkAdapter(state, named);
  if (auto* error = std::get_if<CommandResult>(&network_adapter_result)) {
    return *error;
  }
  auto network_adapter = std::move(
      std::get<std::shared_ptr<datadog::NetworkAdapter>>(network_adapter_result)
  );

  // ... and the hostname
  auto hostname = Unquote(named.Get("hostname"));
  if (hostname.empty()) {
    return CommandResult::Error("No hostname specified!");
  }

  // Generate the trace
  *trace_slot = network_adapter->TraceForHostname(hostname);

  // Print the trace slot index and headers
  auto trace_index = std::distance(state.request_traces.begin(), trace_slot);
  std::cout << "Request trace index: " << trace_index << "\nHeaders:\n";
  for (const auto& header : trace_slot->value().headers) {
    std::cout << "  " << header.GetName() << ": " << header.GetValue() << '\n';
  }
  return CommandResult::OK("NetworkAdapter::TraceForHostname()");
}

CommandResult HandleGetTraceForUrl(State& state, const CommandInput& args) {
  if (!state.core) {
    return CommandResult::Error("Core is not registered!");
  }

  // Find a slot to keep this trace
  // NOLINTNEXTLINE(readability-qualified-auto)
  auto trace_slot =
      std::find(state.request_traces.begin(), state.request_traces.end(), std::nullopt);
  if (trace_slot == state.request_traces.end()) {
    return CommandResult::Error("Request trace limit reached!");
  }

  // Grab the network adapter...
  auto named = args.Named();
  auto network_adapter_result = GetNetworkAdapter(state, named);
  if (auto* error = std::get_if<CommandResult>(&network_adapter_result)) {
    return *error;
  }
  auto network_adapter = std::move(
      std::get<std::shared_ptr<datadog::NetworkAdapter>>(network_adapter_result)
  );

  // ... and the URL
  auto url = Unquote(named.Get("url"));
  if (url.empty()) {
    return CommandResult::Error("No URL specified!");
  }

  // Generate the trace
  auto trace = network_adapter->TraceForUrl(url);
  if (!trace) {
    return CommandResult::Error("Invalid URL!");
  }
  *trace_slot = std::move(*trace);

  // Print the trace slot index and headers
  auto trace_index = std::distance(state.request_traces.begin(), trace_slot);
  std::cout << "Request trace index: " << trace_index << "\nHeaders:\n";
  for (const auto& header : trace_slot->value().headers) {
    std::cout << "  " << header.GetName() << ": " << header.GetValue() << '\n';
  }
  return CommandResult::OK("NetworkAdapter::TraceForUrl()");
}
