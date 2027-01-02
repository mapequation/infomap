#include "vendor/doctest.h"

#include "Infomap.h"
#include "core/LeafIds.h"
#include "network/LayerNodes.h"
#include "search/PartitionTree.h"
#include "utils/InfomapError.h"
#include "output/OutputArtifacts.h"
#include "output/OutputView.h"
#include "utils/FaultInjection.h"
#include "utils/Log.h"

#include "TestUtils.h"
#include "utils/Random.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace {

using InfomapWrapper = infomap::test::InfomapWithTestEngine;

using InternalEdge = std::tuple<unsigned int, unsigned int, double>;
using NodeIdentity = std::tuple<unsigned int, unsigned int, std::vector<int>>;
using OutputRowIdentity = std::tuple<unsigned int, unsigned int, unsigned int>;

struct LogCapture {
  std::ostringstream output;
  std::ostream& previousStream;
  bool previousSilent;

  // Capture the previous global log state and restore it in the destructor, so a capture
  // never leaks the output stream / silent flag into subsequent test cases.
  LogCapture()
      : previousStream(infomap::Log::getOutputStream()),
        previousSilent(infomap::Log::isSilent())
  {
    infomap::Log::setOutputStream(output);
    infomap::Log::setSilent(false);
  }

  ~LogCapture()
  {
    infomap::Log::setOutputStream(previousStream);
    infomap::Log::setSilent(previousSilent);
  }
};

std::multiset<InternalEdge> internalEdgesForModule(infomap::InfoNode& module, const infomap::LeafIds& ids)
{
  std::map<unsigned int, unsigned int> stateIds; // By the number of the node
  for (const auto& node : module)
    stateIds[node.number] = ids.stateId(node.number);
  std::multiset<InternalEdge> edges;
  for (auto& node : module) {
    for (const auto& edge : node.outEdges()) {
      const auto neighbour = stateIds.find(edge.neighbour);
      if (neighbour != stateIds.end()) {
        edges.insert(InternalEdge { ids.stateId(node.number), neighbour->second, edge.flow() });
      }
    }
  }
  return edges;
}

std::vector<NodeIdentity> nodeIdentitiesForModule(infomap::InfoNode& module, const infomap::PartitionTree& tree)
{
  std::vector<NodeIdentity> identities;
  for (auto& node : module) {
    identities.emplace_back(tree.leafIds().stateId(node.number), tree.leafIds().physicalId(node.number), tree.moduleTree().extras(node).metaData);
  }
  std::sort(identities.begin(), identities.end());
  return identities;
}

std::vector<std::vector<unsigned int>> canonicalSubPartition(infomap::PartitionSearch& subSearch, bool states)
{
  std::map<unsigned int, unsigned int> modules;
  const infomap::LeafIds& ids = subSearch.tree().leafIds();
  const auto idOf = [&](const infomap::InfoNode& leaf) { return states ? ids.stateId(leaf.number) : ids.physicalId(leaf.number); };
  unsigned int moduleIndex = 0;
  for (auto& topModule : subSearch.tree().root()) {
    if (topModule.isLeaf()) {
      modules[idOf(topModule)] = moduleIndex;
    } else {
      for (auto& leaf : topModule) {
        modules[idOf(leaf)] = moduleIndex;
      }
    }
    ++moduleIndex;
  }
  return infomap::test::canonicalPartition(modules);
}

std::string temporaryOutputPath(const std::string& prefix, const std::string& suffix)
{
  return prefix + suffix;
}

void removeFiles(const std::vector<std::string>& paths)
{
  for (const auto& path : paths) {
    std::remove(path.c_str());
  }
}

std::vector<OutputRowIdentity> outputViewIdentities(InfomapWrapper& im, bool states)
{
  infomap::OutputView view(im.result(), states);
  std::vector<OutputRowIdentity> rows;
  view.forEachLeaf(1, infomap::OutputLeafPolicy::HideBipartite, [&](const infomap::OutputLeafRow& row) {
    rows.emplace_back(row.stateId, row.physicalId, row.layerId);
  });
  std::sort(rows.begin(), rows.end());
  return rows;
}

std::vector<double> runParallelTrialsFixture(const std::string& extraFlags = "")
{
  InfomapWrapper im("--silent --seed 7 --num-trials 4 --parallel-trials --no-file-output " + extraFlags);
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  im.run();
  infomap::test::checkRunSanity(im);
  return im.codelengths();
}

double runSingleTrialFixture(unsigned int seed)
{
  InfomapWrapper im("--silent --seed " + std::to_string(seed) + " --num-trials 1 --two-level --no-file-output");
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  im.run();
  infomap::test::checkRunSanity(im);
  return im.codelength();
}

// Serial single-trial run whose flags (other than seed/num-trials) match runParallelTrialsFixture,
// so parallel trial i must equal the serial run with seed 7+i element-wise for the same mode.
double runSingleTrialFixtureWith(unsigned int seed, const std::string& extraFlags)
{
  InfomapWrapper im("--silent --seed " + std::to_string(seed) + " --num-trials 1 --no-file-output " + extraFlags);
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  im.run();
  infomap::test::checkRunSanity(im);
  return im.codelength();
}

// Interrupt-handler callbacks (signature `bool(*)(void*)`): return true to
// request cooperative cancellation of the current run.
bool alwaysInterrupt(void*) { return true; }
bool neverInterrupt(void*) { return false; }

// Counts how many times the owner-thread checkpoint polled the handler.
bool countPolls(void* data)
{
  ++*static_cast<int*>(data);
  return false;
}

// Returns false for the first *(int*)data polls, then true — lets the run get
// past the entry checkpoint so a later poll point is exercised.
bool interruptAfter(void* data)
{
  auto* remaining = static_cast<int*>(data);
  if (*remaining <= 0)
    return true;
  --*remaining;
  return false;
}

// `clusters` weakly-linked 4-cliques — big enough to build a hierarchy and spawn
// OpenMP tasks, so the in-task cancellation paths are actually exercised.
void buildClusteredNetwork(InfomapWrapper& im, unsigned int clusters)
{
  for (unsigned int c = 0; c < clusters; ++c) {
    const unsigned int b = c * 4 + 1;
    im.addLink(b, b + 1);
    im.addLink(b, b + 2);
    im.addLink(b, b + 3);
    im.addLink(b + 1, b + 2);
    im.addLink(b + 1, b + 3);
    im.addLink(b + 2, b + 3);
    if (c > 0)
      im.addLink(b, b - 4);
  }
}

TEST_CASE("Run throws InterruptionError when the handler requests cancellation [fast][core][lifecycle][crash]")
{
  InfomapWrapper im("--silent --seed 1 --num-trials 1 --no-file-output");
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  im.setInterruptHandler(&alwaysInterrupt);

  CHECK_THROWS_AS(im.run(), infomap::InterruptionError);
}

TEST_CASE("The in-optimizer cancellation checkpoint is reached during a run [fast][core][lifecycle]")
{
  InfomapWrapper im("--silent --seed 1 --num-trials 1 --no-file-output");
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  int polls = 0;
  im.setInterruptHandler(&countPolls, &polls);

  im.run();

  infomap::test::checkRunSanity(im);
  // A single-trial run has exactly two non-optimizer checkpoints (run() entry +
  // per-trial loop); > 2 proves the in-optimizer poll fires. Guards against
  // dropping it (count would fall to 2, leaving mid-run cancellation untested).
  CHECK(polls > 2);
}

TEST_CASE("A non-cancelling handler produces the same result as a no-handler run [fast][core][lifecycle]")
{
  // Reference: no handler installed at all.
  InfomapWrapper ref("--silent --seed 1 --num-trials 1 --no-file-output");
  ref.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  ref.run();

  InfomapWrapper im("--silent --seed 1 --num-trials 1 --no-file-output");
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  im.setInterruptHandler(&neverInterrupt);
  im.run();

  infomap::test::checkRunSanity(im);
  // Installing a (non-cancelling) handler must not change the objective or the
  // partition — the poll points are inert on the no-cancel path (F5).
  CHECK(infomap::test::canonicalPartition(im.getModules()) == infomap::test::canonicalPartition(ref.getModules()));
  CHECK(im.codelength() == doctest::Approx(ref.codelength()));
}

TEST_CASE("requestInterrupt() aborts the run even when the handler returns false [fast][core][lifecycle][crash]")
{
  InfomapWrapper im("--silent --seed 1 --num-trials 1 --no-file-output");
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  // The handler never returns true; it sets the cancel flag directly, proving
  // the thread-safe flag path is observed independently of the callback return.
  im.setInterruptHandler(
      [](void* data) {
        static_cast<InfomapWrapper*>(data)->requestInterrupt();
        return false;
      },
      &im);

  CHECK_THROWS_AS(im.run(), infomap::InterruptionError);
}

TEST_CASE("Tuning ends when no improvement is too small to accept [fast][core][lifecycle]")
{
  // Two parts without links between them, so the search for super modules has a one-level
  // codelength of 0 to rounding. With a threshold of 0 it took a round that changed nothing for
  // an improvement, and went on forever. The rounding decides which networks and seeds are hit.
  const std::vector<std::vector<std::pair<unsigned int, unsigned int>>> networks {
    { { 0, 1 }, { 3, 3 }, { 1, 3 }, { 1, 2 }, { 1, 2 }, { 0, 1 }, { 2, 2 }, { 4, 5 }, { 5, 6 }, { 6, 6 }, { 4, 4 }, { 6, 5 }, { 5, 6 } },
    { { 3, 3 }, { 0, 4 }, { 2, 1 }, { 3, 1 }, { 3, 0 }, { 4, 3 }, { 7, 6 }, { 5, 5 }, { 6, 8 }, { 6, 8 }, { 8, 6 }, { 5, 7 }, { 8, 7 }, { 8, 7 } },
  };
  for (const auto& links : networks) {
    for (unsigned int seed = 1; seed <= 10; ++seed) {
      InfomapWrapper im("--silent --directed --no-file-output --core-loop-codelength-threshold 0 --seed " + std::to_string(seed));
      for (const auto& link : links)
        im.addLink(link.first, link.second);
      int pollsLeft = 100000; // These runs poll some hundred times
      im.setInterruptHandler([](void* polls) { return --*static_cast<int*>(polls) == 0; }, &pollsLeft);
      CHECK_NOTHROW(im.run());
    }
  }
}

TEST_CASE("The codelength is that of the modules when fine-tuning gains less than the threshold [fast][core][lifecycle]")
{
  // The moves behind such a gain are not kept, but the codelength was
  const std::vector<std::pair<unsigned int, unsigned int>> links { { 2, 1 }, { 3, 0 }, { 3, 2 }, { 5, 1 }, { 5, 2 }, { 5, 3 }, { 6, 2 }, { 6, 3 }, { 6, 4 }, { 6, 5 }, { 8, 2 }, { 8, 7 }, { 9, 3 }, { 9, 8 } };
  const std::map<unsigned int, unsigned int> start { { 0, 4 }, { 1, 1 }, { 2, 1 }, { 3, 4 }, { 4, 4 }, { 5, 1 }, { 6, 2 }, { 7, 2 }, { 8, 3 }, { 9, 1 } };
  for (unsigned int seed = 1; seed <= 20; ++seed) {
    CAPTURE(seed);
    InfomapWrapper im("--silent --two-level --no-file-output --core-loop-codelength-threshold 1 --seed " + std::to_string(seed));
    InfomapWrapper given("--silent --no-infomap --no-file-output");
    for (const auto& link : links) {
      im.addLink(link.first, link.second);
      given.addLink(link.first, link.second);
    }
    infomap::test::setInitialPartition(im, start);
    im.run();
    infomap::test::setInitialPartition(given, im.getModules());
    given.run();
    CHECK(im.codelength() == doctest::Approx(given.codelength()).epsilon(1e-9));
  }
}

