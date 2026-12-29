// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "repl/load.hpp"

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <chrono>
#include <cstddef>
#include <limits>
#include <thread>

using namespace std::chrono_literals;

namespace {

constexpr size_t CHUNK_SIZE = 1024;

// Counts the calls, including the recursive ones
class CountingFactorial final : public Factorial {
 public:
  double Of(int n) const override {
    calls++;
    if (n == 100) {
      calls_with_100++;
    }
    return Factorial::Of(n);
  }

  mutable std::atomic<int> calls{0};
  mutable std::atomic<int> calls_with_100{0};
};

class CountingMemoryHog final : public MemoryHog {
 public:
  using MemoryHog::MemoryHog;

  void Open() override {
    opens++;
    MemoryHog::Open();
  }
  size_t Grow() override {
    grows++;
    return MemoryHog::Grow();
  }
  size_t Close() override {
    closes++;
    return MemoryHog::Close();
  }

  std::atomic<int> opens{0};
  std::atomic<int> grows{0};
  std::atomic<int> closes{0};
};

struct LoadFixture {
  CountingFactorial factorial;
  CountingMemoryHog memory{CHUNK_SIZE, 1000};
  Load load{factorial, memory};

  void ResetCounts() {
    factorial.calls = 0;
    factorial.calls_with_100 = 0;
    memory.opens = 0;
    memory.grows = 0;
    memory.closes = 0;
  }
};

LoadScenario Other(LoadScenario scenario) {
  return scenario == LoadScenario::Cpu ? LoadScenario::Memory : LoadScenario::Cpu;
}

template <typename Predicate>
bool WaitFor(Predicate predicate, std::chrono::milliseconds timeout = 5s) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (!predicate()) {
    if (std::chrono::steady_clock::now() > deadline) {
      return false;
    }
    std::this_thread::sleep_for(1ms);
  }
  return true;
}

}  // namespace

TEST_CASE("Factorial M compute n! W Of", "[repl][load]") {
  const Factorial factorial;
  CHECK(factorial.Of(0) == 1.0);
  CHECK(factorial.Of(1) == 1.0);
  CHECK(factorial.Of(5) == 120.0);
  CHECK(factorial.Of(22) == 1124000727777607680000.0);
  CHECK(factorial.Of(100) == factorial.Of(99) * 100.0);
  CHECK(factorial.Of(170) > factorial.Of(169));
  CHECK(factorial.Of(170) < std::numeric_limits<double>::infinity());
}

TEST_CASE("Factorial M recurse once per factor W Of called again", "[repl][load]") {
  const CountingFactorial factorial;

  // The call itself, then one per factor
  factorial.Of(100);
  CHECK(factorial.calls == 101);

  // No result is reused
  factorial.Of(100);
  CHECK(factorial.calls == 202);
}

TEST_CASE("MemoryHog M take nothing W Grow before Open", "[repl][load]") {
  MemoryHog memory{CHUNK_SIZE, 2};
  CHECK(memory.Grow() == 0);
  CHECK(memory.Close() == 0);
}

TEST_CASE("MemoryHog M take chunks up to the limit W Grow", "[repl][load]") {
  MemoryHog memory{CHUNK_SIZE, 2};
  memory.Open();
  CHECK(memory.Grow() == 1);
  CHECK(memory.Grow() == 2);
  CHECK(memory.Grow() == 2);
  CHECK(memory.Close() == 2);
}

TEST_CASE("MemoryHog M keep its chunks W Open again", "[repl][load]") {
  MemoryHog memory{CHUNK_SIZE, 2};
  memory.Open();
  memory.Grow();
  memory.Open();
  CHECK(memory.Grow() == 2);
}

TEST_CASE("MemoryHog M take nothing until reopened W Close", "[repl][load]") {
  MemoryHog memory{CHUNK_SIZE, 2};
  memory.Open();
  memory.Grow();
  CHECK(memory.Close() == 1);

  CHECK(memory.Grow() == 0);
  CHECK(memory.Close() == 0);

  memory.Open();
  CHECK(memory.Grow() == 1);
}

TEST_CASE("Load M refuse to stop or step W never started", "[repl][load]") {
  LoadFixture f;
  const auto scenario = GENERATE(LoadScenario::Cpu, LoadScenario::Memory);
  CHECK_FALSE(f.load.Step(scenario));
  CHECK_FALSE(f.load.Stop(scenario));
  CHECK(f.factorial.calls == 0);
  CHECK(f.memory.grows == 0);
  CHECK(f.memory.closes == 0);
}

TEST_CASE("Load M run until stopped W started", "[repl][load]") {
  LoadFixture f;
  const auto scenario = GENERATE(LoadScenario::Cpu, LoadScenario::Memory);
  CHECK(f.load.Start(scenario));
  CHECK_FALSE(f.load.Start(scenario));
  CHECK(f.load.Step(scenario));
  CHECK(f.load.Step(scenario));
  CHECK(f.load.Stop(scenario));
  CHECK_FALSE(f.load.Stop(scenario));
  CHECK_FALSE(f.load.Step(scenario));

  // And it can be started again
  CHECK(f.load.Start(scenario));
  CHECK(f.load.Step(scenario));
}

TEST_CASE("Load M leave the other scenario alone W started/stopped", "[repl][load]") {
  LoadFixture f;
  const auto scenario = GENERATE(LoadScenario::Cpu, LoadScenario::Memory);
  const LoadScenario other = Other(scenario);

  REQUIRE(f.load.Start(scenario));
  CHECK_FALSE(f.load.Step(other));
  CHECK_FALSE(f.load.Stop(other));
  CHECK(f.load.Start(other));
  CHECK(f.load.Stop(scenario));
  CHECK(f.load.Step(other));
  CHECK_FALSE(f.load.Step(scenario));
}

