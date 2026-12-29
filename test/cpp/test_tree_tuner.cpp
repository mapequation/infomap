// Tests for the tuning of a finished tree, where nodes and modules can move between its branches.

#include "TestUtils.h"

#include <cstddef>
#include <cstdio>
#include <fstream>
#include <map>
#include <string>
#include <vector>

using infomap::InfomapWrapper;

namespace {

const unsigned int numBranches = 8;
const unsigned int numModulesInBranch = 10;
const unsigned int numNodesInModule = 5;
const unsigned int numModules = numBranches * numModulesInBranch;

unsigned int nodeOf(unsigned int module, unsigned int i) { return module * numNodesInModule + i % numNodesInModule + 1; }

// Cliques that are linked within branches of ten, and the branches in a ring
void addBranchLinks(infomap::InfomapBase& im)
{
  for (unsigned int module = 0; module < numModules; ++module) {
    for (unsigned int i = 0; i < numNodesInModule; ++i) {
      for (unsigned int j = i + 1; j < numNodesInModule; ++j)
        im.network().addLink(nodeOf(module, i), nodeOf(module, j), 1.0);
    }
    const unsigned int branch = module / numModulesInBranch;
    for (unsigned int other = module + 1; other < (branch + 1) * numModulesInBranch; ++other)
      im.network().addLink(nodeOf(module, other), nodeOf(other, module), 1.0);
    if (module % numModulesInBranch == 0)
      im.network().addLink(nodeOf(module, 0), nodeOf((module + numModulesInBranch) % numModules, 1), 1.0);
  }
}

// The tree of the branches, but with some nodes in another module
std::string writeBranchTree(const std::string& filename, const std::map<unsigned int, unsigned int>& moduleOfNode, const std::map<unsigned int, unsigned int>& branchOfModule)
{
  std::ofstream tree(filename);
  std::vector<unsigned int> numPlaced(numModules, 0);
  for (unsigned int node = 1; node <= numModules * numNodesInModule; ++node) {
    const auto moved = moduleOfNode.find(node);
    const unsigned int module = moved == moduleOfNode.end() ? (node - 1) / numNodesInModule : moved->second;
    const auto movedModule = branchOfModule.find(module);
    const unsigned int branch = movedModule == branchOfModule.end() ? module / numModulesInBranch : movedModule->second;
    tree << branch + 1 << ":" << module + 1 << ":" << ++numPlaced[module] << " 0 \"" << node << "\" " << node << "\n";
  }
  return filename;
}

double codelengthFromTree(const std::string& flags, const std::string& tree)
{
  InfomapWrapper im(infomap::test::defaultFlags(flags + " --cluster-data " + tree));
  addBranchLinks(im);
  im.run();
  infomap::test::checkRunSanity(im);
  std::remove(tree.c_str());
  return im.codelength();
}

} // namespace

TEST_CASE("A node in the wrong branch of a tree moves to its own [fast][core][partition][tree]")
{
  const double expected = codelengthFromTree("--no-infomap", writeBranchTree("tree_tuner_right.tree", { }, { }));
  // -F keeps the upper levels of the tree. The search only moved nodes within a branch.
  const auto tree = writeBranchTree("tree_tuner_node.tree", { { nodeOf(1, 0), 22 } }, { });
  infomap::test::checkApproxCodelength(codelengthFromTree("-F", tree), expected, 1e-9);
}

TEST_CASE("A module in the wrong branch of a tree moves to its own [fast][core][partition][tree]")
{
  const double expected = codelengthFromTree("--no-infomap", writeBranchTree("tree_tuner_right.tree", { }, { }));
  const auto tree = writeBranchTree("tree_tuner_module.tree", { }, { { 1, 3 } });
  infomap::test::checkApproxCodelength(codelengthFromTree("-F", tree), expected, 1e-9);
}

TEST_CASE("Tuning a tree gives the codelength that the tree has with any objective [fast][core][partition][tree]")
{
  std::vector<std::string> flags { "", "-N 3", "-F", "-d", "-d --recorded-teleportation", "-d --to-nodes", "--markov-time 0.6", "--entropy-corrected", "--preferred-number-of-modules 5", "--preferred-number-of-levels 4", "--regularized" };
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  flags.emplace_back("--lossy");
#endif
  const std::size_t numFlags = flags.size();
  for (std::size_t i = 0; i < numFlags; ++i)
    flags.push_back(flags[i] + " --columnar");
  for (const std::string network : { "unbalanced_hierarchy.net", "" }) {
    for (const std::string& flag : flags) {
      CAPTURE(network);
      CAPTURE(flag);
      if (network.empty() && flag.find("--lossy") == 0) // Does not support state nodes
        continue;
      const auto read = [&](InfomapWrapper& im) {
        if (network.empty())
          im.readInputData(infomap::test::repoPath("examples/networks/states.net"));
        else
          infomap::test::readNetworkFixture(im, network);
      };
      const std::string path = "tree_tuner_result.tree";
      double codelength = 0.0;
      {
        InfomapWrapper im(infomap::test::defaultFlags(flag));
        read(im);
        im.run();
        codelength = im.codelength();
        infomap::writeTree(im.result(), path, true);
      }
      InfomapWrapper reader(infomap::test::defaultFlags(flag + " --no-infomap --cluster-data " + path));
      read(reader);
      reader.run();
      std::remove(path.c_str());
      infomap::test::checkApproxCodelength(reader.codelength(), codelength, 1e-9);
    }
  }
}
