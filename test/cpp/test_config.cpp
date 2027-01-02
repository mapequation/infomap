#include "vendor/doctest.h"

#include "Infomap.h"
#include "TestUtils.h"
#include "config/CommandLineOption.h"
#include "config/Config.h"
#include "utils/InfomapError.h"
#include "config/OutputFormats.h"
#include "output/OutputPlan.h"
#include "output/OutputPreflight.h"
#include "config/ParameterCatalog.h"
#include "config/ProgramInterface.h"
#include "output/RunMetadata.h"
#include "utils/FileSystem.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

using infomap::Config;

std::vector<std::string> resultKeysFor(const Config& config, infomap::OutputPhase phase)
{
  std::vector<std::string> keys;
  for (const auto& artifact : infomap::planOutputArtifacts(config, phase)) {
    keys.push_back(artifact.resultKey);
  }
  return keys;
}

const infomap::ParameterSpec* findParameter(const std::string& longName)
{
  for (const auto& parameter : infomap::parameterCatalog()) {
    if (parameter.longName == longName) {
      return &parameter;
    }
  }
  return nullptr;
}

TEST_CASE("Config accepts no-file-output without an output directory [fast][core][config][cli]")
{
  CHECK_NOTHROW(Config("input.net --silent --no-file-output", true));

  const Config config("input.net --silent --no-file-output", true);
  CHECK(config.noFileOutput);
  CHECK(config.outDirectory.empty());
  CHECK(config.networkFile == "input.net");
}

TEST_CASE("Config parses flow model selection and output formats [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output --flow-model precomputed --output json,tree", true);
  CHECK(infomap::flowModelToString(config.flowModel) == std::string("precomputed"));
  CHECK(config.printJson);
  CHECK(config.printTree);
}

TEST_CASE("Flow model names map to runtime values [fast][core][config][cli]")
{
  const std::vector<std::pair<std::string, int>> expected = {
    { "undirected", static_cast<int>(infomap::FlowModel::undirected) },
    { "directed", static_cast<int>(infomap::FlowModel::directed) },
    { "undirdir", static_cast<int>(infomap::FlowModel::undirdir) },
    { "outdirdir", static_cast<int>(infomap::FlowModel::outdirdir) },
    { "rawdir", static_cast<int>(infomap::FlowModel::rawdir) },
    { "precomputed", static_cast<int>(infomap::FlowModel::precomputed) },
  };

  CHECK(infomap::flowModelNames().size() == expected.size());
  for (const auto& entry : expected) {
    infomap::FlowModel parsed = infomap::FlowModel::undirected;
    CHECK(infomap::parseFlowModel(entry.first, parsed));
    CHECK(parsed == entry.second);
    CHECK(infomap::flowModelToString(parsed) == entry.first);
  }
}

TEST_CASE("Parameter catalog flow model choices match runtime flow model names [fast][core][config][cli]")
{
  const auto& expected = infomap::flowModelNames();

  const auto* flowModel = findParameter("flow-model");
  REQUIRE(flowModel != nullptr);
  CHECK(flowModel->choices == expected);
}

TEST_CASE("Config treats directed shorthand as directed flow model [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output --directed", true);
  CHECK(infomap::flowModelToString(config.flowModel) == std::string("directed"));

  const Config aliasPrecedence("input.net --silent --no-file-output --flow-model undirected --directed", true);
  CHECK(infomap::flowModelToString(aliasPrecedence.flowModel) == std::string("directed"));
}

TEST_CASE("Config adapts parsed runtime defaults after registration [fast][core][config][cli]")
{
  const Config regularized("input.net --silent --no-file-output --regularized", true);
  CHECK(regularized.regularized);
  CHECK(regularized.recordedTeleportation);

  const Config noInfomap("input.net --silent --no-file-output --no-infomap --num-trials 4", true);
  CHECK(noInfomap.noInfomap);
  CHECK(noInfomap.numTrials == 1);

  const Config libraryConfig("--silent", false);
  CHECK(libraryConfig.noFileOutput);
  CHECK(libraryConfig.outDirectory.empty());
}

TEST_CASE("Config construction applies cross-field invariants from flags [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output --flow-model directed --regularized --num-trials 4", true);

  CHECK(config.isCLI);
  CHECK(config.networkFile == "input.net");
  CHECK(config.noFileOutput);
  CHECK(config.regularized);
  CHECK(config.numTrials == 4);
  CHECK(infomap::flowModelToString(config.flowModel) == std::string("directed"));
  // applyOptionInteractions: regularized implies recordedTeleportation
  CHECK(config.recordedTeleportation);
  CHECK_FALSE(config.parsedOptions.empty());
}

TEST_CASE("--pretty warns that it is a deprecated no-op, and only when typed [fast][core][config][cli]")
{
  // The flag has been a no-op since pretty output became the only rendering, and
  // 3.0 removes it from the command line (#756); until now no surface said so
  // (#915). The warning must be tied to the flag being typed, not to the value
  // it leaves behind, which is the same either way.
  const auto warningsFor = [](const std::string& flags) {
    std::ostringstream captured;
    {
      infomap::test::ScopedLogCapture capture(captured);
      const Config config(flags, true);
      CHECK(config.prettyOutput);
    }
    return captured.str();
  };

  const auto typed = warningsFor("input.net --no-file-output --pretty");
  CHECK(typed.find("--pretty") != std::string::npos);
  CHECK(typed.find("deprecated") != std::string::npos);

  // The negated spelling is the same option and gets the same notice.
  const auto negated = warningsFor("input.net --no-file-output --no-pretty");
  CHECK(negated.find("deprecated") != std::string::npos);

  // Not typed: nothing about pretty on the console.
  const auto absent = warningsFor("input.net --no-file-output --num-trials 2");
  CHECK(absent.find("pretty") == std::string::npos);

  // --silent mutes it like every other warning, since it fires after Log::init.
  const auto silenced = warningsFor("input.net --no-file-output --silent --pretty");
  CHECK(silenced.empty());
}

TEST_CASE("A rejected command line hands its usage hint to whoever prints the error [fast][core][config][cli]")
{
  // The version-and-usage hint used to be written to the log for every caller. The
  // log is stdout, so the command line printed it there while the error itself went
  // to stderr. It now travels on the error: the command line prints both on stderr
  // (infomap::run), and a library caller still finds the hint on its log.
  struct Rejection {
    std::string logged;
    std::string usage;
  };
  const auto reject = [](const std::string& flags, bool isCLI) {
    Rejection rejection;
    std::ostringstream captured;
    {
      infomap::test::ScopedLogCapture capture(captured);
      try {
        const Config config(flags, isCLI);
        FAIL("the flags were accepted: " << flags);
      } catch (const infomap::UsageError& e) {
        CHECK(std::string(e.what()) == "Unrecognized option: '--bogus-flag'");
        rejection.usage = e.usage();
      }
    }
    rejection.logged = captured.str();
    return rejection;
  };

  const auto cli = reject("input.net --no-file-output --bogus-flag", true);
  CHECK(cli.logged.empty());
  CHECK(cli.usage.find("Infomap version") != std::string::npos);
  CHECK(cli.usage.find("Usage: Infomap network_file out_directory [options].") != std::string::npos);

  const auto library = reject("--bogus-flag", false);
  CHECK_FALSE(library.usage.empty());
  CHECK(library.logged == library.usage);

  // --silent mutes the hint wherever it would have gone.
  const auto silentCli = reject("input.net --no-file-output --silent --bogus-flag", true);
  CHECK(silentCli.logged.empty());
  CHECK(silentCli.usage.empty());

  const auto silentLibrary = reject("--silent --bogus-flag", false);
  CHECK(silentLibrary.logged.empty());
  CHECK(silentLibrary.usage.empty());
}

