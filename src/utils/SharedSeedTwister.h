/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef SHARED_SEED_TWISTER_H_
#define SHARED_SEED_TWISTER_H_

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <random>
#include <utility>

namespace infomap {

/**
 * The number sequence of std::mt19937, for the many short searches that start from a copy
 * of the same generator. Copies share the first numbers of the seed, which are drawn once.
 * A copy gets a std::mt19937 of its own only when it has used them all, and a search in a
 * small module seldom gets that far. With a std::mt19937 in every copy, a network of very
 * small modules takes an eighth more time.
 */
class SharedSeedTwister {
public:
  using result_type = std::mt19937::result_type;

  explicit SharedSeedTwister(unsigned int seedValue) noexcept : m_seedValue(seedValue) {}

  SharedSeedTwister(const SharedSeedTwister& other)
      : m_seedValue(other.m_seedValue),
        m_next(other.m_next),
        m_start(other.m_start),
        m_own(other.m_own ? std::make_unique<std::mt19937>(*other.m_own) : nullptr) {}

  SharedSeedTwister& operator=(const SharedSeedTwister& other) { return *this = SharedSeedTwister(other); }
  SharedSeedTwister(SharedSeedTwister&&) noexcept = default;
  SharedSeedTwister& operator=(SharedSeedTwister&&) noexcept = default;

  static constexpr result_type min() { return std::mt19937::min(); }
  static constexpr result_type max() { return std::mt19937::max(); }

  void seed(unsigned int seedValue)
  {
    if (seedValue != m_seedValue)
      m_start.reset();
    m_seedValue = seedValue;
    m_own.reset();
    m_next = 0;
  }

  result_type operator()()
  {
    if (m_own)
      return (*m_own)();
    if (!m_start)
      m_start = std::make_shared<const Start>(m_seedValue);
    if (m_next < m_start->numbers.size())
      return m_start->numbers[m_next++];
    m_own = std::make_unique<std::mt19937>(m_start->rest);
    return (*m_own)();
  }

private:
  struct Start {
    explicit Start(unsigned int seedValue) : rest(seedValue)
    {
      std::generate(numbers.begin(), numbers.end(), std::ref(rest));
    }

    std::mt19937 rest; // After the first numbers
    std::array<std::uint32_t, std::mt19937::state_size> numbers;
  };

  unsigned int m_seedValue;
  unsigned int m_next = 0; // of the shared numbers
  std::shared_ptr<const Start> m_start; // Empty until the first draw
  std::unique_ptr<std::mt19937> m_own; // Empty until the shared numbers are used up
};

} // namespace infomap

#endif // SHARED_SEED_TWISTER_H_
