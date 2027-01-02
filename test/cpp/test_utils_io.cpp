#include "vendor/doctest.h"

#include "utils/RowBuffer.h"
#include "utils/FileSystem.h"
#include "utils/SafeFile.h"
#include "utils/FileURI.h"
#include "utils/Log.h"
#include "utils/Console.h"
#include "utils/Random.h"
#include "utils/convert.h"

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <direct.h>
#else
#include <unistd.h>
#endif

namespace {

using infomap::FileURI;

int createDirectory(const char* path)
{
#ifdef _WIN32
  return _mkdir(path);
#else
  return mkdir(path, 0700);
#endif
}

int removeDirectory(const char* path)
{
#ifdef _WIN32
  return _rmdir(path);
#else
  return rmdir(path);
#endif
}

std::string tempDirectoryRoot()
{
  for (const auto* name : { "TMPDIR", "TEMP", "TMP" }) {
    const auto* value = std::getenv(name);
    if (value != nullptr && value[0] != '\0')
      return value;
  }
#ifdef _WIN32
  return ".";
#else
  return "/tmp";
#endif
}

std::string joinPath(const std::string& directory, const std::string& filename)
{
#ifdef _WIN32
  constexpr char separator = '\\';
#else
  constexpr char separator = '/';
#endif
  if (!directory.empty() && (directory.back() == '/' || directory.back() == '\\'))
    return directory + filename;
  return directory + separator + filename;
}

class TempDir {
public:
  TempDir()
  {
    const auto root = tempDirectoryRoot();
    const auto timestamp = static_cast<unsigned long long>(std::time(nullptr));
    const auto clockTicks = static_cast<unsigned long long>(std::clock());
    int lastError = 0;

    for (unsigned int attempt = 0; attempt < 128; ++attempt) {
      const auto candidate = joinPath(root,
          "infomap-tests-" + infomap::text::stringify(timestamp) + "-" +
              infomap::text::stringify(clockTicks) + "-" + infomap::text::stringify(attempt));
      errno = 0;
      if (createDirectory(candidate.c_str()) == 0) {
        m_path = candidate;
        return;
      }
      lastError = errno;
      if (lastError != EEXIST)
        break;
    }

    REQUIRE_MESSAGE(false, std::strerror(lastError));
  }

  ~TempDir()
  {
    removeDirectory(m_path.c_str());
  }

