/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "Config.h"
#include "CommandLineOption.h"
#include "ConfigRules.h"
#include "../utils/FileSystem.h"
#include "../utils/InfomapError.h"
#include "ParameterCatalog.h"
#include "ProgramInterface.h"
#include "../utils/Console.h"
#include "../utils/Log.h"
#include "../utils/format.h"
#include <algorithm>
#include <cstddef>
#include <iterator>
#include <ostream>
#include <vector>
#include <stdexcept>
#include <utility>

namespace infomap {

constexpr int FlowModel::undirected;
constexpr int FlowModel::directed;
constexpr int FlowModel::undirdir;
constexpr int FlowModel::outdirdir;
constexpr int FlowModel::rawdir;
constexpr int FlowModel::precomputed;

namespace {

  const std::vector<std::pair<std::string, FlowModel>>& flowModelMappings()
  {
    static const std::vector<std::pair<std::string, FlowModel>> mappings = {
      { "undirected", FlowModel::undirected },
      { "directed", FlowModel::directed },
      { "undirdir", FlowModel::undirdir },
      { "outdirdir", FlowModel::outdirdir },
      { "rawdir", FlowModel::rawdir },
      { "precomputed", FlowModel::precomputed },
    };
    return mappings;
  }

  // The steps from here on are only for settings that come from flags: they read what the parser
  // holds, touch the file system or set the global log. The rules that also hold for settings that
  // a program has changed are in ConfigRules.cpp.

  void rejectDeprecatedAliases(const ParsedParameterSet& parsed)
  {
    if (parsed.deprecatedIncludeSelfLinks) {
      throw std::runtime_error("The --include-self-links flag is deprecated; self-links are included by default. Use --no-self-links to exclude them.");
    }
  }

  void applyOutputDirectory(Config& config, const ParsedParameterSet& parsed)
  {
    if (!parsed.optionalOutputDir.empty())
      config.outDirectory = parsed.optionalOutputDir[0];
  }

  void applyFlowModelSelection(Config& config, const ParsedParameterSet& parsed)
  {
    if (config.directed) {
      config.setFlowModel(FlowModel::directed);
      return;
    }

    if (parsed.flowModelArg.empty()) {
      return;
    }

    FlowModel flowModel = FlowModel::undirected;
    if (!parseFlowModel(parsed.flowModelArg, flowModel)) {
      throw std::runtime_error(fmt::format(FMT_STRING("Unrecognized flow model: '{}'"), parsed.flowModelArg));
    }
    config.setFlowModel(flowModel);
  }

  void validateOutputDirectory(const Config& config)
  {
    if (config.haveOutput()) {
      ensureDirectoryExists(config.outDirectory);
    }
    if (config.haveOutput() && !isDirectoryWritable(config.outDirectory))
      throw InfomapError(ExitCode::OutputError, fmt::format(FMT_STRING("Can't write to directory '{}'. Check that the directory exists and that you have write permissions."), config.outDirectory));
  }

  void initializeLogging(const Config& config)
  {
    Log::init(config.verbosity, config.silent, config.verboseNumberPrecision);
  }

  // --pretty/--no-pretty do nothing, as pretty console output is the only rendering
  // (applyRuntimeOutputInteractions), and version 3.0 is to remove them. Say so where
  // the flag is typed, after logging is initialised so --silent mutes it like every
  // other warning.
  void warnAboutDeprecatedNoOps(const Config& config)
  {
    const auto& options = config.parsedOptions;
    if (std::any_of(options.begin(), options.end(), [](const ParsedOption& option) { return option.longName == "pretty"; }))
      Console::warn(0, "--pretty/--no-pretty is deprecated and has no effect: pretty console output is always on. The flag leaves the command line in 3.0; drop it from your invocation.");
  }

  // The output directory is the last argument, and it is optional, so the parser takes any number
  // of them. One more is most often the value of an option that was left out.
  void warnAboutArgumentsNotRead(const ParsedParameterSet& parsed)
  {
    for (std::size_t i = 1; i < parsed.optionalOutputDir.size(); ++i)
      Console::warn(0, "The argument '{}' after the output directory is not read. If it is the value of an option, give the option before it.", parsed.optionalOutputDir[i]);
  }

  // Whether the flags ask for silence, read before they are parsed, so that a rejected flag is as
  // quiet as the caller asked for. The Python API passes --silent on every call.
  //
  // The last of --silent and --no-silent counts, as in the parser. Only the parser knows which options
  // take a value, so in `--out-name --silent` this takes the value for the flag. It then leaves out
  // the usage hint of a rejected flag and nothing else.
  bool flagsRequestSilence(const std::string& flags)
  {
    std::vector<std::string> tokens;
    try {
      tokens = splitArguments(flags);
    } catch (const std::runtime_error&) {
      // An unclosed quote. The parser reports it, under the default silence.
      return false;
    }
    const auto last = std::find_if(tokens.rbegin(), tokens.rend(), [](const std::string& token) { return token == "--silent" || token == "--no-silent"; });
    return last != tokens.rend() && *last == "--silent";
  }