TEST_CASE("A handler that fires only inside the nested super-module run stops the run and unmutes logging [fast][core][lifecycle][crash]")
{
  // Not --silent: searchSuperModules() sets Log silent only while the super
  // Infomap runs, so this handler can return true only when a nested instance polls
  // it. The main instance never polls during that run, so before #1134 the signal
  // went unseen and the run completed.
  std::ostringstream out;
  std::streambuf* originalOut = std::cout.rdbuf(out.rdbuf());
  bool threw = false;
  {
    InfomapWrapper im("--seed 1 --num-trials 1 --no-file-output");
    buildClusteredNetwork(im, 16);
    im.setInterruptHandler([](void*) { return infomap::Log::isSilent(); });
    try {
      im.run();
    } catch (const infomap::InterruptionError&) {
      threw = true;
    }
  }
  const bool silentAfter = infomap::Log::isSilent();
  infomap::Log::setSilent(false);
  std::cout.rdbuf(originalOut);

  CHECK(threw);
  // The nested run's mute must not outlive the interrupted run.
  CHECK_FALSE(silentAfter);
}

// Cancel inside optimization, clear the handler, rerun, return the result.
// We do NOT compare against a *fresh* instance: the RNG is seeded once at
// construction (not per run()), so a reused instance legitimately differs from a
// fresh one here — that is RNG continuation, not corruption.
std::pair<std::vector<std::vector<unsigned int>>, double> interruptThenRecover()
{
  InfomapWrapper im("--silent --seed 1 --num-trials 1 --no-file-output");
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  int polls = 3; // cancel inside the optimization phase
  im.setInterruptHandler(&interruptAfter, &polls);
  CHECK_THROWS_AS(im.run(), infomap::InterruptionError);

  im.clearInterruptHandler();
  im.run();
  infomap::test::checkRunSanity(im);
  return { infomap::test::canonicalPartition(im.getModules()), im.codelength() };
}

TEST_CASE("An interrupted instance recovers to a sane, deterministic result [fast][core][lifecycle][crash]")
{
  // Identical interrupt+clear+rerun on two instances must give identical results:
  // no corrupt/nondeterministic state left behind, flag reset (F4).
  const auto a = interruptThenRecover();
  const auto b = interruptThenRecover();

  CHECK(a.first == b.first);
  CHECK(a.second == doctest::Approx(b.second));
  CHECK(a.first.size() > 1);
}

// Cancelling from another thread mid-run must never let an exception escape an
// OpenMP region (std::terminate), and must surface as InterruptionError, not a
// "Parallel trial failed" / wrong-type error (F3). Outcome-robust: completing
// (canceller lost the race) is fine too; only terminate or wrong-type fail.
TEST_CASE("Runs work from threads that exit [fast][core][lifecycle][threads]")
{
  // As a web server does it. With LLVM's OpenMP, the runs after the first crashed or never ended.
  const auto codelength = [](const std::string& flags) {
    InfomapWrapper im("--silent --no-file-output --num-threads 4 --seed 3 " + flags);
    // Rings of ten nodes in a ring
    for (unsigned int node = 0; node < 2000; ++node) {
      im.addLink(node, node / 10 * 10 + (node + 1) % 10);
      im.addLink(node, node / 10 * 10 + (node + 3) % 10);
      if (node % 10 == 0)
        im.addLink(node, (node + 10) % 2000);
    }
    im.run();
    return im.codelength();
  };
  for (const std::string flags : { "", "--num-trials 3 --parallel-trials" }) {
    CAPTURE(flags);
    const double expected = codelength(flags);
    for (unsigned int i = 0; i < 20; ++i) {
      double fromThread = 0.0;
      std::thread([&] { fromThread = codelength(flags); }).join();
      CHECK(fromThread == doctest::Approx(expected).epsilon(1e-12));
    }
  }
}

TEST_CASE("Cancelling a --parallel-trials run never terminates and surfaces InterruptionError [fast][core][lifecycle][crash]")
{
  InfomapWrapper im("--silent --seed 1 --num-trials 200 --parallel-trials --no-file-output");
  buildClusteredNetwork(im, 800);

  std::atomic<bool> started { false };
  std::atomic<bool> done { false };
  // The handler only signals that the run is underway (never cancels), so the
  // canceller waits until then before flipping the shared flag — maximising the
  // chance the flag is set while the parallel-trial workers are running.
  im.setInterruptHandler([](void* d) { static_cast<std::atomic<bool>*>(d)->store(true); return false; }, &started);
  std::thread canceller([&] {
    while (!started.load() && !done.load())
      std::this_thread::yield();
    while (!done.load()) {
      im.requestInterrupt();
      std::this_thread::yield();
    }
  });

  std::string outcome;
  try {
    im.run();
    outcome = "completed";
  } catch (const infomap::InterruptionError&) {
    outcome = "interrupted";
  } catch (const std::exception& e) {
    outcome = std::string("wrong-type: ") + e.what();
  }
  done.store(true);
  canceller.join();

  // Completing (the canceller lost the race) or InterruptionError are both fine;
  // a wrong-type exception fails, and a std::terminate would crash before here.
  INFO("run outcome: " << outcome);
  CHECK(outcome.rfind("wrong-type:", 0) != 0);
}

// The host asks for a stop through the handler only (Ctrl-C), so the trials have to call it too.
// The first call is before the network is read.
TEST_CASE("The interrupt handler stops a --parallel-trials run [fast][core][lifecycle][crash]")
{
  for (const std::string numThreads : { "1", "4" }) {
    CAPTURE(numThreads);
    InfomapWrapper im("--silent --seed 1 --num-trials 200 --parallel-trials --no-file-output --num-threads " + numThreads);
    buildClusteredNetwork(im, 800);
    int polls = 1;
    im.setInterruptHandler(&interruptAfter, &polls);
    CHECK_THROWS_AS(im.run(), infomap::InterruptionError);
  }
}

TEST_CASE("Cancelling a recursive run from another thread never terminates [fast][core][lifecycle][crash]")
{
  InfomapWrapper im("--silent --seed 1 --num-trials 1 --no-file-output");
  buildClusteredNetwork(im, 1200);

  std::atomic<bool> started { false };
  std::atomic<bool> done { false };
  im.setInterruptHandler([](void* d) { static_cast<std::atomic<bool>*>(d)->store(true); return false; }, &started);
  std::thread canceller([&] {
    while (!started.load() && !done.load())
      std::this_thread::yield();
    while (!done.load()) {
      im.requestInterrupt();
      std::this_thread::yield();
    }
  });

  std::string outcome;
  try {
    im.run();
    outcome = "completed";
  } catch (const infomap::InterruptionError&) {
    outcome = "interrupted";
  } catch (const std::exception& e) {
    outcome = std::string("wrong-type: ") + e.what();
  }
  done.store(true);
  canceller.join();

  // Completing (the canceller lost the race) or InterruptionError are both fine;
  // a wrong-type exception fails, and a std::terminate would crash before here.
  INFO("run outcome: " << outcome);
  CHECK(outcome.rfind("wrong-type:", 0) != 0);
}

#ifdef INFOMAP_FAULT_INJECTION
// A throw inside any OpenMP region must reach the caller after the join, not end
// in std::terminate (#1252). No known input throws there, so a test-only hook does.
struct ArmedFault {
  explicit ArmedFault(infomap::faultinjection::Site site) { infomap::faultinjection::arm(site); }
  ~ArmedFault() { infomap::faultinjection::disarm(); }
  ArmedFault(const ArmedFault&) = delete;
  ArmedFault& operator=(const ArmedFault&) = delete;
};

// Runs once with the fault armed, expecting it to surface, then again without
// it, expecting the instance to have recovered.
void checkFaultReachesCaller(InfomapWrapper& im, infomap::faultinjection::Site site)
{
  {
    ArmedFault armed(site);
    CHECK_THROWS_WITH(im.run(), doctest::Contains("injected fault"));
  }
  im.run();
  infomap::test::checkRunSanity(im);
}

TEST_CASE("A throw while building a recursive task's sub-network reaches the caller [fast][core][lifecycle][crash]")
{
  InfomapWrapper im("--silent --seed 1 --num-trials 1 --no-file-output");
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  checkFaultReachesCaller(im, infomap::faultinjection::Site::RecursiveSubNetwork);
}

TEST_CASE("A throw while materializing a recursive task's sub-modules reaches the caller [fast][core][lifecycle][crash]")
{
  InfomapWrapper im("--silent --seed 1 --num-trials 1 --no-file-output");
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  checkFaultReachesCaller(im, infomap::faultinjection::Site::RecursiveMaterialize);
  CHECK(im.numLevels() == 3);
}

#ifdef _OPENMP
// Without OpenMP, --parallel-trials runs the trials serially.
TEST_CASE("A throw while setting up a parallel-trials worker reaches the caller [fast][core][lifecycle][crash]")
{
  InfomapWrapper im("--silent --seed 1 --num-trials 4 --parallel-trials --no-file-output");
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
  checkFaultReachesCaller(im, infomap::faultinjection::Site::ParallelTrialWorkerSetup);
}

TEST_CASE("A throw in the inner-parallel move loop reaches the caller [fast][core][lifecycle][crash]")
{
  // The parallel sweep needs two threads and minNetworkSizeForInnerParallelization nodes.
  InfomapWrapper im("--silent --seed 1 --num-trials 1 --num-threads 2 --two-level --inner-parallelization --no-file-output");
  buildClusteredNetwork(im, 2600);
  checkFaultReachesCaller(im, infomap::faultinjection::Site::InnerParallelMoveLoop);
}

TEST_CASE("A throw while the columnar engine prices moves ahead reaches the caller [fast][core][lifecycle][crash]")
{
  InfomapWrapper im("--silent --seed 1 --num-trials 1 --num-threads 2 --two-level --columnar --inner-parallelization --no-file-output");
  buildClusteredNetwork(im, 2600);
  checkFaultReachesCaller(im, infomap::faultinjection::Site::InnerParallelMoveLoop);
}
#endif
#endif

TEST_CASE("Infomap partitions the unweighted two-triangle fixture into two modules [fast][core][lifecycle]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  infomap::test::addEdgeFixtureLinks(im, "graphs/twotriangles_unweighted.edges");

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.numTopModules() == 2);
  CHECK(im.numLevels() == 2);
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } });
}

TEST_CASE("Infomap can rerun the same multi-trial instance safely [fast][core][lifecycle][crash]")
{
  InfomapWrapper im(infomap::test::defaultFlags("--num-trials 2"));
  infomap::test::addEdgeFixtureLinks(im, "graphs/recorded_teleportation_directed.edges");

  im.run();
  infomap::test::checkRunSanity(im);

  const auto firstPartition = infomap::test::canonicalPartition(im.getModules());
  const auto firstCodelength = im.codelength();
  const auto firstIndexCodelength = im.getIndexCodelength();

  im.run();
  infomap::test::checkRunSanity(im);

  CHECK(infomap::test::canonicalPartition(im.getModules()) == firstPartition);
  CHECK(im.codelength() == doctest::Approx(firstCodelength));
  CHECK(im.getIndexCodelength() == doctest::Approx(firstIndexCodelength));
}

TEST_CASE("A rerun counts the dangling flow once under recorded teleportation [fast][core][lifecycle][flow]")
{
  // The dangling-flow sum behind the recorded teleportation enter flow was never
  // reset, so a second run charged the dangling nodes twice: 2.9177 against 2.8237
  // for the same two modules (#1201). Two cycles bridged by one arc, then the
  // dangling path 6 -> 7 -> 8.
  InfomapWrapper im(infomap::test::defaultFlags("--directed --recorded-teleportation --two-level --no-file-output"));
  for (const auto& link : std::vector<std::pair<unsigned int, unsigned int>> { { 1, 2 }, { 2, 3 }, { 3, 1 }, { 3, 4 }, { 4, 5 }, { 5, 6 }, { 6, 4 }, { 6, 7 }, { 7, 8 } }) {
    im.addLink(link.first, link.second);
  }

  im.run();
  const auto firstPartition = infomap::test::canonicalPartition(im.getModules());
  const auto firstCodelength = im.codelength();

  im.run();

  REQUIRE(infomap::test::canonicalPartition(im.getModules()) == firstPartition);
  CHECK(im.codelength() == doctest::Approx(firstCodelength));
}

// A copy-constructible, seedable UniformRandomBitGenerator (a small LCG) that
// records every seed value it receives and counts every draw — stands in for a
// host RNG (igraph etc.) to exercise the pluggable-engine seam (issue #411).
struct TrackingEngine {
  using result_type = infomap::RandGen::result_type;

