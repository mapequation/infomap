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
    while (text::isBlank(*p)) {
      ++p;
    }
  }

  inline bool parseUnsigned(const char*& p, unsigned int& value)
  {
    skipWhitespace(p);
    if (*p == '+') {
      ++p;
    }
    if (!text::isDigit(*p)) {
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
    } while (text::isDigit(*p));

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

  // The parts of a number: digits * 10^(exponent - numFractionDigits)
  struct Decimal {
    unsigned long long digits = 0; // The first 18, which always fit
    int numDigits = 0;
    int numFractionDigits = 0;
    int exponent = 0;
  };

  inline void readDigits(const char*& p, Decimal& number)
  {
    for (; text::isDigit(*p); ++p, ++number.numDigits) {
      if (number.numDigits < 18)
        number.digits = number.digits * 10 + static_cast<unsigned long long>(*p - '0');
    }
  }

  // digits [. digits], with a digit before or after the point
  inline void readMantissa(const char*& p, Decimal& number)
  {
    readDigits(p, number);
    if (*p == '.' && (number.numDigits > 0 || text::isDigit(p[1]))) {
      const int numIntegerDigits = number.numDigits;
      ++p;
      readDigits(p, number);
      number.numFractionDigits = number.numDigits - numIntegerDigits;
    }
  }

  // (e|E) [+-] digits. Without the digits, the 'e' is not a part of the number.
  inline void readExponent(const char*& p, Decimal& number)
  {
    if (*p != 'e' && *p != 'E')
      return;
    const char* q = p + 1;
    const bool negative = *q == '-';
    if (*q == '-' || *q == '+')
      ++q;
    if (!text::isDigit(*q))
      return;
    int exponent = 0;
    for (; text::isDigit(*q); ++q) {
      if (exponent < 100000) // Far out of range already
        exponent = exponent * 10 + (*q - '0');
    }
    number.exponent = negative ? -exponent : exponent;
    p = q;
  }

  // At most 15 digits form an exact double, and so does 10^k for k <= 22. One multiplication or
  // division of them is rounded correctly, so the result is the double nearest to the number
  // (Clinger's fast path). Not where doubles may be evaluated in extended precision.
  inline bool toDoubleExactly(const Decimal& number, double& magnitude)
  {
#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0
    static const double powersOfTen[] = { 1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };
    const int power = number.exponent - number.numFractionDigits;
    if (number.numDigits > 15 || power < -22 || power > 22)
      return false;
    const auto digits = static_cast<double>(number.digits);
    magnitude = power < 0 ? digits / powersOfTen[-power] : digits * powersOfTen[power];
    return true;
#else
    (void)number;
    (void)magnitude;
    return false;
#endif
  }

  // Any number that follows the grammar, also rounded correctly but slow
  inline double toDoubleByStream(const std::string& number)
  {
    std::istringstream stream(number);
    stream.imbue(std::locale::classic());
    double value = 0.0;
    stream >> value;
    // It fails for a number out of range, and leaves the largest double for one too large, and
    // zero or the nearest tiny double for one too small.
    if (stream.fail() && std::abs(value) >= std::numeric_limits<double>::max())
      return std::copysign(std::numeric_limits<double>::infinity(), value);
    return value;
  }

  // inf, infinity or nan, in any case
  inline bool readNonFinite(const char*& p, bool negative, double& value)
  {
    if (skipWord(p, "infinity") || skipWord(p, "inf")) {
      value = negative ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
      return true;
    }
    if (skipWord(p, "nan")) {
      value = std::numeric_limits<double>::quiet_NaN();
      return true;
    }
    return false;
  }

  // Reads a number, if there is one before the end of the line or a comment:
  //
  //   [+-] digits [. digits] [(e|E) [+-] digits]     with a digit before or after the point
  //   [+-] (inf | infinity | nan)                    in any case
  //
  // Text after it is left for the caller, also without a blank between.
  //
  // Not strtod, which follows the locale of the process. A program that embeds Infomap may have
  // set one with decimal commas, where strtod reads "2.5e-3" as 2.
  inline bool parseOptionalDouble(const char*& p, double& value)
  {
    skipWhitespace(p);
    const char* q = p;
    const bool negative = *q == '-';
    if (*q == '-' || *q == '+')
      ++q;
    if (q[0] == '0' && (q[1] == 'x' || q[1] == 'X'))
      throw std::runtime_error(fmt::format(FMT_STRING("Can't read the number at '{}': hexadecimal numbers are not supported."), p));

    Decimal number;
    readMantissa(q, number);
    if (number.numDigits == 0) {
      if (!readNonFinite(q, negative, value))
        return false;
    } else {
      readExponent(q, number);
      double magnitude = 0.0;
      if (toDoubleExactly(number, magnitude))
        value = negative ? -magnitude : magnitude;
      else
        value = toDoubleByStream(std::string(p, q));
    }
    p = q;
    return true;
  }

  inline bool endsNumber(char c)
  {
    return c == '\0' || c == '#' || text::isBlank(c);
  }

} // namespace input
} // namespace infomap

#endif // INPUT_NUMBERS_H_
