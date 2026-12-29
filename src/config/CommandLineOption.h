/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef COMMAND_LINE_OPTION_H_
#define COMMAND_LINE_OPTION_H_

#include "../utils/convert.h"

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <cstdint>
#include <utility>
#include <vector>

namespace infomap {

// The kinds of value that an option takes
enum class ArgType : std::uint8_t {
  none,
  integer,
  number,
  string,
  path,
  probability,
  option,
  list
};

// As the help shows it. Empty for none.
const char* argTypeName(ArgType type);
char argTypeLetter(ArgType type);

// The parts of the help
enum class OptionGroup : std::uint8_t {
  About,
  Input,
  Algorithm,
  Accuracy,
  Output
};

const char* optionGroupName(OptionGroup group);

// What an option is called and what the help tells about it
struct OptionInfo {
  char shortName = '\0'; // Or none
  std::string longName;
  std::string description;
  ArgType argumentType = ArgType::none; // Of the value that it takes
  OptionGroup group = OptionGroup::About;
  bool isAdvanced = false;
  bool hidden = false;
  bool requireArgument = false;
  bool incrementalArgument = false; // Counts how many times it is given
  std::vector<std::string> choices;
};

/**
 * An option of the command line. Those below write its value to the setting that it stands for.
 */
struct Option : OptionInfo {
  explicit Option(OptionInfo info) : OptionInfo(std::move(info)) {}
  virtual ~Option() = default;

  Option(const Option&) = delete;
  Option& operator=(const Option&) = delete;

  // Give an option that takes a value this one. Returns false if the option can not have it.
  virtual bool parse(const std::string& value) = 0;

  // Switch an option that takes no value on, or off with --no- before its name
  virtual void set(bool value) = 0;

  virtual std::string value() const = 0;

  // The value, for the help to show as the default
  virtual std::string numericValue() const { return ""; }

  bool used = false;
  bool negated = false;
};

class FlagOption : public Option {
public:
  FlagOption(bool& target, OptionInfo info) : Option(std::move(info)), m_target(target) {}

  bool parse(const std::string&) override { return false; }

  void set(bool value) override
  {
    used = true;
    negated = !value;
    m_target = value;
  }

  std::string value() const override { return text::stringify(m_target); }

private:
  bool& m_target;
};

class CounterOption : public Option {
public:
  CounterOption(unsigned int& target, OptionInfo info) : Option(std::move(info)), m_target(target) { incrementalArgument = true; }

  bool parse(const std::string&) override { return false; }

  void set(bool value) override
  {
    used = true;
    negated = !value;
    if (value)
      ++m_target;
    else if (m_target > 0)
      --m_target;
  }

  std::string value() const override { return text::stringify(m_target); }

private:
  unsigned int& m_target;
};

template <typename T>
class ValueOption : public Option {
public:
  ValueOption(T& target, OptionInfo info) : Option(std::move(info)), m_target(target) { requireArgument = true; }

  bool parse(const std::string& value) override
  {
    used = true;
    return text::stringToValue(value, m_target);
  }

  void set(bool) override { used = true; }

  std::string value() const override { return text::stringify(m_target); }
  std::string numericValue() const override { return std::is_arithmetic<T>::value ? value() : ""; }

protected:
  T& m_target;
};

template <typename T>
class BoundedOption : public ValueOption<T> {
public:
  BoundedOption(T& target, OptionInfo info, const T& min) : ValueOption<T>(target, std::move(info)), m_min(min) {}
  BoundedOption(T& target, OptionInfo info, const T& min, const T& max) : ValueOption<T>(target, std::move(info)), m_min(min), m_max(max), m_haveMax(true) {}

  bool parse(const std::string& value) override
  {
    const T& target = this->m_target;
    return ValueOption<T>::parse(value) && !(target < m_min) && !(m_haveMax && target > m_max);
  }

private:
  T m_min;
  T m_max {};
  bool m_haveMax = false;
};

using Options = std::deque<std::unique_ptr<Option>>;

/**
 * An argument that is known by its position and not by a name, as the network file is.
 */
struct PositionalArgument {
  std::string name;
  std::string description;
  bool isList = false; // Takes any number of arguments, also none
  std::function<void(const std::string&)> store;
};

} // namespace infomap

#endif // COMMAND_LINE_OPTION_H_
