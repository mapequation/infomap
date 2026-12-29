/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MODULE_LINKS_H_
#define MODULE_LINKS_H_

#include "DenseNodes.h"
#include "../../core/VirtualModuleEdges.h"
#include "../../utils/LinkQueue.h"

#include <cstddef>
#include <vector>

namespace infomap {

class PartitionTree;

/**
 * The links between modules: the sum of the links between their nodes, by source module and then
 * by target module.
 *
 * The links of each pair of modules are added up in the order of the network, so the sums are
 * the same as with a sorted map of the pairs, to the last bit. The memory is what matters here,
 * as every link of the network can be one between modules.
 */
class ModuleLinks {
public:
  explicit ModuleLinks(unsigned int numModules) : m_numModules(numModules) {}

  // Read the links of the nodes. The nodes are not needed after this. An undirected
  // link counts as one from the module with the lower index.
  void read(const std::vector<InfoNode*>& nodes, const PartitionTree& tree, const DenseNodes& dense, bool undirected);

  // Then add them up
  void sum();

  // Do both for nodes whose links are made on demand, one node at a time. A list of all links
  // would take the memory that is saved by not storing them. If there are more than maxLinks
  // summed links, they are only counted.
  void sumLinksOnDemand(const std::vector<InfoNode*>& nodes, const PartitionTree& tree, std::size_t maxLinks);

  // Whether they are only counted, and then the number of links from and to each module
  bool areOnlyCounted() const noexcept { return m_areOnlyCounted; }
  VirtualModuleEdges::Degrees degrees() const;

  // Give the links to the modules, by module index. A module without nodes is null.
  void addTo(const std::vector<InfoNode*>& modules);

private:
  struct Link {
    unsigned int target; // Module
    double flow;

    Link& operator+=(const Link& other)
    {
      flow += other.flow;
      return *this;
    }
    bool operator<(const Link& other) const { return target < other.target; }
  };

  unsigned int m_numModules;
  // The links from module m are those from m_start[m] up to m_start[m + 1] in m_links or, if
  // made on demand, in m_queue
  std::vector<unsigned int> m_start;
  std::vector<Link> m_links;
  LinkQueue<Link> m_queue;
  bool m_isQueued = false;
  bool m_areOnlyCounted = false;
  std::vector<unsigned int> m_inDegree;
};

} // namespace infomap

#endif // MODULE_LINKS_H_