  struct Stats {
    mutable std::mutex mutex;
    std::vector<unsigned int> seedValues;
    std::atomic<unsigned long> drawCount { 0 };

    void recordSeed(unsigned int seedValue)
    {
      std::lock_guard<std::mutex> lock(mutex);
      seedValues.push_back(seedValue);
    }

    std::vector<unsigned int> snapshot() const
    {
      std::lock_guard<std::mutex> lock(mutex);
      return seedValues;
    }
  };

  std::shared_ptr<Stats> stats;
  result_type state = 0;

  explicit TrackingEngine(std::shared_ptr<Stats> sharedStats) : stats(std::move(sharedStats)) {}

  void seed(unsigned int seedValue)
  {
    state = seedValue;
    stats->recordSeed(seedValue);
  }

  static constexpr result_type min() { return 0; }
  static constexpr result_type max() { return std::numeric_limits<result_type>::max(); }

  result_type operator()()
  {
    ++stats->drawCount;
    state = state * 1664525u + 1013904223u;
    return state;
  }
};

TEST_CASE("A custom RNG engine drives the run and reseeding stays deterministic [fast][core][lifecycle][rng]")
{
  auto stats = std::make_shared<TrackingEngine::Stats>();
  InfomapWrapper im(infomap::test::defaultFlags());
  im.setRandomEngine(TrackingEngine(stats));
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));

  im.run();
  infomap::test::checkRunSanity(im);

  // A positive draw count proves the injected engine supplies the draws
  // themselves — a regression where only seed() is forwarded (draws falling
  // back to the default mt19937) would still pass the determinism checks below.
  const auto drawsAfterFirstRun = stats->drawCount.load();
  CHECK(drawsAfterFirstRun > 0);

  const auto firstPartition = infomap::test::canonicalPartition(im.getModules());
  const auto firstCodelength = im.codelength();

  const auto seedsBeforeReseed = stats->snapshot().size();
  im.reseed(123);
  // reseed() forwards exactly one seed() call to the injected engine.
  REQUIRE(stats->snapshot().size() == seedsBeforeReseed + 1);
  im.run();
  infomap::test::checkRunSanity(im);

  // Same injected engine + same seed -> identical result; the seam reseeds the
  // injected engine (not the default mt19937).
  const auto seedValues = stats->snapshot();
  CHECK(infomap::test::canonicalPartition(im.getModules()) == firstPartition);
  CHECK(im.codelength() == doctest::Approx(firstCodelength));
  REQUIRE(seedValues.size() >= 2);
  CHECK(seedValues[0] == 123u);
  CHECK(seedValues[1] == 123u);
  CHECK(stats->drawCount.load() > drawsAfterFirstRun);
}

TEST_CASE("setConfig preserves the injected RNG engine and applies the new seed [fast][core][lifecycle][rng]")
{
  auto stats = std::make_shared<TrackingEngine::Stats>();
  InfomapWrapper im(infomap::test::defaultFlags());
  im.setRandomEngine(TrackingEngine(stats));

  infomap::Config conf(im.getConfig());
  conf.seedToRandomNumberGenerator = 321;
  im.setConfig(conf);

  // The engine survives setConfig (would be dropped by a plain `*this = conf`)
  // and is reseeded with the new seed.
  const auto seedValues = stats->snapshot();
  REQUIRE(seedValues.size() == 2);
  CHECK(seedValues[0] == 123u);
  CHECK(seedValues[1] == 321u);

  infomap::test::addEdgeFixtureLinks(im, "graphs/twotriangles_unweighted.edges");
  im.run();
  infomap::test::checkRunSanity(im);
}

TEST_CASE("Sub-Infomap creation inherits the injected RNG engine [fast][core][lifecycle][subnetwork][rng]")
{
  auto stats = std::make_shared<TrackingEngine::Stats>();
  InfomapWrapper im(infomap::test::defaultFlags());
  im.setRandomEngine(TrackingEngine(stats));
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.run();

  infomap::test::checkRunSanity(im);
  REQUIRE(im.numTopModules() == 2);

  const auto seedsBeforeSub = stats->snapshot().size();

  auto& module = *im.root().firstChild();
  const auto subSearch = im.m_search.makeSubSearch();
  subSearch->initSubNetwork(im.search().tree(), module);

  // Inheritance is proven by the extra recorded seed: a fresh default-engine
  // sub-search would record none. Sub-searches seed from the config seed.
  const auto seedValues = stats->snapshot();
  REQUIRE(seedValues.size() == seedsBeforeSub + 1);
  CHECK(seedValues.back() == im.getConfig().seedToRandomNumberGenerator);

  subSearch->run();
  CHECK(std::isfinite(subSearch->tree().getHierarchicalCodelength()));
  CHECK(subSearch->tree().getHierarchicalCodelength() >= -1e-12);
}

// An igraph-shaped engine: only seed() + randInt(min, max), no
// UniformRandomBitGenerator surface at all. That this type compiles at the
// setRandomEngine() call site proves bounded-draw engines never have to supply
// raw bits — the host's own bounded mapping (igraph_rng_get_integer et al.) is
// used as-is, so results stay platform-stable for the host. (#411)
struct BoundedTrackingEngine {
  std::shared_ptr<TrackingEngine::Stats> stats;
  unsigned int state = 0;

  explicit BoundedTrackingEngine(std::shared_ptr<TrackingEngine::Stats> sharedStats) : stats(std::move(sharedStats)) {}

  void seed(unsigned int seedValue)
  {
    state = seedValue;
    stats->recordSeed(seedValue);
  }

  unsigned int randInt(unsigned int min, unsigned int max)
  {
    ++stats->drawCount;
    state = state * 1664525u + 1013904223u;
    return min + state % (max - min + 1u);
  }
};

TEST_CASE("A bounded-draw engine without a bit generator drives the run [fast][core][lifecycle][rng]")
{
  auto stats = std::make_shared<TrackingEngine::Stats>();
  InfomapWrapper im(infomap::test::defaultFlags());
  im.setRandomEngine(BoundedTrackingEngine(stats));
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));

  im.run();
  infomap::test::checkRunSanity(im);

  const auto drawsAfterFirstRun = stats->drawCount.load();
  CHECK(drawsAfterFirstRun > 0);

  const auto firstPartition = infomap::test::canonicalPartition(im.getModules());
  const auto firstCodelength = im.codelength();

  im.reseed(123);
  im.run();
  infomap::test::checkRunSanity(im);

  // Same bounded engine + same seed -> identical result; every draw went
  // through the engine's own bounded mapping.
  CHECK(infomap::test::canonicalPartition(im.getModules()) == firstPartition);
  CHECK(im.codelength() == doctest::Approx(firstCodelength));
  CHECK(stats->drawCount.load() > drawsAfterFirstRun);
}

namespace {

// Runs a few seeds on jazz, whose trials end at different codelengths, and checks that each
// run reports its lowest trial codelength. Returns how many runs had a best trial later than
// the first, so a caller can require that the selection was exercised. These tests used
// ninetriangles, where every trial ties, so a run that kept the first trial passed too.
unsigned int checkBestTrialReported(const std::string& extraFlags)
{
  unsigned int numRunsWithLaterBest = 0;
  for (unsigned int seed = 1; seed <= 5; ++seed) {
    CAPTURE(seed);
    InfomapWrapper im("--silent --no-file-output --num-trials 5 --seed " + std::to_string(seed) + extraFlags);
    im.readInputData(infomap::test::repoPath("examples/notebooks/data/jazz.net"));
    im.run();

    infomap::test::checkRunSanity(im);
    const auto& codelengths = im.codelengths();
    REQUIRE(codelengths.size() == 5);
    const double best = *std::min_element(codelengths.begin(), codelengths.end());
    CHECK(im.codelength() == doctest::Approx(best).epsilon(1e-9));
    if (best < codelengths.front() - 1e-9)
      ++numRunsWithLaterBest;
  }
  return numRunsWithLaterBest;
}

} // namespace

TEST_CASE("Multi-trial run reports the best trial codelength [fast][core][lifecycle]")
{
  CHECK(checkBestTrialReported("") > 0);
}

TEST_CASE("Converge stops trials on a codelength plateau within the cap [fast][core][lifecycle]")
{
  const unsigned int cap = 30;
  InfomapWrapper im("--silent --seed 1 --converge --num-trials " + std::to_string(cap));
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));

  im.run();

  infomap::test::checkRunSanity(im);
  const auto& codelengths = im.codelengths();
  // Ran at least the floor, never exceeded the cap, and the best is reported.
  // Local copy avoids odr-use of the constexpr member (C++14: no out-of-line def).
  const unsigned int minTrials = infomap::Config::convergeMinTrials;
  CHECK(codelengths.size() >= minTrials);
  CHECK(codelengths.size() <= cap);

  auto bestIt = std::min_element(codelengths.begin(), codelengths.end());
  REQUIRE(bestIt != codelengths.end());
  CHECK(im.codelength() == doctest::Approx(*bestIt));
}

TEST_CASE("Converge is deterministic for a given input and seed [fast][core][lifecycle]")
{
  auto runOnce = [] {
    InfomapWrapper im("--silent --seed 1 --converge --num-trials 30");
    im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    im.run();
    return std::make_pair(im.codelengths().size(), im.codelength());
  };

  const auto first = runOnce();
  const auto second = runOnce();
  CHECK(first.first == second.first); // same trial count
  CHECK(first.second == doctest::Approx(second.second)); // same best codelength
}

TEST_CASE("The summary report carries the power iteration's outcome [fast][core][lifecycle][output][flow]")
{
  // A failed power iteration means the flow is not the network's stationary
  // distribution, so no codelength below it describes the network. It was reported
  // through exactly one channel -- a console line -- and --summary-json requires
  // --silent, so the documented pipeline shape provably could not see it (#899).
  const std::vector<std::string> paths = {
    "run_report_flow_converged.json",
    "run_report_flow_not_converged.json",
  };
  removeFiles(paths);

  {
    InfomapWrapper converged("--silent --seed 7 --directed --no-file-output --summary-json " + paths[0]);
    infomap::test::addEdgeFixtureLinks(converged, "graphs/twotriangles_unweighted.edges");
    converged.run();
    const auto json = infomap::test::readTextFile(paths[0]);
    CHECK(json.find("\"flow\":{\"converged\":true") != std::string::npos);
    CHECK(json.find("\"iterations\":") != std::string::npos);
    CHECK(json.find("\"error\":") != std::string::npos);
  }

  {
    // Two iterations is not enough for this network to reach tolerance, so the run
    // completes with a flow that is not stationary -- exactly the case that used to
    // leave no trace in any file.
    InfomapWrapper notConverged("--silent --seed 7 --directed --max-flow-iterations 2 --no-file-output --summary-json " + paths[1]);
    notConverged.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    notConverged.run();
    const auto json = infomap::test::readTextFile(paths[1]);
    CHECK(json.find("\"flow\":{\"converged\":false") != std::string::npos);
    CHECK(json.find("\"iterations\":2,") != std::string::npos);
  }

  removeFiles(paths);
}

