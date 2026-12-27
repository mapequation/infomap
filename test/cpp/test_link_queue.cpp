#include "vendor/doctest.h"

#include "utils/LinkQueue.h"

using infomap::LinkQueue;

TEST_CASE("LinkQueue gives back its links in order across blocks")
{
  // More than two blocks of 65536 links, the last one not full
  constexpr unsigned int numLinks = 150000;
  LinkQueue links;
  for (unsigned int i = 0; i < numLinks; ++i)
    links.push({ i, 0.5 * i });
  unsigned int numInOrder = 0;
  for (unsigned int i = 0; i < numLinks; ++i) {
    const auto link = links.pop();
    if (link.first == i && link.second == 0.5 * i)
      ++numInOrder;
  }
  CHECK(numInOrder == numLinks);
}
