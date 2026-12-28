/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef SHARED_SEED_TWISTER_H_
#define SHARED_SEED_TWISTER_H_

#include <array>
#include <cstdint>
#include <memory>
#include <random>
#include <utility>

namespace infomap {

/**
 * The number sequence of std::mt19937, for the many short searches that start from a copy
 * of the same generator. Copies share the first 624 numbers of the seed, which are worked
 * out at the first draw. A copy gets a state of its own only when it has drawn them all,
 * and a search in a small module seldom gets that far. With std::mt19937, a network of very
 * small modules takes an eighth more time.
 */
class SharedSeedTwister {
public:
  using result_type = std::mt19937::result_type;

  explicit SharedSeedTwister(unsigned int seedValue) noexcept : m_seedValue(seedValue) {}

  SharedSeedTwister(const SharedSeedTwister& other)
      : m_seedValue(other.m_seedValue),
        m_index(other.m_index),
        m_first(other.m_first),
        m_own(other.m_own ? std::make_unique<State>(*other.m_own) : nullptr) {}

  // The generator moved from starts over from its seed
  SharedSeedTwister(SharedSeedTwister&& other) noexcept : SharedSeedTwister(other.m_seedValue) { swap(other); }

  SharedSeedTwister& operator=(SharedSeedTwister other) noexcept
  {
    swap(other);
    return *this;
  }

  static constexpr result_type min() { return std::mt19937::min(); }
  static constexpr result_type max() { return std::mt19937::max(); }

  void seed(unsigned int seedValue)
  {
    if (seedValue != m_seedValue)
      m_first.reset();
    m_seedValue = seedValue;
    m_own.reset();
    m_index = m_first ? 0 : size;
  }

  result_type operator()()
  {
    if (m_index == size)
      refill();
    std::uint32_t y = (m_own ? *m_own : *m_first)[m_index++];
    y ^= y >> 11;
    y ^= (y << 7) & 0x9d2c5680u;
    y ^= (y << 15) & 0xefc60000u;
    return y ^ (y >> 18);
  }

private:
  static constexpr unsigned int size = 624;
  static constexpr unsigned int shift = 397;
  using State = std::array<std::uint32_t, size>;

  void swap(SharedSeedTwister& other) noexcept
  {
    std::swap(m_seedValue, other.m_seedValue);
    std::swap(m_index, other.m_index);
    m_first.swap(other.m_first);
    m_own.swap(other.m_own);
  }

  void refill()
  {
    if (!m_first) {
      m_first = firstState(m_seedValue);
    } else {
      if (!m_own)
        m_own = std::make_unique<State>(*m_first);
      twist(*m_own);
    }
    m_index = 0;
  }

  static std::shared_ptr<const State> firstState(unsigned int seedValue)
  {
    auto first = std::make_shared<State>();
    auto& x = *first;
    x[0] = seedValue;
    for (unsigned int i = 1; i < size; ++i)
      x[i] = 1812433253u * (x[i - 1] ^ (x[i - 1] >> 30)) + i;
    twist(x);
    return first;
  }

  static std::uint32_t next(std::uint32_t shifted, std::uint32_t high, std::uint32_t low)
  {
    const std::uint32_t y = (high & 0x80000000u) | (low & 0x7fffffffu);
    return shifted ^ (y >> 1) ^ ((0u - (y & 1u)) & 0x9908b0dfu);
  }

  static void twist(State& x)
  {
    unsigned int i = 0;
    for (; i < size - shift; ++i)
      x[i] = next(x[i + shift], x[i], x[i + 1]);
    for (; i < size - 1; ++i)
      x[i] = next(x[i + shift - size], x[i], x[i + 1]);
    x[size - 1] = next(x[shift - 1], x[size - 1], x[0]);
  }

  unsigned int m_seedValue = 0;
  unsigned int m_index = size; // of the next number, size when a state has to be worked out
  std::shared_ptr<const State> m_first; // empty until the first draw
  std::unique_ptr<State> m_own; // empty as long as the next number is one of the first
};

} // namespace infomap

#endif // SHARED_SEED_TWISTER_H_
