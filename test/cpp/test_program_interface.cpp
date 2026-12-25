#include "vendor/doctest.h"

#include "io/ProgramInterface.h"

#include <string>
#include <vector>

namespace {

TEST_CASE("ProgramInterface parses bool, incremental and positional arguments [fast][core][parser][cli]")
{
  bool toggle = false;
  bool feature = true;
  unsigned int verbosity = 0;
  unsigned int count = 0;
  std::string input;
  std::vector<std::string> extras;

  infomap::ProgramInterface api("Test", "Test parser", "1.0");
  api.addOptionArgument(toggle, 't', "toggle", "Toggle on", "Core");
  api.addOptionArgument(feature, "feature", "Feature flag", "Core");
  api.addIncrementalOptionArgument(verbosity, 'v', "verbose", "Verbose", "Core");
  api.addOptionArgument(count, 'c', "count", "Count", infomap::ArgType::integer, "Core");
  api.addNonOptionArgument(input, "input", "Input file", "Core");
  api.addOptionalNonOptionArguments(extras, "extras", "Extra files", "Core");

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
  api.addOptionArgument(seed, 's', "seed", "Seed", infomap::ArgType::integer, "Core");
  api.addOptionArgument(rate, '\0', "rate", "Rate", infomap::ArgType::number, "Core");

  api.parseArgs("--seed 123 --rate 0.25");

  CHECK(seed == 123ul);
  CHECK(rate == doctest::Approx(0.25));
}

TEST_CASE("ProgramInterface requires explicit JSON parameter metadata [fast][core][parser][cli]")
{
  infomap::ProgramInterface missingMetadata("Test", "Test parser", "1.0");
  CHECK_THROWS_WITH_AS(
      missingMetadata.parseArgs("--print-json-parameters"),
      "JSON parameter metadata is not configured for this ProgramInterface.",
      std::runtime_error);

  infomap::ProgramInterface configured("Test", "Test parser", "1.0");
  configured.setJsonParameters("{\"parameters\": []}");
  CHECK_THROWS_AS(configured.parseArgs("--print-json-parameters"), infomap::CleanExit);

  bool providerCalled = false;
  infomap::ProgramInterface lazyConfigured("Test", "Test parser", "1.0");
  lazyConfigured.setJsonParametersProvider([&providerCalled]() {
    providerCalled = true;
    return "{\"parameters\": []}";
  });

  CHECK_THROWS_AS(lazyConfigured.parseArgs("--print-json-parameters"), infomap::CleanExit);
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
