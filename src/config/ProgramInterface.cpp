/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ProgramInterface.h"
#include "ShellCompletion.h"
#include "../utils/Features.h"
#include "../utils/InfomapError.h"
#include "../utils/Log.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <sstream>
#include <iomanip>
#include <algorithm>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace infomap {

const char* argTypeName(ArgType type)
{
  switch (type) {
  case ArgType::none:
    return "";
  case ArgType::integer:
    return "integer";
  case ArgType::number:
    return "number";
  case ArgType::string:
    return "string";
  case ArgType::path:
    return "path";
  case ArgType::probability:
    return "probability";
  case ArgType::option:
    return "option";
  case ArgType::list:
    return "list";
  }
  throw std::logic_error("Unknown type of option value");
}

char argTypeLetter(ArgType type)
{
  switch (type) {
  case ArgType::integer:
    return 'n';
  case ArgType::number:
    return 'f';
  case ArgType::string:
    return 's';
  case ArgType::path:
    return 'p';
  case ArgType::probability:
    return 'P';
  case ArgType::option:
    return 'o';
  case ArgType::list:
    return 'l';
  case ArgType::none:
    break;
  }
  throw std::logic_error("An option without a value has no letter for its type");
}

const char* optionGroupName(OptionGroup group)
{
  switch (group) {
  case OptionGroup::About:
    return "About";
  case OptionGroup::Input:
    return "Input";
  case OptionGroup::Algorithm:
    return "Algorithm";
  case OptionGroup::Accuracy:
    return "Accuracy";
  case OptionGroup::Output:
    return "Output";
  }
  throw std::logic_error("Unknown group of options");
}

namespace {

  using ShortOptionMap = std::map<char, Option*>;
  using LongOptionMap = std::map<std::string, Option*>;

  struct OptionLookup {
    ShortOptionMap shortOptions;
    LongOptionMap longOptions;
  };

  OptionLookup buildOptionLookup(Options& options)
  {
    OptionLookup lookup;
    for (auto& optionArgument : options) {
      auto& opt = *optionArgument;
      if (opt.shortName != '\0') {
        auto inserted = lookup.shortOptions.insert(std::make_pair(opt.shortName, &opt));
        if (!inserted.second)
          throw std::runtime_error(fmt::format(FMT_STRING("Duplication of option '{}'"), opt.shortName));
      }

      auto inserted = lookup.longOptions.insert(std::make_pair(opt.longName, &opt));
      if (!inserted.second)
        throw std::runtime_error(fmt::format(FMT_STRING("Duplication of option \"{}\""), opt.longName));
    }
    return lookup;
  }

  void parseOptionValue(Option& opt, const std::string& value)
  {
    if (!opt.parse(value))
      throw std::runtime_error(fmt::format(FMT_STRING("Cannot parse '{}' as argument to option '{}'."), value, opt.longName));
  }

  void parseLongOption(const std::string& arg, const LongOptionMap& longOptions, const std::vector<std::string>& flags, unsigned int& i)
  {
    if (arg.length() < 3)
      throw std::runtime_error("Illegal argument '--'");

    std::string longOpt = arg.substr(2);
    bool flagValue = true;
    auto it = longOptions.find(longOpt);
    if (it == longOptions.end()) {
      // Unrecognized option, check if it negates a recognised option with the '--no-' prefix
      if (longOpt.compare(0, 3, "no-") == 0 && longOptions.find(std::string(longOpt, 3)) != longOptions.end()) {
        longOpt = std::string(longOpt, 3);
        it = longOptions.find(longOpt);
        flagValue = false;
      } else {
        throw std::runtime_error(fmt::format(FMT_STRING("Unrecognized option: '--{}'"), longOpt));
      }
    }

    auto& opt = *it->second;
    if (!opt.requireArgument) {
      opt.set(flagValue);
      return;
    }

    const auto numArgsLeft = flags.size() - i - 1;
    if (numArgsLeft == 0)
      throw std::runtime_error(fmt::format(FMT_STRING("Option '{}' requires argument"), opt.longName));

    ++i;
    parseOptionValue(opt, flags[i]);
  }

  void parseShortOptions(const std::string& arg, const ShortOptionMap& shortOptions, const std::vector<std::string>& flags, unsigned int& i)
  {
    for (unsigned int j = 1; j < arg.length(); ++j) {
      const auto optionName = arg[j];
      const auto numCharsLeft = arg.length() - j - 1;
      auto it = shortOptions.find(optionName);
      if (it == shortOptions.end())
        throw std::runtime_error(fmt::format(FMT_STRING("Unrecognized option: '-{}'"), optionName));

      auto& opt = *it->second;
      if (!opt.requireArgument) {
        opt.set(true);
        continue;
      }

      std::string optArg;
      const auto numArgsLeft = flags.size() - i - 1;
      if (numCharsLeft > 0) {
        optArg = arg.substr(j + 1);
        j = static_cast<unsigned int>(arg.length() - 1);
      } else if (numArgsLeft > 0) {
        ++i;
        optArg = flags[i];
      } else {
        throw std::runtime_error(fmt::format(FMT_STRING("Option '{}' requires argument"), opt.longName));
      }

      parseOptionValue(opt, optArg);
    }
  }

