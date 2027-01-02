#include "Infomap.h"
#include "TestUtils.h"
#include "core/FlowData.h"
#include "core/InfoNode.h"
#include "network/InitialPartition.h"
#include "objective/BiasedMapEquation.h"
#include "objective/MapEquation.h"
#include "objective/MapEquationBase.h"
#include "objective/MemMapEquation.h"
#include "objective/MetaMapEquation.h"
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
#include "objective/RegularizedMultilayerMapEquation.h"
#endif
#include "search/PartitionSearch.h"
#include "search/tree/OptimizerFor.h"
#include "search/SearchInvariants.h"
#include "utils/InfomapError.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Invariant tests for the map-equation objective family.
//
// After a search, the optimizer's *tracked* codelength (getCodelength(), updated
// incrementally by updateCodelengthOnMovingNode as nodes move) must equal a
// *fresh recompute* of the resulting partition (calcCodelengthOnTree, which
// recomputes every module from its children rather than returning any running
// value). The search loop relies on this equality; when it drifts, the reported
// codelength is wrong even if the partition is fine -- the class of tree-engine
// codelength-consistency bugs (#830/#831/#837).
//
// The objective is chosen from the input/flags (see PartitionSearch::initOptimizer):
//   ordinary network      -> BiasedMapEquation (the default)
//   memory/state network  -> MemMapEquation
//   --meta-data           -> MetaMapEquation
//   memory + regularized  -> RegularizedMultilayerMapEquation (feature-gated)
// so each TEST_CASE picks its objective purely through configuration.
//
// The search is private in InfomapBase; this TU is
// compiled with -fno-access-control (see CMakeLists.txt) to reach them.

