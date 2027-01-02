/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ShellCompletion.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  // The names of one option as it is written on the command line
  std::vector<std::string> optionWords(const Option& option)
  {
    std::vector<std::string> words;
    if (option.shortName != '\0')
      words.push_back(fmt::format(FMT_STRING("-{}"), option.shortName));
    words.push_back(fmt::format(FMT_STRING("--{}"), option.longName));
    return words;
  }

  // The names of the options in the help for which `include` is true, with the separator between
  template <typename Include>
  std::string optionWords(const Options& options, const char* separator, Include include)
  {
    std::vector<std::string> words;
    for (const auto& option : options) {
      if (option->hidden || !include(*option))
        continue;
      for (auto& word : optionWords(*option))
        words.push_back(std::move(word));
    }
    return text::stringify(words, separator);
  }

  // The lines of the script that complete the value of an option
  std::string bashValueCases(const Options& options)
  {
    std::string cases;
    for (const auto& option : options) {
      if (option->hidden || option->choices.empty())
        continue;
      cases += fmt::format(FMT_STRING("    {}) __infomap_words \"{}\"; return ;;\n"), text::stringify(optionWords(*option), "|"), text::stringify(option->choices, " "));
    }
    const auto pathOptions = optionWords(options, "|", [](const Option& option) { return option.argumentType == ArgType::path; });
    if (!pathOptions.empty())
      cases += fmt::format(FMT_STRING("    {}) __infomap_files; return ;;\n"), pathOptions);
    return cases;
  }

  // Without the characters that mean something in the description of an option
  std::string zshDescription(std::string value)
  {
    const std::string special = "'[]:\\";
    std::replace_if(value.begin(), value.end(), [&special](char c) { return special.find(c) != std::string::npos; }, ' ');
    return value;
  }

  std::string zshValue(const Option& option)
  {
    if (!option.requireArgument)
      return std::string();
    const std::string action = !option.choices.empty() ? fmt::format(FMT_STRING("({})"), text::stringify(option.choices, " "))
        : option.argumentType == ArgType::path         ? "_files"
                                                       : "";
    return fmt::format(FMT_STRING(":{}:{}"), argTypeName(option.argumentType), action);
  }

  std::string zshOption(const Option& option)
  {
    const auto description = zshDescription(option.description);
    const auto value = zshValue(option);
    if (option.shortName == '\0')
      return fmt::format(FMT_STRING("    '--{}[{}]{}' \\\n"), option.longName, description, value);
    // A name given once is not offered again, neither the short nor the long
    return fmt::format(FMT_STRING("    '(-{0} --{1})'{{-{0},--{1}}}'[{2}]{3}' \\\n"), option.shortName, option.longName, description, value);
  }

  std::string bashCompletion(const Options& options)
  {
    const auto valueOptions = optionWords(options, "|", [](const Option& option) { return option.requireArgument; });
    const auto allOptions = optionWords(options, " ", [](const Option&) { return true; });

    return R"sh(# bash completion for Infomap
_infomap_completion()
{
  local cur prev position
  COMPREPLY=()
  cur="${COMP_WORDS[COMP_CWORD]}"
  prev="${COMP_WORDS[COMP_CWORD-1]}"

  __infomap_words() { COMPREPLY=( $(compgen -W "$1" -- "$cur") ); }
  __infomap_files() { if declare -F _filedir >/dev/null; then _filedir; else COMPREPLY=( $(compgen -f -- "$cur") ); fi; }
  __infomap_dirs() { if declare -F _filedir >/dev/null; then _filedir -d; else COMPREPLY=( $(compgen -d -- "$cur") ); fi; }
  __infomap_option_requires_value() {
    case "$1" in
      )sh"
        + valueOptions + R"sh() return 0 ;;
    esac
    return 1
  }
  __infomap_position() {
    local i word count=0
    for ((i = 1; i < COMP_CWORD; ++i)); do
      word="${COMP_WORDS[i]}"
      if __infomap_option_requires_value "$word"; then ((++i)); continue; fi
      [[ "$word" == -* ]] && continue
      ((++count))
    done
    printf '%s' "$count"
  }

  case "$prev" in
)sh" + bashValueCases(options)
        + R"sh(  esac

  case "$cur" in
    -*) __infomap_words ")sh"
        + allOptions + R"sh("; return ;;
  esac

  position="$(__infomap_position)"
  if [[ "$position" -ge 1 ]]; then
    __infomap_dirs
  else
    __infomap_files
  fi
}

complete -F _infomap_completion Infomap infomap
)sh";
  }

  std::string zshCompletion(const Options& options)
  {
    std::string script = R"sh(#compdef Infomap infomap

_infomap() {
  _arguments -C \
)sh";
    for (const auto& option : options) {
      if (!option->hidden)
        script += zshOption(*option);
    }
    return script + R"sh(    '1:network file:_files' \
    '2:output directory:_files -/'
}

_infomap "$@"
)sh";
  }

  struct Shell {
    const char* name;
    std::string (*script)(const Options& options);
  };

  constexpr Shell shells[] = {
    { "bash", bashCompletion },
    { "zsh", zshCompletion },
  };

} // namespace

std::vector<std::string> completionShells()
{
  std::vector<std::string> names;
  std::transform(std::begin(shells), std::end(shells), std::back_inserter(names), [](const Shell& shell) { return shell.name; });
  return names;
}

std::string completionScript(const std::string& shellName, const Options& options)
{
  const auto* shell = std::find_if(std::begin(shells), std::end(shells), [&shellName](const Shell& s) { return s.name == shellName; });
  if (shell == std::end(shells))
    throw std::runtime_error(fmt::format(FMT_STRING("Unsupported completion shell '{}'. Supported shells: {}."), shellName, text::stringify(completionShells(), ", ")));
  return shell->script(options);
}

} // namespace infomap
