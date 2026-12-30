#include "vendor/doctest.h"

#include "TestUtils.h"

#include "Infomap.h"
#include "core/ModuleTree.h"
#include "core/iterators/InfomapIterator.h"
#include "network/IdMap.h"
#include "utils/LinkQueue.h"
#include "utils/Range.h"
#include "utils/VectorMap.h"

#include <algorithm>
#include <iterator>
#include <numeric>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using infomap::InfoNode;
using infomap::ModuleNode;
using infomap::ModuleTree;
using infomap::NodePtr;

// What the standard algorithms ask of an input iterator. The step has to give the iterator's own
// type, or a copy of it is cut down to its base class.
template <typename It, typename Category = typename std::iterator_traits<It>::iterator_category>
struct IsInputIterator
    : std::integral_constant<bool,
                             std::is_base_of<std::input_iterator_tag, Category>::value
                                 && std::is_copy_constructible<It>::value
                                 && std::is_copy_assignable<It>::value
                                 && std::is_move_assignable<It>::value
                                 && std::is_same<decltype(++std::declval<It&>()), It&>::value
                                 && std::is_convertible<decltype(std::declval<It&>()++), It>::value
                                 && std::is_same<decltype(std::declval<It&>()++), std::decay_t<decltype(std::declval<It&>()++)>>::value
                                 && std::is_same<decltype(*std::declval<const It&>()), typename std::iterator_traits<It>::reference>::value
                                 && std::is_convertible<decltype(std::declval<const It&>() == std::declval<const It&>()), bool>::value> {
};

template <typename It>
struct IsForwardIterator
    : std::integral_constant<bool,
                             IsInputIterator<It>::value
                                 && std::is_base_of<std::forward_iterator_tag, typename std::iterator_traits<It>::iterator_category>::value
                                 && std::is_default_constructible<It>::value
                                 && std::is_same<decltype(std::declval<It&>()++), It>::value> {
};

template <typename Container>
using IteratorOf = decltype(std::declval<Container&>().begin());

static_assert(IsForwardIterator<IteratorOf<InfoNode>>::value, "children");
static_assert(IsForwardIterator<IteratorOf<const InfoNode>>::value, "const children");
static_assert(IsForwardIterator<IteratorOf<decltype(std::declval<ModuleNode&>().modules())>>::value, "modules");
static_assert(IsForwardIterator<IteratorOf<decltype(std::declval<const ModuleNode&>().modules())>>::value, "const modules");
static_assert(IsForwardIterator<IteratorOf<decltype(std::declval<ModuleNode&>().childModules())>>::value, "child modules");
static_assert(IsForwardIterator<IteratorOf<decltype(std::declval<InfoNode&>().leafNodes())>>::value, "leaf nodes");
static_assert(IsForwardIterator<IteratorOf<decltype(std::declval<InfoNode&>().postOrder())>>::value, "post order");
static_assert(IsForwardIterator<IteratorOf<infomap::EdgeRange>>::value, "edges");
static_assert(IsInputIterator<infomap::IndexIterator>::value, "positions");
static_assert(IsForwardIterator<IteratorOf<infomap::IdMap<int>>>::value, "IdMap");
static_assert(IsForwardIterator<IteratorOf<const infomap::IdMap<int>>>::value, "const IdMap");
static_assert(IsForwardIterator<IteratorOf<infomap::VectorMap<int>>>::value, "VectorMap");

static_assert(IsInputIterator<infomap::InfomapIterator>::value, "InfomapIterator");
static_assert(IsInputIterator<infomap::InfomapModuleIterator>::value, "InfomapModuleIterator");
static_assert(IsInputIterator<infomap::InfomapLeafModuleIterator>::value, "InfomapLeafModuleIterator");
static_assert(IsInputIterator<infomap::InfomapLeafIterator>::value, "InfomapLeafIterator");
static_assert(IsForwardIterator<infomap::InfomapParentIterator>::value, "InfomapParentIterator");
static_assert(IsInputIterator<infomap::InfomapIteratorPhysical>::value, "InfomapIteratorPhysical");
static_assert(IsInputIterator<infomap::InfomapLeafIteratorPhysical>::value, "InfomapLeafIteratorPhysical");
static_assert(!IsForwardIterator<infomap::InfomapIterator>::value, "the nodes do not outlive the iterators");

