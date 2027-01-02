#include "TestUtils.h"
#include "objective/columnar/NonRedundantTerms.h"
#include "config/Config.h"

#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

// What --non-redundant can be combined with, and that a ragged tree, a tree with leaf nodes at the top and
// a tree of state nodes are scored with this objective, and not with the standard map equation instead.
// The arithmetic and its values are in test_lhat_star_columnar.cpp.
//
// The objective is not a correction that is added to the standard one: it has other enter, module and
// exit codebooks at every level. Only the columnar engine has it, so the flag implies --columnar.

namespace infomap {
namespace test {

namespace {

Config nonRedundantConfig(const std::string& extraFlags)
{
  return Config("input.net --silent --no-file-output " + extraFlags, true);
}

// The codelength of a partition of a network, both from fixtures, with the objective of the flags
double scoreFixedPartition(const std::string& network, const std::string& cluster, const std::string& flags)
{
  InfomapWrapper im(defaultFlags(flags + " --no-infomap --cluster-data " + clusterFixturePath(cluster)));
  im.readInputData(networkFixturePath(network));
  im.run();
  return im.codelength();
}

struct RingLink {
  unsigned int source;
  unsigned int target;
  double weight;
};

// k triangles in a ring: triangle i on nodes 3i+1, 3i+2, 3i+3, its last node
// linked on to the next triangle's first. k = 2 is the canonical two-module
// network; larger k gives the multi-module case.
std::vector<RingLink> ringOfTriangles(unsigned int k)
{
  std::vector<RingLink> links;
  for (unsigned int i = 0; i < k; ++i) {
    const unsigned int a = 3 * i + 1;
    links.push_back({ a, a + 1, 1.0 });
    links.push_back({ a + 1, a + 2, 1.0 });
    links.push_back({ a + 2, a, 1.0 });
    links.push_back({ a + 2, 3 * ((i + 1) % k) + 1, 1.0 });
  }
  return links;
}

// Score the partition of ringOfTriangles(k) with one module for each triangle, on the physical network
// (copies == 1) or on one with state nodes that is the same network: every physical node has `copies`
// state nodes, and the weight of every link is spread evenly over the copies x copies pairs of them.
//
// Each state node of u has 1/copies of the flow of u, and the same next step as u. So the walk on the
// state nodes is the walk on the physical network, and the partition keeps the state nodes of a
// physical node in one module. The codelength must then be the same with both objectives.
double scoreRingOfTriangles(unsigned int k, unsigned int copies, const std::string& flags)
{
  const unsigned int n = 3 * k;
  const auto links = ringOfTriangles(k);
  InfomapWrapper im(defaultFlags(flags + " --two-level --no-infomap"));
  std::map<unsigned int, unsigned int> partition;
  if (copies == 1) {
    for (const auto& link : links)
      im.addLink(link.source, link.target, link.weight);
    for (unsigned int u = 1; u <= n; ++u)
      partition[u] = (u - 1) / 3 + 1;
  } else {
    for (unsigned int u = 1; u <= n; ++u) {
      for (unsigned int c = 0; c < copies; ++c) {
        im.addStateNode(u + c * n, u);
        partition[u + c * n] = (u - 1) / 3 + 1;
      }
    }
    const double share = 1.0 / static_cast<double>(copies * copies);
    for (const auto& link : links) {
      for (unsigned int cs = 0; cs < copies; ++cs) {
        for (unsigned int ct = 0; ct < copies; ++ct)
          im.addLink(link.source + cs * n, link.target + ct * n, link.weight * share);
      }
    }
  }
  infomap::test::setInitialPartition(im, partition);
  im.run();
  return im.codelength();
}

} // namespace

TEST_CASE("NonRedundant/columnar: --non-redundant parses and implies --columnar [fast][core][non-redundant]")
{
  const auto conf = nonRedundantConfig("--non-redundant");
  CHECK(conf.nonRedundant);
  CHECK(conf.columnarSearch); // the non-redundant code runs on the columnar engine

  const auto directedConf = nonRedundantConfig("--non-redundant --directed");
  CHECK(directedConf.nonRedundant);
}

TEST_CASE("NonRedundant/columnar: no input is excluded and every objective but lossy composes [fast][core][non-redundant]")
{
  // The objective is about which codebooks a step uses, and not about the steps. So it can be combined with
  // higher-order dynamics and with the corrections.
  auto accepts = [](const std::string& flags) {
    const auto conf = nonRedundantConfig(flags);
    CHECK(conf.nonRedundant);
    CHECK(conf.columnarSearch);
  };
  accepts("--non-redundant --meta-data foo.txt");
  accepts("--non-redundant --entropy-corrected");
  accepts("--non-redundant --preferred-number-of-modules 5");
  accepts("--non-redundant --directed --regularized");
  accepts("--non-redundant --multilayer-relax-rate 0.15");
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // The exception is the lossy map equation: it takes off sum_leaf plogp(f) with the factor 1, which is what
  // the standard map equation charges for it, but not this one (#1011). In both orders of the flags.
  CHECK_THROWS_AS(nonRedundantConfig("--non-redundant --lossy"), std::runtime_error);
  CHECK_THROWS_AS(nonRedundantConfig("--lossy --non-redundant"), std::runtime_error);
#endif
}

TEST_CASE("NonRedundant/columnar: higher-order input runs under --non-redundant [fast][core][non-redundant]")
{
  // That a network has state nodes is known when it has been read, and not from the flags, so this has to
  // run. Both of these have the codebook of physical nodes (MemCorrection).
  for (const char* net : { "states_flow.net", "multilayer.net" }) {
    InfomapWrapper im(defaultFlags("--non-redundant --num-trials 1"));
    im.readInputData(networkFixturePath(net));
    im.run();
    CHECK(std::isfinite(im.codelength()));
    CHECK(im.codelength() > 0.0);
  }
}

TEST_CASE("NonRedundant/columnar: an ADDITIVE correction adds the same term under --non-redundant as under L [fast][core][non-redundant]")
{
  // A correction that adds a term of its own adds the same with both objectives. The metadata term is
  // metaDataRate * sum_m F_m*H_m: a codebook that is used each time a node is visited, however the node
  // itself is coded. The entropy bias and the preferred number of modules only count, so they are the
  // same too.
  //
  // MemCorrection is not like that. It replaces the sum plogp(flow) over state nodes with one over
  // physical nodes in the term of the objective itself, so it depends on the factor there (#1009). The
  // test below is about that one.
  const std::string net = "twotriangles_flow.net";
  const std::string clu = "twotriangles_two_modules.clu";
  const std::string meta = " --meta-data " + fixturePath("meta/twotriangles.meta");

  const double L = scoreFixedPartition(net, clu, "--columnar --two-level");
  const double Lmeta = scoreFixedPartition(net, clu, "--columnar --two-level" + meta);
  const double Lhat = scoreFixedPartition(net, clu, "--non-redundant --two-level");
  const double LhatMeta = scoreFixedPartition(net, clu, "--non-redundant --two-level" + meta);

  CHECK(Lmeta != doctest::Approx(L)); // the correction has to bite for this to mean anything
  CHECK(LhatMeta - Lhat == doctest::Approx(Lmeta - L).epsilon(1e-9));
  // ... and adding a correction must not perturb the base itself. Python's golden.
  CHECK(Lhat == doctest::Approx(1.999192930915).epsilon(1e-9));
}

TEST_CASE("NonRedundant/columnar: Lhat* is invariant under exactly lumpable state duplication [fast][core][non-redundant]")
{
  // State nodes that the walker cannot tell apart, all in the same module, describe the same process as
  // their physical node. So the codelength must be the same (#1009). MemCorrection replaces the sum
  // plogp(flow) over state nodes with one over physical nodes, with the factor 1, and this holds only if
  // the objective has that sum with the factor 1 too. Lhat* has: the sum is only in H(p).
  //
  // rawdir is there since the enter and exit flow of a module are equal in the other two.
  for (const std::string& flow : { std::string(""), std::string(" --directed"), std::string(" --flow-model rawdir") }) {
    for (unsigned int k : { 2u, 5u }) { // two modules, then multi-module
      CAPTURE(flow);
      CAPTURE(k);
      // If this fails it is the state network that is wrong, and not the objective
      const double L = scoreRingOfTriangles(k, 1, "--columnar" + flow);
      const double Ldup = scoreRingOfTriangles(k, 2, "--columnar" + flow);
      CHECK(Ldup == doctest::Approx(L).epsilon(1e-12));

      const double Lhat = scoreRingOfTriangles(k, 1, "--non-redundant" + flow);
      const double LhatDup = scoreRingOfTriangles(k, 2, "--non-redundant" + flow);
      CHECK(LhatDup == doctest::Approx(Lhat).epsilon(1e-12));
      CHECK(Lhat < L); // the cheaper description of the same partition
    }
  }

  // Goldens on the physical arm, so the pair cannot pass by both sides moving together.
  // Computed in Python from the closed form, not read back out of the engine.
  CHECK(scoreRingOfTriangles(2, 1, "--non-redundant") == doctest::Approx(2.383206219346).epsilon(1e-9));
  CHECK(scoreRingOfTriangles(5, 1, "--non-redundant") == doctest::Approx(2.883206219346).epsilon(1e-9));
}

TEST_CASE("NonRedundant/columnar: a ragged tree is scored under Lhat*, not the base map equation [fast][core][non-redundant]")
{
  // A tree with leaf nodes at different depths does not fit a stack. It is made to fit by adding modules
  // with one child, which cost nothing here. So the value is that of the fixture where they are written
  // out, and not that of the standard map equation. The value is calculated in Python from the closed
  // form.
  const double ragged = scoreFixedPartition("twotriangles_flow.net", "twotriangles_ragged_branches.tree", "--non-redundant");
  const double padded = scoreFixedPartition("twotriangles_flow.net", "twotriangles_ragged_branches_padded.tree", "--non-redundant");
  const double raggedL = scoreFixedPartition("twotriangles_flow.net", "twotriangles_ragged_branches.tree", "");

  CHECK(ragged == doctest::Approx(padded).epsilon(1e-12));
  CHECK(ragged == doctest::Approx(2.085466428681).epsilon(1e-9));
  CHECK(ragged < raggedL); // it was bit-equal to raggedL (2.614170945) before
  CHECK(raggedL == doctest::Approx(2.614170945).epsilon(1e-9)); // the base value must not move
}

TEST_CASE("NonRedundant/columnar: a ragged STATE tree is scored under Lhat* [fast][core][non-redundant]")
{
  // The same with state nodes, where MemCorrection changes the term of the lowest modules.
  //
  // There is no value from the closed form, as that would take the flow model of state networks in Python
  // too. So this tests that the two trees have the same value, that it is not the one of the standard map
  // equation, and that the latter is as it was. The arithmetic with physical nodes is tested above.
  const double ragged = scoreFixedPartition("states.net", "states_ragged_branches.tree", "--non-redundant");
  const double padded = scoreFixedPartition("states.net", "states_ragged_branches_padded.tree", "--non-redundant");
  const double raggedL = scoreFixedPartition("states.net", "states_ragged_branches.tree", "");

  CHECK(ragged == doctest::Approx(padded).epsilon(1e-12));
  CHECK(ragged != doctest::Approx(raggedL).epsilon(1e-9));
  CHECK(raggedL == doctest::Approx(4.251629167).epsilon(1e-9));
}

TEST_CASE("NonRedundant/columnar: Lhat* is invariant under a pass-through level, the base map equation is not [fast][core][non-redundant]")
{
  // A level where each module has one child costs nothing with Lhat* (for such a node
  // D_v - qEnter_child == qExit_self and E_v == qEnter_self, so its two terms cancel), but it does with the
  // standard map equation. So what the added modules cost has to be taken off there.
  const double raggedL = scoreFixedPartition("twotriangles_flow.net", "twotriangles_ragged_branches.tree", "");
  const double paddedL = scoreFixedPartition("twotriangles_flow.net", "twotriangles_ragged_branches_padded.tree", "");
  CHECK(paddedL > raggedL + 1e-6);

  const double ragged = scoreFixedPartition("twotriangles_flow.net", "twotriangles_ragged_branches.tree", "--non-redundant");
  const double padded = scoreFixedPartition("twotriangles_flow.net", "twotriangles_ragged_branches_padded.tree", "--non-redundant");
  CHECK(ragged == doctest::Approx(padded).epsilon(1e-12));
}

TEST_CASE("NonRedundant/columnar: the ragged padding does not leak into the entropy bias [fast][core][non-redundant]")
{
  // --entropy-corrected is the one correction that counts NODES, so the phantom levels
  // the padding inserts would inflate it. The evaluation takes their charge back off
  // the total; this pins that it takes off exactly one node's worth (the ragged tree
  // needs one pass-through, above module 1).
  //
  // The per-node bias is derived from the fixture rather than hard-coded: the
  // single-module partition has 6 leaves + 1 module = 7 non-root nodes, and two of
  // those codebook slots carry no free parameter -- the root's index codebook holds
  // one codeword, and the module holds all the flow so it has no exit codeword -- so
  // the gap the flag opens there is 5 times the per-node term.
  const double oneModule = scoreFixedPartition("twotriangles_flow.net", "twotriangles_single_module.clu", "--non-redundant --two-level");
  const double oneModuleBiased = scoreFixedPartition("twotriangles_flow.net", "twotriangles_single_module.clu", "--non-redundant --two-level --entropy-corrected");
  const double biasPerNode = (oneModuleBiased - oneModule) / 5.0;
  CHECK(biasPerNode > 0.0);

  const double raggedBiased = scoreFixedPartition("twotriangles_flow.net", "twotriangles_ragged_branches.tree", "--non-redundant --entropy-corrected");
  const double paddedBiased = scoreFixedPartition("twotriangles_flow.net", "twotriangles_ragged_branches_padded.tree", "--non-redundant --entropy-corrected");
  CHECK(raggedBiased == doctest::Approx(paddedBiased - biasPerNode).epsilon(1e-9));
}

TEST_CASE("NonRedundant/columnar: a BARE top-level leaf is scored under Lhat* too [fast][core][non-redundant]")
{
  // A leaf node directly under the root (`2 0.15 "A" 1`) next to deeper paths. It is read as `2:1` (#1067), so
  // node A is alone in top module 2, one level above the others.
  //
  // The three fixtures are three ways to write the same partition: with the leaf node under the root, with
  // its module written out, and with one more module with one child. So they have the same value. It is
  // calculated in Python from the closed form.
  const double bare = scoreFixedPartition("twotriangles_flow.net", "twotriangles_top_level_leaf.tree", "--non-redundant");
  const double module_ = scoreFixedPartition("twotriangles_flow.net", "twotriangles_top_level_leaf_module.tree", "--non-redundant");
  const double rect = scoreFixedPartition("twotriangles_flow.net", "twotriangles_top_level_leaf_rect.tree", "--non-redundant");

  CHECK(bare == doctest::Approx(module_).epsilon(1e-12));
  CHECK(bare == doctest::Approx(rect).epsilon(1e-12));
  CHECK(bare == doctest::Approx(2.146110286012).epsilon(1e-9));

  // The standard map equation charges for each level. The first two are the same tree when it has been
  // read, so they have the same value, which is also that of the tree engine (see test_partition.cpp).
  const double bareL = scoreFixedPartition("twotriangles_flow.net", "twotriangles_top_level_leaf.tree", "");
  const double moduleL = scoreFixedPartition("twotriangles_flow.net", "twotriangles_top_level_leaf_module.tree", "");
  CHECK(moduleL == doctest::Approx(3.014170945).epsilon(1e-9));
  CHECK(bareL == doctest::Approx(moduleL).epsilon(1e-12));
  CHECK(bare < bareL - 1e-6); // it was bit-equal to bareL before

  // --entropy-corrected counts nodes, so the pass-through the padding stacks above A's
  // module is discounted -- but A's own module is not phantom and is counted.
  const double bareBiased = scoreFixedPartition("twotriangles_flow.net", "twotriangles_top_level_leaf.tree", "--non-redundant --entropy-corrected");
  const double moduleBiased = scoreFixedPartition("twotriangles_flow.net", "twotriangles_top_level_leaf_module.tree", "--non-redundant --entropy-corrected");
  const double rectBiased = scoreFixedPartition("twotriangles_flow.net", "twotriangles_top_level_leaf_rect.tree", "--non-redundant --entropy-corrected");
  CHECK(bareBiased == doctest::Approx(moduleBiased).epsilon(1e-9));
  CHECK(rectBiased > bareBiased + 1e-9); // the hand-written pass-through is a real node
}

TEST_CASE("NonRedundant/columnar: an all-top-level tree never becomes ragged in the first place [fast][core][non-redundant]")
{
  // Every leaf node is directly under the root here. That is read as a partition with one module for each
  // node, so the tree has two levels and fits a stack as it is. So it has the same value as that partition
  // in a .clu file, and one below that of the standard map equation. It is calculated in Python from the
  // closed form.
  const double flatTree = scoreFixedPartition("twotriangles_flow.net", "twotriangles_all_top_level.tree", "--non-redundant");
  const double clu = scoreFixedPartition("twotriangles_flow.net", "twotriangles_singletons.clu", "--non-redundant");
  CHECK(flatTree == doctest::Approx(clu).epsilon(1e-12));
  CHECK(flatTree == doctest::Approx(3.151452828848).epsilon(1e-9));

  const double flatTreeL = scoreFixedPartition("twotriangles_flow.net", "twotriangles_all_top_level.tree", "");
  CHECK(flatTree < flatTreeL - 1e-6);
}

TEST_CASE("Columnar: the preferred-modules penalty survives the fallback to the tree engine [fast][core][non-redundant]")
{
  // A ragged tree with the standard map equation still has to pay for the preferred number of modules. That
  // counts the top modules in both engines (#1068), so it is two for this fixture, and not its three
  // lowest modules. With --columnar, as this is about that engine.
  const double ragged = scoreFixedPartition("twotriangles_flow.net", "twotriangles_ragged_branches.tree", "--columnar");
  // The ragged fixture has two top modules, 1 and 2 (and three leaf modules: 1, 2:1
  // and 2:2).
  for (unsigned int preferred = 1; preferred <= 6; ++preferred) {
    const double biased = scoreFixedPartition("twotriangles_flow.net",
                                              "twotriangles_ragged_branches.tree",
                                              "--columnar --preferred-number-of-modules " + std::to_string(preferred));
    const double expectedPenalty = std::abs(2.0 - static_cast<double>(preferred));
    CHECK(biased == doctest::Approx(ragged + expectedPenalty).epsilon(1e-9));
  }
}

} // namespace test
} // namespace infomap
