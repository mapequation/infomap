/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef JSON_ROOT_READER_H_
#define JSON_ROOT_READER_H_

#include <cstddef>
#include <istream>
#include <iterator>
#include <vector>

namespace infomap {
namespace input {

  // Reads a JSON document with the contents of every array and object below the root
  // left out, so that the parser only sees the fields of the root itself. What is left
  // out is not checked; the parser does that when it reads the whole document.
  class RootLevelReader {
  public:
    explicit RootLevelReader(std::istream& stream) : m_stream(stream), m_buffer(1U << 16U) {}

    // The next character, or no value (false) at the end of the document.
    bool next(char& c)
    {
      if (m_atOpening) {
        m_atOpening = false;
        return skipToClosing(c);
      }
      if (!get(c))
        return false;
      if (m_inString) {
        if (m_escaped)
          m_escaped = false;
        else if (c == '\\')
          m_escaped = true;
        else if (c == '"')
          m_inString = false;
      } else if (c == '"') {
        m_inString = true;
      } else if (c == '{' || c == '[') {
        m_atOpening = m_inRoot;
        m_inRoot = true;
      }
      return true;
    }

  private:
    bool get(char& c)
    {
      if (m_position == m_size) {
        m_size = static_cast<std::size_t>(m_stream.rdbuf()->sgetn(m_buffer.data(), static_cast<std::streamsize>(m_buffer.size())));
        m_position = 0;
        if (m_size == 0)
          return false;
      }
      c = m_buffer[m_position++];
      return true;
    }

    bool skipToClosing(char& c)
    {
      std::size_t depth = 1;
      while (get(c)) {
        if (c == '"') {
          while (get(c) && c != '"') {
            if (c == '\\')
              get(c);
          }
        } else if (c == '{' || c == '[') {
          ++depth;
        } else if ((c == '}' || c == ']') && --depth == 0) {
          return true;
        }
      }
      return false;
    }

    std::istream& m_stream;
    std::vector<char> m_buffer;
    std::size_t m_position = 0;
    std::size_t m_size = 0;
    bool m_inRoot = false;
    bool m_inString = false;
    bool m_escaped = false;
    bool m_atOpening = false; // of an array or object below the root
  };

  // Lets the parser read from a RootLevelReader. A default-constructed iterator is the end.
  class RootLevelIterator {
  public:
    using iterator_category = std::input_iterator_tag;
    using value_type = char;
    using difference_type = std::ptrdiff_t;
    using pointer = const char*;
    using reference = const char&;

    RootLevelIterator() = default;
    explicit RootLevelIterator(RootLevelReader& reader) : m_reader(&reader) { ++*this; }

    reference operator*() const { return m_char; }
    RootLevelIterator& operator++()
    {
      if (!m_reader->next(m_char))
        m_reader = nullptr;
      return *this;
    }
    bool operator==(const RootLevelIterator& other) const { return m_reader == other.m_reader; }
    bool operator!=(const RootLevelIterator& other) const { return !(*this == other); }

  private:
    RootLevelReader* m_reader = nullptr;
    char m_char = 0;
  };

} // namespace input
} // namespace infomap

#endif // JSON_ROOT_READER_H_