// The leaf nodes 1 to 5 as ((1 2) (3)) (4 5), with the modules 12, 11 and 10 around the first three
void addNodes(ModuleTree& tree)
{
  const auto add = [&](ModuleNode& parent, unsigned int id) -> ModuleNode& {
    return parent.addChild(tree.makeModule(infomap::FlowData(0.1 * id), id));
  };
  ModuleNode& deep = add(tree.root(), 10);
  ModuleNode& first = add(deep, 11);
  add(first, 1);
  add(first, 2);
  add(add(deep, 12), 3);
  ModuleNode& last = add(tree.root(), 13);
  add(last, 4);
  add(last, 5);
}

template <typename Nodes>
std::vector<unsigned int> idsOf(const Nodes& nodes)
{
  std::vector<unsigned int> ids;
  std::transform(nodes.begin(), nodes.end(), std::back_inserter(ids), [](const InfoNode& node) { return node.number; });
  return ids;
}

using Ids = std::vector<unsigned int>;

} // namespace

TEST_CASE("The ranges of a node give its tree in order [fast][core][tree][iterators]")
{
  ModuleTree tree;
  addNodes(tree);
  ModuleNode& root = tree.root();
  const ModuleNode& constRoot = root;

  CHECK(idsOf(root) == Ids { 10, 13 });
  CHECK(idsOf(root.childModules()) == Ids { 10, 13 });
  CHECK(idsOf(constRoot.childModules()) == Ids { 10, 13 });
  CHECK(idsOf(constRoot) == Ids { 10, 13 });
  CHECK(idsOf(root.modules()) == Ids { 0, 10, 11, 12, 13 });
  CHECK(idsOf(constRoot.modules()) == Ids { 0, 10, 11, 12, 13 });
  CHECK(idsOf(root.leafNodes()) == Ids { 1, 2, 3, 4, 5 });
  CHECK(idsOf(root.postOrder()) == Ids { 1, 2, 11, 3, 12, 10, 4, 5, 13, 0 });

  // Within a module, and not on to the module beside it
  ModuleNode& deep = root.firstChild()->asModule();
  CHECK(idsOf(deep) == Ids { 11, 12 });
  CHECK(idsOf(deep.modules()) == Ids { 10, 11, 12 });
  CHECK(idsOf(deep.leafNodes()) == Ids { 1, 2, 3 });
  CHECK(idsOf(deep.postOrder()) == Ids { 1, 2, 11, 3, 12, 10 });

  // A node without children holds no modules, and is a leaf node itself
  ModuleNode& leaf = deep.firstChild()->firstChild()->asModule();
  CHECK(idsOf(leaf).empty());
  CHECK(idsOf(leaf.modules()).empty());
  CHECK(idsOf(leaf.leafNodes()) == Ids { 1 });
  CHECK(idsOf(leaf.postOrder()) == Ids { 1 });
}

TEST_CASE("The standard algorithms take the ranges of a node [fast][core][tree][iterators]")
{
  ModuleTree tree;
  addNodes(tree);
  ModuleNode& root = tree.root();

  const auto hasId = [](unsigned int id) { return [id](const InfoNode& node) { return node.number == id; }; };
  const auto hasLessFlow = [](const InfoNode& a, const InfoNode& b) { return a.data.flow < b.data.flow; };

  const auto modules = root.modules();
  CHECK(std::distance(modules.begin(), modules.end()) == 5);
  CHECK(std::count_if(modules.begin(), modules.end(), [](const InfoNode& module) { return module.isLeafModule(); }) == 3);
  const auto found = std::find_if(modules.begin(), modules.end(), hasId(12));
  REQUIRE(found != modules.end());
  CHECK(found.depth() == 2);
  CHECK(std::find_if(modules.begin(), modules.end(), hasId(1)) == modules.end());

  const auto leafNodes = root.leafNodes();
  CHECK(std::max_element(leafNodes.begin(), leafNodes.end(), hasLessFlow)->number == 5);
  CHECK(std::is_sorted(leafNodes.begin(), leafNodes.end(), hasLessFlow));
  const double flow = std::accumulate(leafNodes.begin(), leafNodes.end(), 0.0, [](double sum, const InfoNode& node) { return sum + node.data.flow; });
  CHECK(flow == doctest::Approx(1.5));

  CHECK(std::none_of(root.begin(), root.end(), [](const InfoNode& module) { return module.isLeaf(); }));
  std::for_each(root.begin(), root.end(), [](InfoNode& module) { module.index = module.childDegree(); });
  CHECK(root.firstChild()->index == 2);

  // A step after gives the node before it
  auto it = leafNodes.begin();
  CHECK((it++)->number == 1);
  CHECK(it->number == 2);
}