  // The list gets the values that are left when each of the other arguments has one
  void storeArguments(const std::vector<std::string>& values, const std::vector<PositionalArgument>& arguments, bool haveListArgument)
  {
    const auto numSingle = arguments.size() - (haveListArgument ? 1 : 0);
    if (values.size() < numSingle)
      throw std::runtime_error("Missing required arguments.");
    if (values.size() > numSingle && !haveListArgument)
      throw std::runtime_error("Too many arguments.");

    auto value = values.begin();
    for (const auto& argument : arguments) {
      const auto numValues = argument.isList ? values.size() - numSingle : 1;
      for (std::size_t i = 0; i < numValues; ++i)
        argument.store(*value++);
    }
  }

  // The name of an option as the help shows it, with the kind of value that it takes
  std::string optionSyntax(const Option& option)
  {
    const auto value = [&option](const std::string& kind) {
      return option.requireArgument ? fmt::format(FMT_STRING("<{}>"), kind) : option.incrementalArgument ? "[+]"
                                                                                                         : "   ";
    };
    const auto shortKind = option.requireArgument ? std::string(1, argTypeLetter(option.argumentType)) : std::string();
    const auto shortOption = option.shortName != '\0' ? fmt::format(FMT_STRING("  -{}{}"), option.shortName, value(shortKind)) : std::string(7, ' ');
    return fmt::format(FMT_STRING("{} --{} {}"), shortOption, option.longName, value(argTypeName(option.argumentType)));
  }

  OptionInfo aboutOption(char shortName, std::string longName, std::string description)
  {
    OptionInfo info;
    info.shortName = shortName;
    info.longName = std::move(longName);
    info.description = std::move(description);
    info.group = OptionGroup::About;
    return info;
  }

  // What a script can tell from the exit status. An interrupted run has none of its own on
  // POSIX: it ends by the signal, which a shell turns into 128 plus the number of the signal.
  std::string exitStatusText()
  {
    return fmt::format(
        FMT_STRING("\nExit status\n-----------\n"
                   "  {} on success, {} for invalid arguments, {} when input cannot be read or parsed or holds no nodes, {} when output cannot be written, {} for an internal error.\n"
                   "  An interrupted run ends by the signal that interrupted it, which a shell reports as {} for SIGINT (Ctrl-C) and 143 for SIGTERM. On Windows it exits with {}.\n"),
        exitCodeValue(ExitCode::Success),
        exitCodeValue(ExitCode::InvalidArguments),
        exitCodeValue(ExitCode::InputError),
        exitCodeValue(ExitCode::OutputError),
        exitCodeValue(ExitCode::InternalError),
        exitCodeValue(ExitCode::Interrupted),
        exitCodeValue(ExitCode::Interrupted));
  }

} // namespace

ProgramInterface::ProgramInterface(std::string name, std::string shortDescription, std::string version)
    : m_programName(std::move(name)),
      m_shortProgramDescription(std::move(shortDescription)),
      m_programVersion(std::move(version))
{
  addOption(std::make_unique<CounterOption>(m_displayHelp, aboutOption('h', "help", "Prints this help message. Use -hh to show advanced options.")));
  addOption(std::make_unique<FlagOption>(m_displayVersion, aboutOption('V', "version", "Display program version information.")));

  auto completion = aboutOption('\0', "completion", "Print shell completion script for bash or zsh.");
  completion.argumentType = ArgType::option;
  completion.choices = completionShells();
  addOption(std::make_unique<ValueOption<std::string>>(m_completionShell, completion));

  auto printJsonParameters = aboutOption('\0', "print-json-parameters", "Print Infomap parameters in JSON.");
  printJsonParameters.hidden = true;
  addOption(std::make_unique<FlagOption>(m_printJsonParameters, printJsonParameters));
}

std::string ProgramInterface::helpText(bool showAdvanced) const
{
  std::string text = fmt::format(FMT_STRING("Name:\n        {} - {}\n\nUsage:\n        {}"), m_programName, m_shortProgramDescription, m_executableName);
  std::string arguments;
  for (const auto& argument : m_arguments) {
    text += " " + argument.name;
    arguments += fmt::format(FMT_STRING("\n[{}]\n    {}\n"), argument.name, argument.description);
  }
  text += " [options]\n" + arguments + "\n[options]\n" + optionsText(showAdvanced) + exitStatusText() + "\n";
  return text;
}

