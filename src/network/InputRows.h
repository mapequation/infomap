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

#include <cstddef>
#include <cstdint>
#include <istream>
#include <string>

namespace infomap {
namespace input {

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
        if (text::isBlank(m_line) || m_line[0] == '#')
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

} // namespace input
} // namespace infomap

#endif // INPUT_ROWS_H_