TEST_CASE("Config refuses a number with something after it [fast][core][config][cli]")
{
  CHECK(Config("--markov-time 1.5 --clu-level 2 --silent").markovTime == 1.5);

  for (const char* flags : { "--markov-time 1,5", "--markov-time 1abc", "--markov-time 0x2", "--clu-level 1.5", "--teleportation-probability 0.1x" }) {
    CAPTURE(flags);
    CHECK_THROWS_WITH_AS(Config(std::string(flags) + " --silent"), doctest::Contains("as argument to option"), std::runtime_error);
  }
}

TEST_CASE("Config construction applies runtime output interactions [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output --verbose --pretty --print-all-trials --num-trials 1 --output json", true);

  CHECK(config.isCLI);
  CHECK(config.parsedString == "input.net --silent --no-file-output --verbose --pretty --print-all-trials --num-trials 1 --output json");
  CHECK_FALSE(config.parsedOptions.empty());
  CHECK(config.verbosity == 1);
  // Pretty is the base layer at every verbosity; -v adds diagnostics on top
  // rather than disabling pretty.
  CHECK(config.prettyOutput);
  // applyRuntimeOutputInteractions: printAllTrials requires numTrials >= 2
  CHECK_FALSE(config.printAllTrials);
  CHECK(config.printJson);
  CHECK_FALSE(config.printTree);
  // applyOutputNameDefault: outName derives from networkFile when not set
  CHECK(config.outName == "input");
}

TEST_CASE("adaptDefaults applies invariants when called on a library-mutated config [fast][core][config][library]")
{
  Config config;
  config.outputFormats = "tree";
  config.regularized = true;
  config.noInfomap = true;
  config.numTrials = 7;
  config.networkFile = "graph.net";

  config.adaptDefaults();

  // applyLibraryOutputDefaults: non-CLI with empty outDirectory implies noFileOutput
  CHECK(config.noFileOutput);
  // applyOptionInteractions: regularized -> recordedTeleportation, noInfomap -> numTrials = 1
  CHECK(config.recordedTeleportation);
  CHECK(config.numTrials == 1);
  // applyOutputNameDefault: outName derives from networkFile
  CHECK(config.outName == "graph");
}

TEST_CASE("Pretty output is always on; --pretty/--no-pretty are deprecated no-ops [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output --pretty", true);
  CHECK(config.prettyOutput);

  // --no-pretty is a deprecated no-op: pretty output stays enabled.
  const Config negatedConfig("input.net --silent --no-file-output --no-pretty", true);
  CHECK(negatedConfig.prettyOutput);

  // The default (no flag at all) is pretty as well.
  const Config defaultConfig("input.net --silent --no-file-output", true);
  CHECK(defaultConfig.prettyOutput);
}

TEST_CASE("A warning names each argument that is not read [fast][core][config][cli]")
{
  const auto logOf = [](const std::string& flags) {
    std::ostringstream log;
    {
      const infomap::test::ScopedLogCapture capture(log);
      const Config config("input.net . --no-file-output " + flags, true);
      CHECK(config.numTrials == 1);
    }
    return log.str();
  };

  CHECK(logOf("--two-level").find("is not read") == std::string::npos);
  const auto log = logOf("5 --two-level other.net");
  CHECK(log.find("'5'") != std::string::npos);
  CHECK(log.find("'other.net'") != std::string::npos);
}

TEST_CASE("Config parses parallel trials flag [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output --num-trials 4 --parallel-trials", true);
  CHECK(config.numTrials == 4);
  CHECK(config.parallelTrials);

  const auto* parameter = findParameter("parallel-trials");
  REQUIRE(parameter != nullptr);
  CHECK(parameter->group == infomap::OptionGroup::Accuracy);
  CHECK(parameter->isAdvanced);
  CHECK_FALSE(parameter->requireArgument);
}

TEST_CASE("Config parses converge flag and treats num-trials as a cap [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output --num-trials 30 --converge", true);
  CHECK(config.convergeTrials);
  CHECK(config.numTrials == 30); // explicit -N stays the cap

  const auto* parameter = findParameter("converge");
  REQUIRE(parameter != nullptr);
  CHECK(parameter->group == infomap::OptionGroup::Accuracy);
  CHECK_FALSE(parameter->requireArgument);
}

TEST_CASE("Config uses a default cap for converge without explicit num-trials [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output --converge", true);
  CHECK(config.convergeTrials);
  // Local copy avoids odr-use of the constexpr member (C++14: no out-of-line def).
  const unsigned int defaultCap = Config::convergeDefaultMaxTrials;
  CHECK(config.numTrials == defaultCap);
}

TEST_CASE("Config honors an explicit single-trial cap for converge [fast][core][config][cli]")
{
  // -N 1 --converge used to be rewritten to the default cap, because numTrials
  // == 1 doubled as the "no explicit -N" sentinel. A cap of one makes --converge
  // a no-op, which is a legitimate thing to ask for, and silently running the
  // default cap's worth of trials instead can change the reported result.
  const unsigned int defaultCap = Config::convergeDefaultMaxTrials;

  const Config explicitOne("input.net --silent --no-file-output --num-trials 1 --converge", true);
  CHECK(explicitOne.convergeTrials);
  CHECK(explicitOne.numTrials == 1);

  // The short form is the same option, so it must behave identically.
  const Config shortForm("input.net --silent --no-file-output -N 1 --converge", true);
  CHECK(shortForm.numTrials == 1);

  // And the default cap still applies when the count is left unsaid.
  const Config implicit("input.net --silent --no-file-output --converge", true);
  CHECK(implicit.numTrials == defaultCap);
}

