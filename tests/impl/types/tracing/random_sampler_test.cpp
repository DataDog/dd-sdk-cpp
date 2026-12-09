// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#include "datadog/impl/types/tracing/random_sampler.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cstddef>
#include <numeric>

#include "support/threading.hpp"

using Catch::Matchers::WithinAbs;
using datadog::impl::ISampler;
using datadog::impl::RandomSampler;

TEST_CASE("RandomSampler", "[unit][tracing]") {
  SECTION("M always return the boundary decision W rate is zero or one hundred") {
    const auto [sample_rate, expected] = GENERATE(
        Catch::Generators::table<float, bool>(
            {{-50.0f, false}, {0.0f, false}, {100.0f, true}, {150.0f, true}}
        )
    );
    CAPTURE(sample_rate);
    const RandomSampler sampler(sample_rate);

    for (std::size_t iteration = 0; iteration < 100; ++iteration) {
      REQUIRE(sampler.Sample() == expected);
    }
  }

  SECTION("M return the sampling rate and normalized RulePSR") {
    const auto [sample_rate, expected] = GENERATE(
        Catch::Generators::table<float, double>(
            {{-50.0f, 0.0},
             {0.0f, 0.0},
             {25.0f, 0.25},
             {42.91f, 0.4291},
             {100.0f, 1.0},
             {150.0f, 1.0}}
        )
    );
    CAPTURE(sample_rate);
    const RandomSampler sampler(sample_rate);
    const ISampler& sampler_interface = sampler;

    REQUIRE_THAT(
        sampler_interface.GetSampleRate(), WithinAbs(expected * 100.0, 0.0001)
    );
    REQUIRE_THAT(sampler_interface.GetRulePSR(), WithinAbs(expected, 0.000001));
  }

  SECTION("M make fresh decisions near the configured rate W sampled repeatedly") {
    constexpr std::size_t RUN_COUNT = 100000;
    const float sample_rate = GENERATE(10.0f, 50.0f, 90.0f);
    CAPTURE(sample_rate);
    const RandomSampler sampler(sample_rate);
    std::size_t sampled_count = 0;

    for (std::size_t iteration = 0; iteration < RUN_COUNT; ++iteration) {
      if (sampler.Sample()) {
        ++sampled_count;
      }
    }

    const double observed_rate =
        static_cast<double>(sampled_count) / static_cast<double>(RUN_COUNT);
    REQUIRE_THAT(
        observed_rate, WithinAbs(static_cast<double>(sample_rate) / 100.0, 0.02)
    );
  }

  SECTION("M support concurrent sampling W threads share one sampler") {
    constexpr std::size_t THREAD_COUNT = 4;
    constexpr std::size_t RUN_COUNT_PER_THREAD = 25000;
    constexpr std::size_t TOTAL_RUN_COUNT = THREAD_COUNT * RUN_COUNT_PER_THREAD;
    const RandomSampler sampler(50.0f);
    std::array<std::size_t, THREAD_COUNT> sampled_counts{};

    auto threads = RunParallel(THREAD_COUNT, [&](std::size_t thread_index) {
      std::size_t sampled_count = 0;
      for (std::size_t iteration = 0; iteration < RUN_COUNT_PER_THREAD; ++iteration) {
        if (sampler.Sample()) {
          ++sampled_count;
        }
      }
      sampled_counts.at(thread_index) = sampled_count;
    });
    for (auto& thread : threads) {
      thread.join();
    }

    const std::size_t sampled_count =
        std::accumulate(sampled_counts.begin(), sampled_counts.end(), std::size_t{0});
    const double observed_rate =
        static_cast<double>(sampled_count) / static_cast<double>(TOTAL_RUN_COUNT);
    REQUIRE_THAT(observed_rate, WithinAbs(0.5, 0.02));
  }
}
