// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

// Throwaway probe of the cost of timeseries collection in a long-lived RUM session:
//
//   timeseries_probe idle    <timeseries 0|1> <storage dir> <seconds> <extra threads>
//     Prints the CPU time and context switches of an idle process with an active session.
//     The extra threads do nothing: they stand in for a large application's threads.
//   timeseries_probe latency <timeseries 0|1> <storage dir>
//     Prints how long RUM calls block the calling thread.
//
// Each prints one JSON object.

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "datadog/core.hpp"
#include "datadog/rum.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <intrin.h>
#include <windows.h>
#else
#include <sys/resource.h>
#include <time.h>
#endif

using namespace datadog;
using SteadyClock = std::chrono::steady_clock;

struct Usage {
  double cpu_us;
  int64_t context_switches;  // -1 if the platform can't report them
};

#if defined(_WIN32)
// GetProcessTimes() only advances in steps of about 15.6 ms, so count cycles instead, and
// convert them with the frequency of the timestamp counter
static double cycles_per_us() {
  static const double rate = [] {
    const auto start = SteadyClock::now();
    const uint64_t cycles = __rdtsc();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const uint64_t elapsed = __rdtsc() - cycles;
    return static_cast<double>(elapsed) /
           std::chrono::duration<double, std::micro>(SteadyClock::now() - start).count();
  }();
  return rate;
}
static Usage read_usage() {
  const double rate = cycles_per_us();
  ULONG64 cycles = 0;
  QueryProcessCycleTime(GetCurrentProcess(), &cycles);
  return {static_cast<double>(cycles) / rate, -1};
}
#else
static Usage read_usage() {
  timespec ts{};
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
  rusage usage{};
  getrusage(RUSAGE_SELF, &usage);
  return {
      static_cast<double>(ts.tv_sec) * 1e6 + static_cast<double>(ts.tv_nsec) / 1e3,
      static_cast<int64_t>(usage.ru_nvcsw)
  };
}
#endif

template <typename Fn>
static void print_latency(const char* name, Fn&& fn) {
  static const int CALLS = 5000;
  std::vector<double> us;
  for (int i = 0; i < CALLS; ++i) {
    const auto start = SteadyClock::now();
    fn(i);
    us.push_back(
        std::chrono::duration<double, std::micro>(SteadyClock::now() - start).count()
    );
    std::this_thread::sleep_for(std::chrono::microseconds(200));
  }
  std::sort(us.begin(), us.end());
  std::printf(
      ", \"%s\": {\"p50_us\": %.2f, \"p99_us\": %.2f, \"max_us\": %.2f}",
      name,
      us[CALLS / 2],
      us[CALLS * 99 / 100],
      us.back()
  );
}

int main(int argc, char** argv) {
  if (argc < 4) {
    return 2;
  }
  const std::string mode = argv[1];
  const bool timeseries = std::atoi(argv[2]) != 0;

  CoreConfig config("token", "service", "env");
  config.SetApplicationStoragePath(argv[3]);
  config.SetDiagnosticHandler(nullptr);
  config.Internal_UseCustomEndpoint("http://127.0.0.1:9");

  // With pending consent, nothing is uploaded
  auto core = Core::Create(config, TrackingConsent::Pending);
  RumConfig rum_config("a991ca10-4004-4004-4004-beefbeefbeef");
  if (timeseries) {
    rum_config.SetTimeseriesConfiguration(TimeseriesConfiguration(true));
  }
  auto rum = Rum::Register(core, rum_config);
  if (!core->Start()) {
    return 1;
  }
  rum->StartView("view");
  std::printf("{\"timeseries\": %d", timeseries ? 1 : 0);

  if (mode == "idle" && argc >= 6) {
    const int seconds = std::atoi(argv[4]);
    const int extra_threads = std::atoi(argv[5]);
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    std::vector<std::thread> threads;
    for (int i = 0; i < extra_threads; ++i) {
      threads.emplace_back([&] {
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return done; });
      });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    const Usage before = read_usage();
    std::this_thread::sleep_for(std::chrono::seconds(seconds));
    const Usage after = read_usage();
    {
      std::lock_guard lock(mutex);
      done = true;
    }
    cv.notify_all();
    for (std::thread& thread : threads) {
      thread.join();
    }
    std::printf(
        ", \"extra_threads\": %d, \"cpu_us_per_s\": %.2f, \"switches_per_s\": %.2f",
        extra_threads,
        (after.cpu_us - before.cpu_us) / seconds,
        static_cast<double>(after.context_switches - before.context_switches) / seconds
    );
  } else {
    print_latency("add_action", [&](int) {
      rum->AddAction(RumActionType::Custom, "action");
    });
    print_latency("toggle_foreground", [&](int i) {
      if (i % 2 == 0) {
        rum->OnEnterBackground();
      } else {
        rum->OnEnterForeground();
      }
    });
  }
  std::printf("}\n");
  core->Stop();
  return 0;
}