TEST_CASE("The standard algorithms take the edges of a node [fast][core][tree][iterators]")
{
  InfoNode a({}, 1);
  InfoNode b({}, 2);
  InfoNode c({}, 3);
  b.number = 1;
  c.number = 2;
  CHECK(a.outEdges().begin() == a.outEdges().end());
  a.addOutEdge(b, 0.25);
  a.addOutEdge(c, 0.5);
  const auto edges = a.outEdges();
  CHECK(std::distance(edges.begin(), edges.end()) == 2);
  const auto toC = std::find_if(edges.begin(), edges.end(), [&](const infomap::InfoEdge& edge) { return edge.neighbour == c.number; });
  REQUIRE(toC != edges.end());
  CHECK(toC->flow() == 0.5);
  CHECK(c.inEdges().begin()->neighbour == a.number);
}

TEST_CASE("The standard algorithms take the iterators of a result [fast][core][partition][iterators]")
{
  infomap::InfomapWrapper im("--seed 123 --silent --no-file-output");
  im.readInputData(infomap::test::repoPath("examples/networks/states.net"));
  im.run();

  CHECK(std::distance(im.iterLeafNodes(), infomap::InfomapLeafIterator()) == im.numLeafNodes());
  CHECK(std::count_if(im.iterTree(), infomap::InfomapIterator(), [](const infomap::ResultNode& node) { return node.isLeaf(); }) == im.numLeafNodes());
  CHECK(std::distance(im.iterLeafModules(), infomap::InfomapLeafModuleIterator()) == im.numTopModules());
  CHECK(std::distance(im.iterModules(), infomap::InfomapModuleIterator()) == im.numTopModules() + 1);

  // A step after gives an iterator of the same kind, which goes on over the leaf nodes only
  auto it = im.iterLeafNodes();
  auto before = it++;
  CHECK(before != it);
  CHECK(++before == it);

  // The physical nodes, with the flow of all their state nodes in the module
  const double flow = std::accumulate(im.iterLeafNodesPhysical(), infomap::InfomapLeafIteratorPhysical(), 0.0, [](double sum, const infomap::ResultNode& node) { return sum + node.data.flow; });
  CHECK(flow == doctest::Approx(1.0));
  const auto heavy = std::find_if(im.iterLeafNodesPhysical(), infomap::InfomapLeafIteratorPhysical(), [](const infomap::ResultNode& node) { return node.stateNodes().size() == 1; });
  REQUIRE_FALSE(heavy.isEnd());
  CHECK(heavy->isLeaf());
}

TEST_CASE("A VectorMap gives its values in the order they were added [fast][core][iterators]")
{
  infomap::VectorMap<double> map(10);
  CHECK(map.begin() == map.end());
  map.startRound();
  map.add(7, 1.0);
  map.add(2, 2.0);
  map.add(7, 3.0);
  CHECK(std::vector<double>(map.begin(), map.end()) == std::vector<double> { 4.0, 2.0 });
  map.startRound();
  CHECK(map.begin() == map.end());
}

TEST_CASE("A LinkQueue gives its links in the order they were added, also across blocks [fast][core]")
{
  infomap::LinkQueue<unsigned int> queue;
  const unsigned int numLinks = 150000; // Three blocks
  for (unsigned int i = 0; i < numLinks; ++i)
    queue.push(i);
  unsigned int numInOrder = 0;
  for (unsigned int i = 0; i < numLinks; ++i)
    numInOrder += queue.pop() == i;
  CHECK(numInOrder == numLinks);
}

TEST_CASE("A row gives its positions and its values [fast][core][iterators]")
{
  const std::vector<unsigned int> offsets = { 0, 2, 2, 5 };
  const std::vector<double> values = { 1.0, 2.0, 3.0, 4.0, 5.0 };

  const auto positions = [&](std::size_t row) {
    const auto range = infomap::rowPositions(offsets, row);
    return Ids(range.begin(), range.end());
  };
  CHECK(positions(0) == Ids { 0, 1 });
  CHECK(positions(1).empty());
  CHECK(positions(2) == Ids { 2, 3, 4 });

  const auto last = infomap::rowOf(values, offsets, 2);
  CHECK(std::accumulate(last.begin(), last.end(), 0.0) == 12.0);
  CHECK(infomap::rowOf(values, offsets, 1).empty());
}
