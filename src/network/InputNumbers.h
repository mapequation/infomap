/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INPUT_NUMBERS_H_
#define INPUT_NUMBERS_H_

#include "../utils/convert.h"
#include "../utils/format.h"

#include <cfloat>
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>

namespace infomap {
namespace input {

  // Each reads from `p`, and on success moves it past what was read. In the header, as they are
  // called for every link of a file.

  inline void skipWhitespace(const char*& p)
  {
    while (io::isBlank(*p)) {
      ++p;
    }
  }

  inline bool parseUnsigned(const char*& p, unsigned int& value)
  {
    skipWhitespace(p);
    if (*p == '+') {
      ++p;
    }
    if (!io::isDigit(*p)) {
      return false;
    }

    unsigned long long result = 0;
    const unsigned long long maxValue = std::numeric_limits<unsigned int>::max();
    do {
      result = result * 10 + static_cast<unsigned long long>(*p - '0');
      if (result > maxValue) {
        return false;
      }
      ++p;
    } while (io::isDigit(*p));

    value = static_cast<unsigned int>(result);
    return true;
  }

  // True if the text at `p` is `word`, in any case; `p` is then moved past it.
  inline bool skipWord(const char*& p, const char* word)
  {
    const char* q = p;
    for (; *word != '\0'; ++word, ++q) {
      if ((*q | 0x20) != *word)
        return false;
    }
    p = q;
    return true;
  }

  // Reads a number the same way under every locale and on every platform:
  //
  //   [+-] digits [. digits] [(e|E) [+-] digits]     with a digit before or after the point
  //   [+-] (inf | infinity | nan)                    in any case
  //
  // strtod is not used: it follows the locale of the process, and a program that
  // embeds Infomap may have set one that writes decimals with a comma, where
  // strtod stops at the point and reads "2.5e-3" as 2.
  //
  // The number ends where the grammar ends, so text glued to it is left for the
  // caller. With at most 15 digits the digits form an exact double, and so does
  // 10^k for k <= 22, so one multiplication or division is correctly rounded: the
  // result is the double strtod gives (Clinger's fast path). Longer numbers, and
  // any platform that may evaluate doubles in extended precision, go through a
  // stream in the classic locale, which is correctly rounded too but slow.
  inline bool parseOptionalDouble(const char*& p, double& value)
  {
    skipWhitespace(p);
    if (*p == '\0' || *p == '#') {
      return false;
    }

    const char* q = p;
    const bool negative = *q == '-';
    if (*q == '-' || *q == '+') {
      ++q;
    }
    if (q[0] == '0' && (q[1] == 'x' || q[1] == 'X'))
      throw std::runtime_error(fmt::format(FMT_STRING("Can't read the number at '{}': hexadecimal numbers are not supported."), p));

    unsigned long long digits = 0;
    int numDigits = 0;
    int numFractionDigits = 0;
    for (; io::isDigit(*q); ++q, ++numDigits) {
      if (numDigits < 18)
        digits = digits * 10 + static_cast<unsigned long long>(*q - '0');
    }
    if (*q == '.' && (numDigits > 0 || io::isDigit(q[1]))) {
      ++q;
      for (; io::isDigit(*q); ++q, ++numDigits, ++numFractionDigits) {
        if (numDigits < 18)
          digits = digits * 10 + static_cast<unsigned long long>(*q - '0');
      }
    }
    if (numDigits == 0) {
      if (skipWord(q, "infinity") || skipWord(q, "inf")) {
        value = negative ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
      } else if (skipWord(q, "nan")) {
        value = std::numeric_limits<double>::quiet_NaN();
      } else {
        return false;
      }
      p = q;
      return true;
    }

    int exponent = 0;
    if (*q == 'e' || *q == 'E') {
      const char* e = q + 1;
      const bool negativeExponent = *e == '-';
      if (*e == '-' || *e == '+') {
        ++e;
      }
      if (io::isDigit(*e)) {
        for (; io::isDigit(*e); ++e) {
          if (exponent < 100000)
            exponent = exponent * 10 + (*e - '0');
        }
        if (negativeExponent)
          exponent = -exponent;
        q = e;
      }
    }

#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0
    static const double powersOfTen[] = { 1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };
    const int power = exponent - numFractionDigits;
    if (numDigits <= 15 && power >= -22 && power <= 22) {
      const double magnitude = power < 0 ? static_cast<double>(digits) / powersOfTen[-power] : static_cast<double>(digits) * powersOfTen[power];
      value = negative ? -magnitude : magnitude;
      p = q;
      return true;
    }
#endif

    std::istringstream number(std::string(p, q));
    number.imbue(std::locale::classic());
    double parsed = 0.0;
    number >> parsed;
    // The text is a well-formed number, so a failure says it is out of range: the
    // stream then leaves the largest double for one too large, and zero or the
    // nearest tiny double for one too small.
    if (number.fail() && std::abs(parsed) >= std::numeric_limits<double>::max())
      parsed = negative ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
    value = parsed;
    p = q;
    return true;
  }

  inline bool endsNumber(char c)
  {
    return c == '\0' || c == '#' || io::isBlank(c);
  }

} // namespace input
} // namespace infomap

#endif // INPUT_NUMBERS_H_