TEST_CASE("Converge keeps a library-set trial cap that no option recorded [fast][core][config][library]")
{
  // A library caller mutates the struct and calls adaptDefaults(), so parsedOptions
  // is empty and cannot say whether the count was chosen. Provenance alone would
  // read that as "not given" and overwrite it; the value has to be consulted too.
  Config chosenCap;
  chosenCap.networkFile = "graph.net";
  chosenCap.numTrials = 4;
  chosenCap.convergeTrials = true;
  chosenCap.adaptDefaults();
  CHECK(chosenCap.parsedOptions.empty());
  CHECK(chosenCap.numTrials == 4);

  // Left at the default, the library path still gets the default cap -- there is no
  // provenance to distinguish "untouched" from "deliberately 1" without an option.
  const unsigned int defaultCap = Config::convergeDefaultMaxTrials;
  Config untouched;
  untouched.networkFile = "graph.net";
  untouched.convergeTrials = true;
  untouched.adaptDefaults();
  CHECK(untouched.numTrials == defaultCap);
}

TEST_CASE("Config rejects converge combined with parallel trials [fast][core][config][cli]")
{
  CHECK_THROWS_AS(Config("input.net --silent --no-file-output --converge --parallel-trials --num-trials 10", true), std::runtime_error);
}

TEST_CASE("Config rejects converge combined with distributed sharding [fast][core][config][cli]")
{
  CHECK_THROWS_AS(Config("input.net --silent --no-file-output --converge --trial-offset 5", true), std::runtime_error);
  CHECK_THROWS_AS(Config("input.net --silent --no-file-output --converge --trial-results shard.json", true), std::runtime_error);
}

TEST_CASE("Config parses run report flags [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output --timing-json timing.json --summary-json summary.json --memory-report --manifest-json manifest.json", true);

  CHECK(config.timingJsonPath == "timing.json");
  CHECK(config.summaryJsonPath == "summary.json");
  CHECK(config.memoryReport);
  CHECK(config.runManifestPath == "manifest.json");

  const auto* timingJson = findParameter("timing-json");
  REQUIRE(timingJson != nullptr);
  CHECK(timingJson->group == infomap::OptionGroup::Output);
  CHECK(timingJson->isAdvanced);
  CHECK(timingJson->requireArgument);

  const auto* summaryJson = findParameter("summary-json");
  REQUIRE(summaryJson != nullptr);
  CHECK(summaryJson->group == infomap::OptionGroup::Output);
  CHECK(summaryJson->isAdvanced);
  CHECK(summaryJson->requireArgument);

  const auto* memoryReport = findParameter("memory-report");
  REQUIRE(memoryReport != nullptr);
  CHECK(memoryReport->group == infomap::OptionGroup::Output);
  CHECK(memoryReport->isAdvanced);
  CHECK_FALSE(memoryReport->requireArgument);

  const auto* runManifest = findParameter("manifest-json");
  REQUIRE(runManifest != nullptr);
  CHECK(runManifest->group == infomap::OptionGroup::Output);
  CHECK(runManifest->isAdvanced);
  CHECK(runManifest->requireArgument);
}

TEST_CASE("Config parses batch output safety flags [fast][core][config][cli]")
{
  const Config defaultConfig("input.net --silent --no-file-output", true);
  CHECK(defaultConfig.overwriteOutput());

  const Config strictConfig("input.net --silent --no-file-output --no-overwrite", true);
  CHECK_FALSE(strictConfig.overwriteOutput());

  // --overwrite was removed; only --no-overwrite opts into strict mode.
  CHECK_THROWS_AS(Config("input.net --silent --no-file-output --overwrite", true), std::runtime_error);

  const auto* noOverwrite = findParameter("no-overwrite");
  REQUIRE(noOverwrite != nullptr);
  CHECK(noOverwrite->group == infomap::OptionGroup::Output);
  CHECK(noOverwrite->isAdvanced);
  CHECK_FALSE(noOverwrite->requireArgument);

  CHECK(findParameter("overwrite") == nullptr);
}

TEST_CASE("Config fingerprint ignores presentation output options [fast][core][config][cli]")
{
  const Config base("input.net --silent --no-file-output --seed 7 --num-trials 2 --flow-model directed", true);
  const Config cosmetic("input.net --pretty --verbose --no-file-output --seed 7 --num-trials 2 --flow-model directed --timing-json timing.json --summary-json summary.json", true);
  const Config changed("input.net --silent --no-file-output --seed 8 --num-trials 2 --flow-model directed", true);

  CHECK(infomap::configFingerprint(base) == infomap::configFingerprint(cosmetic));
  CHECK(infomap::configFingerprint(base) != infomap::configFingerprint(changed));
  CHECK(infomap::canonicalConfigJson(base).find("\"seed\":7") != std::string::npos);
}

TEST_CASE("An instance has its settings and is not one of them [fast][core][config]")
{
  static_assert(!std::is_base_of<Config, infomap::InfomapBase>::value, "the settings are reached through getConfig()");

  infomap::InfomapWrapper im("--two-level --seed 7");
  CHECK(im.getConfig().twoLevel);
  im.setTwoLevel(false).setNumTrials(3);
  im.getConfig().markovTime = 2;
  const infomap::InfomapWrapper& constIm = im;
  CHECK_FALSE(constIm.getConfig().twoLevel);
  CHECK(constIm.getConfig().numTrials == 3);
  CHECK(constIm.getConfig().markovTime == 2);

  im.setConfig(Config("--directed"));
  CHECK(im.getConfig().directed);
  CHECK(im.getConfig().numTrials == 1);
}

TEST_CASE("A search in a part of the tree takes over every setting except those named here [fast][core][config]")
{
  // Every setting in the canonical JSON that can be given is given with another value than its
  // default, so a setting that a sub-Infomap loses shows up as a change
  Config config;
  config.recordedTeleportation = config.teleportToNodes = config.noSelfLinks = true;
  config.markovTime = 2;
  config.minimumCodelengthImprovement = 1e-3;
  config.minimumSingleNodeCodelengthImprovement = 1e-4;
  config.minimumRelativeTuneIterationImprovement = 1e-2;
  config.randomizeCoreLoopLimit = config.noCoarseTune = config.preferModularSolution = true;
  config.numRandomMoves = config.maxDegreeForRandomMoves = 7;
  config.variableMarkovTimeMinLocalScale = 3;
  config.seedToRandomNumberGenerator = 7;
  config.coreLoopLimit = config.levelAggregationLimit = config.tuneIterationLimit = 3;
  config.onlySuperModules = true;
  config.fastHierarchicalSolution = 2;
  config.preferredNumberOfModules = 4;
  config.preferredNumberOfLevels = 5;
  config.preferredNumberOfLevelsStrength = 6;

  Config expected = config;
  expected.preferredNumberOfModules = 0;
  CHECK(infomap::canonicalConfigJson(config.forSubInfomap()) == infomap::canonicalConfigJson(expected));

  const Config defaults;
  expected.coreLoopLimit = defaults.coreLoopLimit;
  expected.levelAggregationLimit = expected.tuneIterationLimit = 0;
  expected.onlySuperModules = false;
  expected.fastHierarchicalSolution = 0;
  expected.preferredNumberOfLevels = 0;
  expected.preferredNumberOfLevelsStrength = defaults.preferredNumberOfLevelsStrength;
  CHECK(infomap::canonicalConfigJson(config.forSuperInfomap()) == infomap::canonicalConfigJson(expected));
}