TEST_CASE("Run reports write machine-readable JSON with no-file-output [fast][core][lifecycle][output]")
{
  const std::vector<std::string> paths = {
    "run_report_timing.json",
    "run_report_summary.json",
  };
  removeFiles(paths);

  InfomapWrapper im("--silent --seed 7 --num-trials 2 --no-file-output --memory-report --timing-json " + paths[0] + " --summary-json " + paths[1]);
  infomap::test::addEdgeFixtureLinks(im, "graphs/twotriangles_unweighted.edges");

  im.run();

  infomap::test::checkRunSanity(im);
  const auto timingJson = infomap::test::readTextFile(paths[0]);
  const auto summaryJson = infomap::test::readTextFile(paths[1]);

  CHECK(summaryJson.find("\"version\":\"") != std::string::npos);
  CHECK(summaryJson.find("\"codelength\":") != std::string::npos);
  CHECK(summaryJson.find("\"top_modules\":") != std::string::npos);
  CHECK(summaryJson.find("\"levels\":") != std::string::npos);
  CHECK(summaryJson.find("\"trials\":2,") != std::string::npos);
  CHECK(summaryJson.find("\"best_trial\":") != std::string::npos);
  CHECK(summaryJson.find("\"trial_codelengths\":[") != std::string::npos);
  CHECK(summaryJson.find("\"trial_top_modules\":[") != std::string::npos);

  CHECK(timingJson.find("\"version\":\"") != std::string::npos);
  CHECK(timingJson.find("\"openmp\":") != std::string::npos);
  CHECK(timingJson.find("\"threads_requested\":") != std::string::npos);
  CHECK(timingJson.find("\"threads_used\":") != std::string::npos);
  CHECK(timingJson.find("\"thread_source\":\"") != std::string::npos);
  CHECK(timingJson.find("\"thread_source\":\"\"") == std::string::npos); // value is non-empty
  CHECK(timingJson.find("\"network\":{\"nodes\":") != std::string::npos);
  CHECK(timingJson.find("\"directed\":false") != std::string::npos);
  CHECK(timingJson.find("\"timing\":{") != std::string::npos);
  CHECK(timingJson.find("\"flow_calculation_s\":") != std::string::npos);
  CHECK(timingJson.find("\"init_network_s\":") != std::string::npos);
  CHECK(timingJson.find("\"trial_optimize_s\":") != std::string::npos);
  CHECK(timingJson.find("\"total_s\":") != std::string::npos);
  CHECK(timingJson.find("\"parse_input_s\"") == std::string::npos);
  CHECK(timingJson.find("\"trials\":[") != std::string::npos);
  CHECK(timingJson.find("\"trial\":1,") != std::string::npos);
  CHECK(timingJson.find("\"trial\":2,") != std::string::npos);
  CHECK(timingJson.find("\"thread\":0,") != std::string::npos);
  CHECK(timingJson.find("\"seed\":7,") != std::string::npos);
  CHECK(timingJson.find("\"seed\":8,") != std::string::npos);
  CHECK(timingJson.find("\"top_modules\":") != std::string::npos);
  CHECK(timingJson.find("\"num_levels\":") != std::string::npos);
  CHECK(timingJson.find("\"memory\":{\"rss_peak_mb\":") != std::string::npos);

  removeFiles(paths);
}

TEST_CASE("undirdir keeps its links directed, and the run report, summary and parser say so [fast][core][lifecycle][output]")
{
  // undirdir computes the steady state as if the links were undirected, then takes one
  // directed power step: every link stays directed as given, so 1 2 and 2 1 are two links.
  const std::string links = "1 2 1\n2 1 3\n2 3 1\n3 1 1\n3 4 1\n4 5 1\n5 6 1\n6 4 1\n";
  const auto runUndirdir = [&](const std::string& heading, std::string& timingJson) {
    const std::vector<std::string> paths = { "undirdir_links.net", "undirdir_timing.json" };
    removeFiles(paths);
    {
      std::ofstream network(paths[0]);
      network << heading << "\n"
              << links;
    }
    std::ostringstream captured;
    {
      infomap::test::ScopedLogCapture capture(captured);
      // Not defaultFlags: it carries --silent, which mutes the summary and the notes.
      InfomapWrapper im("--seed 7 --num-trials 1 --no-file-output --flow-model undirdir --timing-json " + paths[1]);
      im.readInputData(paths[0]);
      im.run();
    }
    timingJson = infomap::test::readTextFile(paths[1]);
    removeFiles(paths);
    return captured.str();
  };
  const auto directionLine = [](const std::string& log) {
    const auto start = log.find("Direction");
    return start == std::string::npos ? std::string() : log.substr(start, log.find('\n', start) - start);
  };

  std::string timingJson;
  const auto arcsLog = runUndirdir("*Arcs", timingJson);
  CHECK(timingJson.find("\"network\":{\"nodes\":6,\"links\":8,\"directed\":true}") != std::string::npos);
  CHECK(directionLine(arcsLog).find("directed") != std::string::npos);
  CHECK(directionLine(arcsLog).find("undirected") == std::string::npos);
  CHECK(arcsLog.find("undirected steady state, directed links") != std::string::npos);
  CHECK(arcsLog.find("parsed as undirected") == std::string::npos);

  const auto edgesLog = runUndirdir("*Edges", timingJson);
  CHECK(edgesLog.find("Links marked as undirected but parsed as directed.") != std::string::npos);
}

TEST_CASE("Timing report counts the threads a run started [fast][core][lifecycle][output][openmp]")
{
  // threads_used is the largest OpenMP team the run started, not the number of
  // trial workers (#1145). A single trial still runs coarse-tune and its
  // recursive partition on the whole budget; a two-level run without tuning or
  // --inner-parallelization starts no team; parallel trials share a team of the whole
  // budget, where a thread without a trial helps with the others. A search on fewer than 300 nodes starts no team either.
  const std::string path = "run_report_threads_used.json";
  const auto threadsUsed = [&path](const std::string& flags, unsigned int numTriangles = 100) {
    removeFiles({ path });
    InfomapWrapper im("--silent --seed 7 --no-file-output --timing-json " + path + " " + flags);
    // A ring of triangles
    for (unsigned int first = 0; first < 3 * numTriangles; first += 3) {
      im.addLink(first, first + 1);
      im.addLink(first + 1, first + 2);
      im.addLink(first + 2, first);
      im.addLink(first + 2, (first + 3) % (3 * numTriangles));
    }
    im.run();
    const auto timingJson = infomap::test::readTextFile(path);
    removeFiles({ path });
    const std::string key = "\"threads_used\":";
    const auto at = timingJson.find(key);
    REQUIRE(at != std::string::npos);
    return std::stoul(timingJson.substr(at + key.size()));
  };

#ifdef _OPENMP
  CHECK(threadsUsed("--num-trials 1 --num-threads 3") == 3);
  CHECK(threadsUsed("--num-trials 1 --num-threads 3", 99) == 1);
  CHECK(threadsUsed("--num-trials 1 --num-threads 3 --two-level") == 3);
  CHECK(threadsUsed("--num-trials 1 --num-threads 3 --two-level --tune-iteration-limit 1") == 1);
  CHECK(threadsUsed("--num-trials 1 --num-threads 3 --two-level --tune-iteration-limit 1 --inner-parallelization") == 1); // below the size threshold
  CHECK(threadsUsed("--num-trials 2 --num-threads 3 --parallel-trials") == 3);
  CHECK(threadsUsed("--num-trials 1 --num-threads 1") == 1);

  // The Runtime line printed the size of a default OpenMP team, which is not the
  // budget and contradicted the Threads section printed below it.
  LogCapture capture;
  InfomapWrapper im("--seed 7 --num-trials 1 --num-threads 2 --no-file-output");
  infomap::test::addEdgeFixtureLinks(im, "graphs/twotriangles_unweighted.edges");
  im.run();
  CHECK(capture.output.str().find("Runtime    OpenMP " + std::to_string(_OPENMP) + "\n") != std::string::npos);
#else
  CHECK(threadsUsed("--num-trials 1 --num-threads 3") == 1);
#endif
}

TEST_CASE("Per-trial num_levels reports the tree's depth, not the first-child branch's [fast][core][lifecycle][output]")
{
  // numLevels() used to walk the first-child chain only, so on a ragged tree it reported
  // one arbitrary branch's depth while the console summary, the .tree file and the JSON
  // tree output all counted over every branch. --timing-json and --trial-results share
  // the record, so both carried the shallow branch (#1036). --no-infomap keeps the
  // fixture's ragged shape through the trial, where the difference is observable.
  const std::vector<std::string> paths = {
    "run_report_ragged_timing.json",
    "run_report_ragged_trials.json",
  };
  removeFiles(paths);

  InfomapWrapper im("--silent --seed 1 --num-trials 1 --no-file-output --no-infomap"
                    " --cluster-data "
                    + infomap::test::clusterFixturePath("twotriangles_ragged_branches.tree")
                    + " --timing-json " + paths[0] + " --trial-results " + paths[1]);
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));

  im.run();

  // The fixture's shape, pinned so an edit to it cannot silently stop exercising this:
  // three deep, with the SHALLOW branch first. Root's leftmost top module ends at depth
  // 2 while another branch runs to 3, which is what made the leftmost-branch walk report
  // 2 for a three-level tree.
  REQUIRE(im.maxTreeDepth() == 3);
  REQUIRE(im.numLevels() == im.maxTreeDepth());
  const infomap::InfoNode* firstTopModule = im.root().firstChild();
  REQUIRE(firstTopModule != nullptr);
  REQUIRE(firstTopModule->firstChild() != nullptr);
  REQUIRE(firstTopModule->firstChild()->isLeaf());

  CHECK(infomap::test::readTextFile(paths[0]).find("\"num_levels\":3") != std::string::npos);
  CHECK(infomap::test::readTextFile(paths[1]).find("\"num_levels\":3") != std::string::npos);

  removeFiles(paths);
}

TEST_CASE("Parallel trials report the best trial codelength [fast][core][lifecycle][openmp]")
{
  CHECK(checkBestTrialReported(" --parallel-trials") > 0);
}

TEST_CASE("Parallel trials are deterministic for the same seed [fast][core][lifecycle][openmp]")
{
  const auto first = runParallelTrialsFixture();
  const auto second = runParallelTrialsFixture();

  REQUIRE(first.size() == 4);
  REQUIRE(second.size() == 4);
  CHECK(first == second);
}

TEST_CASE("Parallel trials are invariant to worker count [fast][core][lifecycle][openmp]")
{
#ifdef _OPENMP
  // Worker count is driven by OMP_NUM_THREADS; the per-trial codelength vector must be
  // identical regardless of how many workers run the trials (trial i always uses seed+i).
  const int previousThreads = omp_get_max_threads();

  omp_set_num_threads(1);
  const auto oneWorker = runParallelTrialsFixture();

  omp_set_num_threads(4);
  const auto manyWorkers = runParallelTrialsFixture();

  omp_set_num_threads(previousThreads);

  REQUIRE(oneWorker.size() == 4);
  REQUIRE(manyWorkers.size() == 4);
  CHECK(oneWorker == manyWorkers);
#endif
}

TEST_CASE("Parallel trial workers reset between trials [fast][core][lifecycle][openmp]")
{
#ifdef _OPENMP
  InfomapWrapper im("--silent --seed 7 --num-trials 8 --parallel-trials --two-level --no-file-output");
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));

  im.run();

  infomap::test::checkRunSanity(im);
  const auto& codelengths = im.codelengths();
  REQUIRE(codelengths.size() == 8);
  for (unsigned int i = 0; i < codelengths.size(); ++i) {
    CHECK(codelengths[i] == doctest::Approx(runSingleTrialFixture(7 + i)));
  }
#endif
}

// A worker builds its leaf network once and resets it between trials (#996). Under a
// hard partition each trial swaps the collapsed hard modules in as the leaf network and back
// out at the end, so the reset must still hand every trial the original leaves: one worker
// running all eight trials must match a fresh run of each trial's seed.
TEST_CASE("Parallel trial workers reset between trials under a hard partition [fast][core][lifecycle][openmp]")
{
#ifdef _OPENMP
  const std::map<unsigned int, unsigned int> partition { { 1, 1 }, { 2, 1 }, { 3, 1 }, { 4, 2 }, { 5, 2 }, { 6, 2 }, { 7, 3 }, { 8, 3 }, { 9, 3 } };
  const auto run = [&](unsigned int seed, unsigned int numTrials) {
    const auto parallel = numTrials > 1 ? " --parallel-trials" : "";
    InfomapWrapper im("--silent --seed " + std::to_string(seed) + " --num-trials " + std::to_string(numTrials) + parallel + " --no-file-output");
    im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    im.getConfig().clusterDataIsHard = true;
    infomap::test::setInitialPartition(im, partition);
    im.run();
    infomap::test::checkRunSanity(im);
    return im.codelengths();
  };

  const int previousThreads = omp_get_max_threads();
  omp_set_num_threads(1);
  const auto codelengths = run(7, 8);
  omp_set_num_threads(previousThreads);

  REQUIRE(codelengths.size() == 8);
  for (unsigned int i = 0; i < codelengths.size(); ++i) {
    CAPTURE(i);
    CHECK(codelengths[i] == doctest::Approx(run(7 + i, 1).front()));
  }
#endif
}

