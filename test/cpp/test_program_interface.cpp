#include "vendor/doctest.h"

#include "config/CommandLineOption.h"
#include "config/ProgramInterface.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

infomap::OptionInfo optionInfo(char shortName, const std::string& longName)
{
  infomap::OptionInfo info;
  info.shortName = shortName;
  info.longName = longName;
  return info;
}

TEST_CASE("ProgramInterface parses bool, incremental and positional arguments [fast][core][parser][cli]")
{
  bool toggle = false;
  bool feature = true;
  unsigned int verbosity = 0;
  unsigned int count = 0;
  std::string input;
  std::vector<std::string> extras;

  infomap::ProgramInterface api("Test", "Test parser", "1.0");
  api.addOption(std::make_unique<infomap::FlagOption>(toggle, optionInfo('t', "toggle")));
  api.addOption(std::make_unique<infomap::FlagOption>(feature, optionInfo('\0', "feature")));
  api.addOption(std::make_unique<infomap::CounterOption>(verbosity, optionInfo('v', "verbose")));
  api.addOption(std::make_unique<infomap::ValueOption<unsigned int>>(count, optionInfo('c', "count")));
  api.addArgument(input, "input", "Input file");
  api.addListArgument(extras, "extras", "Extra files");

  api.parseArgs("-tvv -c7 --no-feature primary.net extra-a extra-b");

  CHECK(toggle);
  CHECK_FALSE(feature);
  CHECK(verbosity == 2u);
  CHECK(count == 7u);
  CHECK(input == "primary.net");
  CHECK(extras == std::vector<std::string> { "extra-a", "extra-b" });

  const auto used = api.getUsedOptionArguments();
  REQUIRE(used.size() == 4);
  CHECK(used[0].longName == "toggle");
  CHECK(used[1].longName == "feature");
  CHECK(used[1].negated);
  CHECK(used[2].longName == "verbose");
  CHECK(used[3].longName == "count");
}

TEST_CASE("ProgramInterface parses long options with separate values [fast][core][parser][cli]")
{
  unsigned long seed = 0;
  double rate = 0.0;

  infomap::ProgramInterface api("Test", "Test parser", "1.0");
  api.addOption(std::make_unique<infomap::ValueOption<unsigned long>>(seed, optionInfo('s', "seed")));
  api.addOption(std::make_unique<infomap::ValueOption<double>>(rate, optionInfo('\0', "rate")));

  api.parseArgs("--seed 123 --rate 0.25");

  CHECK(seed == 123ul);
  CHECK(rate == doctest::Approx(0.25));
}

TEST_CASE("ProgramInterface rejects values outside the bounds of an option [fast][core][parser][cli]")
{
  const auto parses = [](const std::string& arguments) {
    double rate = 0.0;
    unsigned int count = 0;
    infomap::ProgramInterface api("Test", "Test parser", "1.0");
    api.addOption(std::make_unique<infomap::BoundedOption<double>>(rate, optionInfo('r', "rate"), 0.0, 1.0));
    api.addOption(std::make_unique<infomap::BoundedOption<unsigned int>>(count, optionInfo('c', "count"), 1u));
    try {
      api.parseArgs(arguments);
      return true;
    } catch (const infomap::UsageError&) {
      return false;
    }
  };
  CHECK(parses("--rate 0 --count 1"));
  CHECK(parses("--rate 1 -c 4000000000"));
  CHECK_FALSE(parses("--rate 1.01"));
  CHECK_FALSE(parses("--rate -0.1"));
  CHECK_FALSE(parses("--count 0"));
  CHECK_FALSE(parses("--rate x"));
}

TEST_CASE("ProgramInterface gives the list the arguments that the others leave [fast][core][parser][cli]")
{
  const auto parse = [](const std::string& arguments) {
    std::string input;
    std::vector<std::string> extras;
    infomap::ProgramInterface api("Test", "Test parser", "1.0");
    api.addArgument(input, "input", "Input file");
    api.addListArgument(extras, "extras", "Extra files");
    api.parseArgs(arguments);
    extras.insert(extras.begin(), input);
    return extras;
  };
  CHECK(parse("a") == std::vector<std::string> { "a" });
  CHECK(parse("a b c") == std::vector<std::string> { "a", "b", "c" });
  CHECK_THROWS_WITH_AS(parse(""), "Missing required arguments.", infomap::UsageError);
}

TEST_CASE("ProgramInterface requires explicit JSON parameter metadata [fast][core][parser][cli]")
{
  infomap::ProgramInterface missingMetadata("Test", "Test parser", "1.0");
  CHECK_THROWS_WITH_AS(
      missingMetadata.parseArgs("--print-json-parameters"),
      "JSON parameter metadata is not configured for this ProgramInterface.",
      std::runtime_error);

  bool providerCalled = false;
  infomap::ProgramInterface configured("Test", "Test parser", "1.0");
  configured.setJsonParametersProvider([&providerCalled]() {
    providerCalled = true;
    return "{\"parameters\": []}";
  });

  CHECK_THROWS_AS(configured.parseArgs("--print-json-parameters"), infomap::CleanExit);
  CHECK(providerCalled);
}

} // namespace

TEST_CASE("Arguments are split at blanks outside double quotes")
{
  using infomap::splitArguments;
  using Parts = std::vector<std::string>;

  CHECK(splitArguments("") == Parts {});
  CHECK(splitArguments("  a\tb\n") == Parts { "a", "b" });
  CHECK(splitArguments("\"my net.net\" out") == Parts { "my net.net", "out" });
  CHECK(splitArguments("--out-name \"a  b\"") == Parts { "--out-name", "a  b" });
  CHECK(splitArguments("pre\"mid dle\"post") == Parts { "premid dlepost" });
  CHECK(splitArguments("\"say \"\"hi\"\"\"") == Parts { "say \"hi\"" });
  CHECK(splitArguments("\"\" x") == Parts { "", "x" });
  CHECK(splitArguments("C:\\dir\\ \"C:\\my dir\\\"") == Parts { "C:\\dir\\", "C:\\my dir\\" });
  CHECK(splitArguments("it's") == Parts { "it's" });
  CHECK_THROWS_WITH_AS(splitArguments("\"open"), "A double quote in the arguments is not closed.", std::runtime_error);
}

TEST_CASE("A quoted argument splits back into itself")
{
  using infomap::quoteArgument;
  using infomap::splitArguments;

  CHECK(quoteArgument("plain") == "plain");
  CHECK(quoteArgument("C:\\dir\\file.net") == "C:\\dir\\file.net");
  CHECK(quoteArgument("my net.net") == "\"my net.net\"");
  CHECK(quoteArgument("") == "\"\"");

  const std::vector<std::string> arguments = { "my net.net", "", "a\tb", "say \"hi\"", "\"", "C:\\my dir\\", "--flag", "x  y" };
  std::string joined;
  for (const auto& argument : arguments)
    joined += quoteArgument(argument) + " ";
  CHECK(splitArguments(joined) == arguments);
}
