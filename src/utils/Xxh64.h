/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef XXH64_H_
#define XXH64_H_

#include <cstddef>
#include <cstdint>

namespace infomap {

namespace detail {

  constexpr std::uint64_t prime1 = 11400714785074694791ull;
  constexpr std::uint64_t prime2 = 14029467366897019727ull;
  constexpr std::uint64_t prime3 = 1609587929392839161ull;
  constexpr std::uint64_t prime4 = 9650029242287828579ull;
  constexpr std::uint64_t prime5 = 2870177450012600261ull;

  inline std::uint64_t rotl64(std::uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }

  // Little-endian on every host; compilers fold this into a single load.
  inline std::uint64_t readLE64(const unsigned char* p)
  {
    std::uint64_t v = 0;
    for (int i = 7; i >= 0; --i)
      v = (v << 8) | p[i];
    return v;
  }

  inline std::uint32_t readLE32(const unsigned char* p)
  {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) | (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
  }

  inline std::uint64_t round(std::uint64_t acc, std::uint64_t input)
  {
    acc += input * prime2;
    acc = rotl64(acc, 31);
    return acc * prime1;
  }

  inline std::uint64_t mergeRound(std::uint64_t acc, std::uint64_t val)
  {
    acc ^= round(0, val);
    return acc * prime1 + prime4;
  }

} // namespace detail

// XXH64 (seed 0), the 64-bit xxHash: https://github.com/Cyan4973/xxHash
// It consumes the input eight bytes at a time in four independent lanes, where
// byte-at-a-time FNV-1a cost about 7.5 instructions per input byte. The
// value is the one `xxhsum -H64` prints for the same file.
class Xxh64 {
public:
  static constexpr std::size_t stripeSize = 32;

  // Whole stripes only; the caller passes any remainder to finish().
  void stripes(const unsigned char* p, std::size_t size)
  {
    for (const auto* end = p + size; p != end; p += stripeSize) {
      m_v1 = detail::round(m_v1, detail::readLE64(p));
      m_v2 = detail::round(m_v2, detail::readLE64(p + 8));
      m_v3 = detail::round(m_v3, detail::readLE64(p + 16));
      m_v4 = detail::round(m_v4, detail::readLE64(p + 24));
    }
    m_length += size;
  }

  std::uint64_t finish(const unsigned char* p, std::size_t size) const
  {
    std::uint64_t h;
    if (m_length >= stripeSize) {
      h = detail::rotl64(m_v1, 1) + detail::rotl64(m_v2, 7) + detail::rotl64(m_v3, 12) + detail::rotl64(m_v4, 18);
      h = detail::mergeRound(h, m_v1);
      h = detail::mergeRound(h, m_v2);
      h = detail::mergeRound(h, m_v3);
      h = detail::mergeRound(h, m_v4);
    } else {
      h = detail::prime5;
    }
    h += m_length + size;

    for (; size >= 8; p += 8, size -= 8)
      h = detail::rotl64(h ^ detail::round(0, detail::readLE64(p)), 27) * detail::prime1 + detail::prime4;
    if (size >= 4) {
      h = detail::rotl64(h ^ (detail::readLE32(p) * detail::prime1), 23) * detail::prime2 + detail::prime3;
      p += 4;
      size -= 4;
    }
    for (; size > 0; ++p, --size)
      h = detail::rotl64(h ^ (*p * detail::prime5), 11) * detail::prime1;

    h ^= h >> 33;
    h *= detail::prime2;
    h ^= h >> 29;
    h *= detail::prime3;
    h ^= h >> 32;
    return h;
  }

private:
  std::uint64_t m_v1 = detail::prime1 + detail::prime2;
  std::uint64_t m_v2 = detail::prime2;
  std::uint64_t m_v3 = 0;
  std::uint64_t m_v4 = 0 - detail::prime1;
  std::uint64_t m_length = 0;
};

} // namespace infomap

#endif // XXH64_H_