TEST_CASE("Config fingerprint ignores the input path [fast][core][config][cli]")
{
  // Input identity is captured by the input fingerprint, not the config
  // fingerprint, so the same algorithm config over a different path matches.
  const Config a("a.net --silent --no-file-output --seed 7 --num-trials 2", true);
  const Config b("sub/dir/b.net --silent --no-file-output --seed 7 --num-trials 2", true);

  CHECK(infomap::configFingerprint(a) == infomap::configFingerprint(b));
  CHECK(infomap::canonicalConfigJson(a).find(".net") == std::string::npos);
}

TEST_CASE("Config fingerprint round-trips double precision [fast][core][config][cli]")
{
  // Default stream precision (6) would collapse these to the same string.
  const Config base("input.net --silent --no-file-output --markov-time 1.0", true);
  const Config nudged("input.net --silent --no-file-output --markov-time 1.0000000001", true);

  CHECK(infomap::configFingerprint(base) != infomap::configFingerprint(nudged));
}

TEST_CASE("Config fingerprint tracks multilayer relax settings [fast][core][config][cli]")
{
  const Config base("input.net --silent --no-file-output", true);
  const Config relaxed("input.net --silent --no-file-output --multilayer-relax-rate 0.3", true);

  CHECK(infomap::configFingerprint(base) != infomap::configFingerprint(relaxed));
}

TEST_CASE("Config parses fingerprint-only CLI flag [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output --print-config-fingerprint", true);

  CHECK(config.printConfigFingerprint);

  const auto* parameter = findParameter("print-config-fingerprint");
  REQUIRE(parameter != nullptr);
  CHECK(parameter->group == infomap::OptionGroup::Output);
  CHECK(parameter->isAdvanced);
  CHECK_FALSE(parameter->requireArgument);
}

TEST_CASE("Config rejects two stdout run report streams [fast][core][config][cli]")
{
  CHECK_THROWS_WITH_AS(
      Config("input.net --silent --no-file-output --timing-json - --summary-json -", true),
      "--timing-json - and --summary-json - cannot both write to stdout",
      std::runtime_error);
  CHECK_THROWS_WITH_AS(
      Config("input.net --silent --no-file-output --summary-json - --manifest-json -", true),
      "--summary-json - and --manifest-json - cannot both write to stdout",
      std::runtime_error);
}

TEST_CASE("Config rejects memory report without timing JSON [fast][core][config][cli]")
{
  CHECK_THROWS_WITH_AS(
      Config("input.net --silent --no-file-output --memory-report", true),
      "--memory-report requires --timing-json",
      std::runtime_error);

  CHECK_THROWS_WITH_AS(
      Config("input.net --silent --no-file-output --summary-json summary.json --memory-report", true),
      "--memory-report requires --timing-json",
      std::runtime_error);
}

TEST_CASE("Config requires silent mode for stdout run reports [fast][core][config][cli]")
{
  CHECK_THROWS_WITH_AS(
      Config("input.net --no-file-output --timing-json -", true),
      "--timing-json - requires --silent",
      std::runtime_error);
  CHECK_THROWS_WITH_AS(
      Config("input.net --no-file-output --summary-json -", true),
      "--summary-json - requires --silent",
      std::runtime_error);
  CHECK_THROWS_WITH_AS(
      Config("input.net --no-file-output --manifest-json -", true),
      "--manifest-json - requires --silent",
      std::runtime_error);

  CHECK_NOTHROW(Config("input.net --silent --no-file-output --timing-json -", true));
  CHECK_NOTHROW(Config("input.net --silent --no-file-output --summary-json -", true));
  CHECK_NOTHROW(Config("input.net --silent --no-file-output --manifest-json -", true));
}

TEST_CASE("Config accepts zero sentinel limits [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output --core-level-limit 0 --tune-iteration-limit 0", true);
  CHECK(config.levelAggregationLimit == 0);
  CHECK(config.tuneIterationLimit == 0);
}

TEST_CASE("Config rejects unknown flow models and output formats [fast][core][config][cli]")
{
  CHECK_THROWS_WITH_AS(Config("input.net --silent --no-file-output --flow-model unknown", true), "Unrecognized flow model: 'unknown'", std::runtime_error);
  CHECK_THROWS_AS(Config("input.net --silent --no-file-output --output tree,unknown", true), std::runtime_error);
}

TEST_CASE("Feature-gated option follows compile-time flag [fast][core][config][cli]")
{
#if INFOMAP_FEATURE_TEST_FEATURE
  CHECK(findParameter("test-feature") != nullptr);

  const Config config("input.net --silent --no-file-output --test-feature", true);
  CHECK(config.testFeature);
#else
  CHECK(findParameter("test-feature") == nullptr);
  CHECK_THROWS_AS(Config("input.net --silent --no-file-output --test-feature", true), std::runtime_error);
#endif
}

TEST_CASE("Output format manifest describes CLI formats and compatible filenames [fast][core][config][cli]")
{
  const std::vector<std::string> expectedOptions = {
    "clu",
    "tree",
    "ftree",
    "newick",
    "json",
    "csv",
    "network",
    "states",
    "flow",
  };
  CHECK(infomap::outputFormatNames() == expectedOptions);

  std::map<std::string, std::vector<std::string>> expectedFiles = {
    { "clu", { "network.clu", "network_states.clu" } },
    { "tree", { "network.tree", "network_states.tree" } },
    { "ftree", { "network.ftree", "network_states.ftree" } },
    { "newick", { "network.nwk", "network_states.nwk" } },
    { "json", { "network.json", "network_states.json" } },
    { "csv", { "network.csv", "network_states.csv" } },
    { "network", { "network.net", "network_states_as_physical.net" } },
    { "states", { "network_states.net" } },
    { "flow", { "network_flow.net", "network_states_as_physical_flow.net" } },
  };

  for (const auto& optionName : expectedOptions) {
    const auto* format = infomap::findOutputFormat(optionName);
    REQUIRE(format != nullptr);
    std::vector<std::string> filenames;
    for (const auto& file : format->files) {
      filenames.push_back(infomap::outputFilename("network", file));
    }
    CHECK(filenames == expectedFiles[optionName]);
  }
}

TEST_CASE("Output format manifest result keys stay unique [fast][core][config][cli]")
{
  std::set<std::string> resultKeys;
  for (const auto& format : infomap::outputFormats()) {
    for (const auto& file : format.files) {
      CHECK(resultKeys.insert(file.resultKey).second);
    }
  }
  CHECK(resultKeys.count("json_states") == 1);
  CHECK(resultKeys.count("flow_as_physical") == 1);
}

