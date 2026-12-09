// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#include "datadog/impl/types/tracing/random_sampler.hpp"

#include <algorithm>

#include "datadog/impl/types/util/insecure_random_generator.hpp"

namespace datadog::impl {

RandomSampler::RandomSampler(float sample_rate)
    : _sample_rate(std::clamp(sample_rate, 0.0f, 100.0f)) {}

bool RandomSampler::Sample() const {
  thread_local InsecureRandomDoubleGenerator generator(0.0, 100.0);
  return generator.NextValue() < _sample_rate;
}

float RandomSampler::GetSampleRate() const { return _sample_rate; }

}  // namespace datadog::impl
