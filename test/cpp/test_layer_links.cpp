#include "vendor/doctest.h"

#include "network/LayerLinks.h"

#include <map>
#include <random>
#include <stdexcept>
#include <utility>

namespace {

using infomap::LayerLinks;

// The links by the ids of their nodes, where each node's links have to be sorted and its
// out-weight their sum
std::map<std::pair<unsigned int, unsigned int>, double> asMap(const LayerLinks& links)
{
  std::map<std::pair<unsigned int, unsigned int>, double> map;
  for (unsigned int s = 0; s < links.numNodes(); ++s) {
    double outWeight = 0.0;
    for (unsigned int e = links.rows().rowBegin(s); e < links.rows().rowEnd(s); ++e) {
      if (e > links.rows().rowBegin(s))
        CHECK(links.rows().target(e - 1) < links.rows().target(e));
      map[{ links.nodeId(s), links.nodeId(links.rows().target(e)) }] = links.rows().weight(e);
      outWeight += links.rows().weight(e);
    }
    CHECK(links.outWeight(s) == doctest::Approx(outWeight));
  }
  return map;
}

} // namespace

TEST_CASE("LayerLinks sums parallel links and finds nodes by id [fast][core][multilayer]")
{
  LayerLinks links;
  CHECK(links.add(7, 3, 1.0));
  CHECK(links.add(3, 4000000000u, 2.0));
  CHECK(links.add(7, 3, 0.5));
  CHECK_FALSE(links.add(8, 9, 0.0));
  CHECK_THROWS_AS(links.add(1, 2, -1.0), std::invalid_argument);
  links.build();

  CHECK(links.numNodes() == 3);
  CHECK(links.nodeId(links.find(4000000000u)) == 4000000000u);
  CHECK(links.find(8) == LayerLinks::noNode);
  CHECK(links.hasLink(links.find(7), links.find(3)));
  CHECK_FALSE(links.hasLink(links.find(3), links.find(7)));
  CHECK(asMap(links) == decltype(asMap(links)) { { { 3, 4000000000u }, 2.0 }, { { 7, 3 }, 1.5 } });
}

TEST_CASE("LayerLinks takes more links after it is built [fast][core][multilayer]")
{
  LayerLinks links;
  links.add(1, 2, 1.0);
  links.build();
  links.add(0, 1, 3.0);
  links.add(1, 2, 1.0);
  links.build();
  links.build();
  CHECK(asMap(links) == decltype(asMap(links)) { { { 0, 1 }, 3.0 }, { { 1, 2 }, 2.0 } });
}

TEST_CASE("LayerLinks adds opposite links as a map does [fast][core][multilayer]")
{
  std::mt19937 random(123);
  for (int round = 0; round < 50; ++round) {
    LayerLinks links;
    std::map<std::pair<unsigned int, unsigned int>, double> expected;
    for (int i = 0; i < 60; ++i) {
      const unsigned int source = random() % 12;
      const unsigned int target = random() % 12;
      const double weight = 1 + random() % 4;
      links.add(source, target, weight);
      expected[{ source, target }] += weight;
      if (source != target)
        expected[{ target, source }] += weight;
    }
    links.build();
    CHECK(asMap(links.withOppositeLinks()) == expected);
  }
}
