/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef JSON_ROW_WRITER_H_
#define JSON_ROW_WRITER_H_

#include <nlohmann/json.hpp>

#include "JsonText.h"
#include "../utils/format.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <ostream>
#include <string>
#include <vector>

namespace infomap {

// Writes the objects of the long arrays directly as text, in the format that the
// JSON library writes. Building an object of the library for each takes longer than writing it.
class JsonRowWriter {
public:
  explicit JsonRowWriter(std::ostream& outStream) : m_outStream(outStream) {}

  void beginRow()
  {
    m_row += m_firstRow ? "{" : ",{";
    m_firstRow = false;
    m_firstField = true;
  }

  void endRow()
  {
    m_row += '}';
    m_outStream.write(m_row.data(), static_cast<std::streamsize>(m_row.size()));
    m_row.clear();
  }

  void field(const char* key, unsigned int value)
  {
    writeKey(key);
    write(value);
  }

  void field(const char* key, double value)
  {
    writeKey(key);
    if (!std::isfinite(value)) {
      m_row += "null";
      return;
    }
    std::array<char, 64> buffer {};
    m_row.append(buffer.data(), nlohmann::detail::to_chars(buffer.data(), buffer.data() + buffer.size(), value));
  }

  void field(const char* key, const std::string& value)
  {
    writeKey(key);
    const bool isPlain = std::all_of(value.begin(), value.end(), [](char c) { return c >= ' ' && c <= '~' && c != '"' && c != '\\'; });
    if (isPlain)
      m_row.append(1, '"').append(value).append(1, '"');
    else
      m_row += jsonText(value);
  }

  void field(const char* key, const std::vector<unsigned int>& values)
  {
    writeKey(key);
    m_row += '[';
    for (std::size_t i = 0; i < values.size(); ++i) {
      if (i > 0)
        m_row += ',';
      write(values[i]);
    }
    m_row += ']';
  }

  void field(const char* key, const nlohmann::ordered_json& value)
  {
    writeKey(key);
    m_row += jsonText(value);
  }

private:
  void writeKey(const char* key)
  {
    if (!m_firstField)
      m_row += ',';
    m_firstField = false;
    m_row.append(1, '"').append(key).append("\":");
  }

  void write(unsigned int value)
  {
    const fmt::format_int digits(value);
    m_row.append(digits.data(), digits.size());
  }

  std::ostream& m_outStream;
  std::string m_row;
  bool m_firstRow = true;
  bool m_firstField = true;
};

} // namespace infomap

#endif // JSON_ROW_WRITER_H_
