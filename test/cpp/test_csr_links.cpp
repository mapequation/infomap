#include "vendor/doctest.h"

#include "network/CsrLinks.h"
#include "network/StateNetwork.h"
#include "network/Network.h"

#include <map>
#include <random>
#include <utility>
#include <vector>

namespace {

using infomap::CsrLinks;
using LinkMap = std::map<std::pair<unsigned int, unsigned int>, double>;

LinkMap asMap(const CsrLinks& links, unsigned int numNodes)
{
  LinkMap map;
  for (unsigned int s = 0; s < numNodes; ++s) {
    for (unsigned int e = links.rowBegin(s); e < links.rowEnd(s); ++e) {
      if (e > links.rowBegin(s))
        CHECK(links.target(e - 1) < links.target(e));
      map[{ s, links.target(e) }] = links.weight(e);
    }
  }
  return map;
}

// Each link a b and its opposite link b a as one link from the lower end, if both exist
LinkMap withOppositeLinksSummed(const LinkMap& entered)
{
  LinkMap summed;
  for (const auto& link : entered) {
    const auto source = link.first.first;
    const auto target = link.first.second;
    if (target < source && entered.count({ target, source }) > 0)
      summed[{ target, source }] += link.second;
    else
      summed[link.first] = link.second;
  }
  return summed;
}

CsrLinks build(const LinkMap& entered, unsigned int numNodes)
{
  CsrLinks links;
  links.start(numNodes, entered.size());
  for (const auto& link : entered)
    links.add(link.first.first, link.first.second, link.second);
  links.finish();
  return links;
}

LinkMap asMap(const infomap::Network& network)
{
  LinkMap map;
  network.forEachLink([&](unsigned int s, unsigned int t, double weight, double) {
    map[{ network.nodeId(s), network.nodeId(t) }] = weight;
  });
  return map;
}

} // namespace

TEST_CASE("CsrLinks sums opposite links and restores them bit for bit [fast][core][csr]")
{
  std::mt19937 random(7);
  for (unsigned int round = 0; round < 50; ++round) {
    const unsigned int numNodes = 1 + random() % 12;
    LinkMap entered;
    for (unsigned int i = random() % 60; i > 0; --i)
      entered[{ random() % numNodes, random() % numNodes }] = 0.1 * (1 + random() % 30);
    auto links = build(entered, numNodes);
    const auto summed = withOppositeLinksSummed(entered);

    links.sumOppositeLinks();
    links.sumOppositeLinks(); // a second time changes nothing
    CHECK(asMap(links, numNodes) == summed);
    CHECK(links.numSummedLinks() == entered.size() - summed.size());
    CHECK(links.flows() == std::vector<double>(summed.size(), 0.0));

    links.restoreOppositeLinks();
    CHECK(asMap(links, numNodes) == entered);
    CHECK(links.numSummedLinks() == 0);
    CHECK(links.flows() == std::vector<double>(entered.size(), 0.0));
  }
}

TEST_CASE("CsrLinks keeps the flows when no link has an opposite link [fast][core][csr]")
{
  auto links = build({ { { 0, 1 }, 1.0 }, { { 0, 2 }, 1.0 } }, 3);
  links.flow(1) = 0.5;
  links.sumOppositeLinks();
  links.restoreOppositeLinks();
  CHECK(links.flows() == std::vector<double> { 0.0, 0.5 });
}

TEST_CASE("CsrLinks without rows has an undirected view without links [fast][core][csr]")
{
  CsrLinks links;
  links.sumOppositeLinks();
  links.restoreOppositeLinks();
  CHECK(links.empty());

  infomap::Network network("--silent");
  network.addLink(1, 2);
  network.addLink(2, 1);
  network.clearLinks();
  network.useUndirectedLinkView(true);
  CHECK(asMap(network).empty());
}

TEST_CASE("NodeIndexer gives the rank of dense and of sparse ids [fast][core][csr]")
{
  for (const unsigned int gap : { 1u, 3u, 1000u }) {
    std::vector<unsigned int> ids;
    for (unsigned int i = 0; i < 20; ++i)
      ids.push_back(5 + i * gap);
    const infomap::NodeIndexer indexOf(ids);
    for (unsigned int i = 0; i < 20; ++i)
      CHECK(indexOf(ids[i]) == i);
  }
}

TEST_CASE("Links stay as entered through any order of changes, views and reads [fast][core][csr]")
{
  // Finalized links are taken back to a buffer or a map when the network changes. Whatever
  // the order, the network has to hold the links a plain map of the same changes holds.
  std::mt19937 random(11);
  for (unsigned int round = 0; round < 60; ++round) {
    infomap::Network network("--silent");
    LinkMap entered;
    bool undirected = false;
    for (unsigned int step = 0; step < 60; ++step) {
      const unsigned int source = 1 + random() % 8;
      const unsigned int target = 1 + random() % 8;
      const auto operation = random() % 10;
      if (operation < 5) {
        const double weight = 0.1 * (1 + random() % 30);
        network.addLink(source, target, weight);
        entered[{ source, target }] += weight;
        undirected = false;
      } else if (operation == 5) {
        const bool exists = entered.erase({ source, target }) > 0;
        CHECK(network.removeLink(source, target) == exists);
        network.useUndirectedLinkView(false);
        undirected = false;
      } else if (operation == 6) {
        if (network.addNode(100 + random() % 5).second)
          undirected = false;
      } else if (operation == 7) {
        undirected = random() % 2 == 0;
        network.useUndirectedLinkView(undirected);
      } else {
        const auto expected = undirected ? withOppositeLinksSummed(entered) : entered;
        CHECK(asMap(network) == expected);
        CHECK(network.numLinks() == expected.size());
      }
    }
  }
}