  const std::string& path() const { return m_path; }

private:
  std::string m_path;
};

TEST_CASE("convert parses unsigned integer values strictly [fast][core][utils][io]")
{
  unsigned int value = 0;
  CHECK(infomap::text::stringToValue("42", value));
  CHECK(value == 42u);

  CHECK_FALSE(infomap::text::stringToValue("", value));
  CHECK_FALSE(infomap::text::stringToValue("-1", value));
  CHECK_FALSE(infomap::text::stringToValue("12abc", value));
  CHECK_FALSE(infomap::text::stringToValue("4294967296", value));
}

TEST_CASE("convert parses unsigned long values strictly [fast][core][utils][io]")
{
  unsigned long value = 0;
  CHECK(infomap::text::stringToValue("42", value));
  CHECK(value == 42ul);

  CHECK_FALSE(infomap::text::stringToValue("", value));
  CHECK_FALSE(infomap::text::stringToValue("-1", value));
  CHECK_FALSE(infomap::text::stringToValue("12abc", value));

  const auto overflow = infomap::text::stringify(std::numeric_limits<unsigned long long>::max()) + "0";
  CHECK_FALSE(infomap::text::stringToValue(overflow, value));
}

TEST_CASE("convert parses decimal numbers strictly [fast][core][utils][io]")
{
  const std::vector<std::pair<const char*, double>> accepted = { { "1", 1.0 }, { "-1.5", -1.5 }, { "+.5", 0.5 }, { "2.", 2.0 }, { "1e-7", 1e-7 }, { "2.5E3", 2500.0 }, { " 1.5 ", 1.5 } };
  for (const auto& number : accepted) {
    CAPTURE(number.first);
    double value = 0.0;
    CHECK(infomap::text::stringToValue(number.first, value));
    CHECK(value == number.second);
  }
  for (const char* text : { "", " ", "1,5", "1abc", "1 2", "1.5.5", "1e", "0x2", "nan", "inf", "true" }) {
    CAPTURE(text);
    double value = 7.0;
    CHECK_FALSE(infomap::text::stringToValue(text, value));
    CHECK(value == 7.0);
  }
}

TEST_CASE("convert parses signed integers strictly [fast][core][utils][io]")
{
  int value = 0;
  CHECK(infomap::text::stringToValue("-1", value));
  CHECK(value == -1);
  for (const char* text : { "", "1.5", "1,5", "1e3", "2abc", "0x2", "2147483648" }) {
    CAPTURE(text);
    CHECK_FALSE(infomap::text::stringToValue(text, value));
    CHECK(value == -1);
  }
}

TEST_CASE("convert helpers preserve current tokenization behavior [fast][core][utils][io]")
{
  const auto parts = infomap::text::split("alpha,,beta,gamma", ',');
  CHECK(parts == std::vector<std::string> { "alpha", "beta", "gamma" });
  CHECK(infomap::text::firstWord("  one two three") == "one");
  CHECK(infomap::text::stringify(parts, "|") == "alpha|beta|gamma");
  CHECK(infomap::text::tolower("MiXeD") == "mixed");
}

TEST_CASE("Console formats plain output without ANSI and clamps tiny percentages [fast][core][utils][io]")
{
  std::ostringstream output;
  infomap::Log::setOutputStream(output);
  infomap::Log::init(0, false);

#ifndef _WIN32
  setenv("NO_COLOR", "1", 1);
#endif

  infomap::Console::section("Flow");
  infomap::Console::metric("Model", "directed");
  infomap::Console::metric("Nodes", "{} of {}", 1, 2);
  // A text that is given alone is no format string
  infomap::Console::metric("Input", "{}.net");
  infomap::Console::status("Recursive", infomap::Console::percent(-1.0e-12));
  {
    infomap::Console::Progress progress("Two-level");
    progress.update("{} modules", 3);
    progress.finish("{} modules", 2);
  }
  infomap::Console::done("trial 1/1", 0.25, 1.5);

  CHECK(output.str() == "\nFlow\n"
                        "  Model                         directed\n"
                        "  Nodes                         1 of 2\n"
                        "  Input                         {}.net\n"
                        "  - Recursive     0%\n"
                        "  - Two-level     2 modules\n"
                        "\nDone trial 1/1 in 0.25s | codelength 1.5\n");
  CHECK(infomap::Console::percent(-1.55696863e-14) == "0%");

#ifndef _WIN32
  unsetenv("NO_COLOR");
#endif
  infomap::Log::setOutputStream(std::cout);
  infomap::Log::init(0, false);
}

TEST_CASE("Log output is level-gated and respects verbosity and silent [fast][core][utils][io]")
{
  std::ostringstream output;
  infomap::Log::setOutputStream(output);

  // Verbosity 0: level-0 lines show, level>=1 (verbose) lines are hidden.
  infomap::Log::init(0, false);
  infomap::Log::write(0, "base");
  infomap::Log::write(1, "verbose");
  infomap::Log::write(0, "important");
  CHECK(output.str().find("base") != std::string::npos);
  CHECK(output.str().find("verbose") == std::string::npos);
  CHECK(output.str().find("important") != std::string::npos);

  // Verbosity 1: level-1 diagnostics now layer on top additively.
  output.str("");
  output.clear();
  infomap::Log::init(1, false);
  infomap::Log::write(1, "verbose");
  CHECK(output.str().find("verbose") != std::string::npos);

  // Silent: nothing is emitted on any channel.
  output.str("");
  output.clear();
  infomap::Log::init(0, true);
  infomap::Log::write(0, "base");
  infomap::Log::write(0, "important");
  CHECK(output.str().empty());

  infomap::Log::setOutputStream(std::cout);
  infomap::Log::init(0, false);
}

TEST_CASE("A log sink gets whole lines with their level [fast][core][utils][io]")
{
  class Sink : public infomap::LogSink {
  public:
    void writeLine(unsigned int level, const std::string& line) override { lines.emplace_back(level, line); }
    std::vector<std::pair<unsigned int, std::string>> lines;
  };

  Sink sink;
  infomap::Log::setSink(&sink);
  infomap::Log::init(1, false);
  infomap::Log::write(0, "\nfirst\nsecond\n");
  infomap::Log::print(1, "{} of {}\n", 1, 2);
  infomap::Log::print(2, "hidden\n");
  {
    const infomap::Log::ScopedMute mute;
    infomap::Log::write(0, "muted\n");
  }
  infomap::Log::write(0, "without a newline");
  infomap::Log::setSink(nullptr);
  infomap::Log::init(0, false);

  const std::vector<std::pair<unsigned int, std::string>> expected = { { 0, "" }, { 0, "first" }, { 0, "second" }, { 1, "1 of 2" }, { 0, "without a newline" } };
  CHECK(sink.lines == expected);
}

TEST_CASE("Random keeps the standard library distribution by default [fast][core][utils]")
{
  infomap::Random random(2501);
  CHECK(random.randInt(42, 42) == 42u);

  for (unsigned int i = 0; i < 32; ++i) {
    const auto value = random.randInt(7, 19);
    CHECK(value >= 7u);
    CHECK(value <= 19u);
  }
}

TEST_CASE("FileURI splits valid paths and rejects invalid ones [fast][core][utils][io]")
{
  const FileURI nested("dir/subdir/file.net");
  CHECK(nested.getName() == "file");
  CHECK(nested.getExtension() == "net");

  const FileURI noExt("plain-file");
  CHECK(noExt.getName() == "plain-file");
  CHECK(noExt.getExtension().empty());

  CHECK_THROWS_AS(FileURI("dir/"), std::invalid_argument);
  CHECK_THROWS_AS(FileURI("file."), std::invalid_argument);
}

TEST_CASE("SafeFile detects writable and missing directories [fast][core][utils][io]")
{
  const TempDir tempDir;
  CHECK(infomap::isDirectoryWritable(tempDir.path() + "/"));
  CHECK_FALSE(infomap::isDirectoryWritable(tempDir.path() + "/missing/"));
}

TEST_CASE("SafeOutFile commits atomically and overwrites by default [fast][core][utils][io]")
{
  const TempDir tempDir;
  const auto path = joinPath(tempDir.path(), "result.txt");

  {
    infomap::SafeOutFile initial(path);
    initial << "old\n";
    initial.commit();
  }

  {
    infomap::SafeOutFile replacement(path);
    replacement << "new\n";
    replacement.commit();
  }

  std::ifstream input(path.c_str());
  std::ostringstream contents;
  contents << input.rdbuf();
  CHECK(contents.str() == "new\n");
}

TEST_CASE("SafeOutFile no-overwrite preserves existing targets [fast][core][utils][io]")
{
  const TempDir tempDir;
  const auto path = joinPath(tempDir.path(), "result.txt");

  {
    infomap::SafeOutFile initial(path);
    initial << "old\n";
    initial.commit();
  }

  const auto expectedMessage = "Output file already exists: '" + path + "'";
  CHECK_THROWS_WITH_AS(
      infomap::SafeOutFile(path, std::ios_base::out, false),
      expectedMessage.c_str(),
      std::runtime_error);

  std::ifstream input(path.c_str());
  std::ostringstream contents;
  contents << input.rdbuf();
  CHECK(contents.str() == "old\n");
}

TEST_CASE("SafeOutFile removes uncommitted temp files [fast][core][utils][io]")
{
  const TempDir tempDir;
  const auto path = joinPath(tempDir.path(), "result.txt");

  {
    infomap::SafeOutFile output(path);
    output << "partial\n";
  }

  std::ifstream input(path.c_str());
  CHECK_FALSE(input.good());
}

TEST_CASE("ensureDirectoryExists creates a deep directory chain [fast][core][utils][io]")
{
  const TempDir tempDir;
  const auto leaf = joinPath(joinPath(joinPath(tempDir.path(), "a"), "b"), "c");

  infomap::ensureDirectoryExists(leaf);

  CHECK(infomap::isDirectory(leaf));
  // Idempotent: a second call on an existing chain is a no-op, not an error.
  CHECK_NOTHROW(infomap::ensureDirectoryExists(leaf));
}

// Characterization test locking the byte-for-byte equivalence claim in
// convert.cpp: text::toPrecision now formats with {fmt} ({:.{}g} / {:.{}f})
// instead of std::ostringstream. This reference reproduces the *previous*
// iostream implementation verbatim; the matrix below asserts fmt reproduces it
// exactly so a future fmt bump or refactor can't silently shift Infomap's
// numeric output. (Both run under the default "C" locale here, matching the
// CLI, so locale divergence is out of scope.)
std::string toPrecisionLegacy(double value, unsigned int precision, bool fixed)
{
  std::ostringstream o;
  if (fixed)
    o << std::fixed << std::setprecision(static_cast<int>(precision));
  else
    o << std::setprecision(static_cast<int>(precision));
  o << value;
  return o.str();
}

TEST_CASE("toPrecision reproduces the legacy iostream output byte-for-byte [fast][core][utils][io]")
{
  const std::vector<double> values = {
    0.0,
    -0.0,
    1.0,
    -1.0,
    0.5,
    1.0 / 3.0,
    2.0 / 3.0,
    3.14159265358979,
    0.1,
    0.125,
    0.15, // classic banker's-rounding edge
    2.675, // classic float-representation rounding edge
    9.9999999999,
    1234.5678,
    123456789.123456789,
    -42.0,
    1e-9,
    1e9,
    1e-300,
    1e300,
    std::numeric_limits<double>::min(), // smallest normal
    std::numeric_limits<double>::denorm_min(), // subnormal
    std::numeric_limits<double>::max(),
  };
  const std::vector<unsigned int> precisions = { 0, 1, 2, 3, 6, 9, 10, 15, 17 };

  for (const double value : values) {
    for (const unsigned int precision : precisions) {
      for (const bool fixed : { false, true }) {
        const std::string expected = toPrecisionLegacy(value, precision, fixed);
        const std::string actual = fixed ? infomap::text::toFixed(value, precision) : infomap::text::toPrecision(value, precision);
        INFO("value=" << value << " precision=" << precision << " fixed=" << fixed);
        CHECK(actual == expected);
      }
    }
  }
}

} // namespace

