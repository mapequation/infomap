#include "vendor/doctest.h"

#include "core/ModuleTree.h"
#include "core/iterators/InfomapIterator.h"
#include "network/CsrLinks.h"
#include "network/IdMap.h"
#include "utils/SlimVector.h"
#include "utils/VectorMap.h"

#include <algorithm>
#include <iterator>
#include <ranges>
#include <utility>
#include <vector>

// The one test that builds as C++20: the concepts there say in full what test_iterators.cpp has
// to spell out, and std::ranges takes our own ranges as they are.

namespace {

using infomap::InfoNode;


using Modules = decltype(std::declval<InfoNode&>().modules());
using LeafNodes = decltype(std::declval<InfoNode&>().leafNodes());
using PostOrder = decltype(std::declval<InfoNode&>().postOrder());

static_assert(std::ranges::forward_range<InfoNode&> && std::ranges::common_range<InfoNode&>);
static_assert(std::ranges::forward_range<const InfoNode&>);

// Our ranges own nothing, so a view takes them by value and an iterator outlives them
template <typename R>
concept ForwardView = std::ranges::forward_range<R> && std::ranges::view<R> && std::ranges::borrowed_range<R>;
static_assert(ForwardView<Modules>);
static_assert(ForwardView<LeafNodes>);
static_assert(ForwardView<PostOrder>);
static_assert(ForwardView<infomap::IndexRange>);
static_assert(ForwardView<infomap::EdgeRange> && std::ranges::contiguous_range<infomap::EdgeRange>);

static_assert(std::ranges::contiguous_range<infomap::SlimVector<int>&> && std::ranges::sized_range<infomap::SlimVector<int>&>);
static_assert(std::ranges::contiguous_range<infomap::VectorMap<double>&> && std::ranges::sized_range<infomap::VectorMap<double>&>);
static_assert(std::ranges::bidirectional_range<infomap::IdMap<int>&> && std::ranges::sized_range<infomap::IdMap<int>&>);
static_assert(std::ranges::bidirectional_range<const infomap::IdMap<int>&>);

static_assert(std::forward_iterator<infomap::InfomapIterator>);
static_assert(std::forward_iterator<infomap::InfomapModuleIterator>);
static_assert(std::forward_iterator<infomap::InfomapLeafModuleIterator>);
static_assert(std::forward_iterator<infomap::InfomapLeafIterator>);
static_assert(std::forward_iterator<infomap::InfomapParentIterator>);
static_assert(std::input_iterator<infomap::InfomapIteratorPhysical>);
static_assert(std::input_iterator<infomap::InfomapLeafIteratorPhysical>);

} // namespace

TEST_CASE("std::ranges takes the ranges of a node and of a row [fast][core][iterators]")
{
  // The leaf nodes 1 to 3 as (1 2) (3), in the modules 10 and 11
  infomap::ModuleTree tree;
  InfoNode& root = tree.root();
  const auto add = [&](InfoNode& parent, unsigned int id) -> InfoNode& {
    return parent.addChild(tree.makeNode(infomap::FlowData(0.1 * id), id));
  };
  InfoNode& first = add(root, 10);
  add(first, 1);
  add(first, 2);
  add(add(root, 11), 3);

  CHECK(std::ranges::count_if(root.leafNodes(), [](const InfoNode& node) { return node.stateId > 1; }) == 2);
  CHECK(std::ranges::find(root.modules(), 11u, &InfoNode::stateId)->firstChild()->stateId == 3);

  std::vector<unsigned int> ids;
  for (const unsigned int id : root.modules() | std::views::drop(1) | std::views::transform(&InfoNode::stateId))
    ids.push_back(id);
  CHECK(ids == std::vector<unsigned int> { 10, 11 });

  infomap::CsrLinks links;
  links.start(2, 3);
  links.add(0, 0, 1.0);
  links.add(1, 0, 2.0);
  links.add(1, 1, 3.0);
  links.finish();
  const auto isHeavy = [&](unsigned int link) { return links.weight(link) > 2.0; };
  CHECK(std::ranges::distance(links.row(1) | std::views::filter(isHeavy)) == 1);
}
