#include "vendor/doctest.h"

#include "core/EdgeScratch.h"
#include "core/FlowData.h"
#include "core/InfoEdge.h"
#include "core/InfoNode.h"
#include "core/LeafData.h"
#include "core/LeafIds.h"
#include "core/ModuleTree.h"

#include <cstddef>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {

using infomap::InfoNode;
using infomap::ModuleTree;
using infomap::NodePtr;

// Four leaf nodes in a ring
void addRing(ModuleTree& tree)
{
  tree.reserveLeafNodes(4);
  for (unsigned int id = 0; id < 4; ++id)
    tree.addLeafNode(infomap::FlowData(0.25), id);
  infomap::InfoEdge* edge = tree.reserveLeafEdges({ 1, 1, 1, 1 }, { 1, 1, 1, 1 });
  for (unsigned int i = 0; i < 4; ++i) {
    *edge++ = { (i + 1) % 4, 0.25 }; // Out-edge
    *edge++ = { (i + 3) % 4, 0.25 }; // In-edge
  }
}

// The leaf nodes two by two in modules
void addModules(ModuleTree& tree)
{
  auto nodes = tree.root().takeChildren();
  for (std::size_t i = 0; i < nodes.size(); i += 2) {
    InfoNode& module = tree.root().addChild(tree.makeModule());
    module.addChild(std::move(nodes[i]));
    module.addChild(std::move(nodes[i + 1]));
  }
}

} // namespace

TEST_CASE("A ModuleTree owns its nodes and their edges [fast][core][tree][ownership]")
{
  // The address sanitizer sees a node or an edge that is destroyed twice, or not at all
  ModuleTree tree;
  CHECK(tree.numLeafNodes() == 0);
  CHECK_FALSE(tree.haveModules());

  addRing(tree);
  CHECK(tree.numLeafNodes() == 4);
  CHECK(tree.maxDepth() == 1);
  CHECK_FALSE(tree.haveModules());
  infomap::EdgeScratch scratch;
  for (InfoNode* leaf : tree.leafNodes()) {
    CHECK(leaf->inDegree() == 1);
    for (const auto& edge : tree.outEdges(*leaf, scratch))
      CHECK(tree.leafNodes()[edge.neighbour]->number == (leaf->number + 1) % 4);
  }

  addModules(tree);
  CHECK(tree.haveModules());
  CHECK(tree.numTopModules() == 2);
  CHECK(tree.maxDepth() == 2);

  // It can be used again
  tree.clear();
  CHECK(tree.numLeafNodes() == 0);
  CHECK(tree.root().isLeaf());
  addRing(tree);
  CHECK(tree.numTopModules() == 4);
}

TEST_CASE("Trees of the same network share the edges of their leaf nodes [fast][core][tree][ownership]")
{
  ModuleTree other;
  other.reserveLeafNodes(4);
  for (unsigned int id = 0; id < 4; ++id)
    other.addLeafNode(infomap::FlowData(0.25), id);
  {
    ModuleTree tree;
    CHECK_THROWS_AS(other.shareLeafEdges(tree), std::logic_error);
    addRing(tree);
    other.shareLeafEdges(tree);
    CHECK(other.leafNodes()[0]->outEdges().begin() == tree.leafNodes()[0]->outEdges().begin());
  }
  // They are there after the tree that made them, and cannot be changed
  for (InfoNode* leaf : other.leafNodes()) {
    CHECK(leaf->outEdges().begin()->neighbour == (leaf->number + 1) % 4);
    CHECK(leaf->inEdges().begin()->neighbour == (leaf->number + 3) % 4);
    CHECK_THROWS_AS(leaf->ownOutEdges(), std::logic_error);
    CHECK_THROWS_AS(leaf->ownInEdges(), std::logic_error);
  }
}

TEST_CASE("The leaf nodes of a ModuleTree outlive the modules they are in [fast][core][tree][ownership]")
{
  ModuleTree tree;
  addRing(tree);
  const auto leafs = tree.leafNodes();
  for (std::size_t i = 0; i < leafs.size(); ++i)
    CHECK(leafs[i] == leafs[0] + i);

  addModules(tree);
  tree.ensureExtras(*leafs[3]).metaData = { 5 };
  tree.root().deleteChildren();
  CHECK(tree.root().isLeaf());
  for (std::size_t i = 0; i < leafs.size(); ++i) {
    CHECK(leafs[i]->number == i);
    CHECK(leafs[i]->outEdges().begin()->neighbour == (i + 1) % 4);
  }
  CHECK(tree.extras(*leafs[3]).metaData == std::vector<int> { 5 });
}

