// Lets each allocation of a part of a run fail in turn. The failure has to reach the caller as an
// exception, which some parts make one of their own. In a function that is noexcept, or in a
// destructor, it ends the process, which in Python or R is the whole session. That also ends this
// test, without a report from doctest.

#include "vendor/doctest.h"

#include "Infomap.h"
#include "TestUtils.h"
#include "core/ObjectPool.h"
#include "flow/FlowCalculator.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <new>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

std::atomic<bool> isCounting { false };
std::atomic<unsigned long> numAllocations { 0 };
std::atomic<unsigned long> failingAllocation { 0 }; // From 1, and 0 for none
std::atomic<long> numLive { 0 };

// While there is one, allocations are counted, and the one with that number fails
class FailingAllocation {
public:
  explicit FailingAllocation(unsigned long number)
  {
    numAllocations = 0;
    failingAllocation = number;
  }
  ~FailingAllocation() { stop(); }
  FailingAllocation(const FailingAllocation&) = delete;
  FailingAllocation& operator=(const FailingAllocation&) = delete;

  static void start() { isCounting = true; }
  static void stop() { isCounting = false; }
};

void* allocate(std::size_t size) noexcept
{
  if (isCounting && ++numAllocations == failingAllocation)
    return nullptr;
  void* block = std::malloc(size != 0 ? size : 1);
  if (block != nullptr)
    ++numLive;
  return block;
}

void release(void* block) noexcept
{
  if (block == nullptr)
    return;
  --numLive;
  std::free(block);
}

} // namespace