TEST_CASE("Output plan expands first-order modular artifacts [fast][core][config][output]")
{
  Config config;
  config.outName = "network";
  config.printTree = true;

  const auto artifacts = infomap::planOutputArtifacts(config, infomap::OutputPhase::AfterPartition);

  REQUIRE(artifacts.size() == 1);
  CHECK(artifacts.front().resultKey == "tree");
  CHECK(artifacts.front().label == "tree");
  CHECK(artifacts.front().filename == "network.tree");
  CHECK(artifacts.front().kind == infomap::OutputKind::Tree);
  CHECK_FALSE(artifacts.front().states);
}

TEST_CASE("Output plan expands state and physical modular artifacts [fast][core][config][output]")
{
  Config config;
  config.outName = "network";
  config.printTree = true;
  config.setStateOutput();

  const auto artifacts = infomap::planOutputArtifacts(config, infomap::OutputPhase::AfterPartition);

  REQUIRE(artifacts.size() == 2);
  CHECK(resultKeysFor(config, infomap::OutputPhase::AfterPartition) == std::vector<std::string> { "tree", "tree_states" });
  CHECK(artifacts[0].label == "physical tree");
  CHECK(artifacts[0].filename == "network.tree");
  CHECK_FALSE(artifacts[0].states);
  CHECK(artifacts[1].label == "state tree");
  CHECK(artifacts[1].filename == "network_states.tree");
  CHECK(artifacts[1].states);
}

TEST_CASE("Output plan assigns network artifacts to write phases [fast][core][config][output]")
{
  Config config;
  config.outName = "network";
  config.printClu = true;
  config.printTree = true;
  config.printFlowNetwork = true;
  config.printPajekNetwork = true;
  config.printStateNetwork = true;
  config.setStateOutput();

  CHECK(resultKeysFor(config, infomap::OutputPhase::BeforeFlow) == std::vector<std::string> { "states", "states_as_physical" });
  CHECK(resultKeysFor(config, infomap::OutputPhase::AfterFlow) == std::vector<std::string> { "flow_as_physical" });
  CHECK(resultKeysFor(config, infomap::OutputPhase::AfterPartition) == std::vector<std::string> { "tree", "tree_states", "clu", "clu_states" });

  for (const auto phase : { infomap::OutputPhase::BeforeFlow, infomap::OutputPhase::AfterFlow, infomap::OutputPhase::AfterPartition }) {
    for (const auto& artifact : infomap::planOutputArtifacts(config, phase)) {
      const auto& files = infomap::outputFormat(artifact.kind).files;
      CHECK(std::count_if(files.begin(), files.end(), [&](const infomap::OutputFileFormat& file) { return file.resultKey == artifact.resultKey; }) == 1);
    }
  }
}

TEST_CASE("Output plan applies trial suffix before format suffix [fast][core][config][output]")
{
  Config config;
  config.outDirectory = "out/";
  config.outName = "network";
  config.printTree = true;
  config.printAllTrials = true;
  config.numTrials = 3;

  const auto artifacts = infomap::planOutputArtifacts(config, infomap::OutputPhase::AfterPartition, 2);

  REQUIRE(artifacts.size() == 1);
  CHECK(infomap::outputBasename(config, 2) == "out/network_trial_2");
  CHECK(artifacts.front().filename == "out/network_trial_2.tree");
}

TEST_CASE("Output preflight refuses to write over the run's own input [fast][core][config][output]")
{
  // `Infomap ml.net . -o network` plans ./ml.net for the Pajek output, which is
  // the input itself. It used to overwrite it and exit 0, replacing the network
  // with Infomap's own dump of it. First-order input, which is what this config
  // describes -- higher-order input takes the `_states_as_physical` name and does
  // not collide, which the write-phase case below pins down.
  Config config;
  config.networkFile = "ml.net";
  config.outDirectory = "./";
  config.outName = "ml";
  config.printPajekNetwork = true;

  CHECK_THROWS_AS(infomap::preflightOutputTargets(config, infomap::HigherOrderInput::No), infomap::InfomapError);

  try {
    infomap::preflightOutputTargets(config, infomap::HigherOrderInput::No);
    FAIL("expected the input collision to be rejected");
  } catch (const infomap::InfomapError& e) {
    CHECK(e.code() == infomap::ExitCode::OutputError);
    // The message has to name the file, or the user cannot tell which of several
    // inputs collided.
    CHECK(std::string(e.what()).find("ml.net") != std::string::npos);
  }
}

TEST_CASE("Output preflight input check ignores the overwrite policy [fast][core][config][output]")
{
  // --no-overwrite is not the mitigation: it rejects every ordinary re-run, so
  // the input check has to hold under the default permissive policy too.
  Config config;
  config.networkFile = "net.json";
  config.outDirectory = "";
  config.outName = "net";
  config.printJson = true;

  REQUIRE(config.overwriteOutput());
  CHECK_THROWS_AS(infomap::preflightOutputTargets(config, infomap::HigherOrderInput::No), infomap::InfomapError);
}

TEST_CASE("Output preflight protects every input the run reads [fast][core][config][output]")
{
  const auto collides = [](void (*attach)(Config&)) {
    Config config;
    config.networkFile = "input.net";
    config.outDirectory = "";
    config.outName = "seed";
    config.printTree = true;
    attach(config);
    try {
      infomap::preflightOutputTargets(config, infomap::HigherOrderInput::No);
    } catch (const infomap::InfomapError&) {
      return true;
    }
    return false;
  };

  CHECK(collides([](Config& c) { c.clusterDataFile = "seed.tree"; }));
  CHECK(collides([](Config& c) { c.metaDataFile = "seed.tree"; }));
  CHECK(collides([](Config& c) { c.additionalInput.push_back("seed.tree"); }));
  // A basename that shares nothing with any input is fine.
  CHECK_FALSE(collides([](Config& c) { c.clusterDataFile = "other.tree"; }));
}

TEST_CASE("Output preflight names the option that owns a colliding report path [fast][core][config][output]")
{
  // A report path is given directly, so --out-name cannot move it and suggesting
  // it would be useless advice. The message has to name the owning option.
  Config config;
  config.networkFile = "run.json";
  config.outDirectory = "";
  config.outName = "run";
  config.summaryJsonPath = "run.json";

  try {
    infomap::preflightOutputTargets(config, infomap::HigherOrderInput::No);
    FAIL("expected the report-path collision to be rejected");
  } catch (const infomap::InfomapError& e) {
    const std::string message = e.what();
    CHECK(message.find("--summary-json") != std::string::npos);
    CHECK(message.find("--out-name") == std::string::npos);
  }

  // A basename-derived artifact keeps the basename guidance.
  Config artifactCollision;
  artifactCollision.networkFile = "run.tree";
  artifactCollision.outDirectory = "";
  artifactCollision.outName = "run";
  artifactCollision.printTree = true;

  try {
    infomap::preflightOutputTargets(artifactCollision, infomap::HigherOrderInput::No);
    FAIL("expected the artifact collision to be rejected");
  } catch (const infomap::InfomapError& e) {
    const std::string message = e.what();
    CHECK(message.find("--out-name") != std::string::npos);
    CHECK(message.find("--summary-json") == std::string::npos);
  }
}

