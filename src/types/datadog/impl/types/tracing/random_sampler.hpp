// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2026-Present Datadog, Inc.

#pragma once

#include "datadog/impl/types/tracing/sampler.hpp"

namespace datadog::impl {

class RandomSampler final : public ISampler {
 public:
  explicit RandomSampler(float sample_rate);

  bool Sample() const override;

  float GetSampleRate() const override;

 private:
  float _sample_rate;
};

}  // namespace datadog::impl
