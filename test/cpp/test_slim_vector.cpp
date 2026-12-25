#include "vendor/doctest.h"

#include "core/FlowData.h"
#include "utils/SlimVector.h"

#include <utility>
#include <vector>

namespace {

using infomap::PhysData;
using infomap::SlimVector;

std::vector<unsigned int> elementsOf(const SlimVector<unsigned int>& v) { return { v.begin(), v.end() }; }

} // namespace

TEST_CASE("SlimVector takes one pointer and is empty from the start")
{
  const SlimVector<PhysData> v;
  CHECK(sizeof(v) == sizeof(void*));
  CHECK(v.empty());
  CHECK(v.size() == 0);
  CHECK(v.begin() == v.end());
}

TEST_CASE("SlimVector keeps its elements in order as it grows")
{
  SlimVector<PhysData> v;
  for (unsigned int i = 0; i < 100; ++i)
    v.emplace_back(i, 0.5 * i);
  REQUIRE(v.size() == 100);
  for (unsigned int i = 0; i < 100; ++i) {
    CHECK(v[i].physNodeIndex == i);
    CHECK(v[i].sumFlowFromM2Node == 0.5 * i);
  }
}

TEST_CASE("SlimVector takes one of its own elements when it is full")
{
  SlimVector<unsigned int> v;
  v.push_back(7);
  while (v.size() < 9)
    v.push_back(v[0]);
  CHECK(elementsOf(v) == std::vector<unsigned int>(9, 7));
}

TEST_CASE("SlimVector copies and moves its elements")
{
  SlimVector<unsigned int> v;
  v.push_back(1);
  v.push_back(2);

  SlimVector<unsigned int> copy(v);
  copy.push_back(3);
  CHECK(elementsOf(v) == std::vector<unsigned int> { 1, 2 });
  CHECK(elementsOf(copy) == std::vector<unsigned int> { 1, 2, 3 });

  v = copy;
  CHECK(elementsOf(v) == std::vector<unsigned int> { 1, 2, 3 });

  const SlimVector<unsigned int> moved(std::move(v));
  CHECK(elementsOf(moved) == std::vector<unsigned int> { 1, 2, 3 });

  copy = SlimVector<unsigned int>();
  CHECK(copy.empty());
}

TEST_CASE("SlimVector can be filled again after a clear")
{
  SlimVector<unsigned int> v;
  v.clear();
  v.push_back(1);
  v.clear();
  CHECK(v.empty());
  v.push_back(2);
  CHECK(elementsOf(v) == std::vector<unsigned int> { 2 });
}