TEST_CASE("csvQuoted doubles a quote inside the field [fast][core][utils][io]")
{
  // RFC 4180. Without the doubling a node name containing a quote closed the field
  // early, so the row came out with one more column than the header and every CSV
  // reader mis-parsed it (#908).
  CHECK(infomap::text::csvQuoted("plain") == "\"plain\"");
  CHECK(infomap::text::csvQuoted("gene \"X\", alias") == "\"gene \"\"X\"\", alias\"");
  CHECK(infomap::text::csvQuoted("") == "\"\"");
  CHECK(infomap::text::csvQuoted("\"") == "\"\"\"\"");
}

TEST_CASE("RowBuffer writes numbers, names and paths as the stream does [fast][io]")
{
  std::ostringstream direct;
  std::ostringstream buffered;
  infomap::RowBuffer rows(buffered);
  const auto write = [&](double value) {
    direct << value << '\n';
    rows << value << '\n';
  };
  for (const double value : { 0.0, -0.0, 1.0, 0.1, 1e5, 1e6, 999999.5, 123456789.0, 1e-4, 1e-5, 0.00012345678, 1e300, 5e-324, std::numeric_limits<double>::max(), std::numeric_limits<double>::infinity() })
    write(value);
  // Enough rows to fill the buffer several times
  std::mt19937 random(1);
  std::uniform_real_distribution<double> mantissa(1.0, 10.0);
  std::uniform_int_distribution<int> exponent(-20, 20);
  for (unsigned int i = 0; i < 50000; ++i)
    write(mantissa(random) * std::pow(10.0, exponent(random)));

  direct << "a \"name\" " << 0u << ' ' << 4294967295u << " 1:20:300\n";
  rows << std::string("a \"name\" ") << 0u << ' ' << 4294967295u << " " << std::vector<unsigned int> { 1, 20, 300 } << "\n";
  rows.flush();
  CHECK(buffered.str() == direct.str());
}