TEST_CASE("Parallel trials log nothing from their searches [fast][core][lifecycle][openmp]")
{
#ifdef _OPENMP
  // A thread that finds no trial left helps with the searches of the others. Which thread takes
  // what differs from run to run, so make some.
  const int previousThreads = omp_get_max_threads();
  omp_set_num_threads(4);
  for (int seed = 1; seed <= 5; ++seed) {
    CAPTURE(seed);
    LogCapture capture;
    InfomapWrapper im("--num-trials 5 --parallel-trials --no-file-output --seed " + std::to_string(seed));
    im.readInputData(infomap::test::networkFixturePath("clique_ring.net"));
    im.run();
    CHECK(capture.output.str().find("Optimization") == std::string::npos);
    CHECK(capture.output.str().find("Two-level") == std::string::npos);
  }
  omp_set_num_threads(previousThreads);
#endif
}

TEST_CASE("Parallel trials with one trial warn and run serially [fast][core][lifecycle]")
{
  LogCapture capture;
  InfomapWrapper im("--seed 7 --num-trials 1 --parallel-trials --no-file-output");
  infomap::test::addEdgeFixtureLinks(im, "graphs/twotriangles_unweighted.edges");

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.codelengths().size() == 1);
  CHECK(capture.output.str().find("--parallel-trials requires --num-trials > 1") != std::string::npos);
}

TEST_CASE("Parallel trials run with variable Markov time without falling back [fast][core][lifecycle]")
{
  LogCapture capture;
  InfomapWrapper im("--seed 7 --num-trials 2 --parallel-trials --variable-markov-time --no-file-output");
  infomap::test::addEdgeFixtureLinks(im, "graphs/twotriangles_unweighted.edges");

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.codelengths().size() == 2);
  CHECK(capture.output.str().find("is not supported with --variable-markov-time") == std::string::npos);
}

TEST_CASE("Parallel trials run with entropy correction without falling back [fast][core][lifecycle]")
{
  LogCapture capture;
  InfomapWrapper im("--seed 7 --num-trials 2 --parallel-trials --entropy-corrected --no-file-output");
  infomap::test::addEdgeFixtureLinks(im, "graphs/twotriangles_unweighted.edges");

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.codelengths().size() == 2);
  CHECK(capture.output.str().find("is not supported with --entropy-corrected") == std::string::npos);
}

TEST_CASE("Serial entropy correction is deterministic across fresh instances [fast][core][lifecycle]")
{
  // Hierarchical search spawns sub-Infomap instances; entropy bias correction must keep using
  // the full network's total degree / node count (formerly a shared static, now propagated to
  // sub instances via makeSubSearch()). We assert seed determinism rather than an
  // absolute codelength: the exact value is a platform-dependent local optimum (greedy
  // tie-breaking differs across libm/FP), so a golden number is not portable. Propagation
  // correctness (serial results unchanged vs the pre-fix build) is verified out of band.
  const auto run = [] {
    InfomapWrapper im("--silent --seed 7 --num-trials 1 --entropy-corrected --no-file-output");
    im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));
    im.run();
    infomap::test::checkRunSanity(im);
    return im.codelength();
  };

  CHECK(run() == doctest::Approx(run()));
}

TEST_CASE("Parallel trials with variable Markov time match serial trials [fast][core][lifecycle][openmp]")
{
#ifdef _OPENMP
  // Each parallel trial i must equal the serial single-trial run with seed 7+i for the same mode.
  // This pins both correctness (parallel == serial) and that serial VMT results are unchanged.
  const auto codelengths = runParallelTrialsFixture("--variable-markov-time");
  REQUIRE(codelengths.size() == 4);
  for (unsigned int i = 0; i < codelengths.size(); ++i) {
    CHECK(codelengths[i] == doctest::Approx(runSingleTrialFixtureWith(7 + i, "--variable-markov-time")));
  }
#endif
}

TEST_CASE("Parallel trials with entropy correction match serial trials [fast][core][lifecycle][openmp]")
{
#ifdef _OPENMP
  const auto codelengths = runParallelTrialsFixture("--entropy-corrected");
  REQUIRE(codelengths.size() == 4);
  for (unsigned int i = 0; i < codelengths.size(); ++i) {
    CHECK(codelengths[i] == doctest::Approx(runSingleTrialFixtureWith(7 + i, "--entropy-corrected")));
  }
#endif
}

TEST_CASE("Parallel trials with variable Markov time are invariant to worker count [fast][core][lifecycle][openmp]")
{
#ifdef _OPENMP
  const int previousThreads = omp_get_max_threads();

  omp_set_num_threads(1);
  const auto oneWorker = runParallelTrialsFixture("--variable-markov-time");

  omp_set_num_threads(4);
  const auto manyWorkers = runParallelTrialsFixture("--variable-markov-time");

  omp_set_num_threads(previousThreads);

  REQUIRE(oneWorker.size() == 4);
  REQUIRE(manyWorkers.size() == 4);
  CHECK(oneWorker == manyWorkers);
#endif
}

TEST_CASE("Parallel trials with entropy correction are invariant to worker count [fast][core][lifecycle][openmp]")
{
#ifdef _OPENMP
  const int previousThreads = omp_get_max_threads();

  omp_set_num_threads(1);
  const auto oneWorker = runParallelTrialsFixture("--entropy-corrected");

  omp_set_num_threads(4);
  const auto manyWorkers = runParallelTrialsFixture("--entropy-corrected");

  omp_set_num_threads(previousThreads);

  REQUIRE(oneWorker.size() == 4);
  REQUIRE(manyWorkers.size() == 4);
  CHECK(oneWorker == manyWorkers);
#endif
}

TEST_CASE("Parallel trials warn when inner parallelization is requested [fast][core][lifecycle][openmp]")
{
#ifdef _OPENMP
  LogCapture capture;
  InfomapWrapper im("--seed 7 --num-trials 2 --parallel-trials --inner-parallelization --no-file-output");
  infomap::test::addEdgeFixtureLinks(im, "graphs/twotriangles_unweighted.edges");

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.codelengths().size() == 2);
  CHECK(capture.output.str().find("--parallel-trials ignores --inner-parallelization") != std::string::npos);
#endif
}

TEST_CASE("Infomap reruns ninetriangles deterministically on the same instance [fast][core][lifecycle][crash]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));

  im.run();
  infomap::test::checkRunSanity(im);

  const auto firstPartition = infomap::test::canonicalPartition(im.getModules());
  const auto firstCodelength = im.codelength();
  const auto firstIndexCodelength = im.getIndexCodelength();

  im.run();
  infomap::test::checkRunSanity(im);
}

TEST_CASE("readInputData accumulate=false replaces the previous network [fast][core][lifecycle][parser]")
{
  InfomapWrapper im(infomap::test::defaultFlags());

  infomap::test::readNetworkFixture(im, "accumulate_a.net", false);
  infomap::test::readNetworkFixture(im, "accumulate_b.net", false);

  CHECK(im.network().numNodes() == 2);
  CHECK(im.network().numLinks() == 1);

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.numTopModules() == 1);
  infomap::test::checkCanonicalPartition(im, { { 3, 4 } });
}

TEST_CASE("A network that replaces another one is not taken for the kind the other was [fast][core][lifecycle][parser]")
{
  InfomapWrapper fresh(infomap::test::defaultFlags());
  fresh.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  fresh.run();

  InfomapWrapper im(infomap::test::defaultFlags());
  SUBCASE("states") { im.readInputData(infomap::test::repoPath("examples/networks/states.net")); }
  SUBCASE("layers") { im.readInputData(infomap::test::repoPath("examples/networks/multilayer.net")); }
  SUBCASE("two kinds of nodes") { im.readInputData(infomap::test::repoPath("examples/networks/bipartite.net")); }
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"), false);

  const auto& network = im.network();
  CHECK_FALSE(network.higherOrderInputMethodCalled());
  CHECK_FALSE(network.haveMemoryInput());
  CHECK_FALSE(network.haveStateNodeWeights());
  CHECK_FALSE(network.isBipartite());
  CHECK(network.numLayers() == 0);

  im.run();
  CHECK(im.getConfig().printStates() == fresh.getConfig().printStates());
  CHECK(im.codelength() == doctest::Approx(fresh.codelength()));
}

TEST_CASE("A run does not leave the kind of its network in the settings [fast][core][lifecycle][parser]")
{
  // The settings are made again only when the flags change, so they said that the next network had
  // states or layers too
  const std::vector<std::string> files {
    infomap::test::repoPath("examples/networks/ninetriangles.net"),
    infomap::test::repoPath("examples/networks/states.net"),
    infomap::test::repoPath("examples/networks/multilayer.net"),
  };
  std::string flags;
  SUBCASE("undirected") {}
  SUBCASE("directed") { flags = "--directed"; }
  for (const auto& first : files) {
    for (const auto& second : files) {
      CAPTURE(first);
      CAPTURE(second);
      InfomapWrapper im(infomap::test::defaultFlags(flags));
      im.readInputData(first);
      im.run();
      im.readInputData(second, false);
      im.run();

      InfomapWrapper fresh(infomap::test::defaultFlags(flags));
      fresh.readInputData(second);
      fresh.run();

      CHECK(im.codelength() == fresh.codelength());
      CHECK(im.getConfig().haveMemory() == fresh.getConfig().haveMemory());
      CHECK(im.getConfig().printStates() == fresh.getConfig().printStates());
      CHECK(im.getConfig().isMultilayerNetwork() == fresh.getConfig().isMultilayerNetwork());
      CHECK(im.getModules(1, true) == fresh.getModules(1, true));
    }
  }
}

TEST_CASE("Precomputed flow asks for the weights of the nodes also after a network that had them [fast][core][lifecycle][flow]")
{
  const auto path = infomap::test::tempFilePath("precomputed_weights.net");
  {
    std::ofstream out(path);
    out << "*Vertices\n1 \"a\" 0.5\n2 \"b\" 0.5\n*Arcs\n1 2 0.5\n2 1 0.5\n";
  }
  InfomapWrapper im(infomap::test::defaultFlags() + " --flow-model precomputed");
  im.readInputData(path);
  std::remove(path.c_str());
  CHECK_NOTHROW(im.run());

  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"), false);
  CHECK_THROWS_AS(im.run(), infomap::InfomapError);
}

TEST_CASE("The options of one run are not for what is added after it [fast][core][lifecycle]")
{
  const auto addTriangle = [](infomap::Network& network) {
    network.addLink(1, 2);
    network.addLink(2, 3);
    network.addLink(3, 1);
  };
  const auto addLeftOutLinks = [](infomap::Network& network) {
    network.addLink(1, 1, 2.0);
    network.addLink(1, 4, 0.3);
  };
  const std::string leaveOut = "--no-self-links --weight-threshold 0.5";

  InfomapWrapper im(infomap::test::defaultFlags());
  addTriangle(im.network());
  im.run(leaveOut);
  addLeftOutLinks(im.network());
  CHECK(im.network().numLinks() == 5);

  // Also on a network of the caller
  infomap::Network network(infomap::test::defaultFlags());
  addTriangle(network);
  InfomapWrapper(infomap::test::defaultFlags(), network).run(leaveOut);
  addLeftOutLinks(network);
  CHECK(network.numLinks() == 5);

  // Nor refuse what is read
  im.run("--regularized");
  CHECK_NOTHROW(im.readInputData(infomap::test::repoPath("examples/networks/multilayer.net"), false));

  // And after a run that fails
  InfomapWrapper failing(infomap::test::defaultFlags());
  addTriangle(failing.network());
  CHECK_THROWS(failing.run(leaveOut + " --meta-data no-such-file"));
  addLeftOutLinks(failing.network());
  CHECK(failing.network().numLinks() == 5);

  // The options of the instance are for all of its links
  InfomapWrapper own(infomap::test::defaultFlags(leaveOut));
  addTriangle(own.network());
  own.run();
  own.run("--two-level");
  addLeftOutLinks(own.network());
  CHECK(own.network().numLinks() == 3);
}