  // Silence of the log while the flags are read, and the previous one afterwards. Set also when it is
  // not asked for, as an earlier run in the same process can have left the log silent.
  class ScopedParseSilence {
  public:
    explicit ScopedParseSilence(bool silent)
        : m_previous(Log::isSilent())
    {
      Log::setSilent(silent);
    }

    ~ScopedParseSilence()
    {
      Log::setSilent(m_previous);
    }

  private:
    bool m_previous;
  };

  void buildConfigFromFlags(Config& config, const std::string& flags, bool isCLI)
  {
    config.parsedString = flags;

    ProgramInterface api("Infomap",
                         "Implementation of the Infomap clustering algorithm based on the Map Equation (see www.mapequation.org)",
                         INFOMAP_VERSION);

    api.setGroups({ OptionGroup::Input, OptionGroup::Algorithm, OptionGroup::Accuracy, OptionGroup::Output });
    api.setJsonParametersProvider(parameterCatalogJson);

    ParsedParameterSet staging;
    registerCatalogWithProgramInterface(api, { config, staging }, isCLI);

    // Scoped to end before initializeLogging: the guard restores the previous
    // silence on destruction, so leaving it open would undo the real setting.
    {
      const ScopedParseSilence parseSilence(flagsRequestSilence(flags));

      try {
        api.parseArgs(flags);
      } catch (const UsageError& e) {
        // A library caller reads the usage hint where it reads everything else the
        // engine says, on its log. The command line prints it on stderr next to
        // the error it explains (infomap::run), so it is left alone here.
        if (!isCLI)
          Log() << e.usage();
        throw;
      }
      config.parsedOptions = api.getUsedOptionArguments();

      rejectDeprecatedAliases(staging);
      applyOutputDirectory(config, staging);
      applyFlowModelSelection(config, staging);

      config.adaptDefaults();

      validateOutputDirectory(config);
    }

    initializeLogging(config);
    warnAboutDeprecatedNoOps(config);
    warnAboutArgumentsNotRead(staging);
  }

} // namespace

const std::vector<std::string>& flowModelNames()
{
  static const std::vector<std::string> names = [] {
    const auto& mappings = flowModelMappings();
    std::vector<std::string> values;
    values.reserve(mappings.size());
    std::transform(mappings.begin(), mappings.end(), std::back_inserter(values), [](const auto& mapping) { return mapping.first; });
    return values;
  }();
  return names;
}

bool parseFlowModel(const std::string& name, FlowModel& flowModel)
{
  const auto& mappings = flowModelMappings();
  const auto mapping = std::find_if(mappings.begin(), mappings.end(), [&name](const auto& m) { return m.first == name; });
  if (mapping == mappings.end())
    return false;
  flowModel = mapping->second;
  return true;
}

const char* flowModelToString(const FlowModel& flowModel)
{
  const auto& mappings = flowModelMappings();
  const auto mapping = std::find_if(mappings.begin(), mappings.end(), [&flowModel](const auto& m) { return m.second == flowModel; });
  return mapping != mappings.end() ? mapping->first.c_str() : "undirected";
}

Config::Config(const std::string& flags, bool isCLI) : isCLI(isCLI)
{
  buildConfigFromFlags(*this, flags, isCLI);
}

Config Config::forSubInfomap() const
{
  Config config(*this);
  // The modules of a sub-search are never the top modules of the tree, which alone are charged
  // for the preferred number of modules (calcCodelengthOnTree). A sub-search that charged its own
  // would keep or reject splits on a cost that the tree does not have.
  config.preferredNumberOfModules = 0;
  return config;
}

Config Config::forSuperInfomap() const
{
  const Config defaults;
  Config config(*this);
  // The limits hold for the search that the user asked for, not for the one on top of it
  config.coreLoopLimit = defaults.coreLoopLimit;
  config.levelAggregationLimit = defaults.levelAggregationLimit;
  config.tuneIterationLimit = defaults.tuneIterationLimit;
  config.onlySuperModules = defaults.onlySuperModules;
  config.fastHierarchicalSolution = defaults.fastHierarchicalSolution;
  // The preferences are for the whole tree
  config.preferredNumberOfModules = defaults.preferredNumberOfModules;
  config.preferredNumberOfLevels = defaults.preferredNumberOfLevels;
  config.preferredNumberOfLevelsStrength = defaults.preferredNumberOfLevelsStrength;
  return config;
}

// parsedOptions has the long name, also of an option that was given by its short one
bool Config::isOptionGiven(const std::string& longName) const
{
  const auto& catalog = parameterCatalog();
  if (std::none_of(catalog.begin(), catalog.end(), [&longName](const ParameterSpec& parameter) { return parameter.longName == longName; }))
    throw std::logic_error(fmt::format(FMT_STRING("There is no option --{}"), longName));
  return std::any_of(parsedOptions.begin(), parsedOptions.end(), [&longName](const ParsedOption& option) {
    return option.longName == longName && !option.negated;
  });
}

void Config::adaptDefaults()
{
  applyConfigRules(*this);
}

std::ostream& operator<<(std::ostream& out, FlowModel f)
{
  return out << flowModelToString(f);
}

} // namespace infomap