TEST_CASE("Output preflight compares paths through './' [fast][core][config][output]")
{
  // The reachable form: the input is given bare and the output directory is ".",
  // so the planned path differs from the input as a string but names the same file.
  Config config;
  config.networkFile = "net.tree";
  config.outDirectory = "./";
  config.outName = "net";
  config.printTree = true;

  CHECK_THROWS_AS(infomap::preflightOutputTargets(config, infomap::HigherOrderInput::No), infomap::InfomapError);
}

TEST_CASE("Output preflight anchors relative paths to the working directory [fast][core][config][output]")
{
  // The two sides need not be given in the same form. `Infomap ml.net $PWD -o network`
  // plans $PWD/ml.net, which is the input; comparing the strings as given matched
  // neither way round, and the input was overwritten at exit 0.
  //
  // Reading the working directory through the same function the guard uses is the
  // point: an empty result means the guard's anchoring is silently off, and this
  // test should say so rather than skip.
  const std::string cwd = infomap::currentWorkingDirectory();
  REQUIRE_FALSE(cwd.empty());

  Config relativeInput;
  relativeInput.networkFile = "ml.net";
  relativeInput.outDirectory = cwd + "/";
  relativeInput.outName = "ml";
  relativeInput.printPajekNetwork = true;
  CHECK_THROWS_AS(infomap::preflightOutputTargets(relativeInput, infomap::HigherOrderInput::No), infomap::InfomapError);

  Config absoluteInput;
  absoluteInput.networkFile = cwd + "/ml.net";
  absoluteInput.outDirectory = "./";
  absoluteInput.outName = "ml";
  absoluteInput.printPajekNetwork = true;
  CHECK_THROWS_AS(infomap::preflightOutputTargets(absoluteInput, infomap::HigherOrderInput::No), infomap::InfomapError);

  // Report paths are given directly, so they mix forms just as easily.
  Config absoluteReport;
  absoluteReport.networkFile = "run.json";
  absoluteReport.outDirectory = "";
  absoluteReport.outName = "run";
  absoluteReport.summaryJsonPath = cwd + "/run.json";
  CHECK_THROWS_AS(infomap::preflightOutputTargets(absoluteReport, infomap::HigherOrderInput::No), infomap::InfomapError);

#ifdef _WIN32
  // A UNC path and a root-relative one with the same tail name different files, and
  // the leading "\\" is the only thing that says so. Folding it away made this a
  // refusal of a run that overwrites nothing.
  Config uncVersusRootRelative;
  uncVersusRootRelative.networkFile = "\\\\server\\share\\net.tree";
  uncVersusRootRelative.outDirectory = "\\server\\share\\";
  uncVersusRootRelative.outName = "net";
  uncVersusRootRelative.printTree = true;
  REQUIRE(uncVersusRootRelative.overwriteOutput());
  CHECK_NOTHROW(infomap::preflightOutputTargets(uncVersusRootRelative, infomap::HigherOrderInput::No));

  // Two UNC paths that do name the same file must still be caught.
  Config uncCollision;
  uncCollision.networkFile = "\\\\server\\share\\net.tree";
  uncCollision.outDirectory = "\\\\server\\share\\";
  uncCollision.outName = "net";
  uncCollision.printTree = true;
  CHECK_THROWS_AS(infomap::preflightOutputTargets(uncCollision, infomap::HigherOrderInput::No), infomap::InfomapError);
#endif

#ifndef _WIN32
  // "a:/net.tree" is a relative path into a directory named "a:" here, however much
  // it looks like a Windows drive. Treating it as absolute would skip the anchoring.
  Config driveLetterLookalike;
  driveLetterLookalike.networkFile = "a:/net.tree";
  driveLetterLookalike.outDirectory = cwd + "/a:/";
  driveLetterLookalike.outName = "net";
  driveLetterLookalike.printTree = true;
  CHECK_THROWS_AS(infomap::preflightOutputTargets(driveLetterLookalike, infomap::HigherOrderInput::No), infomap::InfomapError);
#endif

  // Anchoring must not turn a different directory into a collision.
  Config elsewhere;
  elsewhere.networkFile = "ml.net";
  elsewhere.outDirectory = cwd + "/out/";
  elsewhere.outName = "ml";
  elsewhere.printPajekNetwork = true;
  REQUIRE(elsewhere.overwriteOutput());
  CHECK_NOTHROW(infomap::preflightOutputTargets(elsewhere, infomap::HigherOrderInput::No));
}

#ifndef _WIN32
TEST_CASE("Output preflight sees the input through \"..\" and symbolic links [fast][core][config][output]")
{
  // `Infomap net.net ../dir -o network`, run in dir, replaced the input at exit 0: the paths
  // differ as strings. So did an output directory reached through a symbolic link, as a home
  // directory often is on a cluster, where the working directory is the physical path.
  const std::string directory = infomap::test::tempFilePath("preflight_aliases");
  const std::string name = directory.substr(directory.find_last_of('/') + 1);
  const std::string linkedDirectory = directory + "_link";
  REQUIRE(mkdir(directory.c_str(), 0777) == 0);
  REQUIRE(symlink(directory.c_str(), linkedDirectory.c_str()) == 0);
  {
    std::ofstream(directory + "/net.net") << "1 2\n";
  }
  REQUIRE(symlink("net.net", (directory + "/alias.net").c_str()) == 0);

  auto planFor = [&](const std::string& networkFile, const std::string& outDirectory, const std::string& outName) {
    Config config;
    config.networkFile = networkFile;
    config.outDirectory = outDirectory;
    config.outName = outName;
    config.printPajekNetwork = true;
    return config;
  };

  CHECK_THROWS_AS(infomap::preflightOutputTargets(planFor(directory + "/net.net", directory + "/../" + name + "/", "net"), infomap::HigherOrderInput::No), infomap::InfomapError);
  CHECK_THROWS_AS(infomap::preflightOutputTargets(planFor(directory + "/net.net", linkedDirectory + "/", "net"), infomap::HigherOrderInput::No), infomap::InfomapError);
  // An input that is a link to the output would be replaced through it
  CHECK_THROWS_AS(infomap::preflightOutputTargets(planFor(directory + "/alias.net", directory + "/", "net"), infomap::HigherOrderInput::No), infomap::InfomapError);
  // Writing the link itself replaces the link, and the input it points to is kept
  CHECK_NOTHROW(infomap::preflightOutputTargets(planFor(directory + "/net.net", directory + "/", "alias"), infomap::HigherOrderInput::No));
  // A path elsewhere is not the input
  CHECK_NOTHROW(infomap::preflightOutputTargets(planFor(directory + "/net.net", directory + "/sub/", "net"), infomap::HigherOrderInput::No));

  std::remove((directory + "/alias.net").c_str());
  std::remove((directory + "/net.net").c_str());
  std::remove(linkedDirectory.c_str());
  rmdir(directory.c_str());
}
#endif