TEST_CASE("A network is written with the settings of the run [fast][core][lifecycle][output]")
{
  const auto written = infomap::test::tempFilePath("written_after_run.net");
  const auto content = [&] {
    std::ostringstream out;
    out << std::ifstream(written).rdbuf();
    return out.str();
  };

  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.run("--directed");
  im.writePajekNetwork(written);
  CHECK(content().find("*Arcs") != std::string::npos);
  CHECK(content().find("--directed") != std::string::npos);
  im.run();
  im.writePajekNetwork(written);
  CHECK(content().find("*Edges") != std::string::npos);
  CHECK(content().find("--directed") == std::string::npos);
  std::remove(written.c_str());
}

TEST_CASE("The meta data file of a run is not used by the next run [fast][core][lifecycle][parser][output]")
{
  const std::string withFile = "--meta-data " + infomap::test::fixturePath("meta/twotriangles.meta");
  const auto written = infomap::test::tempFilePath("meta_data_of_run.json");
  const auto writesMetaData = [&](InfomapWrapper& im) {
    im.writeJsonTree(written);
    std::ostringstream content;
    content << std::ifstream(written).rdbuf();
    return content.str().find("\"metadata\"") != std::string::npos;
  };

  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.run();
  const double without = im.codelength();
  im.run(withFile);
  const double with = im.codelength();
  CHECK(with > without + 0.1);
  CHECK(writesMetaData(im));
  im.run();
  CHECK(im.codelength() == without);
  CHECK_FALSE(writesMetaData(im));

  // What the network has of its own is there again after the run, also when that fails
  im.addMetaData(1, 1);
  im.run();
  const double withOwn = im.codelength();
  im.run(withFile);
  CHECK(im.codelength() == with);
  CHECK_THROWS(im.run(withFile + " --cluster-data no-such-file"));
  im.run();
  CHECK(im.codelength() == withOwn);
  CHECK(im.network().metaData().size() == 1);
  std::remove(written.c_str());
}

TEST_CASE("readInputData accumulate=true appends first-order fixtures [fast][core][lifecycle][parser]")
{
  InfomapWrapper im(infomap::test::defaultFlags());

  infomap::test::readNetworkFixture(im, "accumulate_a.net", false);
  infomap::test::readNetworkFixture(im, "accumulate_b.net", true);

  CHECK(im.network().numNodes() == 4);
  CHECK(im.network().numLinks() == 2);

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.numTopModules() == 2);
  infomap::test::checkCanonicalPartition(im, { { 1, 2 }, { 3, 4 } });
}

TEST_CASE("readInputData accumulate mode stays stable across multiple runs on the same instance [fast][core][lifecycle][parser]")
{
  InfomapWrapper im(infomap::test::defaultFlags());

  infomap::test::readNetworkFixture(im, "accumulate_a.net", false);
  CHECK(im.network().numNodes() == 2);
  CHECK(im.network().numLinks() == 1);

  im.run();
  infomap::test::checkRunSanity(im);
  CHECK(im.numTopModules() == 1);
  infomap::test::checkCanonicalPartition(im, { { 1, 2 } });

  infomap::test::readNetworkFixture(im, "accumulate_b.net", true);
  CHECK(im.network().numNodes() == 4);
  CHECK(im.network().numLinks() == 2);

  im.run();
  infomap::test::checkRunSanity(im);
  CHECK(im.numTopModules() == 2);
  infomap::test::checkCanonicalPartition(im, { { 1, 2 }, { 3, 4 } });

  infomap::test::readNetworkFixture(im, "accumulate_b.net", false);
  CHECK(im.network().numNodes() == 2);
  CHECK(im.network().numLinks() == 1);

  im.run();
  infomap::test::checkRunSanity(im);
  CHECK(im.numTopModules() == 1);
  infomap::test::checkCanonicalPartition(im, { { 3, 4 } });
}

TEST_CASE("Higher-order module queries require state ids [fast][core][lifecycle]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  infomap::test::readNetworkFixture(im, "states.net");

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.numTopModules() == 2);
  CHECK(im.numLevels() == 2);
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } }, true);
  CHECK_THROWS_WITH_AS(im.getModules(false), "Cannot get modules on higher-order network without states.", std::runtime_error);
}

TEST_CASE("Higher-order input reruns deterministically on the same instance [fast][core][lifecycle][crash]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  infomap::test::readNetworkFixture(im, "states.net");

  im.run();
  infomap::test::checkRunSanity(im);

  const auto firstPartition = infomap::test::canonicalPartition(im.getModules(1, true));
  const auto firstCodelength = im.codelength();
  const auto firstIndexCodelength = im.getIndexCodelength();

  im.run();
  infomap::test::checkRunSanity(im);

  CHECK(infomap::test::canonicalPartition(im.getModules(1, true)) == firstPartition);
  CHECK(im.codelength() == doctest::Approx(firstCodelength));
  CHECK(im.getIndexCodelength() == doctest::Approx(firstIndexCodelength));
}

TEST_CASE("File-backed multilayer input clusters as a higher-order network [fast][core][lifecycle][parser]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  infomap::test::readNetworkFixture(im, "multilayer.net");

  CHECK(im.network().haveMemoryInput());
  CHECK(im.network().numPhysicalNodes() == 5);

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.network().haveMemoryInput());
  CHECK(im.getModules(1, true).size() == im.numLeafNodes());
}

TEST_CASE("A state node added after a run does not count its physical node again [fast][core][lifecycle]")
{
  const auto runWithStateNode = [](bool runBefore) {
    InfomapWrapper im("--silent --regularized");
    im.addLink(5, 4);
    im.addLink(3, 7);
    if (runBefore) {
      im.run();
    }
    im.addStateNode(8, 4);
    im.addLink(8, 3);
    im.run();
    CHECK(im.network().numPhysicalNodes() == 4);
    return im.codelength();
  };

  CHECK(runWithStateNode(true) == doctest::Approx(runWithStateNode(false)));
}

TEST_CASE("A node added after a run gets the weight it is given [fast][core][lifecycle]")
{
  InfomapWrapper im("--silent --use-node-weights-as-flow");
  im.addLink(3, 8);
  im.run();
  im.addNode(2, 4.0);
  im.run();
  CHECK(im.network().nodes().at(2).weight == 4.0);
  CHECK(im.network().nodes().at(3).weight == 1.0);
  CHECK(im.network().nodes().at(8).weight == 1.0);
}

TEST_CASE("getMultilayerStateId resolves physical (layer, node) to the generated state id [fast][core][multilayer][parser]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  infomap::test::readNetworkFixture(im, "multilayer.net");

  const auto& layerNodes = im.network().layerNodes();
  REQUIRE(!layerNodes.empty());
  layerNodes.forEach([&](infomap::LayerNode node, unsigned int stateId) { CHECK(im.getMultilayerStateId(node.layer, node.node) == stateId); });

  CHECK_THROWS_AS(im.getMultilayerStateId(99999, 99999), std::out_of_range);
}

TEST_CASE("Invalid multilayer input failure does not poison later valid multilayer init on the same instance [fast][core][lifecycle][parser]")
{
  InfomapWrapper im(infomap::test::defaultFlags());

  CHECK_THROWS_AS(infomap::test::readNetworkFixture(im, "invalid_multilayer.net"), std::runtime_error);

  infomap::test::readNetworkFixture(im, "multilayer.net");
  CHECK(im.network().haveMemoryInput());
  CHECK(im.network().numPhysicalNodes() == 5);

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.network().haveMemoryInput());
  CHECK(im.getModules(1, true).size() == im.numLeafNodes());
}

TEST_CASE("File-backed multilayer input reruns deterministically on the same instance [fast][core][lifecycle][crash]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  infomap::test::readNetworkFixture(im, "multilayer.net");

  im.run();
  infomap::test::checkRunSanity(im);
  CHECK(im.network().haveMemoryInput());
  CHECK(im.network().numPhysicalNodes() == 5);

  const auto firstPartition = infomap::test::canonicalPartition(im.getModules(1, true));
  const auto firstCodelength = im.codelength();
  const auto firstIndexCodelength = im.getIndexCodelength();

  im.run();
  infomap::test::checkRunSanity(im);
  CHECK(im.network().haveMemoryInput());
  CHECK(im.network().numPhysicalNodes() == 5);

  CHECK(infomap::test::canonicalPartition(im.getModules(1, true)) == firstPartition);
  CHECK(im.codelength() == doctest::Approx(firstCodelength));
  CHECK(im.getIndexCodelength() == doctest::Approx(firstIndexCodelength));
}

TEST_CASE("Searches of the same parent module stay stable on the same parent module [fast][core][lifecycle][subnetwork]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.run();

  infomap::test::checkRunSanity(im);
  REQUIRE(im.numTopModules() == 2);

  auto& module = *im.root().firstChild();
  const auto originalEdges = internalEdgesForModule(module, im.search().tree().leafIds());
  std::vector<unsigned int> expectedLeafIds;
  for (const auto& node : module) {
    expectedLeafIds.push_back(im.search().tree().leafIds().stateId(node.number));
  }
  std::sort(expectedLeafIds.begin(), expectedLeafIds.end());

  auto runSubnetwork = [&]() -> std::tuple<std::vector<std::vector<unsigned int>>, double, double> {
    const auto subSearch = im.m_search.makeSubSearch();
    subSearch->initSubNetwork(im.search().tree(), module);
    REQUIRE(subSearch->tree().root().owner() == &module);
    CHECK(internalEdgesForModule(subSearch->tree().root(), subSearch->tree().leafIds()) == originalEdges);

    subSearch->run();
    CHECK(std::isfinite(subSearch->tree().getHierarchicalCodelength()));
    CHECK(std::isfinite(subSearch->getIndexCodelength()));
    CHECK(subSearch->tree().getHierarchicalCodelength() >= -1e-12);
    CHECK(subSearch->getIndexCodelength() >= -1e-12);
    CHECK(subSearch->tree().maxTreeDepth() >= 1);
    CHECK(subSearch->tree().numLeafNodes() == module.childDegree());

    std::map<unsigned int, unsigned int> modules;
    unsigned int moduleIndex = 0;
    for (auto& topModule : subSearch->tree().root()) {
      if (topModule.isLeaf()) {
        modules[subSearch->tree().leafIds().stateId(topModule.number)] = moduleIndex;
      } else {
        for (auto& leaf : topModule) {
          modules[subSearch->tree().leafIds().stateId(leaf.number)] = moduleIndex;
        }
      }
      ++moduleIndex;
    }

    std::vector<unsigned int> coveredIds;
    coveredIds.reserve(modules.size());
    for (const auto& moduleEntry : modules) {
      coveredIds.push_back(moduleEntry.first);
    }
    CHECK(coveredIds == expectedLeafIds);

    return { infomap::test::canonicalPartition(modules), subSearch->tree().getHierarchicalCodelength(), subSearch->getIndexCodelength() };
  };

  const auto firstRun = runSubnetwork();
  const auto secondRun = runSubnetwork();
  const auto& firstPartition = std::get<0>(firstRun);
  const auto firstCodelength = std::get<1>(firstRun);
  const auto firstIndexCodelength = std::get<2>(firstRun);
  const auto& secondPartition = std::get<0>(secondRun);
  const auto secondCodelength = std::get<1>(secondRun);
  const auto secondIndexCodelength = std::get<2>(secondRun);

  CHECK(secondPartition == firstPartition);
  CHECK(secondCodelength == doctest::Approx(firstCodelength));
  CHECK(secondIndexCodelength == doctest::Approx(firstIndexCodelength));
}