void* operator new(std::size_t size)
{
  if (void* block = allocate(size))
    return block;
  throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return operator new(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return allocate(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return allocate(size); }
void operator delete(void* block) noexcept { release(block); }
void operator delete[](void* block) noexcept { release(block); }
void operator delete(void* block, std::size_t) noexcept { release(block); }
void operator delete[](void* block, std::size_t) noexcept { release(block); }
void operator delete(void* block, const std::nothrow_t&) noexcept { release(block); }
void operator delete[](void* block, const std::nothrow_t&) noexcept { release(block); }

namespace {

using infomap::InfomapWrapper;

// The built-in random numbers, where the first one that a search draws starts the count
struct CountingEngine {
  std::mt19937 numbers;
  void seed(unsigned int value) { numbers.seed(value); }
  unsigned int randInt(unsigned int min, unsigned int max)
  {
    FailingAllocation::start();
    return min + static_cast<unsigned int>(numbers() % (std::uint64_t { max } - min + 1));
  }
};

/**
 * Calls run() once for each allocation in it, which then fails. It returns what it found, and has to
 * find the same if it gets by without the memory. `run` starts the count itself.
 */
template <typename Run>
void failEachAllocation(Run run)
{
  const auto attempt = [&run](unsigned long number) {
    const FailingAllocation failing(number);
    return run();
  };
  const auto expected = attempt(0); // Also makes what is made once and kept
  attempt(0);
  const unsigned long total = numAllocations;
  REQUIRE(total > 0);

  unsigned long numFailures = 0;
  unsigned long numOtherResults = 0;
  unsigned long numLeaks = 0;
  for (unsigned long number = 1; number <= total; ++number) {
    const long numLiveBefore = numLive;
    try {
      numOtherResults += attempt(number) == expected ? 0 : 1;
    } catch (const std::exception&) {
      ++numFailures;
    }
    numLeaks += numLive == numLiveBefore ? 0 : 1;
  }
  CHECK(numFailures > 0);
  CHECK(numOtherResults == 0);
  CHECK(numLeaks == 0);
  CHECK(attempt(0) == expected);
}

const std::string options = "--silent --no-file-output --seed 5 --num-threads 1 ";

struct Case {
  const char* network;
  const char* options;
};

} // namespace

TEST_CASE("A search without memory fails and leaves nothing behind [fast][core][crash]")
{
  for (const Case& c : {
           Case { "ninetriangles", "" },
           Case { "ninetriangles", "--directed --two-level" },
           Case { "ninetriangles", "--columnar" },
           Case { "states", "--directed" },
           Case { "states", "--columnar" },
           Case { "multilayer_intra", "" },
           Case { "bipartite", "" },
       }) {
    CAPTURE(std::string(c.network));
    CAPTURE(std::string(c.options));
    failEachAllocation([&] {
      InfomapWrapper im(options + c.options);
      im.setRandomEngine(CountingEngine {});
      im.readInputData(infomap::test::repoPath(std::string("examples/networks/") + c.network + ".net"));
      im.run();
      FailingAllocation::stop();
      return im.codelength();
    });
  }
}

TEST_CASE("The flow calculation without memory fails and leaves nothing behind [fast][core][flow][crash]")
{
  for (const Case& c : {
           Case { "ninetriangles", "" },
           Case { "ninetriangles", "--directed" },
           Case { "ninetriangles", "--directed --recorded-teleportation --to-nodes" },
           Case { "ninetriangles", "--flow-model rawdir" },
           Case { "ninetriangles", "--flow-model outdirdir" },
           Case { "ninetriangles", "--regularized" },
           Case { "ninetriangles", "--directed --regularized" },
           Case { "multilayer_intra", "--directed" },
           Case { "bipartite", "" },
       }) {
    CAPTURE(std::string(c.network));
    CAPTURE(std::string(c.options));
    failEachAllocation([&] {
      InfomapWrapper im(options + c.options);
      im.readInputData(infomap::test::repoPath(std::string("examples/networks/") + c.network + ".net"));
      const infomap::Config config = im.getConfig();
      FailingAllocation::start();
      infomap::flow::arrangeLinks(im.network(), config);
      const auto flow = infomap::flow::calculateFlow(im.network(), config);
      FailingAllocation::stop();
      return flow.sumLinkFlow;
    });
  }
}

TEST_CASE("A network file read without memory is not taken for a shorter one [fast][core][network][crash]")
{
  for (const char* network : { "ninetriangles", "states", "multilayer" }) {
    CAPTURE(std::string(network));
    failEachAllocation([&] {
      InfomapWrapper im(options);
      const auto path = infomap::test::repoPath(std::string("examples/networks/") + network + ".net");
      FailingAllocation::start();
      im.readInputData(path);
      FailingAllocation::stop();
      return std::make_pair(im.network().numNodes(), im.network().sumLinkWeight());
    });
  }
}

TEST_CASE("The iterators of a result without memory fail and leave nothing behind [fast][core][iterators][crash]")
{
  InfomapWrapper im(options + "--directed");
  im.readInputData(infomap::test::repoPath("examples/networks/states.net"));
  im.run();
  const auto walk = [](auto it) {
    std::size_t length = 0;
    for (; !it.isEnd(); it++)
      length += it.path().size() + it->stateNodes().size();
    return length;
  };
  failEachAllocation([&] {
    FailingAllocation::start();
    const std::array<std::size_t, 4> lengths = { { walk(im.iterTree()), walk(im.iterLeafNodes()), walk(im.iterTreePhysical()), walk(im.iterLeafNodesPhysical()) } };
    FailingAllocation::stop();
    return lengths;
  });
}

TEST_CASE("To free an object of a pool takes no memory [fast][core][crash]")
{
  using Text = std::array<char, 64>;
  infomap::ObjectPool<Text> pool;
  std::array<Text*, 100> objects {};
  for (auto& object : objects)
    object = pool.alloc();
  {
    const FailingAllocation counted(0);
    FailingAllocation::start();
    for (auto* object : objects)
      pool.free(object);
  }
  CHECK(numAllocations == 0);
  CHECK(pool.freeCount() == objects.size());
}

TEST_CASE("The place of an object whose constructor throws is used again [fast][core]")
{
  struct Picky {
    explicit Picky(int value) : value(value)
    {
      if (value < 0)
        throw std::invalid_argument("negative");
    }
    int value;
  };
  infomap::ObjectPool<Picky> pool;
  Picky* first = pool.alloc(1);
  CHECK_THROWS_AS(pool.alloc(-1), std::invalid_argument);
  CHECK(pool.liveCount() == 1);
  CHECK(pool.freeCount() == 1);
  Picky* second = pool.alloc(2);
  CHECK(pool.freeCount() == 0);
  CHECK_THROWS_AS(pool.allocInNewChunk(-1), std::invalid_argument);
  CHECK(pool.freeCount() == 1);
  pool.free(first);
  pool.free(second);
  pool.releaseEmptyChunks();
  CHECK(pool.chunkCount() == 0);
  CHECK(pool.freeCount() == 0);
}