TEST_CASE("Load M touch only the factorial W Cpu runs", "[repl][load]") {
  LoadFixture f;
  f.load.Start(LoadScenario::Cpu);
  CHECK(f.factorial.calls == 0);

  f.load.Step(LoadScenario::Cpu);
  CHECK(f.factorial.calls_with_100 == 1);
  CHECK(f.factorial.calls == 101);

  f.load.Stop(LoadScenario::Cpu);
  CHECK(f.factorial.calls == 101);
  CHECK(f.memory.opens == 0);
  CHECK(f.memory.grows == 0);
  CHECK(f.memory.closes == 0);
}

TEST_CASE("Load M open, grow and close memory once W Memory runs", "[repl][load]") {
  LoadFixture f;
  f.load.Start(LoadScenario::Memory);
  f.load.Start(LoadScenario::Memory);
  CHECK(f.memory.opens == 1);
  CHECK(f.memory.grows == 0);
  CHECK(f.memory.closes == 0);

  f.ResetCounts();
  f.load.Step(LoadScenario::Memory);
  CHECK(f.memory.opens == 0);
  CHECK(f.memory.grows == 1);
  CHECK(f.memory.closes == 0);

  f.ResetCounts();
  f.load.Stop(LoadScenario::Memory);
  f.load.Stop(LoadScenario::Memory);
  CHECK(f.memory.opens == 0);
  CHECK(f.memory.grows == 0);
  CHECK(f.memory.closes == 1);
  CHECK(f.factorial.calls == 0);

  // Nothing is left to free
  CHECK(f.memory.Close() == 0);
}

TEST_CASE("Load M hold no memory W stopped while steps are made", "[repl][load]") {
  LoadFixture f;
  std::atomic<bool> done{false};
  std::thread stepper([&] {
    while (!done) {
      f.load.Step(LoadScenario::Memory);
    }
  });
  int leftovers = 0;
  for (int i = 0; i < 200; i++) {
    f.load.Start(LoadScenario::Memory);
    std::this_thread::yield();
    f.load.Stop(LoadScenario::Memory);
    if (f.memory.Close() != 0) {
      leftovers++;
    }
  }
  done = true;
  stepper.join();
  CHECK(leftovers == 0);
}

TEST_CASE("LoadThreads M repeat the CPU step until stopped W Start", "[repl][load]") {
  LoadFixture f;
  LoadThreads threads{f.load};

  CHECK_FALSE(threads.Stop(LoadScenario::Cpu));
  REQUIRE(threads.Start(LoadScenario::Cpu));
  CHECK_FALSE(threads.Start(LoadScenario::Cpu));
  CHECK(WaitFor([&] { return f.factorial.calls_with_100 >= 3; }));
  CHECK(threads.Stop(LoadScenario::Cpu));

  // The thread is joined: it does no more work
  const int calls = f.factorial.calls;
  std::this_thread::sleep_for(10ms);
  CHECK(f.factorial.calls == calls);

  // And the load can be started again
  REQUIRE(threads.Start(LoadScenario::Cpu));
  CHECK(WaitFor([&] { return f.factorial.calls > calls; }));
}

TEST_CASE(
    "LoadThreads M repeat the memory step until stopped W Start", "[repl][load]"
) {
  LoadFixture f;
  LoadThreads threads{f.load, 1ms};

  CHECK_FALSE(threads.Stop(LoadScenario::Memory));
  for (int run = 0; run < 2; run++) {
    f.ResetCounts();
    REQUIRE(threads.Start(LoadScenario::Memory));
    CHECK_FALSE(threads.Start(LoadScenario::Memory));
    CHECK(WaitFor([&] { return f.memory.grows >= 3; }));
    CHECK(threads.Stop(LoadScenario::Memory));
    CHECK(f.memory.Close() == 0);
  }
}

TEST_CASE("LoadThreads M wait between memory steps W Start", "[repl][load]") {
  LoadFixture f;
  LoadThreads threads{f.load, 1h};

  REQUIRE(threads.Start(LoadScenario::Memory));
  REQUIRE(WaitFor([&] { return f.memory.grows == 1; }));
  std::this_thread::sleep_for(20ms);
  CHECK(f.memory.grows == 1);

  // Stopping wakes the wait rather than sitting through it
  const auto start = std::chrono::steady_clock::now();
  CHECK(threads.Stop(LoadScenario::Memory));
  CHECK(std::chrono::steady_clock::now() - start < 1min);
}

TEST_CASE("LoadThreads M stop both scenarios W StopAll or destroyed", "[repl][load]") {
  LoadFixture f;
  const bool destroy = GENERATE(false, true);
  {
    LoadThreads threads{f.load, 1ms};
    REQUIRE(threads.Start(LoadScenario::Cpu));
    REQUIRE(threads.Start(LoadScenario::Memory));
    if (!destroy) {
      threads.StopAll();
      CHECK_FALSE(f.load.Step(LoadScenario::Cpu));
      CHECK_FALSE(f.load.Step(LoadScenario::Memory));
    }
  }
  CHECK_FALSE(f.load.Step(LoadScenario::Cpu));
  CHECK_FALSE(f.load.Step(LoadScenario::Memory));
  CHECK(f.memory.Close() == 0);
}
