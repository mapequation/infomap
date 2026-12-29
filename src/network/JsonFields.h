/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef JSON_FIELDS_H_
#define JSON_FIELDS_H_

#include "../utils/format.h"

#include <iterator>
#include <algorithm>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

namespace infomap {
namespace input {

  // The type of a JSON value, named as in the error messages.
  enum class ValueType : std::uint8_t { Null,
                                        Boolean,
                                        Number,
                                        String,
                                        Array,
                                        Object };

  inline const char* describe(ValueType type)
  {
    switch (type) {
    case ValueType::Null:
      return "null";
    case ValueType::Boolean:
      return "a boolean";
    case ValueType::Number:
      return "a number";
    case ValueType::String:
      return "a string";
    case ValueType::Array:
      return "an array";
    case ValueType::Object:
      return "an object";
    }
    return "an unknown value";
  }

  // A field that the format knows, and the type it must have. Others may hold anything.
  template <typename Field>
  struct FieldType {
    const char* name;
    Field field;
    ValueType type;
  };

  // Null if the name is not of one of the fields
  template <typename Field, std::size_t N>
  const FieldType<Field>* findField(const FieldType<Field> (&fields)[N], const std::string& name)
  {
    const auto* field = std::find_if(std::begin(fields), std::end(fields), [&name](const FieldType<Field>& f) { return name == f.name; });
    return field != std::end(fields) ? field : nullptr;
  }

  // Integer coercion (RFC): integral-valued doubles are accepted, non-integral
  // values are rejected, ids are bounded by unsigned int (uint32) max.
  inline bool coerceUnsigned(double value, unsigned int& out)
  {
    if (std::floor(value) != value)
      return false;
    if (value < 0.0)
      return false;
    if (value > static_cast<double>(std::numeric_limits<unsigned int>::max()))
      return false;
    out = static_cast<unsigned int>(value);
    return true;
  }

  inline bool coerceUnsigned(std::int64_t value, unsigned int& out)
  {
    if (value < 0)
      return false;
    if (static_cast<std::uint64_t>(value) > std::numeric_limits<unsigned int>::max())
      return false;
    out = static_cast<unsigned int>(value);
    return true;
  }

  inline bool coerceUnsigned(std::uint64_t value, unsigned int& out)
  {
    if (value > std::numeric_limits<unsigned int>::max())
      return false;
    out = static_cast<unsigned int>(value);
    return true;
  }

  [[noreturn]] inline void throwJsonSyntaxError(std::size_t position, const std::string& lastToken, const nlohmann::json::exception& error)
  {
    throw std::runtime_error(fmt::format(FMT_STRING("JSON parse error at byte {} (near '{}'): {}"), position, lastToken, error.what()));
  }

} // namespace input
} // namespace infomap

#endif // JSON_FIELDS_H_
