// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "repl/load.hpp"

#include <memory>
#include <new>

double Factorial::Of(int n) const {
  if (n == 0) {
    return 1.0;
  }
  return n * Of(n - 1);
}

void MemoryHog::Open() {
  const std::lock_guard<std::mutex> lock(_mutex);
  _opened = true;
}

size_t MemoryHog::Grow() {
  const std::lock_guard<std::mutex> lock(_mutex);
  if (!_opened || _chunks.size() >= _limit) {
    return _chunks.size();
  }
  try {
    // make_unique zeroes the chunk, which matters: memory that is reserved but never
    // written doesn't show up in the resident set of the process
    _chunks.push_back(std::make_unique<std::byte[]>(_chunk_size));
  } catch (const std::bad_alloc&) {
    return _chunks.size();
  }
  return _chunks.size();
}

size_t MemoryHog::Close() {
  const std::lock_guard<std::mutex> lock(_mutex);
  _opened = false;
  const size_t freed = _chunks.size();
  _chunks.clear();
  return freed;
}

bool Load::Start(LoadScenario scenario) {
  const std::lock_guard<std::mutex> lock(_transition_mutex);
  std::atomic<bool>& active = ActiveFlag(scenario);
  if (active) {
    return false;
  }
  if (scenario == LoadScenario::Memory) {
    _memory.Open();
  }
  active = true;
  return true;
}

bool Load::Stop(LoadScenario scenario) {
  const std::lock_guard<std::mutex> lock(_transition_mutex);
  std::atomic<bool>& active = ActiveFlag(scenario);
  if (!active) {
    return false;
  }
  active = false;
  if (scenario == LoadScenario::Memory) {
    _memory.Close();
  }
  return true;
}

bool Load::Step(LoadScenario scenario) {
  if (!ActiveFlag(scenario)) {
    return false;
  }
  switch (scenario) {
    case LoadScenario::Cpu:
      _last_factorial = _factorial.Of(100);
      break;
    case LoadScenario::Memory:
      _memory.Grow();
      break;
  }
  return true;
}

std::atomic<bool>& Load::ActiveFlag(LoadScenario scenario) {
  return scenario == LoadScenario::Cpu ? _cpu_active : _memory_active;
}

bool LoadThreads::Start(LoadScenario scenario) {
  if (!_load.Start(scenario)) {
    return false;
  }
  // Stop() joins, so the thread of the previous run is never alive here
  if (scenario == LoadScenario::Cpu) {
    _cpu_thread = std::thread([this] { RunCpu(); });
  } else {
    _memory_stopping = false;
    _memory_thread = std::thread([this] { RunMemory(); });
  }
  return true;
}

bool LoadThreads::Stop(LoadScenario scenario) {
  if (!_load.Stop(scenario)) {
    return false;
  }
  if (scenario == LoadScenario::Cpu) {
    _cpu_thread.join();
  } else {
    {
      const std::lock_guard<std::mutex> lock(_wake_mutex);
      _memory_stopping = true;
    }
    _wake.notify_one();
    _memory_thread.join();
  }
  return true;
}

void LoadThreads::StopAll() {
  Stop(LoadScenario::Cpu);
  Stop(LoadScenario::Memory);
}

void LoadThreads::RunCpu() {
  while (_load.Step(LoadScenario::Cpu)) {
  }
}

void LoadThreads::RunMemory() {
  while (_load.Step(LoadScenario::Memory)) {
    std::unique_lock<std::mutex> lock(_wake_mutex);
    _wake.wait_for(lock, _memory_interval, [this] { return _memory_stopping; });
  }
}
