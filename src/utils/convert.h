/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef CONVERT_H_
#define CONVERT_H_

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <stdexcept>
#include <sstream>
#include <string>
#include <locale> // std::locale, std::tolower
#include <limits>
#include <vector>

namespace infomap {

namespace text {

  // Not std::isspace and std::isdigit, which follow the locale of the process
  inline bool isBlank(char c)
  {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
  }

  inline bool isDigit(char c)
  {
    return c >= '0' && c <= '9';
  }

  inline std::string tolower(std::string str)
  {
    const std::locale loc;
    std::transform(str.begin(), str.end(), str.begin(), [&loc](char c) { return std::tolower(c, loc); });
    return str;
  }

  template <typename T>
  inline std::string stringify(const T& x)
  {
    std::ostringstream o;
    if (!(o << x))
      throw std::runtime_error("Can't write a value as text");
    return o.str();
  }

  template <>
  inline std::string stringify(const bool& x)
  {
    return x ? "true" : "false";
  }

  template <typename Container>
  inline std::string stringify(const Container& cont, const std::string& delimiter)
  {
    if (cont.empty())
      return "";
    std::ostringstream o;
    std::copy(cont.begin(), std::prev(cont.end()), std::ostream_iterator<typename Container::value_type>(o, delimiter.c_str()));
    if (!(o << cont.back()))
      throw std::runtime_error("Can't write a list as text");
    return o.str();
  }

  // The parts between the delimiters, without the empty ones
  inline std::vector<std::string> split(const std::string& s, char delim)
  {
    std::vector<std::string> items;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, delim)) {
      if (!item.empty()) {
        items.push_back(item);
      }
    }
    return items;
  }

  // Reads a signed integer or a decimal number that is the whole of `str`, blanks
  // around it aside. A stream stops where the number ends, so without the check of
  // the rest "1,5" and "1abc" were taken as 1, and 1.5 as 1 for an integer.
  //
  // The accepted characters are checked first because standard libraries differ in
  // what else they read as a number (hexadecimal digits, "inf", "nan").
  template <typename T>
  inline bool stringToValue(std::string const& str, T& value)
  {
    if (str.find_first_not_of("0123456789+-.eE \t\r\n\f\v") != std::string::npos)
      return false;

    std::istringstream istream(str);
    istream.imbue(std::locale::classic());
    T parsed {};
    if (!(istream >> parsed))
      return false;

    istream >> std::ws;
    if (!istream.eof())
      return false;

    value = parsed;
    return true;
  }

  // A string value is taken whole. The stream form would stop at the first blank.
  inline bool stringToValue(std::string const& str, std::string& value)
  {
    value = str;
    return !str.empty();
  }

  template <typename T>
  inline bool stringToUnsignedValue(std::string const& str, T& value)
  {
    std::istringstream istream(str);
    istream >> std::ws;
    if (!istream.good() || istream.peek() == '-' || istream.peek() == std::char_traits<char>::eof())
      return false;

    unsigned long long target = 0;
    if (!(istream >> target))
      return false;

    istream >> std::ws;
    if (!istream.eof() || target > std::numeric_limits<T>::max())
      return false;

    value = static_cast<T>(target);
    return true;
  }

  template <>
  inline bool stringToValue(std::string const& str, unsigned int& value)
  {
    return stringToUnsignedValue(str, value);
  }

  template <>
  inline bool stringToValue(std::string const& str, unsigned long& value)
  {
    return stringToUnsignedValue(str, value);
  }

  // Reads the word at or after `position`, and moves `position` past it. False if the rest of the
  // line is blank.
  inline bool readWord(const std::string& line, std::size_t& position, std::string& word)
  {
    while (position < line.size() && isBlank(line[position]))
      ++position;
    const std::size_t start = position;
    while (position < line.size() && !isBlank(line[position]))
      ++position;
    word.assign(line, start, position - start);
    return !word.empty();
  }

  inline std::string firstWord(const std::string& line)
  {
    std::size_t position = 0;
    std::string word;
    readWord(line, position, word);
    return word;
  }

  // Reads the digits at `p` as a number and moves `p` past them. False if there is none, or if the
  // number does not fit. `std::istream >> unsigned` takes "-2" for 4294967294.
  //
  // The bound is checked after every digit, so a long string of digits can not overflow.
  inline bool parseDigits(const char*& p, unsigned int& value)
  {
    if (!isDigit(*p))
      return false;
    unsigned long long result = 0;
    do {
      result = result * 10 + static_cast<unsigned long long>(*p - '0');
      if (result > std::numeric_limits<unsigned int>::max())
        return false;
      ++p;
    } while (isDigit(*p));
    value = static_cast<unsigned int>(result);
    return true;
  }

  // Whether `token` is a non-negative decimal integer that fits an unsigned int, which is then
  // stored in `value`. A '+' may come first. All ids are read by this rule, or by the same one in
  // input::parseUnsigned for the rows of links.
  inline bool parseNonNegativeInteger(const std::string& token, unsigned int& value)
  {
    const char* p = token.c_str();
    if (*p == '+')
      ++p;
    unsigned int number = 0;
    if (!parseDigits(p, number) || p != token.c_str() + token.size())
      return false;
    value = number;
    return true;
  }

  // Whether a line holds nothing but whitespace, so the input readers skip it like an
  // empty line. A blank line in a file with Windows (CRLF) line endings reaches them as
  // "\r", and a line of spaces is just as empty.
  inline bool isBlank(const std::string& line)
  {
    return line.find_first_not_of(" \t\r\n\f\v") == std::string::npos;
  }

  // Defined in convert.cpp with fmt, to keep the heavy fmt header out of this
  // widely-included file. {:.{}g} reproduces std::setprecision(precision) with
  // the default floatfield, {:.{}f} reproduces std::fixed << setprecision(...);
  // both verified byte-for-byte against the previous iostream implementation.
  std::string toPrecision(double value, unsigned int precision = 10, bool fixed = false);

  //! Render a value as an RFC 4180 quoted CSV field: wrapped in quotes, with any quote in
  //! it written twice. Without the doubling a name containing a quote closes the field
  //! early and the row gains a column, which every CSV reader then mis-parses.
  //! As std::quoted(value, '"', '"') writes it, without a stream for each row.
  inline std::string csvQuoted(const std::string& value)
  {
    std::string quoted;
    quoted.reserve(value.size() + 2);
    quoted += '"';
    for (const char c : value) {
      if (c == '"')
        quoted += '"';
      quoted += c;
    }
    quoted += '"';
    return quoted;
  }

} // namespace text

} // namespace infomap

#endif // CONVERT_H_
