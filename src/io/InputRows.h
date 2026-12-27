/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INPUT_ROWS_H_
#define INPUT_ROWS_H_

#include "../utils/convert.h"
#include "../utils/format.h"

#include <cfloat>
#include <cmath>
#include <cstdint>
#include <istream>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>

namespace infomap {
namespace input {
  namespace detail {

    // The rows of a text file, the same way in every reader: blank lines and lines that
    // start with '#' are skipped, and a line that starts with '*' is a heading.
    //
    //   RowReader rows(file);
    //   while (rows.next())
    //     read(rows.line());
    //   return rows.heading();
    class RowReader {
    public:
      enum class Headings : std::uint8_t {
        stop, // a heading ends the rows, and heading() is then that line
        skip,
      };

      explicit RowReader(std::istream& file, Headings headings = Headings::stop) : m_file(file), m_headings(headings) {}

      // Moves to the next row and says whether there is one.
      bool next()
      {
        while (!std::getline(m_file, m_line).fail()) {
          ++m_lineNumber;
          if (io::isBlank(m_line) || m_line[0] == '#')
            continue;
          if (m_line[0] != '*')
            return true;
          if (m_headings == Headings::stop) {
            m_atHeading = true;
            return false;
          }
        }
        return false;
      }

      const std::string& line() const noexcept { return m_line; }

      // 1 for the first line read, with the skipped lines counted
      unsigned int lineNumber() const noexcept { return m_lineNumber; }

      // The heading that ended the rows, empty at the end of the file.
      std::string heading() const { return m_atHeading ? m_line : std::string(); }

    private:
      std::istream& m_file;
      Headings m_headings;
      std::string m_line;
      unsigned int m_lineNumber = 0;
      bool m_atHeading = false;
    };

    // Reads the name between the first quote at or after `from` and the last quote of the
    // line, so a name can hold quotes. Returns the text after it, or nullptr if the line
    // has no quoted name.
    inline const char* readQuotedName(const std::string& line, std::size_t from, std::string& name)
    {
      const auto start = line.find_first_of('"', from);
      const auto end = line.find_last_of('"');
      if (start == std::string::npos || start >= end)
        return nullptr;
      name = line.substr(start + 1, end - start - 1);
      return line.c_str() + end + 1;
    }

    inline bool isInputWhitespace(char c)
    {
      return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
    }

    inline bool isDigit(char c)
    {
      return c >= '0' && c <= '9';
    }

    inline void skipWhitespace(const char*& p)
    {
      while (isInputWhitespace(*p)) {
        ++p;
      }
    }

    inline bool parseUnsigned(const char*& p, unsigned int& value)
    {
      skipWhitespace(p);
      if (*p == '+') {
        ++p;
      }
      if (!isDigit(*p)) {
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
      } while (isDigit(*p));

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
      for (; isDigit(*q); ++q, ++numDigits) {
        if (numDigits < 18)
          digits = digits * 10 + static_cast<unsigned long long>(*q - '0');
      }
      if (*q == '.' && (numDigits > 0 || isDigit(q[1]))) {
        ++q;
        for (; isDigit(*q); ++q, ++numDigits, ++numFractionDigits) {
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
        if (isDigit(*e)) {
          for (; isDigit(*e); ++e) {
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
      return c == '\0' || c == '#' || isInputWhitespace(c);
    }

  } // namespace detail
} // namespace input
} // namespace infomap

#endif // INPUT_ROWS_H_
