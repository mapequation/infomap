/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef VIRTUAL_MODULE_EDGES_H_
#define VIRTUAL_MODULE_EDGES_H_

#include "InfoEdge.h"
#include "InfoNode.h"
#include "VirtualLeafEdges.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace infomap {

/**
 * The edges between the modules of leaf nodes that have virtual edges (VirtualLeafEdges), summed
 * from those when asked for instead of stored.
 *
 * The first passes of a search join the leaf nodes in small modules, which have nearly as many
 * links between them as the leaf nodes. Stored as edges those take several times the memory of the
 * rest of the network. Here a module has no edges of its own: they are written to scratch space
 * from the edges of its nodes, in the order and with the flow that ModuleLinks gives stored edges,
 * to the last bit, so a search reads the same network either way.
 *
 * Merging the modules adds a level: the edges of a module are then the sums of those of the
 * modules merged into it, which are sums themselves. The modules are known by their ids on each
 * level, as those merged are no longer in the tree.
 */
class VirtualModuleEdges {
public:
  using Scratch = VirtualLeafEdges::Scratch;

  explicit VirtualModuleEdges(const VirtualLeafEdges& leafEdges) : m_leafEdges(leafEdges) {}

  // The number of links between the modules of the highest level
  struct Degrees {
    std::vector<unsigned int> out;
    std::vector<unsigned int> in;
  };

  // Add the modules made of the nodes of the level below, which are the leaf nodes for the first
  // level. Each of those has the index of its module. A module without nodes is null. The
  // degrees are by module index.
  void addLevel(const std::vector<InfoNode*>& nodes, const std::vector<InfoNode*>& modules, const Degrees& degrees);

  // Then write the ids to the modules, as their state ids. A node of the level below that becomes
  // a module has to be read before that.
  void giveIds() const noexcept;

  // Whether the node is one of the modules of the highest level
  bool owns(const InfoNode& node) const noexcept
  {
    return idOf(node) < m_modules.size() && m_modules[idOf(node)] == &node;
  }

  unsigned int outDegree(const InfoNode& module) const noexcept { return m_degrees.out[idOf(module)]; }
  unsigned int inDegree(const InfoNode& module) const noexcept { return m_degrees.in[idOf(module)]; }

  // The edges from the module by ascending target, and to it by ascending source. They are summed
  // in memory of this object, so only one thread can ask for them.
  EdgeRange outEdges(const InfoNode& module, Scratch& scratch) const;
  EdgeRange inEdges(const InfoNode& module, Scratch& scratch) const;

  // Give the modules edges of their own. They are not owned after this.
  void store();

private:
  // A module has no state id of its own
  static unsigned int idOf(const InfoNode& module) noexcept { return module.stateId; }

  // The flow on a link to or from a node of a level, by its id
  struct Link {
    unsigned int node;
    double flow;
  };

  // A part of the flow on a link to a module
  struct Term {
    unsigned int module; // The source
    unsigned int source; // The source node
    unsigned int target; // The target node
    double flow;
  };

  // A term of a sum of three or more, with its place in that sum
  struct Part {
    std::uint64_t order;
    double flow;
  };

  struct Sum {
    double flow;
    unsigned int numTerms;
    unsigned int partsEnd; // Where the terms go when they are placed next to each other
  };

  // Adds up flow by module, and lists the sums by ascending module without a sort: a bit for each
  // module tells which have a sum, and a bit for each word of those tells which words to read
  class Sums {
  public:
    void resize(std::size_t numModules);
    void add(unsigned int module, double flow) noexcept
    {
      Sum& sum = m_sums[module];
      if (sum.numTerms++ == 0) {
        sum.flow = flow;
        m_haveSum[module / 64] |= std::uint64_t { 1 } << (module % 64);
        m_haveWord[module / 4096] |= std::uint64_t { 1 } << (module / 64 % 64);
      } else {
        sum.flow += flow;
      }
    }
    Sum& operator[](unsigned int module) noexcept { return m_sums[module]; }
    // Then start over
    void moveTo(std::vector<Link>& links);

  private:
    std::vector<Sum> m_sums;
    std::vector<std::uint64_t> m_haveSum;
    std::vector<std::uint64_t> m_haveWord;
  };

  struct Level {
    std::vector<unsigned int> moduleOf; // of each node of the level below
    std::vector<unsigned int> place; // of each node of the level below in the network, or empty if by id
    // The nodes of module m, in the order of the network, are those from start[m] up to start[m + 1]
    std::vector<unsigned int> start;
    std::vector<unsigned int> nodes;

    // Memory to sum the links of one module in, and the links that it is asked for by the level above
    mutable Sums sums;
    mutable std::vector<Term> terms;
    mutable std::vector<Part> parts;
    mutable std::vector<unsigned int> groups;
    mutable std::vector<Link> links;

    unsigned int placeOf(unsigned int node) const noexcept { return place.empty() ? node : place[node]; }
  };

  // Write the links of a module on a level, counted from 1, by ascending id at the other end
  const std::vector<Link>& sumLinksFrom(std::size_t level, unsigned int module) const;
  const std::vector<Link>& sumLinksTo(std::size_t level, unsigned int module) const;

  static void sumInOrder(const Level& level);

  EdgeRange toEdges(const std::vector<Link>& links, Scratch& scratch, unsigned int numEdges) const;

  const VirtualLeafEdges& m_leafEdges;
  std::vector<Level> m_levels;
  mutable Scratch m_leafScratch;
  // On the highest level, by id
  std::vector<InfoNode*> m_modules;
  Degrees m_degrees;
};

} // namespace infomap

#endif // VIRTUAL_MODULE_EDGES_H_