std::string ProgramInterface::optionsText(bool showAdvanced) const
{
  std::string::size_type width = 0;
  for (const auto& option : m_options)
    width = std::max(width, optionSyntax(*option).length());

  std::string text;
  const auto addOption = [&](const Option& option) {
    if (option.isAdvanced && !showAdvanced)
      return;
    text += fmt::format(FMT_STRING("{:<{}}   {}"), optionSyntax(option), width, option.description);
    const auto defaultValue = option.numericValue();
    if (!defaultValue.empty())
      text += fmt::format(FMT_STRING(" (Default: {})"), defaultValue);
    text += '\n';
  };

  if (m_groups.empty()) {
    for (const auto& option : m_options)
      addOption(*option);
    return text;
  }

  const auto addGroup = [&](OptionGroup group) {
    const std::string name = optionGroupName(group);
    text += fmt::format(FMT_STRING("\n{}\n{}\n"), name, std::string(name.length(), '-'));
    for (const auto& option : m_options) {
      if (option->group == group)
        addOption(*option);
    }
  };
  addGroup(OptionGroup::About);
  for (const auto group : m_groups)
    addGroup(group);
  return text;
}

std::string ProgramInterface::programLine() const
{
  std::string line = fmt::format(FMT_STRING("{} version {}"), m_programName, m_programVersion);
#ifdef _OPENMP
  line += " compiled with OpenMP";
#endif
  return line + "\n";
}

std::string ProgramInterface::versionText() const
{
  const auto features = enabledFeatures();
  return programLine() + (features.empty() ? "" : "Features: " + text::stringify(features, ", ") + "\n") + "See www.mapequation.org for terms of use.\n";
}

std::string ProgramInterface::jsonParameters() const
{
  if (!m_jsonParametersProvider)
    throw std::runtime_error("JSON parameter metadata is not configured for this ProgramInterface.");
  return m_jsonParametersProvider();
}

void ProgramInterface::answerAndExit() const
{
  if (m_displayHelp > 0)
    Log() << helpText(m_displayHelp > 1);
  else if (m_displayVersion)
    Log() << versionText();
  else if (!m_completionShell.empty())
    Log() << completionScript(m_completionShell, m_options);
  else
    Log() << jsonParameters();
  throw CleanExit {};
}

void ProgramInterface::rejectArguments(const std::string& reason) const
{
  std::string usage = programLine() + "Usage: " + m_executableName;
  for (const auto& argument : m_arguments)
    usage += " " + argument.name;
  usage += " [options]. Run with option '-h' for more information.\n";

  // The caller prints the hint, or leaves it out when the log is silenced
  throw UsageError(reason, Log().isVisible() ? usage : std::string());
}

std::vector<std::string> splitArguments(const std::string& args)
{
  std::vector<std::string> result;
  std::string current;
  bool inArgument = false;
  bool inQuotes = false;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const char c = args[i];
    if (inQuotes) {
      if (c != '"') {
        current += c;
      } else if (i + 1 < args.size() && args[i + 1] == '"') {
        current += '"';
        ++i;
      } else {
        inQuotes = false;
      }
    } else if (c == '"') {
      inQuotes = true;
      inArgument = true;
    } else if (text::isBlank(c)) {
      if (inArgument)
        result.push_back(current);
      current.clear();
      inArgument = false;
    } else {
      current += c;
      inArgument = true;
    }
  }
  if (inQuotes)
    throw std::runtime_error("A double quote in the arguments is not closed.");
  if (inArgument)
    result.push_back(current);
  return result;
}

std::string quoteArgument(const std::string& arg)
{
  if (!arg.empty() && arg.find_first_of(" \t\n\r\f\v\"") == std::string::npos)
    return arg;
  std::ostringstream quoted;
  quoted << std::quoted(arg, '"', '"');
  return quoted.str();
}

void ProgramInterface::parseArgs(const std::string& args)
{
  const auto optionLookup = buildOptionLookup(m_options);
  try {
    std::vector<std::string> arguments;
    const auto flags = splitArguments(args);
    for (unsigned int i = 0; i < flags.size(); ++i) {
      const std::string& arg = flags[i];
      if (arg.empty() || arg == "-")
        throw std::runtime_error(fmt::format(FMT_STRING("Illegal argument '{}'"), arg));

      if (arg[0] != '-')
        arguments.push_back(arg);
      else if (arg[1] == '-')
        parseLongOption(arg, optionLookup.longOptions, flags, i);
      else
        parseShortOptions(arg, optionLookup.shortOptions, flags, i);

      if (asksForAnswer())
        answerAndExit();
    }
    storeArguments(arguments, m_arguments, m_haveListArgument);
  } catch (std::exception& e) {
    rejectArguments(e.what());
  }
}

std::vector<ParsedOption> ProgramInterface::getUsedOptionArguments() const
{
  std::vector<ParsedOption> opts;
  for (const auto& optionArgument : m_options) {
    auto& opt = *optionArgument;
    if (opt.used) {
      opts.push_back({
          opt.shortName,
          opt.longName,
          opt.description,
          optionGroupName(opt.group),
          opt.isAdvanced,
          opt.requireArgument,
          opt.incrementalArgument,
          argTypeName(opt.argumentType),
          opt.negated,
          opt.value(),
      });
    }
  }
  return opts;
}

} // namespace infomap
