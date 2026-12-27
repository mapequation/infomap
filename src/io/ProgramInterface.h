/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef PROGRAM_INTERFACE_H_
#define PROGRAM_INTERFACE_H_

#include "CommandLineOption.h"
#include "ParsedOption.h"

#include <stdexcept>
#include <utility>
#include <vector>
#include <deque>
#include <functional>
#include <memory>
#include <string>

namespace infomap {

/// Thrown by ProgramInterface help/version/json-parameters paths
/// instead of std::exit(0). The CLI binary catches this and exits with
/// status 0; library callers (R/Python/JS bindings) never trigger these
/// flags. Not derived from std::exception so the generic catch in
/// infomap::run() does not treat it as an error.
struct CleanExit {};

/// Splits an argument string at blanks. A part in double quotes is one
/// argument and may hold blanks, and "" inside quotes is one quote character.
std::vector<std::string> splitArguments(const std::string& args);

/// Writes one argument so that splitArguments gives it back.
std::string quoteArgument(const std::string& arg);

/// Thrown by ProgramInterface::parseArgs for a command line it rejects. what() is
/// the reason. usage() is the version-and-usage hint that goes with it. parseArgs
/// does not print it, as where a diagnostic belongs depends on who is asking. The command line prints it on stderr next to the error, a library
/// caller gets it on its log. It is empty when the log is silenced, so --silent
/// mutes the hint wherever it would have gone.
class UsageError : public std::runtime_error {
public:
  UsageError(const std::string& message, std::string usage)
      : std::runtime_error(message),
        m_usage(std::move(usage)) {}

  const std::string& usage() const { return m_usage; }

private:
  std::string m_usage;
};

class ProgramInterface {
public:
  ProgramInterface(std::string name, std::string shortDescription, std::string version);

  void setGroups(std::vector<std::string> groups) { m_groups = std::move(groups); }

  template <typename T>
  void addNonOptionArgument(T& target, std::string variableName, std::string desc, std::string group, bool isAdvanced = false)
  {
    m_nonOptionArguments.emplace_back(new Target<T>(target, std::move(variableName), std::move(desc), std::move(group), isAdvanced));
  }

  template <typename T>
  void addOptionalNonOptionArguments(std::vector<T>& target, std::string variableName, std::string desc, std::string group, bool isAdvanced = false)
  {
    if (m_numOptionalNonOptionArguments != 0)
      throw std::runtime_error("Can't have two non-option vector arguments");
    ++m_numOptionalNonOptionArguments;
    m_nonOptionArguments.emplace_back(new OptionalTargets<T>(target, std::move(variableName), std::move(desc), std::move(group), isAdvanced));
  }

  Option& addOptionArgument(char shortName, std::string longName, std::string description, std::string group, bool isAdvanced = false)
  {
    auto* o = new Option(shortName, std::move(longName), std::move(description), std::move(group), isAdvanced);
    m_optionArguments.emplace_back(o);
    return *o;
  }

  Option& addIncrementalOptionArgument(unsigned int& target, char shortName, std::string longName, std::string description, std::string group, bool isAdvanced = false)
  {
    auto* o = new IncrementalOption(target, shortName, std::move(longName), std::move(description), std::move(group), isAdvanced);
    m_optionArguments.emplace_back(o);
    return *o;
  }

  Option& addOptionArgument(bool& target, char shortName, std::string longName, std::string description, std::string group, bool isAdvanced = false)
  {
    auto* o = new ArgumentOption<bool>(target, shortName, std::move(longName), std::move(description), std::move(group), isAdvanced);
    m_optionArguments.emplace_back(o);
    return *o;
  }

  // Without shortName
  Option& addOptionArgument(bool& target, std::string longName, std::string description, std::string group, bool isAdvanced = false)
  {
    return addOptionArgument(target, '\0', std::move(longName), std::move(description), std::move(group), isAdvanced);
  }

