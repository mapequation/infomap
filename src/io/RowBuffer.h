/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/
#ifndef ROW_BUFFER_H_
#define ROW_BUFFER_H_

#include "../utils/format.h"

#include <cstddef>
#include <iterator>
#include <ostream>
#include <string>
#include <vector>

namespace infomap {

// Collects the rows of a text file and writes them to the stream in large pieces.
// Numbers look as the stream writes them with a precision of six digits, but without
// its cost for each value. Call flush() after the last row and before anything else is
// written to the stream: the destructor does not write, as it may run for an exception.
class RowBuffer {
public:
  explicit RowBuffer(std::ostream& outStream) : m_outStream(outStream) {}

  RowBuffer& operator<<(char value)
  {
    m_rows.push_back(value);
    return flushIfFull();
  }

  RowBuffer& operator<<(const char* value) { return append(fmt::string_view(value)); }

  RowBuffer& operator<<(const std::string& value) { return append(fmt::string_view(value.data(), value.size())); }

  RowBuffer& operator<<(unsigned int value)
  {
    const fmt::format_int digits(value);
    return append(fmt::string_view(digits.data(), digits.size()));
  }

  RowBuffer& operator<<(double value)
  {
    fmt::format_to(std::back_inserter(m_rows), FMT_STRING("{:g}"), value);
    return *this;
  }

  // The path as 1:2:3
  RowBuffer& operator<<(const std::vector<unsigned int>& path)
  {
    for (std::size_t i = 0; i < path.size(); ++i) {
      if (i > 0)
        *this << ':';
      *this << path[i];
    }
    return *this;
  }

  void flush()
  {
    m_outStream.write(m_rows.data(), static_cast<std::streamsize>(m_rows.size()));
    m_rows.clear();
  }

private:
  RowBuffer& append(fmt::string_view text)
  {
    m_rows.append(text.data(), text.data() + text.size());
    return flushIfFull();
  }

  RowBuffer& flushIfFull()
  {
    if (m_rows.size() >= maxSize)
      flush();
    return *this;
  }

  static constexpr std::size_t maxSize = 1u << 16;
  std::ostream& m_outStream;
  fmt::memory_buffer m_rows;
};

} // namespace infomap

#endif // ROW_BUFFER_H_
