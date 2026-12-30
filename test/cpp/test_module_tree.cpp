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
  tree.reserveLeafEdges({ 1, 1, 1, 1 }, { 1, 1, 1, 1 });
  const auto& leafs = tree.leafNodes();
  for (unsigned int i = 0; i < 4; ++i) {
    *leafs[i]->outEdges().begin() = { leafs[(i + 1) % 4], 0.25 };
    *leafs[(i + 1) % 4]->inEdges().begin() = { leafs[i], 0.25 };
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
      CHECK(edge.neighbour->stateId == (leaf->stateId + 1) % 4);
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

TEST_CASE("The leaf nodes of a ModuleTree outlive the modules they are in [fast][core][tree][ownership]")
{
  ModuleTree tree;
  addRing(tree);
  const auto leafs = tree.leafNodes();
  const auto block = tree.blockOf(*leafs[0]);
  CHECK(block.size == 4);
  for (std::size_t i = 0; i < leafs.size(); ++i)
    CHECK(leafs[i] == block.first + i);

  addModules(tree);
  CHECK_FALSE(block.isOfModules);
  const auto moduleBlock = tree.blockOf(*tree.root().firstChild());
  CHECK(moduleBlock.isOfModules);
  CHECK(moduleBlock.holds(*tree.root().lastChild()));
  CHECK(moduleBlock.placeOf(*tree.root().lastChild()) == 1);
  CHECK_FALSE(moduleBlock.holds(*leafs[0]));
  leafs[3]->ensureExtras().metaData = { 5 };
  tree.root().deleteChildren();
  CHECK(tree.root().isLeaf());
  for (std::size_t i = 0; i < leafs.size(); ++i) {
    CHECK(leafs[i]->stateId == i);
    CHECK(leafs[i]->outEdges().begin()->neighbour == leafs[(i + 1) % 4]);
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
