// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <stdexcept>
#include <type_traits>

#include "datadog/impl/types/assert.hpp"

namespace datadog::impl {

/**
 * Generates uniformly distributed random integer or floating-point values.
 *
 * This generator is not cryptographically secure. It must not be used to generate
 * secrets, security tokens, cryptographic nonces, or other security-sensitive values.
 *
 * @tparam NumberType An integer or floating-point type supported by the standard
 * random distributions. Using any other type results in undefined behavior.
 */
template <typename NumberType>
class InsecureRandomGenerator final {
 public:
  explicit InsecureRandomGenerator(
      NumberType minimum = std::numeric_limits<NumberType>::lowest(),
      NumberType maximum = std::numeric_limits<NumberType>::max()
  )
      : _engine(CreateEngine()), _distribution(CreateDistribution(minimum, maximum)) {}

  InsecureRandomGenerator(const InsecureRandomGenerator&) = delete;
  InsecureRandomGenerator& operator=(const InsecureRandomGenerator&) = delete;
  InsecureRandomGenerator(InsecureRandomGenerator&&) = delete;
  InsecureRandomGenerator& operator=(InsecureRandomGenerator&&) = delete;
  ~InsecureRandomGenerator() = default;

  /** Generate the next value within the configured range. */
  NumberType NextValue() { return _distribution(_engine); }

 private:
  using Distribution = std::conditional_t<
      std::is_floating_point_v<NumberType>,
      std::uniform_real_distribution<NumberType>,
      std::uniform_int_distribution<NumberType>>;

  static std::mt19937_64 CreateEngine() {
    constexpr std::size_t SEED_WORD_COUNT = 4;

    std::random_device random_device;
    std::array<std::random_device::result_type, SEED_WORD_COUNT> seed_data{};
    for (auto& value : seed_data) {
      value = random_device();
    }

    std::seed_seq seed(seed_data.cbegin(), seed_data.cend());
    return std::mt19937_64(seed);
  }

  static Distribution CreateDistribution(NumberType minimum, NumberType maximum) {
    DATADOG_ASSERT(minimum <= maximum, "minimum random value must not exceed maximum");

    return Distribution(minimum, maximum);
  }

  std::mt19937_64 _engine;
  Distribution _distribution;
};

using InsecureRandomUInt64Generator = InsecureRandomGenerator<uint64_t>;
using InsecureRandomDoubleGenerator = InsecureRandomGenerator<double>;

}  // namespace datadog::impl