TEST_CASE("Output preflight protects the input against the _states artifacts [fast][core][config][output]")
{
  // #1018: a higher-order run writes both `<name>.<ext>` and `<name>_states.<ext>`,
  // and only the physical half used to be checked. An input named after the state
  // half was destroyed, exit 0, no warning. The `_states` twin exists for every
  // modular format, so each one is checked.
  const auto collides = [](void (*attach)(Config&), infomap::HigherOrderInput higherOrder) {
    Config config;
    config.networkFile = "net_states.tree";
    config.outDirectory = "";
    config.outName = "net";
    attach(config);
    try {
      infomap::preflightOutputTargets(config, higherOrder);
    } catch (const infomap::InfomapError&) {
      return true;
    }
    return false;
  };

  CHECK(collides([](Config& c) { c.printTree = true; }, infomap::HigherOrderInput::Yes));

  // First-order input writes no `_states` half, so the same command is fine. The
  // fix must not buy the refusal above by rejecting runs that would have worked.
  CHECK_FALSE(collides([](Config& c) { c.printTree = true; }, infomap::HigherOrderInput::No));

  const auto stateArtifactCollides = [](void (*attach)(Config&), const std::string& input) {
    Config config;
    config.networkFile = input;
    config.outDirectory = "";
    config.outName = "net";
    attach(config);
    try {
      infomap::preflightOutputTargets(config, infomap::HigherOrderInput::Yes);
    } catch (const infomap::InfomapError&) {
      return true;
    }
    return false;
  };

  CHECK(stateArtifactCollides([](Config& c) { c.printClu = true; }, "net_states.clu"));
  CHECK(stateArtifactCollides([](Config& c) { c.printFlowTree = true; }, "net_states.ftree"));
  CHECK(stateArtifactCollides([](Config& c) { c.printNewick = true; }, "net_states.nwk"));
  CHECK(stateArtifactCollides([](Config& c) { c.printJson = true; }, "net_states.json"));
  CHECK(stateArtifactCollides([](Config& c) { c.printCsv = true; }, "net_states.csv"));

  // The physical half is still protected on higher-order input -- the fix adds
  // paths to the plan, it does not move them.
  CHECK(stateArtifactCollides([](Config& c) { c.printTree = true; }, "net.tree"));
}

TEST_CASE("Output preflight follows state output across the write phases [fast][core][config][output]")
{
  // Config::stateOutput is set by classifyNetwork(), which now runs before
  // every write phase, so one classification names every network artifact. It used
  // to run after the BeforeFlow write: the Pajek dump then kept the first-order
  // name on higher-order input, where it collided with an input the run had no
  // business touching, while the flow network one phase later took the
  // `_states_as_physical_flow` suffix the pre-flight did not know about.
  const auto collides = [](void (*attach)(Config&), const std::string& input, infomap::HigherOrderInput higherOrder) {
    Config config;
    config.networkFile = input;
    config.outDirectory = "";
    config.outName = "ml";
    attach(config);
    try {
      infomap::preflightOutputTargets(config, higherOrder);
    } catch (const infomap::InfomapError&) {
      return true;
    }
    return false;
  };

  const auto pajek = [](Config& c) { c.printPajekNetwork = true; };
  const auto flow = [](Config& c) { c.printFlowNetwork = true; };

  // BeforeFlow, the Pajek dump: the suffix follows the classification, so
  // higher-order input never lands on the bare `ml.net`.
  CHECK(collides(pajek, "ml.net", infomap::HigherOrderInput::No));
  CHECK_FALSE(collides(pajek, "ml.net", infomap::HigherOrderInput::Yes));
  CHECK(collides(pajek, "ml_states_as_physical.net", infomap::HigherOrderInput::Yes));
  CHECK_FALSE(collides(pajek, "ml_states_as_physical.net", infomap::HigherOrderInput::No));

  // A library caller can set stateOutput itself -- it is public, and the Python and
  // R bindings expose a setter. The classification only ever turns it on, never off,
  // so the caller's value survives classifyNetwork() and reaches the writer.
  // The plan has to carry it, not force the phase to first-order.
  const auto pajekWithStateOutput = [](Config& c) {
    c.printPajekNetwork = true;
    c.setStateOutput();
  };
  CHECK(collides(pajekWithStateOutput, "ml_states_as_physical.net", infomap::HigherOrderInput::No));
  CHECK_FALSE(collides(pajekWithStateOutput, "ml.net", infomap::HigherOrderInput::No));

  // AfterFlow, the flow network: same rule, one phase later.
  CHECK(collides(flow, "ml_flow.net", infomap::HigherOrderInput::No));
  CHECK_FALSE(collides(flow, "ml_flow.net", infomap::HigherOrderInput::Yes));
  CHECK(collides(flow, "ml_states_as_physical_flow.net", infomap::HigherOrderInput::Yes));
  CHECK_FALSE(collides(flow, "ml_states_as_physical_flow.net", infomap::HigherOrderInput::No));
}

TEST_CASE("Parameter catalog owns option choices and render policy [fast][core][config][cli]")
{
  const infomap::ParameterSpec* output = nullptr;
  const infomap::ParameterSpec* verbose = nullptr;
  const infomap::ParameterSpec* teleportation = nullptr;
  const infomap::ParameterSpec* numTrials = nullptr;
  for (const auto& parameter : infomap::parameterCatalog()) {
    if (parameter.longName == "output") {
      output = &parameter;
    }
    if (parameter.longName == "verbose") {
      verbose = &parameter;
    }
    if (parameter.longName == "teleportation-probability") {
      teleportation = &parameter;
    }
    if (parameter.longName == "num-trials") {
      numTrials = &parameter;
    }
  }

  REQUIRE(output != nullptr);
  CHECK(output->choices == infomap::outputFormatNames());
  CHECK(output->renderPolicy == "comma_list");

  // Binding names/defaults/docs live in interfaces/parameters/overrides.json,
  // not the engine catalog; the catalog owns only engine-level metadata and
  // the render policy the generator keys on.
  REQUIRE(verbose != nullptr);
  CHECK(verbose->renderPolicy == "repeated_short");

  REQUIRE(teleportation != nullptr);
  CHECK(teleportation->minValue == "0");
  CHECK(teleportation->maxValue == "1");

  REQUIRE(numTrials != nullptr);
  CHECK(numTrials->minValue == "1");

  const auto* coreLevelLimit = findParameter("core-level-limit");
  REQUIRE(coreLevelLimit != nullptr);
  CHECK(coreLevelLimit->defaultValue == "0");
  CHECK(coreLevelLimit->minValue == "0");

  const auto* tuneIterationLimit = findParameter("tune-iteration-limit");
  REQUIRE(tuneIterationLimit != nullptr);
  CHECK(tuneIterationLimit->defaultValue == "0");
  CHECK(tuneIterationLimit->minValue == "0");
}

