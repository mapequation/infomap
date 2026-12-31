/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef CSR_LINKS_H_
#define CSR_LINKS_H_

#include "../utils/Range.h"

#include <cstddef>
#include <deque>
#include <vector>

namespace infomap {

// A link as entered, by the ids of its end nodes
struct LinkTriple {
  unsigned int source;
  unsigned int target;
  double weight;
};

// Throws std::invalid_argument unless the weight is finite and not negative. Any other
// weight makes the flow meaningless, without an error anywhere.
void requireLinkWeight(unsigned int source, unsigned int target, double weight);

/**
 * The index of a node id among ascending ids. Looks ids up in a table when they are dense
 * enough, since a binary search for each end of each link mispredicts its way through them.
 * Every id looked up has to be among them.
 */
class NodeIndexer {
public:
  explicit NodeIndexer(const std::vector<unsigned int>& nodeIds);

  unsigned int operator()(unsigned int id) const { return m_indexById.empty() ? search(id) : m_indexById[id]; }

private:
  unsigned int search(unsigned int id) const;

  const std::vector<unsigned int>& m_nodeIds;
  std::vector<unsigned int> m_indexById;
};

/**
 * Links between nodes given by index, in compressed sparse rows: one row per source node,
 * sorted on target index, with at most one link for each pair of source and target.
 *
 * The links can be read as entered, or in an undirected view where a link a b and its
 * opposite link b a are one link in the row of the lower index.
 */
class CsrLinks {
public:
  // --- Build: start(), then add() by ascending source and target, then finish() ---
  void start(unsigned int numNodes, std::size_t maxNumLinks);
  void add(unsigned int source, unsigned int target, double weight)
  {
    endRowsBefore(source);
    m_targets.push_back(target);
    m_weights.push_back(weight);
  }
  // Ends the rows. The links have no flow.
  void endRows() { endRowsBefore(static_cast<unsigned int>(m_offsets.size()) - 1); }
  // Ends the rows and gives every link zero flow. The flows are not allocated until then,
  // so that what the links are built from can be released first.
  void finish();

  // Builds the rows, without flow, of links given by node index in the order they came, and
  // frees them. Parallel links are summed in that order. Returns the number of self-links.
  unsigned int buildFrom(std::vector<LinkTriple>& links, unsigned int numNodes);

  // Add rows without links after the others
  void addEmptyRows(std::size_t numRows) { m_offsets.resize(m_offsets.size() + numRows, numLinks()); }

  // Remove the links but keep their memory for the next build
  void clear();
  // Remove the links and free their memory
  void release();
  // Free the weights, when all that needs them has read them. The links keep their targets and flow.
  void releaseWeights() { std::vector<double>().swap(m_weights); }

  // --- Read ---
  bool empty() const noexcept { return m_targets.empty(); }
  bool haveWeights() const noexcept { return m_weights.size() == m_targets.size(); }
  unsigned int numLinks() const noexcept { return static_cast<unsigned int>(m_targets.size()); }
  // The positions of the links from a node
  IndexRange row(unsigned int node) const { return rowPositions(m_offsets, node); }
  // Their targets, in ascending order
  Range<const unsigned int*> targetsOf(unsigned int node) const { return rowOf(m_targets, m_offsets, node); }
  unsigned int outDegree(unsigned int node) const { return m_offsets[node + 1] - m_offsets[node]; }
  unsigned int target(std::size_t link) const { return m_targets[link]; }
  double weight(std::size_t link) const { return m_weights[link]; }
  double flow(std::size_t link) const { return m_flows[link]; }
  double& flow(std::size_t link) { return m_flows[link]; }

  const std::vector<unsigned int>& targets() const noexcept { return m_targets; }
  const std::vector<double>& flows() const noexcept { return m_flows; }

  // --- Undirected view ---
  // Sum each link into its opposite link, where there is one. Clears the flows if there was any.
  void sumOppositeLinks();
  // Bring the links back as entered, bit for bit. Clears the flows if any link was summed.
  void restoreOppositeLinks();
  // The number of links summed into their opposite link. Zero for the links as entered.
  unsigned int numSummedLinks() const noexcept { return static_cast<unsigned int>(m_summedLinks.size()); }

private:
  // A link that was summed into its opposite link, and the weight that link had before
  struct SummedLink {
    unsigned int source;
    unsigned int target;
    double weight;
    double oppositeWeight;
  };

  void endRowsBefore(unsigned int node)
  {
    while (m_currentRow < node)
      m_offsets[++m_currentRow] = numLinks();
  }
  // The position of a link that exists
  std::size_t find(unsigned int source, unsigned int target) const;

  std::vector<unsigned int> m_offsets; // size numNodes + 1
  std::vector<unsigned int> m_targets;
  std::vector<double> m_weights;
  std::vector<double> m_flows;
  unsigned int m_currentRow = 0; // while building
  // By ascending source and target. A deque, to not copy them all when it grows.
  std::deque<SummedLink> m_summedLinks;
};

} // namespace infomap

#endif // CSR_LINKS_H_