TEST_CASE("A ModuleTree keeps what few networks need of its nodes, and only for them [fast][core][tree]")
{
  ModuleTree tree;
  addRing(tree);
  addModules(tree);
  const InfoNode& leaf = *tree.leafNodes()[2];
  InfoNode& module = *leaf.parent();
  CHECK(tree.extras(leaf).empty());
  CHECK(tree.flowOf(leaf).flow == 0.25);
  CHECK(tree.teleportFlow(leaf).teleportFlow == 0.0);

  // A module has its own
  tree.ensureExtras(*tree.leafNodes()[2]).metaData = { 7 };
  tree.ensureExtras(module).metaData = { 8 };
  module.ensureTeleport().teleportWeight = 0.75;
  std::vector<infomap::TeleportFlow> teleportFlow(4);
  teleportFlow[2].teleportFlow = 0.5;
  tree.leafData().setTeleportFlow(teleportFlow);
  CHECK(tree.extras(leaf).metaData == std::vector<int> { 7 });
  CHECK(tree.extras(*tree.leafNodes()[1]).empty());
  CHECK(tree.extras(module).metaData == std::vector<int> { 8 });
  CHECK(tree.teleportFlow(leaf).teleportFlow == 0.5);
  CHECK(tree.flowOf(module).teleportWeight == 0.75);

  // Trees of the same network share it
  ModuleTree other;
  addRing(other);
  other.leafData().shareNetworkData(tree.leafData());
  tree.clear();
  CHECK(other.teleportFlow(*other.leafNodes()[2]).teleportFlow == 0.5);
  CHECK(other.extras(*other.leafNodes()[2]).empty());
  addRing(tree);
  CHECK(tree.teleportFlow(*tree.leafNodes()[2]).teleportFlow == 0.0);
  CHECK(tree.extras(*tree.leafNodes()[2]).empty());
}

TEST_CASE("The data of a leaf node can be set while there are more to come [fast][core][tree]")
{
  infomap::LeafData leafs;
  leafs.ensureExtras(1, 2).metaData = { 1 };
  CHECK(leafs.extras(0).empty());
  leafs.ensureExtras(5, 2).metaData = { 5 };
  CHECK(leafs.extras(1).metaData == std::vector<int> { 1 });
  CHECK(leafs.extras(5).metaData == std::vector<int> { 5 });
  CHECK(leafs.extras(6).empty());
}

TEST_CASE("The ids of the leaf nodes take no more memory than they tell [fast][core][tree]")
{
  infomap::LeafIds ids;
  ids.reset(4);
  // Their places in the network, then not, and then with a physical node and a layer of their own
  ids.add(0, 0, 0);
  ids.add(5, 5, 0);
  ids.add(6, 2, 0);
  ids.add(7, 2, 3);
  const auto idsOf = [&](unsigned int leaf) { return std::vector<unsigned int> { ids.stateId(leaf), ids.physicalId(leaf), ids.layerId(leaf) }; };
  CHECK(idsOf(0) == std::vector<unsigned int> { 0, 0, 0 });
  CHECK(idsOf(1) == std::vector<unsigned int> { 5, 5, 0 });
  CHECK(idsOf(2) == std::vector<unsigned int> { 6, 2, 0 });
  CHECK(idsOf(3) == std::vector<unsigned int> { 7, 2, 3 });
}

TEST_CASE("The leaf nodes of a ModuleTree lie side by side also after an earlier tree and with modules around them [fast][core][tree]")
{
  ModuleTree tree;
  addRing(tree);
  addModules(tree);
  CHECK_THROWS_AS(tree.reserveLeafNodes(8), std::logic_error);
  tree.clear();
  CHECK(tree.numLeafNodes() == 0);
  CHECK(tree.root().isLeaf());

  const infomap::NodePtr module = tree.makeModule();
  addRing(tree);
  addModules(tree);
  for (std::size_t i = 0; i < 4; ++i)
    CHECK(tree.leafNodes()[i] == tree.leafNodes()[0] + i);
}