TEST_CASE("Parameter catalog registers with ProgramInterface through a named adapter [fast][core][config][cli]")
{
  Config config;
  infomap::ParsedParameterSet parsed;
  infomap::ProgramInterface api("Infomap", "Test parser", "1.0");

  infomap::registerCatalogWithProgramInterface(api, { config, parsed }, true);
  api.parseArgs("input.net --silent --no-file-output --flow-model directed");

  CHECK(config.networkFile == "input.net");
  CHECK(config.silent);
  CHECK(config.noFileOutput);
  CHECK(parsed.flowModelArg == "directed");
  CHECK_FALSE(api.getUsedOptionArguments().empty());
}

TEST_CASE("Config parses --num-threads as an explicit budget [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output --num-threads 4", true);
  CHECK(config.numThreads == 4);
}

TEST_CASE("Config accepts --threads as an alias for --num-threads [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output --threads 6", true);
  CHECK(config.numThreads == 6);
}

TEST_CASE("Config treats --num-threads auto as the zero sentinel [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output --num-threads auto", true);
  CHECK(config.numThreads == 0);
}

TEST_CASE("Config defaults numThreads to auto when flag absent [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output", true);
  CHECK(config.numThreads == 0);
}

TEST_CASE("Config parses --max-flow-iterations, --min-flow-iterations, and --flow-tolerance [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output --max-flow-iterations 123 --min-flow-iterations 7 --flow-tolerance 1e-8", true);
  CHECK(config.maxFlowIterations == 123);
  CHECK(config.minFlowIterations == 7);
  CHECK(config.flowTolerance == doctest::Approx(1e-8));
}

TEST_CASE("Config defaults flow iteration limits and tolerance when flags are absent [fast][core][config][cli]")
{
  const Config config("input.net --silent --no-file-output", true);
  CHECK(config.maxFlowIterations == 0); // no cap (#1353)
  CHECK(config.minFlowIterations == 50);
  CHECK(config.flowTolerance == doctest::Approx(1e-15));
}

TEST_CASE("Config rejects non-numeric, non-auto --num-threads [fast][core][config][cli]")
{
  CHECK_THROWS(Config("input.net --silent --no-file-output --num-threads banana", true));
}

TEST_CASE("Config rejects --num-threads 0 [fast][core][config][cli]")
{
  CHECK_THROWS(Config("input.net --silent --no-file-output --num-threads 0", true));
}

TEST_CASE("Config rejects an out-of-range --num-threads without crashing [fast][core][config][cli]")
{
  CHECK_THROWS(Config("input.net --silent --no-file-output --num-threads 999999999999999999999999", true));
}

TEST_CASE("Config rejects a negative --num-threads [fast][core][config][cli]")
{
  CHECK_THROWS(Config("input.net --silent --no-file-output --num-threads -1", true));
}

TEST_CASE("Config rejects --num-threads with trailing garbage [fast][core][config][cli]")
{
  CHECK_THROWS(Config("input.net --silent --no-file-output --num-threads 4x", true));
}

TEST_CASE("Config fingerprint is invariant to num_trials and trial offset [fast][core][config][cli]")
{
  const Config a("input.net --silent --no-file-output --num-trials 1", true);
  const Config b("input.net --silent --no-file-output --num-trials 100", true);
  CHECK(infomap::configFingerprint(a) == infomap::configFingerprint(b));
  CHECK(infomap::canonicalConfigJson(a).find("num_trials") == std::string::npos);
}

TEST_CASE("networkFingerprint depends only on content [fast][core][config]")
{
  // Two files with different content must hash differently.
  const auto pathA = infomap::test::networkFixturePath("accumulate_a.net");
  const auto pathB = infomap::test::networkFixturePath("accumulate_b.net");
  CHECK_FALSE(infomap::networkFingerprint(pathA).empty());
  CHECK(infomap::networkFingerprint(pathA) != infomap::networkFingerprint(pathB));

  // The same file read twice must give the same hash (content-stable).
  CHECK(infomap::networkFingerprint(pathA) == infomap::networkFingerprint(pathA));
}

TEST_CASE("Config parses --trial-offset [fast][core][config][cli]")
{
  const Config c("input.net --silent --no-file-output --trial-offset 25", true);
  CHECK(c.trialOffset == 25);
}

TEST_CASE("Config parses --trial-results and --no-final-output [fast][core][config][cli]")
{
  const Config c("input.net --silent --no-file-output --trial-results r.json --no-final-output", true);
  CHECK(c.trialResultsPath == "r.json");
  CHECK(c.noFinalOutput);
}

TEST_CASE("Config rejects a --variable-markov-min-scale that is not positive [fast][core][config][cli]")
{
  CHECK_NOTHROW(Config("input.net --silent --no-file-output --variable-markov-time --variable-markov-min-scale 0.5", true));
  CHECK_THROWS_AS(Config("input.net --silent --no-file-output --variable-markov-time --variable-markov-min-scale 0", true), std::runtime_error);
  CHECK_THROWS_AS(Config("input.net --silent --no-file-output --variable-markov-time --variable-markov-min-scale -1", true), std::runtime_error);

  Config config;
  config.variableMarkovTime = true;
  config.variableMarkovTimeMinLocalScale = 0;
  CHECK_THROWS_AS(config.adaptDefaults(), std::runtime_error);
}

TEST_CASE("Config parses --multilayer-relax-to-self [fast][core][config][cli]")
{
  CHECK_FALSE(Config("input.net --silent --no-file-output", true).multilayerRelaxToSelf);
  const Config c("input.net --silent --no-file-output --multilayer-relax-to-self", true);
  CHECK(c.multilayerRelaxToSelf);
}


} // namespace

TEST_CASE("A quoted argument with blanks is one value")
{
  const Config config("\"my dir/my net.net\" \"out dir\" --silent --out-name \"a b\" --cluster-data \"start here.clu\"", true);
  CHECK(config.networkFile == "my dir/my net.net");
  CHECK(config.outDirectory == "out dir/");
  CHECK(config.outName == "a b");
  CHECK(config.clusterDataFile == "start here.clu");
  CHECK(config.silent);
}

TEST_CASE("Quoted text that looks like options stays one value")
{
  const Config config("input.net --silent --no-file-output --out-name \"net --directed\"", true);
  CHECK(config.outName == "net --directed");
  CHECK(config.flowModel == infomap::FlowModel::undirected);
}

TEST_CASE("An unclosed quote is refused")
{
  CHECK_THROWS_AS(Config("\"input.net --silent --no-file-output", true), std::runtime_error);
}

TEST_CASE("Asking for an option that does not exist is an error, not an option that is not given")
{
  const Config config("--silent --no-file-output --num-trials 2");
  CHECK(config.isOptionGiven("num-trials"));
  CHECK_FALSE(config.isOptionGiven("seed"));
  CHECK_THROWS_AS(config.isOptionGiven("num-trial"), std::logic_error);
}
