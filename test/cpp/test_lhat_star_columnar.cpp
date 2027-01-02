#include "Infomap.h"
#include "TestUtils.h"
#include "objective/columnar/NonRedundantTerms.h"
#include "config/Config.h"

#include <cmath>
#include <cstdio>
#include <map>
#include <string>

// The non-redundant map equation Lhat* of --non-redundant: the arithmetic and its values. What the flag
// can be combined with, and ragged trees and trees of state nodes, is in
// test_non_redundant_columnar.cpp.
//
// The closed form, with Z_a = p_a + q_a^ex, E_v = sum_{c in ch(v)} q_c^en and D_v = q_v^ex + E_v
// (q_root = 0 as the network is closed), and H(p) over the in-flow:
//
//   Lhat* = H(p)
//         + sum_{leaf a}     [ (p_a - q_a^en + q_a^ex) lg Z_a - q_a^ex lg q_a^ex
//                              + q_a^en lg p_a ]
//         + sum_{internal v} [ sum_{c in ch(v)} ( q_c^ex lg(D_v - q_c^en)
//                                                 - q_c^en lg q_c^en )
//                              - q_v^ex lg q_v^ex + q_v^en lg E_v ]
//
// The enter and exit flow of a module are equal when every step that the visit rates count is in one of
// them: with undirected flow, and with directed flow and recorded teleportation. The leaf term is
// then p_a lg Z_a + q_a lg(p_a/q_a). They differ with unrecorded teleportation (-d, outdirdir,
// undirdir), where the teleport steps are in the flow of the nodes but not in that of the links, and
// with rawdir, where the flow of a node is not balanced.
//
// The values are calculated in Python from the closed form, which has been checked against the
// transition matrix of the hierarchical model.
//
// Two properties are tested besides the arithmetic:
//  - One module gives H(p) with all flow models, as the terms of the module are zero. So this tests
//    directed flow and rawdir without another implementation to compare with.
//  - A level where each module has one child costs nothing. So the modules that are added to fit a
//    ragged tree to a stack cost nothing either.

