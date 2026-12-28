// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

// CPU and memory load on demand, to check by hand that RUM timeseries see it. The
// scenarios are independent of each other:
// - Cpu computes the factorial of 100 recursively, over and over, until stopped
// - Memory takes one more chunk of memory every second and keeps it; stopping it frees
//   all of it
enum class LoadScenario { Cpu, Memory };

// The unit of CPU work
class Factorial {
 public:
  Factorial() = default;
  virtual ~Factorial() = default;

  Factorial(const Factorial&) = delete;
  Factorial& operator=(const Factorial&) = delete;
  Factorial(Factorial&&) = delete;
  Factorial& operator=(Factorial&&) = delete;

  // Computes n! by recursion, for n in [0, 170]: 170! is the largest factorial a double
  // holds. There is deliberately no loop, table or cache: the work is the load. The
  // recursive calls are virtual, so the compiler can't turn them into a loop.
  virtual double Of(int n) const;
};

// Memory taken from the heap in chunks of `chunk_size` bytes, and held until Close() is
// called or the instance is destroyed. Never holds more than `limit` chunks, so that a
// forgotten load doesn't take all the memory of the machine. Thread-safe.
class MemoryHog {
 public:
  MemoryHog(size_t chunk_size, size_t limit) : _chunk_size(chunk_size), _limit(limit) {}
  virtual ~MemoryHog() = default;

  MemoryHog(const MemoryHog&) = delete;
  MemoryHog& operator=(const MemoryHog&) = delete;
  MemoryHog(MemoryHog&&) = delete;
  MemoryHog& operator=(MemoryHog&&) = delete;

  // Lets Grow() take memory, until the next Close()
  virtual void Open();

  // Takes one more chunk and returns the number of chunks held after it. Takes nothing
  // at the limit, when not open, or when the allocation fails.
  virtual size_t Grow();

  // Frees every chunk and returns how many were freed. A Grow() that comes late, from
  // another thread, takes nothing until the next Open().
  virtual size_t Close();

 private:
  const size_t _chunk_size;
  const size_t _limit;

  std::mutex _mutex;
  bool _opened{false};
  std::vector<std::unique_ptr<std::byte[]>> _chunks;
};

// Which scenarios run, and one step of the work of each. Every method may be called
// from any thread at the same time as any other. A step that is under way when its
// scenario is stopped finishes, and the next one returns false.
class Load {
 public:
  Load(const Factorial& factorial, MemoryHog& memory)
      : _factorial(factorial), _memory(memory) {}

  // Returns false and changes nothing if the scenario already runs
  bool Start(LoadScenario scenario);

  // Returns false and changes nothing if the scenario doesn't run. Once Memory is
  // stopped, no memory is held.
  bool Stop(LoadScenario scenario);

  // Makes one step of the work of the scenario if it runs; returns whether it ran
  bool Step(LoadScenario scenario);

 private:
  std::atomic<bool>& ActiveFlag(LoadScenario scenario);

  const Factorial& _factorial;
  MemoryHog& _memory;

  // Makes a start or a stop one step for the other starts and stops, so that _memory is
  // open exactly while Memory runs. Steps don't take it: a busy CPU load would starve
  // the stop.
  std::mutex _transition_mutex;
  std::atomic<bool> _cpu_active{false};
  std::atomic<bool> _memory_active{false};

  // Keeps the compiler from dropping the computation
  std::atomic<double> _last_factorial{0.0};
};

// Runs the steps of each started scenario of a Load on a thread of its own. Not
// thread-safe: start and stop from a single thread.
class LoadThreads {
 public:
  explicit LoadThreads(
      Load& load, std::chrono::milliseconds memory_interval = std::chrono::seconds(1)
  )
      : _load(load), _memory_interval(memory_interval) {}
  ~LoadThreads() { StopAll(); }

  LoadThreads(const LoadThreads&) = delete;
  LoadThreads& operator=(const LoadThreads&) = delete;
  LoadThreads(LoadThreads&&) = delete;
  LoadThreads& operator=(LoadThreads&&) = delete;

  // Returns false and starts no thread if the scenario already runs
  bool Start(LoadScenario scenario);

  // Stops the scenario and joins its thread; returns false if it doesn't run
  bool Stop(LoadScenario scenario);

  void StopAll();

 private:
  void RunCpu();
  void RunMemory();

  Load& _load;
  const std::chrono::milliseconds _memory_interval;

  std::thread _cpu_thread;
  std::thread _memory_thread;

  // Wakes the wait between two memory steps on stop
  std::mutex _wake_mutex;
  std::condition_variable _wake;
  bool _memory_stopping{false};
};
