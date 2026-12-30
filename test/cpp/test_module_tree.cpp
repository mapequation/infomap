#include "vendor/doctest.h"

#include "core/ModuleTree.h"

#include <stdexcept>
#include <vector>

namespace {

using infomap::InfoNode;
using infomap::ModuleNode;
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
    ModuleNode& module = tree.root().addChild(tree.makeModule());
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
  infomap::VirtualLeafEdges::Scratch scratch;
  for (InfoNode* leaf : tree.leafNodes()) {
    CHECK(leaf->inDegree() == 1);
    for (const auto& edge : tree.outEdges(*leaf, scratch))
      CHECK(tree.leafNodes()[edge.neighbour]->stateId == (leaf->stateId + 1) % 4);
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
    CHECK(leaf->outEdges().begin()->neighbour == (leaf->stateId + 1) % 4);
    CHECK(leaf->inEdges().begin()->neighbour == (leaf->stateId + 3) % 4);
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
  leafs[3]->ensureExtras().metaData = { 5 };
  tree.root().deleteChildren();
  CHECK(tree.root().isLeaf());
  for (std::size_t i = 0; i < leafs.size(); ++i) {
    CHECK(leafs[i]->stateId == i);
    CHECK(leafs[i]->outEdges().begin()->neighbour == (i + 1) % 4);
  }
  CHECK(leafs[3]->getMetaData() == 5);
}

TEST_CASE("A ModuleTree has room for the leaf nodes it was told of and no more [fast][core][tree]")
{
  ModuleTree tree;
  CHECK_THROWS_AS(tree.addLeafNode(infomap::FlowData(0.25), 0), std::length_error);
  addRing(tree);
  CHECK_THROWS_AS(tree.addLeafNode(infomap::FlowData(0.25), 4), std::length_error);
  CHECK_THROWS_AS(tree.reserveLeafNodes(8), std::logic_error);
  CHECK(tree.numLeafNodes() == 4);
  CHECK(tree.numTopModules() == 4);
}

TEST_CASE("The edges of nodes follow when the nodes are numbered in another order [fast][core][tree]")
{
  // A path 0 - 1 - 2, and a node without links
  std::vector<InfoNode> nodes(4);
  std::vector<InfoNode*> network;
  for (unsigned int i = 0; i < 4; ++i) {
    nodes[i].stateId = i;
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
  const auto depths = [](ModuleNode& module) {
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
  ModuleNode& deep = tree.root().firstChild()->asModule();
  auto nodes = deep.takeChildren();
  ModuleNode& inner = deep.addChild(tree.makeModule());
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
  ModuleNode& deep = tree.root().firstChild()->asModule();
  auto nodes = deep.takeChildren();
  ModuleNode& inner = deep.addChild(tree.makeModule());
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
  ModuleNode& deep = tree.root().lastChild()->asModule();
  auto nodes = deep.takeChildren();
  ModuleNode& inner = deep.addChild(tree.makeModule());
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
  CHECK(tree.leafNodes()[1]->stateId == 1);

  CHECK(tree.expandCollapsedModules() == 4);
  CHECK(tree.numLeafNodes() == 4);
  CHECK(tree.numTopModules() == 2);
  CHECK(tree.maxDepth() == 2);
}