TEST_CASE("Higher-order subnetwork rebuild preserves state identities and internal edges [fast][core][lifecycle][subnetwork]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  infomap::test::readNetworkFixture(im, "states.net");
  im.run();

  infomap::test::checkRunSanity(im);
  REQUIRE(im.numTopModules() == 2);

  auto& module = *im.root().firstChild();
  REQUIRE(module.childDegree() >= 2);

  const auto originalEdges = internalEdgesForModule(module, im.search().tree().leafIds());
  const auto originalIdentities = nodeIdentitiesForModule(module, im.search().tree());

  auto runSubnetwork = [&]() -> std::tuple<std::vector<std::vector<unsigned int>>, double, double> {
    const auto subSearch = im.m_search.makeSubSearch();
    subSearch->initSubNetwork(im.search().tree(), module);
    REQUIRE(subSearch->tree().root().owner() == &module);
    REQUIRE(subSearch->tree().numLeafNodes() == module.childDegree());
    CHECK(internalEdgesForModule(subSearch->tree().root(), subSearch->tree().leafIds()) == originalEdges);
    CHECK(nodeIdentitiesForModule(subSearch->tree().root(), subSearch->tree()) == originalIdentities);

    subSearch->run();
    CHECK(std::isfinite(subSearch->tree().getHierarchicalCodelength()));
    CHECK(std::isfinite(subSearch->getIndexCodelength()));
    CHECK(subSearch->tree().getHierarchicalCodelength() >= -1e-12);
    CHECK(subSearch->getIndexCodelength() >= -1e-12);
    CHECK(subSearch->tree().maxTreeDepth() >= 1);

    return { canonicalSubPartition(*subSearch, true), subSearch->tree().getHierarchicalCodelength(), subSearch->getIndexCodelength() };
  };

  const auto firstRun = runSubnetwork();
  const auto secondRun = runSubnetwork();

  CHECK(std::get<0>(secondRun) == std::get<0>(firstRun));
  CHECK(std::get<1>(secondRun) == doctest::Approx(std::get<1>(firstRun)));
  CHECK(std::get<2>(secondRun) == doctest::Approx(std::get<2>(firstRun)));
}

TEST_CASE("Options that leave links out warn when the network already has the links [fast][core][lifecycle]")
{
  const auto logOfRun = [](const std::string& flags, const std::string& runFlags) {
    std::ostringstream captured;
    infomap::test::ScopedLogCapture capture(captured);
    InfomapWrapper im("--no-file-output " + flags);
    im.addLink(1, 1);
    im.addLink(1, 2);
    im.addLink(2, 3, 0.4);
    im.addLink(3, 1);
    im.run(runFlags);
    return captured.str();
  };
  for (const std::string option : { "--no-self-links", "--weight-threshold 0.5" }) {
    CAPTURE(option);
    CHECK(logOfRun("", option).find("has no effect on the links that the network already has") != std::string::npos);
    CHECK(logOfRun(option, "").find("has no effect") == std::string::npos);
  }
  CHECK(logOfRun("--node-limit 2", "").find("--node-limit has no effect") != std::string::npos);
}

TEST_CASE("Meta data input with no records is rejected instead of crashing the run [fast][core][lifecycle][parser][crash]")
{
  // With no records there are no meta-data columns, so every node got an empty
  // meta-data vector and MetaMapEquation read past its end. A directory reads as an
  // empty stream on POSIX (on Windows it fails to open), so it took the same path.
  for (const auto& noRecordsPath : { infomap::test::fixturePath("meta/no_records.meta"), infomap::test::fixturePath("meta") }) {
    CAPTURE(noRecordsPath);
    InfomapWrapper im(infomap::test::defaultFlags("--meta-data " + noRecordsPath));
    im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
    CHECK_THROWS_AS(im.run(), infomap::InfomapError);
  }
}

TEST_CASE("Metadata-bearing subnetwork rebuild preserves leaf metadata [fast][core][lifecycle][subnetwork][parser]")
{
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));
  im.initMetaData(infomap::test::fixturePath("meta/twotriangles.meta"));
  im.run();

  infomap::test::checkRunSanity(im);
  REQUIRE(im.numTopModules() == 2);

  auto& module = *im.root().firstChild();
  const auto originalEdges = internalEdgesForModule(module, im.search().tree().leafIds());
  const auto originalIdentities = nodeIdentitiesForModule(module, im.search().tree());
  REQUIRE_FALSE(originalIdentities.empty());

  const auto subSearch = im.m_search.makeSubSearch();
  subSearch->initSubNetwork(im.search().tree(), module);
  REQUIRE(subSearch->tree().root().owner() == &module);
  REQUIRE(subSearch->tree().numLeafNodes() == module.childDegree());
  CHECK(internalEdgesForModule(subSearch->tree().root(), subSearch->tree().leafIds()) == originalEdges);
  CHECK(nodeIdentitiesForModule(subSearch->tree().root(), subSearch->tree()) == originalIdentities);

  subSearch->run();
  CHECK(std::isfinite(subSearch->tree().getHierarchicalCodelength()));
  CHECK(std::isfinite(subSearch->getIndexCodelength()));
  CHECK(subSearch->tree().getHierarchicalCodelength() >= -1e-12);
  CHECK(subSearch->getIndexCodelength() >= -1e-12);
  CHECK(subSearch->tree().maxTreeDepth() >= 1);
}

TEST_CASE("Higher-order metadata-bearing subnetwork rebuild stays stable [fast][core][lifecycle][subnetwork][parser]")
{
  InfomapWrapper im(infomap::test::defaultFlags("--meta-data-rate 2"));
  infomap::test::readNetworkFixture(im, "states.net");
  im.initMetaData(infomap::test::fixturePath("meta/states.meta"));
  im.run();

  infomap::test::checkRunSanity(im);
  REQUIRE(im.numTopModules() == 2);

  auto& module = *im.root().firstChild();
  REQUIRE(module.childDegree() >= 2);

  const auto originalEdges = internalEdgesForModule(module, im.search().tree().leafIds());
  const auto originalIdentities = nodeIdentitiesForModule(module, im.search().tree());
  REQUIRE_FALSE(originalIdentities.empty());
  for (const auto& identity : originalIdentities) {
    CHECK_FALSE(std::get<2>(identity).empty());
  }

  auto runSubnetwork = [&]() -> std::tuple<std::vector<std::vector<unsigned int>>, double, double> {
    const auto subSearch = im.m_search.makeSubSearch();
    subSearch->initSubNetwork(im.search().tree(), module);
    REQUIRE(subSearch->tree().root().owner() == &module);
    REQUIRE(subSearch->tree().numLeafNodes() == module.childDegree());
    CHECK(internalEdgesForModule(subSearch->tree().root(), subSearch->tree().leafIds()) == originalEdges);
    CHECK(nodeIdentitiesForModule(subSearch->tree().root(), subSearch->tree()) == originalIdentities);

    subSearch->run();
    CHECK(std::isfinite(subSearch->tree().getHierarchicalCodelength()));
    CHECK(std::isfinite(subSearch->getIndexCodelength()));
    CHECK(subSearch->tree().getHierarchicalCodelength() >= -1e-12);
    CHECK(subSearch->getIndexCodelength() >= -1e-12);
    CHECK(subSearch->tree().maxTreeDepth() >= 1);

    return { canonicalSubPartition(*subSearch, true), subSearch->tree().getHierarchicalCodelength(), subSearch->getIndexCodelength() };
  };

  const auto firstRun = runSubnetwork();
  const auto secondRun = runSubnetwork();

  CHECK(std::get<0>(secondRun) == std::get<0>(firstRun));
  CHECK(std::get<1>(secondRun) == doctest::Approx(std::get<1>(firstRun)));
  CHECK(std::get<2>(secondRun) == doctest::Approx(std::get<2>(firstRun)));
}

TEST_CASE("writeTree and writeClu render higher-order state output [fast][core][output]")
{
  auto im = infomap::test::makeRunningInfomap(
      [&](InfomapWrapper& infomap) { infomap::test::readNetworkFixture(infomap, "states.net"); });

  const auto treePath = temporaryOutputPath("states_tree", ".tree");
  const auto cluPath = temporaryOutputPath("states_clu", ".clu");

  im->writeTree(treePath, true);
  im->writeClu(cluPath, true, 1);

  const auto treeText = infomap::test::readTextFile(treePath);
  const auto cluText = infomap::test::readTextFile(cluPath);

  CHECK(treeText.find("# path flow name state_id node_id") != std::string::npos);
  CHECK(treeText.find("state_id") != std::string::npos);
  CHECK(cluText.find("# state_id module flow node_id") != std::string::npos);
  CHECK(cluText.find("# module level 1") != std::string::npos);

  std::remove(treePath.c_str());
  std::remove(cluPath.c_str());
}

TEST_CASE("OutputView projects first-order leaf rows [fast][core][output]")
{
  auto im = infomap::test::makeRunningInfomap(
      [&](InfomapWrapper& infomap) { infomap::test::addEdgeFixtureLinks(infomap, "graphs/twotriangles_unweighted.edges"); });

  infomap::OutputView view(im->result(), false);
  std::vector<unsigned int> physicalIds;
  unsigned int nonEmptyPaths = 0;
  view.forEachLeaf(1, infomap::OutputLeafPolicy::HideBipartite, [&](const infomap::OutputLeafRow& row) {
    physicalIds.push_back(row.physicalId);
    CHECK(row.stateId == row.physicalId);
    CHECK(row.moduleId > 0);
    if (!row.path.empty()) {
      ++nonEmptyPaths;
    }
  });

  std::sort(physicalIds.begin(), physicalIds.end());
  CHECK(physicalIds == std::vector<unsigned int> { 1, 2, 3, 4, 5, 6 });
  CHECK(nonEmptyPaths == physicalIds.size());
}

TEST_CASE("OutputView separates higher-order physical and state rows [fast][core][output]")
{
  auto im = infomap::test::makeRunningInfomap(
      [&](InfomapWrapper& infomap) { infomap::test::readNetworkFixture(infomap, "states.net"); });

  infomap::OutputView physicalView(im->result(), false);
  infomap::OutputView stateView(im->result(), true);

  CHECK(physicalView.isHigherOrderPhysicalLevel());
  CHECK_FALSE(stateView.isHigherOrderPhysicalLevel());

  const auto physicalRows = outputViewIdentities(*im, false);
  const auto stateRows = outputViewIdentities(*im, true);
  std::set<unsigned int> physicalIds;
  for (const auto& row : stateRows) {
    physicalIds.insert(std::get<1>(row));
  }

  CHECK(physicalRows.size() <= stateRows.size());
  CHECK(physicalIds.size() == 5);
  CHECK(stateRows.size() == 6);
}

TEST_CASE("OutputView exposes multilayer state layer ids [fast][core][output]")
{
  auto im = infomap::test::makeRunningInfomap(
      [&](InfomapWrapper& infomap) { infomap::test::readNetworkFixture(infomap, "multilayer.net"); });

  infomap::OutputView view(im->result(), true);
  bool foundLayer = false;
  view.forEachLeaf(1, infomap::OutputLeafPolicy::HideBipartite, [&](const infomap::OutputLeafRow& row) {
    CHECK(row.physicalId != 0);
    if (row.layerId != 0) {
      foundLayer = true;
    }
  });

  CHECK(view.isMultilayer());
  CHECK(foundLayer);
}

TEST_CASE("OutputView applies bipartite hide filter centrally [fast][core][output]")
{
  auto im = infomap::test::makeRunningInfomap(
      [&](InfomapWrapper& infomap) { infomap.readInputData(infomap::test::repoPath("examples/networks/bipartite.net")); });
  im->getConfig().hideBipartiteNodes = true;

  infomap::OutputView view(im->result(), false);
  std::vector<unsigned int> physicalIds;
  view.forEachLeaf(1, infomap::OutputLeafPolicy::HideBipartite, [&](const infomap::OutputLeafRow& row) {
    physicalIds.push_back(row.physicalId);
  });

  std::sort(physicalIds.begin(), physicalIds.end());
  CHECK(physicalIds == std::vector<unsigned int> { 1, 2, 3 });
}

TEST_CASE("writeFlowTree is stable across repeated calls on the same instance [fast][core][output][regression]")
{
  auto im = infomap::test::makeRunningInfomap(
      [&](InfomapWrapper& infomap) { infomap::test::addEdgeFixtureLinks(infomap, "graphs/twotriangles_unweighted.edges"); });

  const auto firstPath = temporaryOutputPath("first_flow_tree", ".ftree");
  const auto secondPath = temporaryOutputPath("second_flow_tree", ".ftree");

  im->writeFlowTree(firstPath);
  im->writeFlowTree(secondPath);

  const auto firstText = infomap::test::readTextFile(firstPath);
  const auto secondText = infomap::test::readTextFile(secondPath);
  CHECK(firstText == secondText);
  CHECK(firstText.find("#*Links path enterFlow exitFlow numEdges numChildren") != std::string::npos);

  std::remove(firstPath.c_str());
  std::remove(secondPath.c_str());
}

