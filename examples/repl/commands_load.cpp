// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "repl/commands.hpp"
#include "repl/load.hpp"
#include "repl/state.hpp"

CommandResult HandleStartCpuLoad(State& state, const CommandInput&) {
  if (!state.load_threads.Start(LoadScenario::Cpu)) {
    return CommandResult::Error("CPU load is already running!");
  }
  return CommandResult::OK("CPU load started.");
}

CommandResult HandleStopCpuLoad(State& state, const CommandInput&) {
  if (!state.load_threads.Stop(LoadScenario::Cpu)) {
    return CommandResult::Error("CPU load is not running!");
  }
  return CommandResult::OK("CPU load stopped.");
}

CommandResult HandleStartMemoryLoad(State& state, const CommandInput&) {
  if (!state.load_threads.Start(LoadScenario::Memory)) {
    return CommandResult::Error("Memory load is already running!");
  }
  return CommandResult::OK("Memory load started.");
}

CommandResult HandleStopMemoryLoad(State& state, const CommandInput&) {
  if (!state.load_threads.Stop(LoadScenario::Memory)) {
    return CommandResult::Error("Memory load is not running!");
  }
  return CommandResult::OK("Memory load stopped.");
}
