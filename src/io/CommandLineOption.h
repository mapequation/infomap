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
#include <memory>
#include <ostream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace infomap {

// The kinds of value that an option takes, as the help shows them
struct ArgType {
  static const std::string integer;
  static const std::string number;
  static const std::string string;
  static const std::string path;
  static const std::string probability;
  static const std::string option;
  static const std::string list;
  static const std::unordered_map<std::string, char> toShort;
};

/**
 * An option of the command line. This one only tells whether it was used, and those below also
 * write its value to the setting that it stands for.
 */
struct Option {
  Option(char shortName_, std::string longName_, std::string desc, std::string group_, bool isAdvanced_, bool requireArgument_ = false, std::string argName = "")
      : shortName(shortName_),
        longName(std::move(longName_)),
        description(std::move(desc)),
        group(std::move(group_)),
        isAdvanced(isAdvanced_),
        requireArgument(requireArgument_),
        incrementalArgument(false),
        argumentName(std::move(argName)) {}

  virtual ~Option() = default;

  Option(const Option&) = default;
  Option& operator=(const Option&) = default;
  Option(Option&&) = default;
  Option& operator=(Option&&) = default;

  virtual bool parse(std::string const&)
  {
    used = true;
    return true;
  }

  virtual void set(bool value)
  {
    used = true;
    negated = !value;
  }

  Option& setHidden(bool value)
  {
    hidden = value;
    return *this;
  }

  Option& setChoices(std::vector<std::string> values)
  {
    choices = std::move(values);
    return *this;
  }

  virtual std::ostream& printValue(std::ostream& out) const { return out; }
  virtual std::string printValue() const { return ""; }
  virtual std::string printNumericValue() const { return ""; }

  friend std::ostream& operator<<(std::ostream& out, const Option& option)
  {
    out << option.longName;
    if (option.requireArgument) {
      out << " = ";
      option.printValue(out);
    }
    return out;
  }

  char shortName;
  std::string longName;
  std::string description;
  std::string group;
  bool isAdvanced;
  bool requireArgument;
  bool incrementalArgument;
  std::string argumentName;
  bool hidden = false;
  bool used = false;
  bool negated = false;
  std::vector<std::string> choices;
};

struct IncrementalOption : Option {
  IncrementalOption(unsigned int& target_, char shortName_, std::string longName_, std::string desc, std::string group_, bool isAdvanced_)
      : Option(shortName_, std::move(longName_), std::move(desc), std::move(group_), isAdvanced_, false), target(target_)
  {
    incrementalArgument = true;
  }

  bool parse(std::string const& value) override
  {
    Option::parse(value);
    return ++target;
  }

  void set(bool value) override
  {
    Option::set(value);
    if (value) {
      ++target;
    } else if (target > 0) {
      --target;
    }
  }

  std::ostream& printValue(std::ostream& out) const override { return out << target; }
  std::string printValue() const override { return io::stringify(target); }

  unsigned int& target;
};

template <typename T>
struct ArgumentOption : Option {
  ArgumentOption(T& target_, char shortName_, std::string longName_, std::string desc, std::string group_, bool isAdvanced_, std::string argName)
      : Option(shortName_, std::move(longName_), std::move(desc), std::move(group_), isAdvanced_, true, std::move(argName)), target(target_) {}

  bool parse(std::string const& value) override
  {
    Option::parse(value);
    return io::stringToValue(value, target);
  }

  std::string printValue() const override { return io::stringify(target); }
  std::ostream& printValue(std::ostream& out) const override { return out << target; }
  std::string printNumericValue() const override { return TypeInfo<T>::isNumeric() ? printValue() : ""; }

  T& target;
};

template <typename T>
struct LowerBoundArgumentOption : ArgumentOption<T> {
  LowerBoundArgumentOption(T& target_, char shortName_, std::string longName_, std::string desc, std::string group_, bool isAdvanced_, std::string argName, T minValue_)
      : ArgumentOption<T>(target_, shortName_, std::move(longName_), std::move(desc), std::move(group_), isAdvanced_, std::move(argName)), minValue(minValue_) {}

  bool parse(std::string const& value) override
  {
    auto ok = ArgumentOption<T>::parse(value);
    if (ArgumentOption<T>::target < minValue) return false;
    return ok;
  }

  T minValue;
};

template <typename T>
struct LowerUpperBoundArgumentOption : LowerBoundArgumentOption<T> {
  LowerUpperBoundArgumentOption(T& target_, char shortName_, std::string longName_, std::string desc, std::string group_, bool isAdvanced_, std::string argName, T minValue_, T maxValue_)
      : LowerBoundArgumentOption<T>(target_, shortName_, std::move(longName_), std::move(desc), std::move(group_), isAdvanced_, std::move(argName), minValue_), maxValue(maxValue_) {}

  bool parse(std::string const& value) override
  {
    auto ok = LowerBoundArgumentOption<T>::parse(value);
    if (LowerBoundArgumentOption<T>::target > maxValue) return false;
    return ok;
  }

  T maxValue;
};

template <>
struct ArgumentOption<bool> : Option {
  ArgumentOption(bool& target_, char shortName_, std::string longName_, std::string desc, std::string group_, bool isAdvanced_)
      : Option(shortName_, std::move(longName_), std::move(desc), std::move(group_), isAdvanced_, false), target(target_) {}

  bool parse(std::string const& value) override
  {
    Option::parse(value);
    return target = true;
  }

  void set(bool value) override
  {
    Option::set(value);
    target = value;
  }

  std::ostream& printValue(std::ostream& out) const override { return out << target; }
  std::string printValue() const override { return io::stringify(target); }
  std::string printNumericValue() const override { return ""; }

  bool& target;
};

using Options = std::deque<std::unique_ptr<Option>>;

/**
 * An argument that is known by its position and not by a name, as the network file is.
 */
struct TargetBase {
  TargetBase(std::string variableName_, std::string desc, std::string group_, bool isAdvanced_)
      : variableName(std::move(variableName_)), description(std::move(desc)), group(std::move(group_)), isOptionalVector(false), isAdvanced(isAdvanced_) {}

  virtual ~TargetBase() = default;

  TargetBase(const TargetBase&) = default;
  TargetBase& operator=(const TargetBase&) = default;
  TargetBase(TargetBase&&) = default;
  TargetBase& operator=(TargetBase&&) = default;

  virtual bool parse(std::string const& value) = 0;

  std::string variableName;
  std::string description;
  std::string group;
  bool isOptionalVector = false;
  bool isAdvanced;
};

template <typename T>
struct Target : TargetBase {
  Target(T& target_, std::string variableName_, std::string desc, std::string group_, bool isAdvanced_)
      : TargetBase(std::move(variableName_), std::move(desc), std::move(group_), isAdvanced_), target(target_) {}

  bool parse(std::string const& value) override
  {
    return io::stringToValue(value, target);
  }

  T& target;
};

template <typename T>
struct OptionalTargets : TargetBase {
  OptionalTargets(std::vector<T>& target, std::string variableName, std::string desc, std::string group, bool isAdvanced)
      : TargetBase(std::move(variableName), std::move(desc), std::move(group), isAdvanced), targets(target)
  {
    isOptionalVector = true;
  }

  bool parse(std::string const& value) override
  {
    T target;
    bool ok = io::stringToValue(value, target);
    if (ok)
      targets.push_back(target);
    return ok;
  }

  std::vector<T>& targets;
};

} // namespace infomap

#endif // COMMAND_LINE_OPTION_H_