namespace infomap {
namespace test {

namespace {

// Two-level invariant: the incrementally tracked codelength must match a fresh
// recompute of the resulting tree.
void checkTrackedMatchesRecompute(InfomapWrapper& im)
{
  const double tracked = im.getCodelength();
  const double recomputed = im.m_search.tree().calcCodelengthOnTree(im.root(), true);
  INFO("tracked=" << tracked << " recomputed=" << recomputed);
  checkApproxCodelength(tracked, recomputed);
}

} // namespace

TEST_CASE("MapEquation invariant: BiasedMapEquation (ordinary), tracked == recompute [fast][core][mapeq][biased]")
{
  InfomapWrapper im(defaultFlags("--two-level"));
  im.readInputData(networkFixturePath("lossy_benchmark.net"));
  im.run();
  checkTrackedMatchesRecompute(im);
}

// The same invariant with a module-count preference in play. The existing biased
// case above passes at the default --preferred-number-of-modules 0, where the
// |K - K_pref| term is identically zero, so it never covered the term itself.
//
// #1021: biasedCost is one scalar for the whole partition, so calcCodelength has
// no per-node share to return and calcCodelengthOnTree's sum lost the term
// completely. The tracked side kept it, so the two disagreed by |K - K_pref| --
// unbounded in K_pref, and 7 bits on a six-node fixture.
TEST_CASE("MapEquation invariant: BiasedMapEquation with a module preference, tracked == recompute [fast][core][mapeq][biased]")
{
  for (const unsigned int preference : { 1u, 3u, 40u }) {
    InfomapWrapper im(defaultFlags("--two-level --preferred-number-of-modules " + std::to_string(preference)));
    im.readInputData(networkFixturePath("lossy_benchmark.net"));
    im.run();
    INFO("--preferred-number-of-modules " << preference << ", found " << im.numTopModules());
    // The invariant is vacuous where the search satisfies the preference exactly,
    // since |K - K_pref| is then zero and the term under test never appears. At
    // least one of these has to leave a residual, or the case proves nothing --
    // 40 exceeds what this fixture can be split into.
    if (preference == 40u)
      REQUIRE(im.numTopModules() != preference);
    checkTrackedMatchesRecompute(im);
  }
}

// The one-level reference has to price the same objective as the partition it is
// compared against. m_oneLevelCodelength was calcCodelength on the bare root -- a
// tree with no module level at all -- so a partition-level term was missing from it
// while the reported codelength carried one. Scoring the one-module partition then
// gave `Relative savings` of -84% against a reference that is that very partition,
// and the one-level collapse installs this value verbatim on a tree that does have
// one module (#1020).
//
// The entropy-corrected half of that issue is no longer reachable: #1033 gave a
// module that cannot be left no exit codeword, which made the lone module's
// correction match the bare root's. --preferred-number-of-modules is what still
// showed it, and its cost is exactly |K - K_pref| so the expected values follow.
TEST_CASE("The one-level reference prices the same objective as a one-module partition [fast][core][mapeq][biased]")
{
  for (const unsigned int preference : { 0u, 1u, 5u, 9u }) {
    const auto flags = preference == 0u
        ? std::string("--two-level --no-infomap --cluster-data ")
        : "--two-level --preferred-number-of-modules " + std::to_string(preference) + " --no-infomap --cluster-data ";
    InfomapWrapper im(defaultFlags(flags + clusterFixturePath("twotriangles_single_module.clu")));
    im.readInputData(repoPath("test/fixtures/graphs/twotriangles_unweighted.edges"));
    im.run();

    REQUIRE(im.numTopModules() == 1);
    INFO("--preferred-number-of-modules " << preference
                                          << " one-level=" << im.getOneLevelCodelength()
                                          << " codelength=" << im.codelength());
    // The partition under test *is* the one-module partition, so the reference and
    // the reported codelength are the same number and the saving is zero.
    checkApproxCodelength(im.getOneLevelCodelength(), im.codelength());
    CHECK(im.getRelativeCodelengthSavings() == doctest::Approx(0.0).epsilon(1e-9));
  }
}

// The user-visible half of #1021, and the shape the issue reported: scoring a
// tracked partition with --no-infomap never moved, whatever K_pref was, because
// the reported number on that path is calcCodelengthOnTree's sum. The partition
// here has two modules, so the term is exactly |2 - K_pref| and the expected
// values follow from the unbiased run rather than from a hardcoded constant.
TEST_CASE("A module preference reaches a scored partition, not only the search [fast][core][mapeq][biased]")
{
  const auto scoredCodelength = [](const std::string& extraFlags) {
    InfomapWrapper im(defaultFlags(
        "--two-level --no-infomap --cluster-data "
        + clusterFixturePath("twotriangles_two_modules.clu") + " " + extraFlags));
    im.readInputData(repoPath("test/fixtures/graphs/twotriangles_unweighted.edges"));
    im.run();
    REQUIRE(im.numTopModules() == 2);
    return im.codelength();
  };

  const double unbiased = scoredCodelength("");

  for (const unsigned int preference : { 1u, 2u, 5u, 9u }) {
    const double expected = unbiased + std::abs(2.0 - static_cast<double>(preference));
    const double scored = scoredCodelength("--preferred-number-of-modules " + std::to_string(preference));
    INFO("K_pref=" << preference << " scored=" << scored << " expected=" << expected);
    checkApproxCodelength(scored, expected);
  }
}

// The same term through the recursive search. recursivePartition rebuilt the total
// from the top modules' terms, which do not hold the module-count term, so a deep
// tree with K != K_pref top modules was reported |K - K_pref| short: 3.579251676 for
// ninetriangles with -s 3 on macOS, against 4.579251676 for the same tree scored
// with --no-infomap. Seeds reach different trees on different standard libraries
// (std::uniform_int_distribution is implementation-defined), and with K_pref = 2 the
// search can end with two top modules for every seed. A tree with more than two
// levels has at least two top modules, so with K_pref = 1 every deep tree is off the
// preference. This sweeps seeds for both and requires that some run reaches the case.
TEST_CASE("A module preference reaches a deep tree from the recursive search [fast][core][mapeq][biased]")
{
  const std::vector<std::string> networks {
    networkFixturePath("unbalanced_hierarchy.net"),
    repoPath("examples/networks/ninetriangles.net"),
  };
  unsigned int numDeepTreesOffPreference = 0;
  for (const auto& network : networks) {
    for (const unsigned int preference : { 1u, 2u }) {
      for (unsigned int seed = 1; seed <= 20; ++seed) {
        InfomapWrapper im(defaultFlags("--preferred-number-of-modules " + std::to_string(preference) + " --seed " + std::to_string(seed)));
        im.readInputData(network);
        im.run();
        if (im.numLevels() > 2 && im.numTopModules() != preference)
          ++numDeepTreesOffPreference;

        const double reported = im.codelength();
        const double recomputed = im.m_search.tree().calcCodelengthOnTree(im.root(), true);
        INFO(network << " K_pref=" << preference << " seed " << seed << ": " << im.numLevels() << " levels, " << im.numTopModules() << " top modules");
        INFO("reported=" << reported << " recomputed=" << recomputed);
        checkApproxCodelength(reported, recomputed);
      }
    }
  }
  REQUIRE(numDeepTreesOffPreference > 0);
}

// The preference counts the top modules only. A sub-search used to carry it and charge
// |K_sub - K_pref| on its own module count, a term the tree does not have, so the subtree it
// kept priced one bit below the sub-search: from this seed tree with --seed 1, 1.18 bits
// against 2.18. Builds with INFOMAP_CHECK_INVARIANTS throw on that when keeping a
// sub-partition (#1292). Seeds reach different trees on different standard libraries, so
// this sweeps them.
TEST_CASE("Sub-searches from a seed tree do not charge the module preference (#1292) [fast][core][mapeq][biased]")
{
  const std::string network = networkFixturePath("unbalanced_hierarchy.net");
  const std::string treePath = infomap::test::tempFilePath("infomap_1292_seed.tree");
  for (unsigned int seed = 1; seed <= 5; ++seed) {
    InfomapWrapper seedRun(defaultFlags("--seed " + std::to_string(seed)));
    seedRun.readInputData(network);
    seedRun.run();
    REQUIRE(seedRun.numLevels() > 2);
    seedRun.writeTree(treePath);

    InfomapWrapper im(defaultFlags("--preferred-number-of-modules 2 --seed " + std::to_string(seed) + " --cluster-data " + treePath));
    im.readInputData(network);
    im.run();
    const double reported = im.codelength();
    const double recomputed = im.m_search.tree().calcCodelengthOnTree(im.root(), true);
    INFO("seed " << seed << ": reported=" << reported << " recomputed=" << recomputed);
    checkApproxCodelength(reported, recomputed);
  }
  std::remove(treePath.c_str());
}

// Six disjoint triangles under --preferred-number-of-modules 2 end in two top modules
// that no flow crosses. The index codelength is an entropy and must read 0 there, not
// the -1.5e-15 bits that the running enter-flow sum used to leave behind (#1416).
TEST_CASE("The index codelength is not negative when no flow crosses the top modules (#1416) [fast][core][mapeq][biased]")
{
  for (const std::string levels : { "--two-level ", "" }) {
    for (unsigned int seed = 1; seed <= 60; ++seed) {
      InfomapWrapper im(defaultFlags(levels + "--preferred-number-of-modules 2 --seed " + std::to_string(seed)));
      for (unsigned int t = 0; t < 6; ++t) {
        const unsigned int a = 3 * t;
        im.addLink(a, a + 1);
        im.addLink(a + 1, a + 2);
        im.addLink(a + 2, a);
      }
      im.run();
      INFO(levels << "seed " << seed << ": index codelength " << im.getIndexCodelength());
      REQUIRE(im.numTopModules() == 2);
      CHECK(im.getIndexCodelength() >= 0.0);
      infomap::test::checkRunSanity(im);
    }
  }
}

// A single node is never moved, so the search never initialised the objective's terms
// and reported 0 bits for a tree that prices to |1 - K_pref| (#1293).
TEST_CASE("A module preference reaches a one-node network (#1293) [fast][core][mapeq][biased]")
{
  const std::vector<std::string> flagSets {
    "",
    "--two-level",
    "--directed",
    "--regularized",
    "--entropy-corrected",
  };
  for (const auto& flags : flagSets) {
    for (const bool selfLink : { true, false }) {
      InfomapWrapper im(defaultFlags("--preferred-number-of-modules 4 " + flags));
      if (selfLink)
        im.addLink(1, 1);
      else
        im.addNode(1);
      im.run();
      INFO("flags '" << flags << "', self-link " << selfLink);
      REQUIRE(im.numLeafNodes() == 1);
      CHECK(im.codelength() == doctest::Approx(3.0));
      checkApproxCodelength(im.codelength(), im.m_search.tree().calcCodelengthOnTree(im.root(), true));
    }
  }
}

TEST_CASE("MapEquation invariant: MemMapEquation (memory), tracked == recompute [fast][core][mapeq][mem]")
{
  InfomapWrapper im(defaultFlags("--two-level"));
  im.readInputData(networkFixturePath("states.net"));
  im.run();
  checkTrackedMatchesRecompute(im);
}

TEST_CASE("MapEquation invariant: MetaMapEquation (meta-data), tracked == recompute [fast][core][mapeq][meta]")
{
  // states_crossing.meta on purpose, not states.meta: the latter's categories
  // (1,1,1,2,2,2) coincide exactly with the optimal partition of states.net, so
  // metaCodelength is 0 at every initPartition and every per-move deltaMetaL is
  // 0. Both sides of the equality then equal the plain memory value and the case
  // is numerically identical to the MemMapEquation one above -- any bug in the
  // incremental tracking of the meta term, which is the only thing this case adds,
  // would pass unnoticed.
  InfomapWrapper im(defaultFlags("--two-level --meta-data " + repoPath("test/fixtures/meta/states_crossing.meta")));
  im.readInputData(networkFixturePath("states.net"));
  im.run();

  // Guard against silently degenerating again: without a meta term there is
  // nothing for the meta objective to track incrementally, so the invariant below
  // would hold for the wrong reason.
  const double metaCodelength = im.getMetaCodelength();
  INFO("metaCodelength=" << metaCodelength);
  CHECK(metaCodelength > 0.0);

  checkTrackedMatchesRecompute(im);
}

// Regression for #1138: coarse-tune splits each module into sub-modules and
// consolidates them, and by then the optimizer has overwritten each
// sub-module's index with its former module's index. MetaMapEquation looked the
// sub-modules' metadata up by that index, so they received each other's
// collections. The tune loop runs coarse-tune under --two-level too, so the case
// above reaches it, but no module of states.net splits and the two indices never
// diverge there. Here they do: before the fix the tracked meta term fell to 0 and
// the run reported 3.4965 against 5.0757 recomputed from the leaves.
TEST_CASE("MapEquation invariant: MetaMapEquation through coarse-tune, tracked == recompute (repro #1138) [fast][core][mapeq][meta]")
{
  InfomapWrapper im(defaultFlags("--two-level --meta-data " + repoPath("test/fixtures/meta/ninetriangles_crossing.meta")));
  im.readInputData(repoPath("examples/networks/ninetriangles.net"));
  im.run();

  const double metaCodelength = im.getMetaCodelength();
  INFO("metaCodelength=" << metaCodelength);
  CHECK(metaCodelength > 0.0);

  checkTrackedMatchesRecompute(im);
}

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
TEST_CASE("MapEquation invariant: RegularizedMultilayerMapEquation, tracked == recompute [fast][core][mapeq][regularized]")
{
  // Regularized multilayer flow requires *Intra/*Inter input (not *Multilayer).
  InfomapWrapper im(defaultFlags("--two-level --regularized"));
  im.readInputData(networkFixturePath("intra_inter.net"));
  im.run();
  checkTrackedMatchesRecompute(im);
}
#endif

// Regression for #830: the tracked codelength used to drift from a fresh
// recompute under --entropy-corrected (before this fix: tracked 2.9815 against
// recompute 2.9911), because the recompute charged the root index codebook
// childDegree free parameters where it has childDegree - 1 -- an index codebook
// has no exit codeword. Deeper trees are not covered: there the recompute also
// charges the intermediate module-of-modules codebooks that the tracked side
// never sees. The reported codelength of a deep tree is covered by #1176 below.
TEST_CASE("MapEquation invariant: entropy-corrected tracked == recompute (repro #830) [core][mapeq][entropy-corrected]")
{
  InfomapWrapper im(defaultFlags("--two-level --entropy-corrected"));
  im.readInputData(networkFixturePath("lossy_benchmark.net"));
  im.run();
  checkTrackedMatchesRecompute(im);
}

// The recursive search builds a module of modules from a sub-Infomap, whose root
// has no exit codeword, and used to keep that root's term. In the main tree the
// module does have one, so under --entropy-corrected each module of modules below
// the root was one free parameter short, in the reported codelength and in the
// per-level table (#1176: 2.372190815 against 2.391846060 for unbalanced_hierarchy
// with -s 4 on macOS). Swept over seeds, as the module-preference case above.
TEST_CASE("Entropy correction charges every codebook of a deep tree (repro #1176) [fast][core][mapeq][entropy-corrected]")
{
  const std::vector<std::pair<std::string, std::string>> inputs {
    { networkFixturePath("unbalanced_hierarchy.net"), "--entropy-corrected --preferred-number-of-modules 2" },
    { repoPath("examples/networks/modular_w.net"), "--entropy-corrected -d" },
  };
  unsigned int numDeepTrees = 0;
  for (const auto& input : inputs) {
    for (unsigned int seed = 1; seed <= 20; ++seed) {
      InfomapWrapper im(defaultFlags(input.second + " --seed " + std::to_string(seed)));
      im.readInputData(input.first);
      im.run();
      if (im.numLevels() > 2)
        ++numDeepTrees;

      // The per-level table reads the node terms; the module-count term belongs to no node.
      double sumOfNodeTerms = im.m_search.tree().calcTreeCodelengthCost(im.numTopModules());
      for (const InfoNode& module : im.root().modules())
        sumOfNodeTerms += module.codelength();
      const double reported = im.codelength();
      const double recomputed = im.m_search.tree().calcCodelengthOnTree(im.root(), true);
      INFO(input.first << " " << input.second << " seed " << seed << ": " << im.numLevels() << " levels, " << im.numTopModules() << " top modules");
      INFO("reported=" << reported << " node terms=" << sumOfNodeTerms << " recomputed=" << recomputed);
      checkApproxCodelength(reported, recomputed);
      checkApproxCodelength(sumOfNodeTerms, recomputed);
    }
  }
  REQUIRE(numDeepTrees > 0);
}

// A sub-Infomap searches the nodes of one module, and a super-Infomap the modules of
// its parent, so each module codebook it builds has a free parameter per node of that
// network. Both used to take the node count of the whole network from their parent, so
// the tracked codelength charged N - n parameters more than the tree it describes
// (#1283: on twotriangles a sub-search of one triangle charged 6 node parameters, its
// tree 3). The one-level codelength is priced on the tree, so a search compared an
// overcharged partition against a correctly priced single module and kept too few levels.
TEST_CASE("Entropy-corrected sub- and super-searches charge their own nodes (repro #1283) [fast][core][mapeq][entropy-corrected]")
{
  InfomapWrapper im(defaultFlags("--two-level --no-infomap --entropy-corrected --cluster-data "
                                 + clusterFixturePath("twotriangles_two_modules.clu")));
  im.readInputData(repoPath("examples/networks/twotriangles.net"));
  im.run();
  REQUIRE(im.numTopModules() == 2);

  // The tracked codelength of a pinned partition against the same partition priced on the tree.
  const auto checkPinned = [](PartitionSearch& search, std::vector<unsigned int> modules) {
    search.initPartition(modules);
    double priced = search.tree().calcCodelength(search.tree().root());
    for (const auto& module : search.tree().root())
      priced += search.tree().calcCodelength(module);
    INFO(modules.size() << " nodes in " << search.tree().numTopModules() << " modules: tracked=" << search.getCodelength() << " priced=" << priced);
    checkApproxCodelength(search.getCodelength(), priced);
  };

  InfoNode& triangle = *im.root().firstChild();
  REQUIRE(triangle.childDegree() == 3);
  const auto subSearch = im.m_search.makeSubSearch();
  subSearch->initSubNetwork(im.search().tree(), triangle);
  checkPinned(*subSearch, { 0, 0, 0 });
  checkPinned(*subSearch, { 0, 0, 1 });

  const auto superSearch = im.m_search.makeSuperSearch();
  superSearch->initSuperNetwork(im.m_search.tree());
  checkPinned(*superSearch, { 0, 0 });
  checkPinned(*superSearch, { 0, 1 });
}

// The bits that the entropy correction adds to a partition that a search has, in parameters
unsigned int correctedParameters(PartitionSearch& search, std::vector<unsigned int> modules)
{
  search.initPartition(modules);
  const double corrected = search.getCodelength();
  auto parameters = search.tree().objective().parameters();
  parameters.useEntropyBiasCorrection = false;
  search.tree().objective().setParameters(parameters);
  search.initPartition(modules);
  const double plain = search.getCodelength();
  parameters.useEntropyBiasCorrection = true;
  search.tree().objective().setParameters(parameters);
  return static_cast<unsigned int>(std::lround((corrected - plain) * 2 * 14.0 * std::log(2.0)));
}

// The index codebook of a search within a module has the exit codeword of the module, as in the
// tree that the search divides the module in. Without it, dividing a module cost one parameter
// less in the search than in the tree.
TEST_CASE("The entropy correction counts the exit of a module that a search is within [fast][core][mapeq][entropy-corrected]")
{
  InfomapWrapper im(defaultFlags("--two-level --no-infomap --entropy-corrected --cluster-data "
                                 + clusterFixturePath("twotriangles_two_modules.clu")));
  im.readInputData(repoPath("examples/networks/twotriangles.net"));
  im.run();

  const auto subSearch = im.m_search.makeSubSearch();
  subSearch->initSubNetwork(im.m_search.tree(), *im.root().firstChild());
  // Codewords for the two modules and the exit, and for the nodes and the exit of either module
  CHECK(correctedParameters(*subSearch, { 0, 0, 1 }) == (3 - 1) + (3 - 1) + (2 - 1));

  // The whole network has no exit, and neither has a super module of all its modules
  const auto superSearch = im.m_search.makeSuperSearch();
  superSearch->initSuperNetwork(im.m_search.tree(), true);
  CHECK(correctedParameters(*superSearch, { 0, 1 }) == (2 - 1) + (2 - 1) + (2 - 1));
  CHECK(correctedParameters(*superSearch, { 0, 0 }) == 2 - 1);
}

#if INFOMAP_CHECK_INVARIANTS
// checkPartitionCodelength() compares what each search tracks with the codelength of the tree that
// it ends on
TEST_CASE("Every search within a module tracks the codelength of its tree [fast][core][mapeq]")
{
  for (const char* flags : { "--entropy-corrected", "--entropy-corrected --entropy-correction-strength 5" }) {
    CAPTURE(flags);
    InfomapWrapper im(defaultFlags(flags));
    im.readInputData(repoPath("examples/networks/ninetriangles.net"));
    CHECK_NOTHROW(im.run());
  }
  for (const char* flags : { "", "--directed --recorded-teleportation" }) {
    CAPTURE(flags);
    InfomapWrapper im(defaultFlags(flags));
    im.readInputData(repoPath("examples/networks/states.net"));
    CHECK_NOTHROW(im.run());
  }
}
#endif

// Nine triangles, in three groups of three. With a level between the first group and its triangles,
// two of the triangles are together there.
NodePaths ninetrianglesTree(bool withLevelBetween)
{
  NodePaths paths;
  for (unsigned int node = 1; node <= 27; ++node) {
    const unsigned int triangle = (node - 1) / 3;
    const unsigned int group = triangle / 3;
    if (withLevelBetween)
      paths.push_back({ node, Path { group + 1, triangle == 2 ? 2u : 1u, triangle + 1, node } });
    else
      paths.push_back({ node, Path { group + 1, triangle + 1, node } });
  }
  return paths;
}

// The codelength of the codebook of the module and of those of the modules in it
double codelengthWithModules(const PartitionSearch& search, const InfoNode& module)
{
  double codelength = search.tree().calcCodelength(module);
  for (const InfoNode& submodule : module)
    codelength += search.tree().calcCodelength(submodule);
  return codelength;
}

// A search for modules of the triangles, with the three groups as its partition
std::unique_ptr<PartitionSearch> searchForGroups(PartitionSearch& search)
{
  std::vector<unsigned int> triangles;
  for (unsigned int node = 0; node < 27; ++node)
    triangles.push_back(node / 3);
  search.reset();
  search.initPartition(triangles);
  auto superSearch = search.makeSuperSearch();
  superSearch->initSuperNetwork(search.tree());
  superSearch->initPartition({ 0, 0, 0, 1, 1, 1, 2, 2, 2 });
  return superSearch;
}

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
// The nine triangles in two layers, the last triangle of each group in the second one. A node there is
// a state of the same physical node as its counterpart in the triangle before. With the regularized
// flow a node teleports to those in its own layer.
void addNinetrianglesInTwoLayers(InfomapWrapper& im)
{
  const auto layerOf = [](unsigned int node) { return (node - 1) / 3 % 3 == 2 ? 2u : 1u; };
  const auto physicalNodeOf = [&](unsigned int node) { return layerOf(node) == 1 ? node : node - 3; };
  for (unsigned int node = 1; node <= 27; ++node)
    im.network().addMultilayerNode(node, { layerOf(node), physicalNodeOf(node) }, 1.0);

  InfomapWrapper links(defaultFlags());
  links.readInputData(repoPath("examples/networks/ninetriangles.net"));
  links.network().forEachLink([&](unsigned int source, unsigned int target, double weight) {
    if (layerOf(source + 1) == layerOf(target + 1))
      im.addMultilayerIntraLink(layerOf(source + 1), physicalNodeOf(source + 1), physicalNodeOf(target + 1), weight);
  });
  for (unsigned int node = 1; node <= 27; ++node) {
    if (layerOf(node) == 2) {
      im.addMultilayerInterLink(1, physicalNodeOf(node), 2, 1.0);
      im.addMultilayerInterLink(2, physicalNodeOf(node), 1, 1.0);
    }
  }
}
#endif

TEST_CASE("A search for modules of modules prices them as the tree does [fast][core][mapeq][regularized]")
{
  const auto check = [](InfomapWrapper& im) {
    im.run();
    PartitionSearch& search = im.m_search;
    search.reset();
    search.initTree(ninetrianglesTree(false));
    const double priced = codelengthWithModules(search, im.root());

    const double tracked = searchForGroups(search)->getCodelength();
    INFO("tracked=" << tracked << " priced=" << priced);
    checkApproxCodelength(tracked, priced);
  };

  // The last two count teleportation, which the search left out
  for (const std::string& flags : { "--directed", "--directed --recorded-teleportation", "--regularized" }) {
    InfomapWrapper im(defaultFlags(flags + " --no-infomap"));
    im.readInputData(repoPath("examples/networks/ninetriangles.net"));
    CAPTURE(flags);
    check(im);
  }
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  SUBCASE("Teleportation within each layer")
  {
    InfomapWrapper im(defaultFlags("--directed --regularized --no-infomap"));
    addNinetrianglesInTwoLayers(im);
    check(im);
  }
#endif
}

// The codebook of a module of modules has a codeword for each of them, whatever the nodes in them
// are. A search for modules of modules coarse-tunes with a search within each one that it finds,
// and that search took the objective of the nodes. With state nodes all modules then counted as
// states of one physical node, so that to split them only cost, and with meta data the meta data
// of the modules was coded once more.
TEST_CASE("A search within a module of modules prices them as the tree does [fast][core][mapeq][mem][meta][regularized]")
{
  const std::string network = repoPath("examples/networks/ninetriangles.net");
  const auto check = [](InfomapWrapper& im) {
    im.run();
    PartitionSearch& search = im.m_search;
    search.reset();
    search.initTree(ninetrianglesTree(true));
    const InfoNode& group = *im.root().firstChild();
    REQUIRE(group.childDegree() == 2);
    const double priced = codelengthWithModules(search, group);

    const auto superSearch = searchForGroups(search);
    InfoNode& superModule = *superSearch->tree().root().firstChild();
    REQUIRE(superModule.childDegree() == 3);
    const auto within = superSearch->makeCoarseTuneSearch(superModule);
    within->initSubNetwork(superSearch->tree(), superModule);
    within->initPartition({ 0, 0, 1 });
    checkApproxCodelength(within->getCodelength(), priced);
  };

  for (const std::string& flags : { "", "--directed --recorded-teleportation" }) {
    CAPTURE(flags);
    InfomapWrapper im(defaultFlags(flags + " --no-infomap"));
    im.readInputData(network);
    check(im);
  }
  SUBCASE("Meta data")
  {
    InfomapWrapper im(defaultFlags("--no-infomap --meta-data " + fixturePath("meta/ninetriangles_crossing.meta")));
    im.readInputData(network);
    check(im);
  }
  SUBCASE("State nodes")
  {
    // The same links between state nodes, where each triangle has a state of the same three nodes
    InfomapWrapper links(defaultFlags());
    links.readInputData(network);
    InfomapWrapper im(defaultFlags("--no-infomap"));
    for (unsigned int node = 1; node <= 27; ++node)
      im.addStateNode(node, (node - 1) % 3 + 1);
    links.network().forEachLink([&](unsigned int source, unsigned int target, double weight) { im.addLink(source + 1, target + 1, weight); });
    check(im);
  }
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  SUBCASE("Teleportation within each layer")
  {
    InfomapWrapper im(defaultFlags("--directed --regularized --no-infomap"));
    addNinetrianglesInTwoLayers(im);
    check(im);
  }
#endif
}

// An undirected link is walked both ways and an arc one way, so a network has the same
// sample size, and the same correction, listed as links or as arcs in both directions.
TEST_CASE("Entropy correction counts an arc as one walk step [fast][core][mapeq][entropy-corrected]")
{
  const auto correction = [](const std::string& flags, bool bothDirections, double weight) {
    const auto codelengthOf = [&](const std::string& extra) {
      InfomapWrapper im(defaultFlags("--two-level --no-infomap --cluster-data " + clusterFixturePath("twotriangles_two_modules.clu") + " " + flags + extra));
      const std::vector<std::pair<unsigned int, unsigned int>> links { { 1, 2 }, { 1, 3 }, { 2, 3 }, { 3, 4 }, { 4, 5 }, { 4, 6 }, { 5, 6 }, { 5, 5 } };
      for (const auto& link : links) {
        im.addLink(link.first, link.second, weight);
        if (bothDirections && link.first != link.second)
          im.addLink(link.second, link.first, weight);
      }
      im.run();
      return im.codelength();
    };
    return codelengthOf(" --entropy-corrected") - codelengthOf("");
  };
  const auto expected = [](double steps) { return (2 - 1 + 6) / (2 * steps * std::log(2.0)); };

  // Seven links and a self-link, at weight 3 and at a weight below 1, where the links are counted instead.
  for (const double weight : { 3.0, 0.25 }) {
    const double w = std::max(weight, 1.0);
    INFO("weight " << weight);
    checkApproxCodelength(correction("", false, weight), expected(15 * w));
    checkApproxCodelength(correction("--directed", true, weight), expected(15 * w));
    checkApproxCodelength(correction("--directed", false, weight), expected(8 * w));
  }
}

// The size of the correction, on a partition pinned from a file so no search
// enters the comparison. twotriangles has N = 6 nodes and total degree D = 14,
// and the codebooks of an m-module partition hold m - 1 + N free parameters:
// m - 1 in the index codebook and, per module, its nodes plus an exit codeword
// less the codebook's own normalisation. Miller-Madow charges (K - 1) / (2n)
// nats per codebook and the map equation is in bits, so each parameter costs
// 1 / (2 D ln2) bits -- the ln2 is what makes the corrected codelength of a
// fixed partition stay flat as links are removed.
TEST_CASE("Entropy correction charges m - 1 + N parameters at 1/(2 D ln2) bits [fast][core][mapeq][entropy-corrected]")
{
  const auto codelengthOf = [](const std::string& flags) {
    InfomapWrapper im(defaultFlags("--two-level --no-infomap --cluster-data "
                                   + clusterFixturePath("twotriangles_two_modules.clu") + " " + flags));
    im.readInputData(repoPath("examples/networks/twotriangles.net"));
    im.run();
    return im.codelength();
  };

  const double correction = codelengthOf("--entropy-corrected") - codelengthOf("");
  const double expected = (2 - 1 + 6) / (2 * 14.0 * std::log(2.0));
  INFO("correction=" << correction << " expected=" << expected);
  checkApproxCodelength(correction, expected);
}

// A module holding the whole network cannot be exited, so its codebook has no
// exit codeword and the partition has one free parameter less: N - 1, not N.
// Unlike an unobserved node or an unobserved boundary link -- which the declared
// alphabet keeps charging, since a sample that misses them does not make them
// impossible -- this codeword cannot occur in any sample. The index codebook of
// a single module is likewise never used, and both sides of the equality have to
// agree about that.
TEST_CASE("A single module covering the network has no exit codeword [fast][core][mapeq][entropy-corrected]")
{
  const auto run = [](const std::string& flags) {
    auto im = std::make_unique<InfomapWrapper>(defaultFlags("--two-level --no-infomap --cluster-data "
                                                            + clusterFixturePath("twotriangles_single_module.clu") + " " + flags));
    im->readInputData(repoPath("examples/networks/twotriangles.net"));
    im->run();
    return im;
  };

  const auto plain = run("");
  const auto corrected = run("--entropy-corrected");

  const double correction = corrected->codelength() - plain->codelength();
  const double expected = (6 - 1) / (2 * 14.0 * std::log(2.0));
  INFO("correction=" << correction << " expected=" << expected);
  checkApproxCodelength(correction, expected);

  checkTrackedMatchesRecompute(*corrected);
}

// Without links the total degree D is 0: there is no sample to correct, so the
// correction is 0. Dividing by D made every codelength inf or nan, no trial beat the
// initial best, and no tree was written (#1296).
TEST_CASE("Entropy correction on a network without links is 0 (#1296) [fast][core][mapeq][entropy-corrected]")
{
  const std::vector<std::string> flagSets {
    "",
    "--two-level",
    "--directed",
  };
  for (const auto& flags : flagSets) {
    for (const unsigned int numNodes : { 1u, 3u }) {
      const auto run = [numNodes](const std::string& runFlags) {
        auto im = std::make_unique<InfomapWrapper>(defaultFlags(runFlags));
        for (unsigned int node = 1; node <= numNodes; ++node)
          im->addNode(node);
        im->run();
        return im;
      };
      const auto plain = run(flags);
      const auto corrected = run("--entropy-corrected " + flags);
      auto& im = *corrected;
      INFO("flags '" << flags << "', " << numNodes << " nodes");
      REQUIRE(im.numLeafNodes() == numNodes);
      CHECK(im.numTopModules() == plain->numTopModules());
      CHECK(im.numLevels() == plain->numLevels());
      CHECK(im.getOneLevelCodelength() == 0.0);
      CHECK(im.codelength() == 0.0);
      checkApproxCodelength(im.codelength(), im.m_search.tree().calcCodelengthOnTree(im.root(), true));
    }
  }
}

// The entropy-bias correction must reach the move loop, not only the reported
// codelength: its delta was gated behind preferredNumModules, so under the
// default --preferred-number-of-modules 0 the search optimized the uncorrected
// map equation and only the printed number changed (#904). Asserted as an
// effect on the returned partition, since that is what a user sees.
TEST_CASE("Entropy correction steers the search, not just the report [core][mapeq][entropy-corrected]")
{
  const auto partitionOf = [](const std::string& flags) {
    InfomapWrapper im(defaultFlags("--two-level -N 1 --seed 42 " + flags));
    im.readInputData(repoPath("examples/networks/ninetriangles.net"));
    im.run();
    // Canonicalized, i.e. compared up to relabeling: module ids are not stable
    // labels, so comparing the raw {node -> module} maps would let a pure
    // renumbering read as a changed clustering and pass this test for the wrong
    // reason.
    return canonicalPartition(im.getModules(1, false));
  };

  const auto uncorrected = partitionOf("");
  // At the documented default strength the correction term is ~1e-4 bits here,
  // far too small to move a node; strength 10 makes it decisive.
  const auto corrected = partitionOf("--entropy-corrected --entropy-correction-strength 10");

  CHECK(uncorrected != corrected);
}

// The super-level Infomap is built without memory, which means from a default Config, so its
// objective ran with the entropy correction off and no module-count preference however the run was
// configured (#904). addSuperLevels() compares that codelength straight against the
// main objective's index codelength, so an uncorrected super solution could read as an improvement,
// be consolidated, and leave the trial describing the network in more bits than the two-level
// partition it had already found and thrown away (measured on this input: 3.7885 against 3.7421).
//
// Asserted as the user-visible invariant rather than on the internal comparison: the hierarchical
// search starts from the two-level solution and only ever adds levels that shorten the description,
// so it must not come back with a worse codelength than a two-level run of the same trial. Note
// that --preferred-number-of-levels deliberately breaks this invariant (#308 lets a depth
// preference accept a longer description), which is why no depth preference is set here.
TEST_CASE("Super level never leaves the trial worse than its own two-level solution [core][mapeq][entropy-corrected]")
{
  const auto codelengthOf = [](const std::string& flags) {
    InfomapWrapper im(defaultFlags("--seed 3 " + flags));
    im.readInputData(repoPath("examples/networks/ninetriangles.net"));
    im.run();
    return im.codelength();
  };

  const double twoLevel = codelengthOf("--two-level --entropy-corrected");
  const double hierarchical = codelengthOf("--entropy-corrected");

  INFO("two-level=" << twoLevel << " hierarchical=" << hierarchical);
  CHECK(hierarchical <= twoLevel + 1e-12);

  // Guard against the invariant holding for the wrong reason: it is trivially true if the
  // correction is so weak here that both runs return the same solution anyway. Stated as a
  // magnitude rather than an ordering on purpose -- the two values come from different objectives
  // and possibly different partitions, so neither direction is guaranteed a priori, while a gap
  // this size can only come from an active correction (it is 35/156 = 0.2244 bits here, the
  // correction term for the nine-module partition both runs find).
  const double uncorrected = codelengthOf("--two-level");
  INFO("uncorrected two-level=" << uncorrected);
  CHECK(std::abs(twoLevel - uncorrected) > 0.1);
}

// The tree has no self-links, but a node whose only out-link is a self-link is not dangling:
// the flow follows the self-link, so the node teleports at rate alpha like any other and the
// teleport flow sums to alpha. Without the self-link the node is dangling in both places (#1182).
TEST_CASE("Recorded teleportation does not take a node with only a self-link for dangling [fast][core][mapeq]")
{
  for (const bool selfLink : { true, false }) {
    INFO("selfLink=" << selfLink);
    InfomapWrapper im(defaultFlags("--directed --recorded-teleportation --no-infomap"));
    for (const auto& link : std::vector<std::pair<unsigned int, unsigned int>> { { 1, 2 }, { 2, 3 }, { 3, 1 }, { 3, 4 }, { 4, 5 }, { 5, 6 }, { 6, 4 }, { 6, 7 } })
      im.addLink(link.first, link.second);
    if (selfLink)
      im.addLink(7, 7);
    im.setInitialPartition({ 1, 2, 3, 4, 5, 6, 7 }, { 1, 1, 1, 2, 2, 2, 2 });
    im.run();

    double sumTeleportFlow = 0.0;
    for (const auto* leaf : im.leafNodes())
      sumTeleportFlow += im.search().tree().moduleTree().teleportFlow(*leaf).teleportFlow;
    if (selfLink) {
      CHECK(sumTeleportFlow == doctest::Approx(0.15).epsilon(1e-12));
      checkApproxCodelength(im.codelength(), 2.033045821, 1e-9);
    } else {
      CHECK(sumTeleportFlow > 0.15);
      checkApproxCodelength(im.codelength(), 2.637456030, 1e-9);
    }
  }
}

// The move loop offers a node the last module on the list of empty ones and takes it off
// the list when the node moves there. Predefined moves can enter the empty modules in any
// order, so the list has to name exactly the empty modules once they are done.
TEST_CASE("The empty modules are listed after predefined moves [fast][core][mapeq]")
{
  InfomapWrapper im(defaultFlags("--two-level"));
  im.readInputData(repoPath("examples/networks/twotriangles.net"));
  im.run();

  im.m_search.setActiveNetworkFromLeafs();
  im.m_search.initActivePartition();
  auto& optimizer = static_cast<OptimizerFor<BiasedMapEquation>&>(*im.m_search.m_optimizer);
  REQUIRE(im.activeNetwork().size() == 6);

  // Nodes 0 and 1 empty modules 0 and 1, in that order, before nodes 2 to 5 enter module 0
  const std::vector<unsigned int> modules { 3, 3, 0, 0, 0, 0 };
  im.m_search.m_optimizer->moveActiveNodesToPredefinedModules(modules);

  std::vector<unsigned int> listed = optimizer.m_emptyModules;
  std::sort(listed.begin(), listed.end());
  CHECK(listed == std::vector<unsigned int> { 1, 2, 4, 5 });
  CHECK(im.numActiveModules() == 2);
}

#if INFOMAP_CHECK_INVARIANTS
// The flow invariants are compiled into debug, sanitizer and fuzz builds and run after
// each phase (#1171). They hold on a real run, and they catch a module whose exit flow
// no longer balances against its children's.
TEST_CASE("Flow invariants hold after a run and catch an unbalanced module [fast][core][mapeq]")
{
  InfomapWrapper im(defaultFlags());
  im.readInputData(repoPath("examples/networks/ninetriangles.net"));
  im.run();
  CHECK_NOTHROW(infomap::checkInvariants(im.m_search.tree(), "a test"));

  auto& module = *im.root().firstChild();
  module.data.exitFlow += 0.01;
  CHECK_THROWS_AS(infomap::checkInvariants(im.m_search.tree(), "a test"), InfomapError);
}

// Enter and exit flow scale with the Markov time, so they are checked relative to it. At
// t = 1e7 the rounding of the boundary rates alone exceeds an absolute 1e-9.
TEST_CASE("Flow invariants accept the boundary rates of a large Markov time [fast][core][mapeq]")
{
  for (const std::string flags : { "--directed", "--flow-model rawdir", "" }) {
    CAPTURE(flags);
    InfomapWrapper im(defaultFlags("--markov-time 1e7 -N 1 --seed 1 " + flags));
    im.readInputData(repoPath("examples/networks/modular_wd.net"));
    CHECK_NOTHROW(im.run());
  }
}

// Whether the leaf flow must sum to 1 is decided per run. A link-free run after a linked one
// on the same instance has zero flow, which is its correct result, not a violation.
TEST_CASE("Flow invariants accept a link-free run on an instance that ran a linked network [fast][core][mapeq]")
{
  InfomapWrapper im(defaultFlags("-N 1 --seed 7"));
  im.addLink(1, 2);
  im.addLink(2, 3);
  im.addLink(3, 1);
  CHECK_NOTHROW(im.run());
  CHECK(im.search().tree().m_flowSumsToOne);

  im.network().clear();
  im.addNode(1);
  im.addNode(2);
  CHECK_NOTHROW(im.run());
  CHECK_FALSE(im.search().tree().m_flowSumsToOne);
  CHECK(im.numLeafNodes() == 2);
}
#endif

// The run's own negative-module-flow guard, which every build has, scales the same way. Module
// enter and exit flow carry rounding residues of about t * 1e-16, which an absolute -1e-10 refused
// from t = 1e7 on (#1192).
TEST_CASE("The negative module flow guard accepts the boundary rates of a large Markov time (#1192) [fast][core][mapeq]")
{
  for (const std::string flags : { "--directed --markov-time 1e7", "--flow-model rawdir --markov-time 3e7", "--flow-model rawdir --markov-time 1e8", "--flow-model undirdir --markov-time 1e8", "--seed 5 --flow-model undirdir --markov-time 1e8" }) {
    CAPTURE(flags);
    InfomapWrapper im(defaultFlags("-N 1 --seed 1 " + flags));
    im.readInputData(repoPath("examples/networks/modular_wd.net"));
    CHECK_NOTHROW(im.run());
  }
}

// Open bugs found by the fuzz_run target (#1171), stated as what should happen and
// marked should_fail, so each turns red when its bug is fixed. Release builds refuse
// some through the negative-flow guard and report a codelength for the others; builds
// with the invariants refuse all of them. When one is fixed, drop its marker here and
// its entry in isKnownFinding() in test/fuzz/fuzz_run.cpp.
namespace {

void checkLeafFlowBalances(InfomapWrapper& im)
{
  CHECK_NOTHROW(im.run());
  double sumEnter = 0.0;
  double sumExit = 0.0;
  for (const auto& node : im.flow().nodes) {
    sumEnter += node.enterFlow;
    sumExit += node.exitFlow;
  }
  INFO("leaf enter flow " << sumEnter << ", exit flow " << sumExit);
  CHECK(sumExit == doctest::Approx(sumEnter));
}

} // namespace

// Under --regularized the leaves' enter and exit flow came from the node flow, which Markov
// time does not scale, while a module subtracts its scaled internal link flow. Above 1 that
// left a module with negative enter and exit flow, and --variable-markov-time did the same
// wherever it scaled a node's links up (#1191). Below 1 a module kept exit flow the walk
// does not have, so one module over the whole network cost more than the one-level
// codelength (#1231). The leaves' enter and exit flow now come from the scaled links plus
// the teleportation to and from other nodes.
TEST_CASE("--regularized with --markov-time above 1 keeps module flow non-negative (#1191) [fast][core][mapeq]")
{
  InfomapWrapper im(defaultFlags("--regularized --markov-time 2"));
  im.addLink(1, 2);
  CHECK_NOTHROW(im.run());
}

TEST_CASE("--regularized with --variable-markov-time keeps module flow non-negative (#1191) [fast][core][mapeq]")
{
  InfomapWrapper im(defaultFlags("--directed --regularized --variable-markov-time"));
  im.readInputData(repoPath("examples/networks/modular_w.net"));
  CHECK_NOTHROW(im.run());
}

TEST_CASE("--regularized with --markov-time below 1: one module costs the one-level codelength (#1231) [fast][core][mapeq]")
{
  for (const char* flags : { "", "--directed" }) {
    CAPTURE(flags);
    InfomapWrapper im(defaultFlags(std::string(flags) + " --regularized --markov-time 0.5 --no-infomap --cluster-data " + clusterFixturePath("twotriangles_single_module.clu")));
    im.readInputData(repoPath("examples/networks/twotriangles.net"));
    im.run();
    REQUIRE(im.numTopModules() == 1);
    checkApproxCodelength(im.codelength(), im.getOneLevelCodelength());
  }
}

// The recorded-teleportation enter and exit terms assumed the directed model's
// teleporting flow. Under undirdir, outdirdir, rawdir and precomputed flow they came on
// top of link flow that already sums to 1, so the leaves exited at a higher rate than
// they were entered. On a single link a release run reported codelength 2 against a
// one-level codelength of 0. Undirected flow kept them out of the leaves, but the module
// terms still came back when the best of several trials was restored. None of these
// models teleport, so the option now has no effect on them: the run equals one without
// it, over one trial and over several (#1188).
namespace {

template <typename AddInput>
void checkOptionHasNoEffect(const std::string& option, const std::string& flags, AddInput addInput)
{
  for (const char* trials : { "--num-trials 1", "--num-trials 2" }) {
    INFO(option << " " << flags << " " << trials);
    InfomapWrapper recorded(defaultFlags(flags + " " + trials + " " + option));
    addInput(recorded);
    checkLeafFlowBalances(recorded);
    InfomapWrapper unrecorded(defaultFlags(flags + " " + trials));
    addInput(unrecorded);
    CHECK_NOTHROW(unrecorded.run());
    CHECK(recorded.codelength() == unrecorded.codelength());
    CHECK(recorded.getOneLevelCodelength() == unrecorded.getOneLevelCodelength());
    std::vector<std::pair<double, double>> recordedModules;
    std::vector<std::pair<double, double>> unrecordedModules;
    for (const InfoNode& node : recorded.root().postOrder())
      recordedModules.emplace_back(node.data.enterFlow, node.data.exitFlow);
    for (const InfoNode& node : unrecorded.root().postOrder())
      unrecordedModules.emplace_back(node.data.enterFlow, node.data.exitFlow);
    CHECK(recordedModules == unrecordedModules);
  }
}

} // namespace

TEST_CASE("--recorded-teleportation has no effect under undirdir, outdirdir and rawdir (#1188) [fast][core][mapeq]")
{
  for (const char* model : { "undirdir", "outdirdir", "rawdir" }) {
    checkOptionHasNoEffect("--recorded-teleportation", std::string("--flow-model ") + model, [](InfomapWrapper& im) { im.addLink(1, 2); });
    checkOptionHasNoEffect("--recorded-teleportation", std::string("--flow-model ") + model, [](InfomapWrapper& im) { im.readInputData(repoPath("examples/networks/ninetriangles.net")); });
  }
}

TEST_CASE("--recorded-teleportation has no effect under precomputed flow (#1188) [fast][core][mapeq]")
{
  checkOptionHasNoEffect("--recorded-teleportation", "--flow-model precomputed", [](InfomapWrapper& im) { im.readInputData(networkFixturePath("twotriangles_flow.net")); });
}

// The columnar engine has terms of its own for recorded teleportation. Whether the walk teleports at all
// is for the flow calculator to tell, and not for the flag: every node has a teleport flow with all flow
// models, so the engine would charge for steps that these walks do not take.
TEST_CASE("--columnar: --recorded-teleportation and --regularized have no effect where the walk does not teleport (#1194, #1196) [fast][core][mapeq]")
{
  checkOptionHasNoEffect("--recorded-teleportation", "--columnar --flow-model undirected", [](InfomapWrapper& im) { im.readInputData(repoPath("examples/networks/modular_w.net")); });
  for (const char* model : { "undirdir", "outdirdir", "rawdir" }) {
    for (const char* option : { "--recorded-teleportation", "--regularized" })
      checkOptionHasNoEffect(option, std::string("--columnar --flow-model ") + model, [](InfomapWrapper& im) { im.readInputData(repoPath("examples/networks/modular_wd.net")); });
  }
}

TEST_CASE("--recorded-teleportation has no effect under undirected flow, over several trials (#1188) [fast][core][mapeq]")
{
  checkOptionHasNoEffect("--recorded-teleportation", "--flow-model undirected", [](InfomapWrapper& im) { im.readInputData(repoPath("examples/networks/ninetriangles.net")); });
}

// undirdir, outdirdir, rawdir and precomputed flow ignored --regularized and left every teleport
// weight at 0, but the run still took the regularized path: the leaves' enter and exit flow came
// from the node flow, not from the links, and teleportation left every module without entering
// any. The search priced a module from its leaves' own flow, while a restored tree (initTree, for
// the super-level fallback, the best of several trials, or cluster data) and the reference
// codelength priced it from the links. A release run could then report a worse tree than the
// recursive search found: on the network below with --seed 1 (libc++), 3.73 bits against 2.00
// for the super-level tree it restored. These models now ignore --regularized altogether, so the
// run equals one without it (#1189).
namespace {

void addRegularizedFindingLinks(InfomapWrapper& im)
{
  for (const auto& link : std::vector<std::pair<unsigned int, unsigned int>> { { 0, 2 }, { 1, 3 }, { 2, 3 }, { 4, 5 }, { 5, 6 }, { 7, 9 }, { 3, 7 } })
    im.addLink(link.first, link.second);
  im.addLink(5, 1, 0.8);
}

// The tree the search found, rebuilt through initTree as a restore does, is priced as the
// search priced it.
void checkRestoredTreeKeepsCodelength(const std::string& network, const std::string& flags)
{
  CAPTURE(flags);
  InfomapWrapper im(defaultFlags(flags));
  im.readInputData(repoPath(network));
  im.run();
  REQUIRE(im.numLevels() > 2);
  const double searched = im.getHierarchicalCodelength();
  NodePaths tree;
  for (auto it(im.iterLeafNodes()); !it.isEnd(); ++it)
    tree.push_back({ it->stateId, it.path() });
  im.m_search.initTree(tree);
  checkApproxCodelength(im.getHierarchicalCodelength(), searched);
}

} // namespace

TEST_CASE("--regularized has no effect under undirdir, outdirdir, rawdir and precomputed (#1189) [fast][core][mapeq]")
{
  for (const char* model : { "undirdir", "outdirdir", "rawdir" }) {
    checkOptionHasNoEffect("--regularized", std::string("--flow-model ") + model, addRegularizedFindingLinks);
    checkOptionHasNoEffect("--regularized", std::string("--flow-model ") + model, [](InfomapWrapper& im) { im.readInputData(repoPath("examples/networks/ninetriangles.net")); });
  }
  checkOptionHasNoEffect("--regularized", "--flow-model precomputed", [](InfomapWrapper& im) { im.readInputData(networkFixturePath("twotriangles_flow.net")); });
}

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
// On multilayer input the prior sets the links between layers under these models too, but the walk
// does not teleport. The nodes' teleportation was still charged as exit flow, with no enter flow to
// match, so the modules of the directed intra-layer triangles below exited with 1.15 in all.
TEST_CASE("--regularized under outdirdir and rawdir balances node flow on multilayer input [fast][core][mapeq][regularized]")
{
  for (const char* model : { "outdirdir", "rawdir" }) {
    CAPTURE(model);
    InfomapWrapper im(defaultFlags(std::string("--no-infomap --regularized --flow-model ") + model));
    for (unsigned int layer : { 1, 2 }) {
      im.addMultilayerIntraLink(layer, 1, 2, 1.0);
      im.addMultilayerIntraLink(layer, 2, 3, 1.0);
      im.addMultilayerIntraLink(layer, 3, 1, 1.0);
    }
    im.run();
    double enterFlow = 0.0;
    double exitFlow = 0.0;
    for (auto it(im.iterLeafNodes()); !it.isEnd(); ++it) {
      enterFlow += it->data.enterFlow;
      exitFlow += it->data.exitFlow;
    }
    CHECK(enterFlow > 0.0);
    CHECK(exitFlow == doctest::Approx(enterFlow));
  }
}
#endif

// Which seeds take the restore path differs between standard libraries, so sweep them.
TEST_CASE("--regularized under outdirdir balances module flow in the finished tree (#1189) [fast][core][mapeq]")
{
  const auto moduleFlowBalances = [](InfomapWrapper& im) {
    try {
      im.run();
    } catch (const InfomapError&) {
      return false; // the invariants, in builds that have them
    }
    for (const InfoNode& node : im.root().modules()) {
      if (node.isRoot())
        continue;
      double sumEnter = 0.0;
      double sumExit = 0.0;
      for (const InfoNode& child : node) {
        sumEnter += child.data.enterFlow;
        sumExit += child.data.exitFlow;
      }
      if (std::abs((sumExit - node.data.exitFlow) - (sumEnter - node.data.enterFlow)) > 1e-9)
        return false;
    }
    return true;
  };

  unsigned int numUnbalanced = 0;
  for (unsigned int seed = 1; seed <= 100; ++seed) {
    InfomapWrapper im(defaultFlags("--flow-model outdirdir --regularized --core-loop-limit 1 --seed " + std::to_string(seed)));
    addRegularizedFindingLinks(im);
    if (!moduleFlowBalances(im))
      ++numUnbalanced;
  }
  CHECK(numUnbalanced == 0);
}

TEST_CASE("--regularized under outdirdir: a restored tree keeps the search's codelength (#1189) [fast][core][mapeq]")
{
  checkRestoredTreeKeepsCodelength("examples/networks/ninetriangles.net", "--flow-model outdirdir --regularized --seed 3");
}

// --regularized with --use-node-weights-as-flow had the same mismatch: the leaves' enter and
// exit flow came from the node weights, while a restored tree is priced from the links. The
// leaves' enter and exit flow now come from the links too (#1189).
TEST_CASE("--regularized with --use-node-weights-as-flow: a restored tree keeps the search's codelength (#1189) [fast][core][mapeq]")
{
  checkRestoredTreeKeepsCodelength("examples/networks/ninetriangles.net", "--regularized --regularization-strength 0.01 --use-node-weights-as-flow --seed 1");
}

// --variable-markov-time scales each link by the log of the largest effective degree, node
// flow times the number of link ends, over the local one. With the walk's own flow that degree
// is at least 1, but with --use-node-weights-as-flow, or the teleportation flow under
// --regularized, an isolated node takes flow from the linked ones and can put it below 1.
// The links were then scaled by a negative Markov time: refused with negative enter flow, or
// under --regularized not refused at all (#1191).
TEST_CASE("--variable-markov-time keeps link flow non-negative with flow on isolated nodes (#1191) [fast][core][mapeq]")
{
  for (const char* flags : { "--use-node-weights-as-flow", "--directed --use-node-weights-as-flow", "--regularized", "--directed --regularized" }) {
    INFO(flags);
    InfomapWrapper im(defaultFlags(std::string(flags) + " --variable-markov-time"));
    im.addNode(3);
    im.addLink(1, 2);
    CHECK_NOTHROW(im.run());
    for (auto* node : im.leafNodes())
      for (const auto& edge : node->outEdges())
        CHECK(edge.flow() >= 0.0);
  }
}

// Each link's Markov time is the largest local scale over its own, and the local scales are
// floored at --variable-markov-min-scale (an effective degree of 2 by default). With no node
// above that floor every node is at it, so every link keeps Markov time 1 and the run is the one
// without --variable-markov-time. The largest scale was not floored: two disjoint links had
// every link scaled to 0 and reported 0 bits, and node weights as flow left a walk without
// link steps (#1191).
TEST_CASE("--variable-markov-time changes nothing when no node has effective degree 2 (#1191) [fast][core][mapeq]")
{
  for (const char* flags : { "", "--directed", "--use-node-weights-as-flow", "--directed --use-node-weights-as-flow" }) {
    INFO(flags);
    const auto run = [&](const std::string& extraFlags) {
      InfomapWrapper im(defaultFlags(std::string(flags) + extraFlags));
      im.addNode(5);
      im.addLink(1, 2);
      im.addLink(3, 4);
      im.run();
      for (auto* node : im.leafNodes())
        for (const auto& edge : node->outEdges())
          CHECK(edge.flow() > 0.0);
      return im.codelength();
    };
    CHECK(run(" --variable-markov-time") == doctest::Approx(run("")).epsilon(1e-12));
  }
}

// The relax-to-self relay in the flow calculation treated any link between two states of
// one physical node as a layer switch and relayed its flow onward, on state networks
// too. Under --regularized that extra link flow left a module with negative enter flow.
// The option is for multilayer input, so a state network now runs as without it (#1191).
TEST_CASE("--multilayer-relax-to-self has no effect on state networks (#1191) [fast][core][mapeq]")
{
  const auto addInput = [](InfomapWrapper& im) {
    im.addStateNode(1, 1);
    im.addStateNode(2, 2);
    im.addStateNode(3, 3);
    im.addStateNode(4, 2);
    im.addLink(2, 3, 1.0);
    im.addLink(4, 2, 0.2);
  };
  for (const char* flags : { "", "--directed", "--regularized", "--directed --regularized" }) {
    INFO(flags);
    InfomapWrapper relaxed(defaultFlags(std::string(flags) + " --multilayer-relax-to-self"));
    addInput(relaxed);
    CHECK_NOTHROW(relaxed.run());
    InfomapWrapper plain(defaultFlags(flags));
    addInput(plain);
    CHECK_NOTHROW(plain.run());
    CHECK(relaxed.codelength() == plain.codelength());
    std::vector<std::pair<double, double>> relaxedModules;
    std::vector<std::pair<double, double>> plainModules;
    for (const InfoNode& node : relaxed.root().postOrder())
      relaxedModules.emplace_back(node.data.enterFlow, node.data.exitFlow);
    for (const InfoNode& node : plain.root().postOrder())
      plainModules.emplace_back(node.data.enterFlow, node.data.exitFlow);
    CHECK(relaxedModules == plainModules);
  }
}

// The option sets how the expansion links the layers. *Multilayer input is not expanded: its links
// between the layers were followed onward in the same step, and the flow was lost at a node with no
// out-links within its layer, so that the node flow summed to 0.91 here.
TEST_CASE("--multilayer-relax-to-self has no effect on links that are given between the layers [fast][core][mapeq]")
{
  const auto addInput = [](InfomapWrapper& im) {
    im.addMultilayerLink(1, 1, 1, 2);
    im.addMultilayerLink(1, 2, 1, 3);
    im.addMultilayerLink(1, 3, 1, 1);
    im.addMultilayerLink(1, 3, 2, 3);
    im.addMultilayerLink(2, 4, 2, 5);
    im.addMultilayerLink(2, 5, 2, 4);
    im.addMultilayerLink(1, 1, 2, 4);
  };
  for (const char* flags : { "", "--directed", "--directed --recorded-teleportation" }) {
    INFO(flags);
    InfomapWrapper relaxed(defaultFlags(std::string(flags) + " --multilayer-relax-to-self"));
    addInput(relaxed);
    relaxed.run();
    InfomapWrapper plain(defaultFlags(flags));
    addInput(plain);
    plain.run();
    CHECK(relaxed.codelength() == plain.codelength());
    CHECK(relaxed.root().data.flow == doctest::Approx(1.0));
  }
}

// Only the *Bipartite section was checked for links that cross the start id, so a
// *Links section or the API could still link feature nodes to each other. Directed
// PageRank with --bipartite-teleportation then diverged to a total node flow of 1.7e27,
// and the other flow models silently uncoded primary nodes. Such links are now refused
// as input on every path (#1190).
namespace {

void checkRefusesLinkInsideBipartiteSide(InfomapWrapper& im, const std::string& link)
{
  try {
    im.run();
    FAIL("expected a bipartite link inside one side to be refused");
  } catch (const infomap::InfomapError& e) {
    CHECK(e.code() == infomap::ExitCode::InputError);
    const std::string message(e.what());
    INFO(message);
    CHECK(message.find("Link " + link + " does not cross bipartite start id") != std::string::npos);
  }
}

} // namespace

TEST_CASE("Bipartite input refuses links inside one side (#1190) [fast][core][mapeq]")
{
  for (const char* flags : { "", "--directed", "--directed --bipartite-teleportation -N 1 --seed 1" }) {
    INFO(flags);
    InfomapWrapper im(defaultFlags(flags));
    im.setBipartiteStartId(4);
    im.addLink(2, 4, 1.0);
    im.addLink(4, 6, 3.0);
    im.addLink(6, 7, 8.0);
    im.addLink(6, 8, 5.0);
    im.addLink(8, 10, 2.0);
    im.addLink(7, 11, 3.0);
    im.addLink(10, 33, 1.0);
    im.addLink(33, 35, 1.0);
    im.addLink(35, 36, 1.0);
    im.addLink(36, 10, 0.5);
    checkRefusesLinkInsideBipartiteSide(im, "4 -> 6");
  }
  // Links added before the start id is set are checked too.
  InfomapWrapper late(defaultFlags());
  late.addLink(1, 3);
  late.addLink(1, 2);
  late.setBipartiteStartId(3);
  checkRefusesLinkInsideBipartiteSide(late, "1 -> 2");
  // A *Links section after the *Bipartite section.
  InfomapWrapper file(defaultFlags("--directed --bipartite-teleportation"));
  file.readInputData(networkFixturePath("bipartite_link_inside_side.net"));
  checkRefusesLinkInsideBipartiteSide(file, "3 -> 4");
}

// On bipartite input the feature nodes are not coded, and their teleport weights were set to 0
// without renormalising the others: they summed to 0.6 on this network. Part of the recorded
// teleportation then went nowhere, and the leaves exited at 0.795 but were entered at 0.735
// (#1175).
TEST_CASE("Bipartite input renormalises the teleport weights of the coded nodes (#1175) [fast][core][mapeq]")
{
  InfomapWrapper im(defaultFlags("--directed --recorded-teleportation --to-nodes"));
  im.readInputData(repoPath("examples/networks/bipartite.net"));
  checkLeafFlowBalances(im);
  double sumWeight = 0.0;
  for (const auto& node : im.flow().nodes)
    sumWeight += node.teleportWeight;
  CHECK(sumWeight == doctest::Approx(1.0));
}

// On bipartite input the feature nodes are not coded, so a module of them has no flow,
// yet the walker enters its children. The search priced that index codebook from its
// running terms, while calcCodelength returned 0 for any module without flow, so a
// sub-search kept 0.667 bits for a tree that priced to 0 (#1290).
TEST_CASE("A module without flow prices the entry of its children as the search does (#1290) [fast][core][mapeq]")
{
  InfoNode module;
  std::vector<InfoNode*> subModules;
  for (int i = 0; i < 2; ++i) {
    FlowData data;
    data.enterFlow = 1.0 / 3;
    auto* subModule = new InfoNode(data);
    subModule->addChild(infomap::NodePtr(new InfoNode()));
    module.addChild(infomap::NodePtr(subModule));
    subModules.push_back(subModule);
  }
  MapEquation<> objective;
  objective.initSubNetwork(module);
  std::vector<ModuleFlowData> moduleFlowData(subModules.size());
  objective.initPartition(subModules, moduleFlowData);
  // Two codewords used at a third each: plogp(2/3) - 2 plogp(1/3) = 2/3 bits.
  CHECK(objective.indexCodelength == doctest::Approx(2.0 / 3));
  CHECK(objective.calcCodelength(module) == doctest::Approx(2.0 / 3));
}

// --use-node-weights-as-flow replaces the node flow after the link flow is computed, and
// the regularized path took enter and exit flow from the node flow. Where a node's weight
// gave it less flow than its links carry, enter flow went negative, on the node itself or
// on the module that holds it (#1191).
TEST_CASE("--regularized with --use-node-weights-as-flow keeps flow non-negative (#1191) [fast][core][mapeq]")
{
  InfomapWrapper im(defaultFlags("--regularized --use-node-weights-as-flow"));
  // Unit node weights give each node a third of the flow; the links give node 7 a twentieth.
  im.addLink(36, 10, 0.5);
  im.addLink(7, 10, 0.05);
  CHECK_NOTHROW(im.run());
}

// Follow-ups (not reproduced here): #831 (two-level initPartition/consolidate
// reentrancy corrupting the recomputed codelength after a prior multi-level
// trial) and #837 (hierarchical super-step degrading a two-level memory
// partition via a wrong super-index consolidation value) are the same
// tracked-vs-recompute drift class but need dedicated multi-trial / hierarchical
// setups to isolate. Add targeted should_fail cases when those are pinned down.

} // namespace test
} // namespace infomap