TEST_CASE("writeResult renders selected first-order output artifacts [fast][core][output]")
{
  auto im = infomap::test::makeRunningInfomap(
      [&](InfomapWrapper& infomap) { infomap::test::addEdgeFixtureLinks(infomap, "graphs/twotriangles_unweighted.edges"); });

  im->getConfig().noFileOutput = false;
  im->getConfig().outDirectory = "";
  im->getConfig().outName = "output_result_first_order";
  im->getConfig().printTree = true;
  im->getConfig().printClu = true;
  im->getConfig().printJson = true;
  im->getConfig().printCsv = true;

  const std::vector<std::string> paths = {
    "output_result_first_order.tree",
    "output_result_first_order.clu",
    "output_result_first_order.json",
    "output_result_first_order.csv",
  };
  removeFiles(paths);

  infomap::writeResultArtifacts(im->result());

  const auto treeText = infomap::test::readTextFile(paths[0]);
  const auto cluText = infomap::test::readTextFile(paths[1]);
  const auto jsonText = infomap::test::readTextFile(paths[2]);
  const auto csvText = infomap::test::readTextFile(paths[3]);

  CHECK(treeText.find("# path flow name node_id") != std::string::npos);
  CHECK(cluText.find("# node_id module flow") != std::string::npos);
  CHECK(jsonText.find("\"nodes\":[") != std::string::npos);
  CHECK(csvText.find("path,flow,name,node_id") != std::string::npos);

  removeFiles(paths);
}

TEST_CASE("writeResult renders selected physical and state output artifacts [fast][core][output]")
{
  auto im = infomap::test::makeRunningInfomap(
      [&](InfomapWrapper& infomap) { infomap::test::readNetworkFixture(infomap, "states.net"); });

  im->getConfig().noFileOutput = false;
  im->getConfig().outDirectory = "";
  im->getConfig().outName = "output_result_states";
  im->getConfig().printTree = true;
  im->getConfig().printClu = true;
  im->getConfig().printJson = true;
  im->getConfig().printCsv = true;

  const std::vector<std::string> paths = {
    "output_result_states.tree",
    "output_result_states_states.tree",
    "output_result_states.clu",
    "output_result_states_states.clu",
    "output_result_states.json",
    "output_result_states_states.json",
    "output_result_states.csv",
    "output_result_states_states.csv",
  };
  removeFiles(paths);

  infomap::writeResultArtifacts(im->result());

  const auto physicalTreeText = infomap::test::readTextFile(paths[0]);
  const auto stateTreeText = infomap::test::readTextFile(paths[1]);
  const auto physicalCluText = infomap::test::readTextFile(paths[2]);
  const auto stateCluText = infomap::test::readTextFile(paths[3]);
  const auto physicalJsonText = infomap::test::readTextFile(paths[4]);
  const auto stateJsonText = infomap::test::readTextFile(paths[5]);
  const auto physicalCsvText = infomap::test::readTextFile(paths[6]);
  const auto stateCsvText = infomap::test::readTextFile(paths[7]);

  CHECK(physicalTreeText.find("# path flow name node_id") != std::string::npos);
  CHECK(stateTreeText.find("# path flow name state_id node_id") != std::string::npos);
  CHECK(physicalCluText.find("# node_id module flow") != std::string::npos);
  CHECK(stateCluText.find("# state_id module flow node_id") != std::string::npos);
  CHECK(physicalJsonText.find("\"stateLevel\":false") != std::string::npos);
  CHECK(stateJsonText.find("\"stateLevel\":true") != std::string::npos);
  CHECK(physicalCsvText.find("path,flow,name,node_id") != std::string::npos);
  CHECK(stateCsvText.find("path,flow,name,state_id,node_id") != std::string::npos);

  removeFiles(paths);
}

// Repeated runs on the same instance free and re-allocate the whole node/edge
// tree from the per-instance ObjectPools. The point is that pool-slot reuse and
// teardown are sound across repeated runs: both runs must complete and yield a
// valid codelength, and (under sanitizers) without any use-after-free, with the
// empty-pool invariant holding at teardown. Exact codelength equality across
// re-runs is NOT asserted -- it is not a guaranteed invariant (e.g. parallel
// scheduling can break ties differently between runs).
TEST_CASE("InfomapWrapper reuses pooled nodes across repeated runs without leaking [fast][core][lifecycle][memory]")
{
  InfomapWrapper im("--two-level --silent --seed 7 --num-trials 1 --no-file-output");
  im.readInputData(infomap::test::repoPath("examples/networks/ninetriangles.net"));

  im.run();
  const double first = im.codelength();

  im.run(); // second run reclaims and reuses freed pool slots
  const double second = im.codelength();

  CHECK(std::isfinite(first));
  CHECK(first > 0.0);
  CHECK(std::isfinite(second));
  CHECK(second > 0.0);
}

// Everything the node setters can write: each state node's physical id, own
// name and weight, the physical names, the physical-node count, and whether
// the network has memory input and state node weights.
using NodeSnapshot = std::tuple<std::vector<std::tuple<unsigned int, unsigned int, std::string, double>>,
                                std::map<unsigned int, std::string>,
                                unsigned int,
                                bool,
                                bool>;

NodeSnapshot nodeSnapshot(InfomapWrapper& im)
{
  std::vector<std::tuple<unsigned int, unsigned int, std::string, double>> nodes;
  for (const auto& entry : im.network().nodes()) {
    const auto& node = entry.second;
    nodes.emplace_back(node.id, node.physicalId, node.name, node.weight);
  }
  return NodeSnapshot(nodes, im.getNames(), im.network().numPhysicalNodes(), im.network().haveMemoryInput(), im.network().haveStateNodeWeights());
}

TEST_CASE("Batch node setters build the same network as the scalar setters [fast][core][network]")
{
  // Repeated ids exercise last-wins (node names, weights) and first-wins
  // (addName, state-node names) exactly as the scalar calls resolve them.
  const std::vector<unsigned int> ids { 1, 2, 1, 3, 2 };
  const std::vector<std::string> names { "a", "b", "c", "", "e" };
  const std::vector<double> weights { 0.5, 2.0, 1.5, 3.0, 0.25 };

  SUBCASE("addNodes, every overload")
  {
    for (int mask = 0; mask < 4; ++mask) {
      const bool withNames = (mask & 1) != 0;
      const bool withWeights = (mask & 2) != 0;
      InfomapWrapper scalar(infomap::test::defaultFlags());
      InfomapWrapper batch(infomap::test::defaultFlags());
      for (std::size_t i = 0; i < ids.size(); ++i) {
        if (withNames && withWeights) {
          scalar.addNode(ids[i], names[i], weights[i]);
        } else if (withNames) {
          scalar.addNode(ids[i], names[i]);
        } else if (withWeights) {
          scalar.addNode(ids[i], weights[i]);
        } else {
          scalar.addNode(ids[i]);
        }
      }
      if (withNames && withWeights) {
        infomap::addNodes(batch.network(), ids, names, weights);
      } else if (withNames) {
        infomap::addNodes(batch.network(), ids, names);
      } else if (withWeights) {
        infomap::addNodes(batch.network(), ids, weights);
      } else {
        infomap::addNodes(batch.network(), ids);
      }
      INFO("names: " << withNames << ", weights: " << withWeights);
      CHECK(nodeSnapshot(batch) == nodeSnapshot(scalar));
    }
  }

  SUBCASE("addStateNodes, every overload")
  {
    const std::vector<unsigned int> physIds { 10, 20, 30, 10, 20 };
    for (int mask = 0; mask < 4; ++mask) {
      const bool withNames = (mask & 1) != 0;
      const bool withWeights = (mask & 2) != 0;
      InfomapWrapper scalar(infomap::test::defaultFlags());
      InfomapWrapper batch(infomap::test::defaultFlags());
      for (std::size_t i = 0; i < ids.size(); ++i) {
        if (withNames && withWeights) {
          scalar.addStateNode(ids[i], physIds[i], names[i], weights[i]);
        } else if (withNames) {
          scalar.addStateNode(ids[i], physIds[i], names[i]);
        } else if (withWeights) {
          scalar.addStateNode(ids[i], physIds[i], weights[i]);
        } else {
          scalar.addStateNode(ids[i], physIds[i]);
        }
      }
      if (withNames && withWeights) {
        infomap::addStateNodes(batch.network(), ids, physIds, names, weights);
      } else if (withNames) {
        infomap::addStateNodes(batch.network(), ids, physIds, names);
      } else if (withWeights) {
        infomap::addStateNodes(batch.network(), ids, physIds, weights);
      } else {
        infomap::addStateNodes(batch.network(), ids, physIds);
      }
      INFO("names: " << withNames << ", weights: " << withWeights);
      CHECK(nodeSnapshot(batch) == nodeSnapshot(scalar));
      // A given weight is the state node's weight, last one wins, as for nodes.
      CHECK(scalar.network().haveStateNodeWeights() == withWeights);
      CHECK(scalar.network().nodes().at(1).weight == (withWeights ? 1.5 : 1.0));
    }
  }

  SUBCASE("addNames")
  {
    InfomapWrapper scalar(infomap::test::defaultFlags());
    InfomapWrapper batch(infomap::test::defaultFlags());
    for (std::size_t i = 0; i < ids.size(); ++i) {
      scalar.addName(ids[i], names[i]);
    }
    infomap::addNames(batch.network(), ids, names);
    CHECK(nodeSnapshot(batch) == nodeSnapshot(scalar));
    CHECK(batch.getName(1) == "a");
  }

  SUBCASE("addMultilayerNodes")
  {
    InfomapWrapper scalar(infomap::test::defaultFlags());
    InfomapWrapper batch(infomap::test::defaultFlags());
    // The last one is there already, and keeps its id
    const std::vector<unsigned int> stateIds { 7, 3, 5, 9 };
    const std::vector<unsigned int> layerIds { 1, 1, 2, 1 };
    const std::vector<unsigned int> nodeIds { 4, 6, 4, 4 };
    const std::vector<double> weights { 0.5, 0.0, 2.0, 3.0 };
    for (std::size_t i = 0; i < stateIds.size(); ++i) {
      scalar.network().addMultilayerNode(stateIds[i], { layerIds[i], nodeIds[i] }, weights[i]);
    }
    infomap::addMultilayerNodes(batch.network(), stateIds, layerIds, nodeIds, weights);
    CHECK(nodeSnapshot(batch) == nodeSnapshot(scalar));
    CHECK(batch.network().nodes().size() == 3);
    CHECK(batch.network().nodes().at(5).layerId == 2);
    CHECK(batch.network().nodes().at(5).weight == 2.0);
  }

  SUBCASE("a column of the wrong length is rejected")
  {
    InfomapWrapper im(infomap::test::defaultFlags());
    const std::vector<unsigned int> physIds { 1, 2, 3, 4, 5 };
    CHECK_THROWS_AS(infomap::addNodes(im.network(), ids, std::vector<std::string> { "a" }), std::invalid_argument);
    CHECK_THROWS_AS(infomap::addNodes(im.network(), ids, std::vector<double> { 1.0 }), std::invalid_argument);
    CHECK_THROWS_AS(infomap::addNodes(im.network(), ids, names, std::vector<double> { 1.0 }), std::invalid_argument);
    CHECK_THROWS_AS(infomap::addStateNodes(im.network(), ids, std::vector<unsigned int>()), std::invalid_argument);
    CHECK_THROWS_AS(infomap::addStateNodes(im.network(), ids, physIds, std::vector<std::string> { "a" }), std::invalid_argument);
    CHECK_THROWS_AS(infomap::addStateNodes(im.network(), ids, physIds, names, std::vector<double> { 1.0 }), std::invalid_argument);
    CHECK_THROWS_AS(infomap::addNames(im.network(), ids, std::vector<std::string>()), std::invalid_argument);
    CHECK_THROWS_AS(infomap::addMultilayerNodes(im.network(), ids, physIds, physIds, std::vector<double> { 1.0 }), std::invalid_argument);
    CHECK(im.network().nodes().empty()); // a rejected batch adds nothing
  }
}

} // namespace