  template <typename T>
  Option& addOptionArgument(T& target, char shortName, std::string longName, std::string description, std::string argumentName, std::string group, bool isAdvanced = false)
  {
    auto* o = new ArgumentOption<T>(target, shortName, std::move(longName), std::move(description), std::move(group), isAdvanced, std::move(argumentName));
    m_optionArguments.emplace_back(o);
    return *o;
  }

  template <typename T>
  Option& addOptionArgument(T& target, char shortName, std::string longName, std::string description, std::string argumentName, std::string group, T minValue, bool isAdvanced = false)
  {
    auto* o = new LowerBoundArgumentOption<T>(target, shortName, std::move(longName), std::move(description), std::move(group), isAdvanced, std::move(argumentName), minValue);
    m_optionArguments.emplace_back(o);
    return *o;
  }

  template <typename T>
  Option& addOptionArgument(T& target, char shortName, std::string longName, std::string description, std::string argumentName, std::string group, T minValue, T maxValue, bool isAdvanced = false)
  {
    auto* o = new LowerUpperBoundArgumentOption<T>(target, shortName, std::move(longName), std::move(description), std::move(group), isAdvanced, std::move(argumentName), minValue, maxValue);
    m_optionArguments.emplace_back(o);
    return *o;
  }

  // Without shortName
  template <typename T>
  Option& addOptionArgument(T& target, std::string longName, std::string description, std::string argumentName, std::string group, bool isAdvanced = false)
  {
    return addOptionArgument(target, '\0', std::move(longName), std::move(description), std::move(argumentName), std::move(group), isAdvanced);
  }

  template <typename T>
  Option& addOptionArgument(T& target, std::string longName, std::string description, std::string argumentName, std::string group, T minValue, bool isAdvanced = false)
  {
    return addOptionArgument(target, '\0', std::move(longName), std::move(description), std::move(argumentName), std::move(group), minValue, isAdvanced);
  }

  template <typename T>
  Option& addOptionArgument(T& target, std::string longName, std::string description, std::string argumentName, std::string group, T minValue, T maxValue, bool isAdvanced = false)
  {
    return addOptionArgument(target, '\0', std::move(longName), std::move(description), std::move(argumentName), std::move(group), minValue, maxValue, isAdvanced);
  }

  void parseArgs(const std::string& args);

  void setJsonParameters(std::string jsonParameters) { m_jsonParameters = std::move(jsonParameters); }
  void setJsonParametersProvider(std::function<std::string()> jsonParametersProvider) { m_jsonParametersProvider = std::move(jsonParametersProvider); }

  std::vector<ParsedOption> getUsedOptionArguments() const;

  unsigned int numRequiredArguments() const { return static_cast<unsigned int>(m_nonOptionArguments.size()) - m_numOptionalNonOptionArguments; }

private:
  // Print what an option such as --help asks for, and throw CleanExit
  void answerAndExit() const;
  bool asksForAnswer() const { return m_displayHelp > 0 || m_displayVersion || !m_completionShell.empty() || m_printJsonParameters; }

  std::string helpText(bool showAdvanced) const;
  std::string optionsText(bool showAdvanced) const;
  std::string versionText() const;
  std::string completionScript() const;
  std::string jsonParameters() const;
  std::string programLine() const;

  [[noreturn]] void rejectArguments(const std::string& reason) const;

  Options m_optionArguments;
  std::deque<std::unique_ptr<TargetBase>> m_nonOptionArguments;
  std::string m_programName = "Infomap";
  std::string m_shortProgramDescription;
  std::string m_programVersion;
  std::vector<std::string> m_groups;
  std::string m_executableName = "Infomap";
  unsigned int m_displayHelp = 0;
  bool m_displayVersion = false;
  bool m_printJsonParameters = false;
  std::string m_completionShell;
  std::string m_jsonParameters;
  std::function<std::string()> m_jsonParametersProvider;

  unsigned int m_numOptionalNonOptionArguments = 0;
};

} // namespace infomap

#endif // PROGRAM_INTERFACE_H_