namespace infomap {
namespace test {

namespace {

Config lhatConfig(const std::string& extraFlags)
{
  return Config("input.net --silent --no-file-output " + extraFlags, true);
}

double scoreFixedPartition(const std::string& network, const std::string& cluster, const std::string& flags)
{
  InfomapWrapper im(defaultFlags(flags + " --no-infomap --cluster-data " + clusterFixturePath(cluster)));
  im.readInputData(networkFixturePath(network));
  im.run();
  return im.codelength();
}

} // namespace

TEST_CASE("Lhat*/columnar: --non-redundant selects this objective and offers no other [fast][core][non-redundant]")
{
  const auto def = lhatConfig("--non-redundant");
  CHECK(def.nonRedundant);
  CHECK(def.columnarSearch);

  // There is no score selector: --non-redundant means this objective and nothing else.
  // Pinned so that reintroducing one is a deliberate act rather than a silent widening.
  CHECK_THROWS(lhatConfig("--non-redundant --non-redundant-score entropy"));
}

TEST_CASE("Lhat*/columnar: two-level Lhat* on a fixed partition, undirected [fast][core][non-redundant]")
{
  const double Lhat = scoreFixedPartition("twotriangles_flow.net", "twotriangles_two_modules.clu", "--non-redundant --two-level");
  CHECK(Lhat == doctest::Approx(1.999192930915).epsilon(1e-9));

  // The standard map equation on the same partition is a different number, so a golden
  // cannot pass by the dispatch falling through to the neighbouring objective.
  const double L = scoreFixedPartition("twotriangles_flow.net", "twotriangles_two_modules.clu", "--columnar --two-level");
  CHECK(L == doctest::Approx(2.114170945008).epsilon(1e-9));
  CHECK(Lhat < L);
}

TEST_CASE("Lhat*/columnar: singletons, where the enter and index books carry everything [fast][core][non-redundant]")
{
  const double Lhat = scoreFixedPartition("twotriangles_flow.net", "twotriangles_singletons.clu", "--non-redundant --two-level");
  CHECK(Lhat == doctest::Approx(3.151452828848).epsilon(1e-9));
}

TEST_CASE("Lhat*/columnar: one module is exactly the node entropy, under every flow model [fast][core][non-redundant]")
{
  // With one module q = 0, so the terms of the module are zero and Lhat* is H(p), as the standard map
  // equation is. That holds for all flow models, so this tests directed flow and rawdir too.
  for (const std::string& flow : { std::string(""), std::string(" --directed"), std::string(" --flow-model rawdir") }) {
    CAPTURE(flow);
    const double Lhat = scoreFixedPartition("twotriangles_flow.net", "twotriangles_single_module.clu", "--non-redundant --two-level" + flow);
    const double L = scoreFixedPartition("twotriangles_flow.net", "twotriangles_single_module.clu", "--columnar --two-level" + flow);
    CHECK(Lhat == doctest::Approx(L).epsilon(1e-12));
  }
  CHECK(scoreFixedPartition("twotriangles_flow.net", "twotriangles_single_module.clu", "--non-redundant --two-level")
        == doctest::Approx(2.470950594455).epsilon(1e-9));
}

TEST_CASE("Lhat*/columnar: a directed golden, from a flow this test knows by symmetry [fast][core][non-redundant]")
{
  // A directed cycle of six nodes in two halves. Every node has one link in and one out, so all have the
  // same PageRank and each link has 1/6 of the flow, whatever the teleportation is. So the value can be
  // calculated by hand for a directed network:
  //
  // p_i = 1/6, p_a = 1/2, q^en_a = q^ex_a = 1/6, Q = 1/3, so
  //   Lhat* = lg 6 + 2*[ (1/2) lg(1/2 + 1/6) - (1/6) lg(1/6) + (1/6) lg(1/2) ]
  //              + 2*[ (1/6) lg(1/3 - 1/6) - (1/6) lg(1/6) ]
  //         = 2.528320833574
  InfomapWrapper im(defaultFlags("--non-redundant --two-level --directed --no-infomap"));
  for (unsigned int i = 1; i <= 6; ++i)
    im.addLink(i, i % 6 + 1, 1.0);
  std::map<unsigned int, unsigned int> partition;
  for (unsigned int i = 1; i <= 6; ++i)
    partition[i] = i <= 3 ? 1 : 2;
  infomap::test::setInitialPartition(im, partition);
  im.run();
  CHECK(im.codelength() == doctest::Approx(2.528320833574).epsilon(1e-9));
}

TEST_CASE("Lhat*/columnar: rawdir, where qEnter and qExit genuinely differ [fast][core][non-redundant]")
{
  // The enter and exit flow of a module differ only when the visit rates count steps that are in neither
  // of them. The flow inside a module is moduleFlow - qExit seen from the inside, and moduleFlow - qEnter
  // from the outside. So undirected flow and recorded teleportation cannot tell the two rates apart, but
  // rawdir can, and so can unrecorded teleportation.
  //
  // That matters for how often the codebook of a module is used, which is (moduleFlow - qEnter) + qExit,
  // and not moduleFlow. The two are the same when qEnter == qExit.
  //
  // The value is calculated from the transition matrix, and not from the closed form of the engine. With
  // pi_ij = w_ij / sum(w) and p = the in-flow, T is p_j/Z_a within a module and
  // (qExit_a/Z_a)(qEnter_b/(Qen - qEnter_a))(p_j/p_b) between two, with rows that sum to 1, and the
  // value is -sum_ij pi_ij lg T_ij. So it finds an error in the closed form too.
  InfomapWrapper im(defaultFlags("--non-redundant --two-level --flow-model rawdir --no-infomap"));
  im.addLink(1, 2, 0.1);
  im.addLink(1, 3, 0.2);
  im.addLink(2, 3, 0.3);
  im.addLink(3, 4, 0.1);
  im.addLink(4, 5, 0.1);
  im.addLink(4, 6, 0.1);
  im.addLink(5, 6, 0.1);
  std::map<unsigned int, unsigned int> partition;
  for (unsigned int i = 1; i <= 6; ++i)
    partition[i] = i <= 3 ? 1 : 2;
  infomap::test::setInitialPartition(im, partition);
  im.run();
  CHECK(im.codelength() == doctest::Approx(1.404184397997).epsilon(1e-9));
}

TEST_CASE("Lhat*/columnar: hierarchical Lhat* on a multilevel fixed partition [fast][core][non-redundant]")
{
  // twotriangles_three_level.tree is the partition with two modules, with a level between where each module
  // has one child. It must have the same value: such a node has D_v - q_c == q_v and E_v == q_v, and its
  // two terms cancel.
  const double Lhat3 = scoreFixedPartition("twotriangles_flow.net", "twotriangles_three_level.tree", "--non-redundant");
  CHECK(Lhat3 == doctest::Approx(1.999192930915).epsilon(1e-9));
}

TEST_CASE("Lhat*/columnar: a ragged tree is scored under Lhat*, and the padding is free [fast][core][non-redundant]")
{
  const double ragged = scoreFixedPartition("twotriangles_flow.net", "twotriangles_ragged_branches.tree", "--non-redundant");
  const double padded = scoreFixedPartition("twotriangles_flow.net", "twotriangles_ragged_branches_padded.tree", "--non-redundant");
  CHECK(ragged == doctest::Approx(2.085466428681).epsilon(1e-9));
  CHECK(padded == doctest::Approx(ragged).epsilon(1e-12));

  // Not the value of the standard map equation for the same tree, which a fallback would give
  const double raggedL = scoreFixedPartition("twotriangles_flow.net", "twotriangles_ragged_branches.tree", "--columnar");
  CHECK(ragged != doctest::Approx(raggedL).epsilon(1e-9));
}

TEST_CASE("Lhat*/columnar: hierarchical search produces a sound, self-consistent Lhat* [fast][core][non-redundant]")
{
  InfomapWrapper hier(defaultFlags("--non-redundant --num-trials 5"));
  hier.readInputData(repoPath("examples/networks/ninetriangles.net"));
  hier.run();
  const double searched = hier.codelength();

  CHECK(std::isfinite(searched));
  CHECK(searched > 0.0);
  CHECK(hier.numLevels() >= 2);

  // Round-trip: re-scoring the written tree reproduces the search codelength, so the
  // number in the file header is the objective the search optimized. Relative path:
  // Windows has no /tmp.
  const std::string treePath = "infomap_lhat_columnar_roundtrip.tree";
  std::remove(treePath.c_str());
  hier.writeTree(treePath);

  InfomapWrapper rescored(defaultFlags("--non-redundant --no-infomap --cluster-data " + treePath));
  rescored.readInputData(repoPath("examples/networks/ninetriangles.net"));
  rescored.run();
  CHECK(rescored.codelength() == doctest::Approx(searched).epsilon(1e-9));
  std::remove(treePath.c_str());
}

TEST_CASE("Lhat*/columnar: the per-module decomposition is the reported total [fast][core][non-redundant]")
{
  // The codelengths of the modules in .json and .ftree sum to that of the run, also with this objective
  // (#1015). Checked in memory, as the file has rounded numbers.
  for (const std::string& flags : { std::string("--non-redundant --num-trials 5"),
                                    std::string("--non-redundant --two-level --num-trials 5"),
                                    std::string("--non-redundant -d --num-trials 5") }) {
    CAPTURE(flags);
    InfomapWrapper im(defaultFlags(flags));
    im.readInputData(repoPath("examples/networks/ninetriangles.net"));
    im.run();
    double stamped = 0.0;
    for (const auto& module : im.root().modules())
      stamped += module.codelength();
    CHECK(stamped == doctest::Approx(im.codelength()).epsilon(1e-9));
  }
}

TEST_CASE("Lhat*/columnar: the closed-form node terms are the arithmetic the scorer uses [fast][core][non-redundant]")
{
    // A pass-through node costs exactly 0: one child, so E == qEnter(self) and
  // D - qEnter(child) == qExit(self). Pinned directly on the kernels, because the
  // padding in ColumnarSearch::calcTreeCodelength() depends on it.
  const double qEn = 0.17, qEx = 0.23;
  const double E = qEn, D = qEx + qEn;
  CHECK(nonRedundantChild(qEn, qEx, D) + nonRedundantModule(qEn, qEx, E) == doctest::Approx(0.0).epsilon(1e-15));

  // A leaf module with no boundary is its own closed network: the within book names a
  // node out of p_a alone, so the term is -F + p lg p, i.e. H(p) rescaled.
  CHECK(nonRedundantLeafModule(1.0, 0.0, 0.0, -0.5) == doctest::Approx(0.5).epsilon(1e-15));

  // The terms with qEnter != qExit, which is the only case where the weight of the codebook of a module
  // shows. In the last two one of the rates is zero: there it matters the most, and it shows if the two
  // arguments are swapped. Calculated from the closed form.
  CHECK(nonRedundantLeafModule(0.50, 0.10, 0.12, 0.90) == doctest::Approx(-0.991555894595).epsilon(1e-11));
  CHECK(nonRedundantLeafModule(0.40, 0.17, 0.23, 0.75) == doctest::Approx(-0.793685184862).epsilon(1e-11));
  CHECK(nonRedundantLeafModule(0.25, 0.05, 0.00, 0.40) == doctest::Approx(-0.900000000000).epsilon(1e-11));
  CHECK(nonRedundantLeafModule(0.30, 0.00, 0.08, 0.55) == doctest::Approx(-0.788944401824).epsilon(1e-11));

  // The leaf term has the sum F with the factor -1, and nothing else has it. So MemCorrection can replace
  // the F of the state nodes with that of the physical nodes, and needs no rate for each module.
  const double a = nonRedundantLeafModule(0.4, 0.1, 0.12, -0.9);
  const double b = nonRedundantLeafModule(0.4, 0.1, 0.12, -0.4);
  CHECK(a - b == doctest::Approx(0.5).epsilon(1e-15));
}

} // namespace test
} // namespace infomap
