/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef PARAMETER_SPEC_BUILDER_H_
#define PARAMETER_SPEC_BUILDER_H_

#include "CommandLineOption.h"
#include "Config.h"
#include "ParameterCatalog.h"
#include "ProgramInterface.h"
#include "../utils/convert.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

// Describes one parameter of the catalog, step by step. The target decides which kind of option it
// is: a flag for a bool, a counter, or an option that takes a value.
class ParameterSpecBuilder {
public:
  ParameterSpecBuilder& shortName(char value)
  {
    m_parameter.shortName = value;
    return *this;
  }

  ParameterSpecBuilder& longName(std::string value)
  {
    m_parameter.longName = std::move(value);
    return *this;
  }

  ParameterSpecBuilder& description(std::string value)
  {
    m_parameter.description = std::move(value);
    return *this;
  }

  ParameterSpecBuilder& group(std::string value)
  {
    m_parameter.group = std::move(value);
    return *this;
  }

  ParameterSpecBuilder& argument(std::string value)
  {
    m_parameter.argumentName = std::move(value);
    m_parameter.requireArgument = true;
    return *this;
  }

  ParameterSpecBuilder& defaultValue(std::string value)
  {
    m_parameter.defaultValue = std::move(value);
    return *this;
  }

  ParameterSpecBuilder& advanced()
  {
    m_parameter.isAdvanced = true;
    return *this;
  }

  ParameterSpecBuilder& hidden()
  {
    m_parameter.hidden = true;
    return *this;
  }

  ParameterSpecBuilder& incremental()
  {
    m_parameter.incrementalArgument = true;
    return *this;
  }

  ParameterSpecBuilder& choices(std::vector<std::string> values)
  {
    m_parameter.choices = std::move(values);
    return *this;
  }

  ParameterSpecBuilder& min(std::string value)
  {
    m_parameter.minValue = std::move(value);
    return *this;
  }

  ParameterSpecBuilder& range(std::string minValue, std::string maxValue)
  {
    m_parameter.minValue = std::move(minValue);
    m_parameter.maxValue = std::move(maxValue);
    return *this;
  }

  ParameterSpecBuilder& renderPolicy(std::string value)
  {
    m_parameter.renderPolicy = std::move(value);
    return *this;
  }

  ParameterSpecBuilder& cliOnly()
  {
    m_parameter.cliOnly = true;
    return *this;
  }

  ParameterSpecBuilder& libraryOnly()
  {
    m_parameter.libraryOnly = true;
    return *this;
  }

  ParameterSpecBuilder& hideFromJson()
  {
    m_parameter.includeInJson = false;
    return *this;
  }

  // The setting that the option writes to
  template <typename T>
  ParameterSpecBuilder& configTarget(T Config::* member)
  {
    m_parameter.registrar = [member](ProgramInterface& api, ConfigParameterTargets& targets, const ParameterSpec& parameter) {
      api.addOption(makeOption(targets.config.*member, parameter));
    };
    return *this;
  }

  ParameterSpecBuilder& incrementalTarget(unsigned int Config::* member)
  {
    m_parameter.registrar = [member](ProgramInterface& api, ConfigParameterTargets& targets, const ParameterSpec& parameter) {
      api.addOption(std::make_unique<CounterOption>(targets.config.*member, parameter));
    };
    return *this;
  }

  // For an option that is not a setting as it is given
  template <typename T>
  ParameterSpecBuilder& parsedTarget(T ParsedParameterSet::* member)
  {
    m_parameter.registrar = [member](ProgramInterface& api, ConfigParameterTargets& targets, const ParameterSpec& parameter) {
      api.addOption(makeOption(targets.parsed.*member, parameter));
    };
    return *this;
  }

  // For an argument that is known by its position
  ParameterSpecBuilder& argumentTarget(std::string Config::* member)
  {
    m_parameter.registrar = [member](ProgramInterface& api, ConfigParameterTargets& targets, const ParameterSpec& parameter) {
      api.addArgument(targets.config.*member, parameter.longName, parameter.description);
    };
    return *this;
  }

  ParameterSpecBuilder& listArgumentTarget(std::vector<std::string> ParsedParameterSet::* member)
  {
    m_parameter.registrar = [member](ProgramInterface& api, ConfigParameterTargets& targets, const ParameterSpec& parameter) {
      api.addListArgument(targets.parsed.*member, parameter.longName, parameter.description);
    };
    return *this;
  }

  operator ParameterSpec() const { return m_parameter; }

private:
  static std::unique_ptr<Option> makeOption(bool& target, const ParameterSpec& parameter) { return std::make_unique<FlagOption>(target, parameter); }

  template <typename T>
  static std::unique_ptr<Option> makeOption(T& target, const ParameterSpec& parameter)
  {
    if (parameter.minValue.empty())
      return std::make_unique<ValueOption<T>>(target, parameter);
    if (parameter.maxValue.empty())
      return std::make_unique<BoundedOption<T>>(target, parameter, bound<T>(parameter, parameter.minValue));
    return std::make_unique<BoundedOption<T>>(target, parameter, bound<T>(parameter, parameter.minValue), bound<T>(parameter, parameter.maxValue));
  }

  template <typename T>
  static T bound(const ParameterSpec& parameter, const std::string& text)
  {
    T value;
    if (!io::stringToValue(text, value))
      throw std::logic_error("Invalid bound '" + text + "' for parameter --" + parameter.longName);
    return value;
  }

  ParameterSpec m_parameter;
};

} // namespace infomap

#endif // PARAMETER_SPEC_BUILDER_H_
