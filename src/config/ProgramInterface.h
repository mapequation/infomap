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
/// does not print it, as where a diagnostic belongs depends on who is asking: the
/// command line prints it on stderr next to the error, and a library caller gets it
/// on its log. It is empty when the log is silenced, so --silent mutes the hint
/// wherever it would have gone.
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

  // The groups in the help, after the one about the program itself
  void setGroups(std::vector<OptionGroup> groups) { m_groups = std::move(groups); }

  void addArgument(std::string& target, std::string name, std::string description)
  {
    m_arguments.push_back({ std::move(name), std::move(description), false, [&target](const std::string& value) { target = value; } });
  }

  // For the arguments that are left when the others have theirs. There can be one of these.
  void addListArgument(std::vector<std::string>& target, std::string name, std::string description)
  {
    if (m_haveListArgument)
      throw std::runtime_error("Can't have two list arguments");
    m_haveListArgument = true;
    m_arguments.push_back({ std::move(name), std::move(description), true, [&target](const std::string& value) { target.push_back(value); } });
  }

  void addOption(std::unique_ptr<Option> option) { m_options.push_back(std::move(option)); }

  void parseArgs(const std::string& args);

  void setJsonParametersProvider(std::function<std::string()> jsonParametersProvider) { m_jsonParametersProvider = std::move(jsonParametersProvider); }

  std::vector<ParsedOption> getUsedOptionArguments() const;

private:
  // Print what an option such as --help asks for, and throw CleanExit
  void answerAndExit() const;
  bool asksForAnswer() const { return m_displayHelp > 0 || m_displayVersion || !m_completionShell.empty() || m_printJsonParameters; }

  std::string helpText(bool showAdvanced) const;
  std::string optionsText(bool showAdvanced) const;
  std::string versionText() const;
  std::string jsonParameters() const;
  std::string programLine() const;

  [[noreturn]] void rejectArguments(const std::string& reason) const;

  Options m_options;
  std::vector<PositionalArgument> m_arguments;
  bool m_haveListArgument = false;
  std::string m_programName = "Infomap";
  std::string m_shortProgramDescription;
  std::string m_programVersion;
  std::vector<OptionGroup> m_groups;
  std::string m_executableName = "Infomap";
  unsigned int m_displayHelp = 0;
  bool m_displayVersion = false;
  bool m_printJsonParameters = false;
  std::string m_completionShell;
  std::function<std::string()> m_jsonParametersProvider;
};

} // namespace infomap

#endif // PROGRAM_INTERFACE_H_
