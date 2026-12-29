/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INFOMATH_H_
#define INFOMATH_H_

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#if defined(__GNUC__) || defined(__clang__)
#define INFOMAP_HOT __attribute__((hot))
#define INFOMAP_ALWAYS_INLINE __attribute__((always_inline))
#define INFOMAP_LIKELY(x) __builtin_expect(!!(x), 1)
#define INFOMAP_UNLIKELY(x) __builtin_expect(!!(x), 0)
// GCC takes a function that only prefetches for one without effects and drops its calls,
// so such a function has to be INFOMAP_ALWAYS_INLINE.
#define INFOMAP_PREFETCH(address) __builtin_prefetch(address)
#else
#define INFOMAP_HOT
#define INFOMAP_ALWAYS_INLINE
#define INFOMAP_LIKELY(x) (x)
#define INFOMAP_UNLIKELY(x) (x)
#define INFOMAP_PREFETCH(address) static_cast<void>(address)
#endif

namespace infomap {
namespace infomath {

  using std::log2;

  INFOMAP_HOT INFOMAP_ALWAYS_INLINE inline double plogp(double p)
  {
    return INFOMAP_LIKELY(p > 0.0) ? p * log2(p) : 0.0;
  }

  // The number of zero bits below the lowest one that is set. Some bit has to be set.
  inline unsigned int lowestBit(std::uint64_t bits) noexcept
  {
#if defined(__GNUC__) || defined(__clang__)
    return static_cast<unsigned int>(__builtin_ctzll(bits));
#else
    unsigned int position = 0;
    while ((bits & 0xFF) == 0) {
      bits >>= 8;
      position += 8;
    }
    while ((bits & 1) == 0) {
      bits >>= 1;
      ++position;
    }
    return position;
#endif
  }

  // Two doubles that are computed with together, in one register where the target has one of
  // that size: SSE2, which all x86-64 has, and Neon.
#if defined(__GNUC__) || defined(__clang__)
  typedef double DoublePair __attribute__((vector_size(16)));
#else
  struct DoublePair {
    double values[2];
    double operator[](int i) const { return values[i]; }
  };
  inline DoublePair operator+(DoublePair a, DoublePair b) { return { { a[0] + b[0], a[1] + b[1] } }; }
  inline DoublePair operator-(DoublePair a, DoublePair b) { return { { a[0] - b[0], a[1] - b[1] } }; }
  inline DoublePair operator*(DoublePair a, DoublePair b) { return { { a[0] * b[0], a[1] * b[1] } }; }
  inline DoublePair operator/(DoublePair a, DoublePair b) { return { { a[0] / b[0], a[1] / b[1] } }; }
  inline DoublePair operator*(double a, DoublePair b) { return { { a * b[0], a * b[1] } }; }
#endif

  // The divisor of a bound below. Alone, it is above zero, as the bound is only taken where it
  // holds. One of a pair can belong to a flow without a bound, so that must not be zero: the
  // least divisor where the bound holds, for x > 1e-12, is 2e-24.
  INFOMAP_ALWAYS_INLINE inline double nonZeroDivisor(double divisor) { return divisor; }
  INFOMAP_ALWAYS_INLINE inline DoublePair nonZeroDivisor(DoublePair divisor)
  {
#if defined(__GNUC__) || defined(__clang__)
    const DoublePair least { 1e-24, 1e-24 };
    return divisor > least ? divisor : least;
#else
    return { { divisor[0] > 1e-24 ? divisor[0] : 1e-24, divisor[1] > 1e-24 ? divisor[1] : 1e-24 } };
#endif
  }

  // Bounds of plogp(x + h) - plogp(x) from plogp(x) without a logarithm, for x > 0 and
  // x + h >= 0. With u = h / x,
  //   plogp(x + h) - plogp(x) = h log2(x) + (x + h) log2(1 + u),
  // and ln(1 + u) <= u (6 + u) / (6 + 4u) for u > -1: the difference is zero at u = 0, and its
  // derivative, -4u^3 / ((1 + u) (6 + 4u)^2), has the opposite sign of u. The same bound of
  // -ln(1 + u) = ln(1 - u / (1 + u)) gives ln(1 + u) >= u (6 + 5u) / ((1 + u) (6 + 2u)).
  // The gap is of the order h^4 / x^3. T is double, or DoublePair for two bounds at once.
  template <typename T>
  INFOMAP_HOT INFOMAP_ALWAYS_INLINE inline T plogpGrowthUpperBound(T x, T plogpX, T h)
  {
    constexpr double log2e = 1.4426950408889634;
    const T divisor = 6.0 * x + 4.0 * h;
    return h * (plogpX * divisor + log2e * (x + h) * (6.0 * x + h)) / nonZeroDivisor(x * divisor);
  }

  template <typename T>
  INFOMAP_HOT INFOMAP_ALWAYS_INLINE inline T plogpGrowthLowerBound(T x, T plogpX, T h)
  {
    constexpr double log2e = 1.4426950408889634;
    const T divisor = 6.0 * x + 2.0 * h;
    return h * (plogpX * divisor + log2e * x * (6.0 * x + 5.0 * h)) / nonZeroDivisor(x * divisor);
  }

  // Bounds of log2(x) for x > 0 that only read its bits. With x = 2^e m and 1 <= m < 2, log2(m)
  // lies between m - 1 and m - 1 + 0.08608, and the bits of x, as an integer, are
  // e + 1023 + m - 1 in units of 2^-52.
  INFOMAP_ALWAYS_INLINE inline double log2LowerBound(double x)
  {
    constexpr double unit = 1.0 / 4503599627370496.0; // 2^-52
    std::int64_t bits = 0;
    std::memcpy(&bits, &x, sizeof(bits));
    return static_cast<double>(bits) * unit - 1023.0;
  }

  INFOMAP_ALWAYS_INLINE inline double log2UpperBound(double x) { return log2LowerBound(x) + 0.08608; }

  inline bool isEqual(double a, double b, double tol = 1e-8)
  {
    return std::abs(a - b) <= tol;
  }

  /**
   * Tsallis entropy S_q of a uniform probability distribution of length n
   */
  inline double tsallisEntropyUniform(double n, double q = 1)
  {
    if (isEqual(q, 1)) {
      return std::log2(n);
    }
    return 1 / (q - 1) * (1 - pow(n, (1 - q))) / std::log(2);
  }

  /**
   * Interpolate from linear (q = 0) to log (q = 1)
   * linlog(k, 0) = k
   * linlog(k, 1) = log2(k)
   *
   * The Tsallis entropy of a uniform distribution already interpolates between
   * (k - 1) / ln2 and log2(k), so two corrections rescale it onto the endpoints
   * above. Both are written in a shape variable s(q) with s(0) = 0 and s(1) = 1,
   * and both are held constant for q > 1. Any such s reproduces the endpoints,
   * but only one with s'(1) = 0 joins the constant branch with a matching
   * derivative, so s(q) = q(2 - q) keeps linlog continuously differentiable in q
   * at q = 1 where the linear s(q) = q leaves a kink.
   */
  inline double linlog(double k, double q = 1)
  {
    double shape = q <= 1 ? q * (2 - q) : 1;
    double baseCorrection = (1 - shape) * std::log(2) + shape;
    double offsetCorrection = 1 - shape;
    return tsallisEntropyUniform(k, q) * baseCorrection + offsetCorrection;
  }

} // namespace infomath
} // namespace infomap

#endif // INFOMATH_H_