TEST_CASE("The edges of nodes follow when the nodes are numbered in another order [fast][core][tree]")
{
  // A path 0 - 1 - 2, and a node without links
  std::vector<InfoNode> nodes(4);
  std::vector<InfoNode*> network;
  for (unsigned int i = 0; i < 4; ++i) {
    nodes[i].number = i;
    network.push_back(&nodes[i]);
  }
  nodes[0].addOutEdge(nodes[1], 0.25);
  nodes[1].addOutEdge(nodes[2], 0.5);
  const auto checkEdges = [&] {
    for (unsigned int i = 0; i < 4; ++i)
      CHECK(network[i]->number == i);
    CHECK(network[nodes[0].outEdges().begin()->neighbour] == &nodes[1]);
    CHECK(network[nodes[1].inEdges().begin()->neighbour] == &nodes[0]);
    CHECK(network[nodes[1].outEdges().begin()->neighbour] == &nodes[2]);
    CHECK(network[nodes[2].inEdges().begin()->neighbour] == &nodes[1]);
  };
  ModuleTree::numberNodes(network);
  checkEdges();

  network = { &nodes[2], &nodes[3], &nodes[0], &nodes[1] };
  ModuleTree::numberNodes(network);
  checkEdges();

  SUBCASE("A node that others have edges to is missing")
  {
    network = { &nodes[1], &nodes[0] };
    CHECK_THROWS_AS(ModuleTree::numberNodes(network), std::logic_error);
  }
  SUBCASE("Two nodes with edges have the same number")
  {
    nodes[1].number = nodes[0].number;
    CHECK_THROWS_AS(ModuleTree::numberNodes(network), std::logic_error);
  }
  SUBCASE("Nodes without edges can have the same number")
  {
    std::vector<InfoNode> others(3);
    network = { &others[0], &others[1], &others[2] };
    ModuleTree::numberNodes(network);
    CHECK(others[2].number == 2);
  }
}

TEST_CASE("The modules of a tree come before those below them, without the leaf nodes [fast][core][tree]")
{
  ModuleTree tree;
  const auto depths = [](InfoNode& module) {
    std::vector<unsigned int> result;
    const auto modules = module.modules();
    for (auto it = modules.begin(); it != modules.end(); ++it) {
      CHECK_FALSE(it->isLeaf());
      result.push_back(it.depth());
    }
    return result;
  };
  CHECK(depths(tree.root()).empty());
  addRing(tree);
  CHECK(depths(tree.root()) == std::vector<unsigned int> { 0 });
  addModules(tree);
  CHECK(depths(tree.root()) == std::vector<unsigned int> { 0, 1, 1 });

  // A module more around the first two nodes
  InfoNode& deep = *tree.root().firstChild();
  auto nodes = deep.takeChildren();
  InfoNode& inner = deep.addChild(tree.makeModule());
  for (NodePtr& node : nodes)
    inner.addChild(std::move(node));
  CHECK(depths(tree.root()) == std::vector<unsigned int> { 0, 1, 2, 1 });
  // Not the next module, which is beside this one
  CHECK(depths(deep) == std::vector<unsigned int> { 0, 1 });
  CHECK(depths(inner) == std::vector<unsigned int> { 0 });
}

TEST_CASE("A ModuleTree removes modules in branches of different depth [fast][core][tree]")
{
  ModuleTree tree;
  addRing(tree);
  addModules(tree);
  // A module more around the first two nodes
  InfoNode& deep = *tree.root().firstChild();
  auto nodes = deep.takeChildren();
  InfoNode& inner = deep.addChild(tree.makeModule());
  for (NodePtr& node : nodes)
    inner.addChild(std::move(node));
  CHECK(tree.maxDepth() == 3);

  CHECK(tree.removeSubModules() == 1);
  CHECK(tree.maxDepth() == 2);
  CHECK(tree.numTopModules() == 2);

  CHECK(tree.removeModules() == 1);
  CHECK(tree.maxDepth() == 1);
  CHECK(tree.numTopModules() == 4);
  CHECK(tree.removeModules() == 0);
}

TEST_CASE("A ModuleTree removes all levels of modules at once [fast][core][tree]")
{
  ModuleTree tree;
  addRing(tree);
  addModules(tree);
  // A module more around the last two nodes
  InfoNode& deep = *tree.root().lastChild();
  auto nodes = deep.takeChildren();
  InfoNode& inner = deep.addChild(tree.makeModule());
  for (NodePtr& node : nodes)
    inner.addChild(std::move(node));

  CHECK(tree.removeModules() == 2);
  CHECK(tree.maxDepth() == 1);
  CHECK(tree.numTopModules() == 4);
  auto leafNode = tree.leafNodes().begin();
  for (InfoNode& child : tree.root())
    CHECK(&child == *leafNode++);
}

TEST_CASE("A ModuleTree takes its modules as leaf nodes and gets the nodes back [fast][core][tree]")
{
  ModuleTree tree;
  addRing(tree);
  addModules(tree);

  tree.collapseTopModules();
  CHECK(tree.haveCollapsedModules());
  CHECK(tree.numLeafNodes() == 2);
  CHECK(tree.maxDepth() == 1);
  CHECK(tree.leafNodes()[1]->number == 1);

  CHECK(tree.expandCollapsedModules() == 4);
  CHECK(tree.numLeafNodes() == 4);
  CHECK(tree.numTopModules() == 2);
  CHECK(tree.maxDepth() == 2);
}
