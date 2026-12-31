/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef STATE_LINKS_H_
#define STATE_LINKS_H_

#include "CsrLinks.h"
#include "ImplicitLinks.h"

#include <cstddef>
#include <map>
#include <memory>
#include <stdexcept>
#include <vector>

namespace infomap {

/**
 * The links of a state network.
 *
 * Links are entered by the ids of their nodes, and read by node index once they are built
 * for the nodes of the network. They are held in one form at a time:
 *
 *  - Entered: a flat list, which only grows. Parallel links are summed when it is built.
 *  - Editable: a nested map, from the first time a link is removed.
 *  - Built: sorted rows (CsrLinks). The list is released, while the map is kept.
 *  - Factored: the links of a relaxed multilayer network (ImplicitLinks), always built.
 *
 * To change links that are built, or the nodes they are built for, they are reopened first,
 * which takes them back to the list or the map.
 */
class StateLinks {
public:
  // Sums and counts of the links added. A link merged into a parallel link counts once.
  struct Totals {
    unsigned int numLinks = 0;
    unsigned int numAggregatedLinks = 0;
    double sumLinkWeight = 0.0;
    // Distinct self-links after aggregation, like numLinks, so that they can be compared.
    // numSelfLinksFound counts every occurrence.
    unsigned int numSelfLinks = 0;
    unsigned int numSelfLinksFound = 0;
    double sumSelfLinkWeight = 0.0;
    double linkWeightAdded = 0.0;
    // Below the weight threshold
    unsigned int numLinksIgnored = 0;
    double linkWeightIgnored = 0.0;
  };

  // --- Edit, by node id ---
  // Returns false if the link was merged into a parallel link. That is only known at once in
  // the editable form, so otherwise it returns true.
  bool add(unsigned int sourceId, unsigned int targetId, double weight);
  // Count a link that is not added, as it is too light or a self-link
  void countIgnored(double weight);
  void countSkippedSelfLink(double weight);
  // Returns false if there is no such link. The links have to be built or editable.
  bool remove(unsigned int sourceId, unsigned int targetId);
  void setFactored(std::unique_ptr<ImplicitLinks::Build> build, unsigned long long numLinks, unsigned int numSelfLinks, std::vector<unsigned int> nodeIds);

  // Removes the links, but the totals keep describing them. There is nothing to build then.
  void release();
  // Frees the weights of links that are built, which then have their flow only
  void releaseWeights() { m_rows.releaseWeights(); }
  void clear() { *this = StateLinks(); }

  // --- Change form ---
  bool isBuilt() const { return m_isBuilt; }
  bool isEditable() const { return m_isEditable; }
  bool isFactored() const { return m_factored != nullptr; }
  bool empty() const { return !m_isEditable && !m_factored && m_entered.empty() && m_rows.empty(); }

  // Build the links for the nodes with these ids, in ascending order. Each link has to be
  // between two of them.
  void build(std::vector<unsigned int> nodeIds);
  // Add nodes without links to those that the links are built for, with larger ids than they have
  void addNodesWithoutLinks(const std::vector<unsigned int>& nodeIds);
  // Take links that are built back to the form they are built from
  void reopen();
  // List each link that the factored form stands for. Throws if they are too many.
  void listFactoredLinks();
  // Read a link a b and its opposite link b a as one link, or read the links as entered.
  // The links have to be built, and not be factored if undirected.
  void setUndirectedView(bool undirected);

  // --- Read, by node index. The links have to be built. ---
  const std::vector<unsigned int>& nodeIds() const { return m_nodeIds; }
  // Empty for links in factored form
  const CsrLinks& rows() const { return m_rows; }
  const ImplicitLinks& factored() const { return *m_factored; }
  ImplicitLinks& factored() { return *m_factored; }
  std::shared_ptr<const ImplicitLinks> sharedFactored() const { return m_factored; }
  void setFlow(std::size_t link, double flow) { m_rows.flow(link) = flow; }
  double sumFlow() const;

  // Calls fn(source, target, weight, flow) by ascending source and target
  template <typename Fn>
  void forEach(Fn&& fn) const
  {
    if (m_factored) {
      for (unsigned int s = 0; s < m_factored->numNodes(); ++s)
        m_factored->forEachLinkFrom(s, [&](unsigned int t, double weight, double flow) { fn(s, t, weight, flow); });
      return;
    }
    if (!m_rows.haveWeights())
      throw std::logic_error("StateLinks::forEach() called when the weights are released");
    for (unsigned int s = 0; s < m_nodeIds.size(); ++s) {
      for (const auto e : m_rows.row(s))
        fn(s, m_rows.target(e), m_rows.weight(e), m_rows.flow(e));
    }
  }

  // Calls fn(source, target, flow) in the same order, also when the weights are released
  template <typename Fn>
  void forEachFlow(Fn&& fn) const
  {
    if (m_factored) {
      forEach([&](unsigned int s, unsigned int t, double, double flow) { fn(s, t, flow); });
      return;
    }
    for (unsigned int s = 0; s < m_nodeIds.size(); ++s) {
      for (const auto e : m_rows.row(s))
        fn(s, m_rows.target(e), m_rows.flow(e));
    }
  }

  const Totals& totals() const { return m_totals; }
  // The summed weight of the links from each node, by id. Only nodes with links have one.
  // The links have to be built or editable.
  std::map<unsigned int, double>& outWeights();

private:
  struct WeightAndFlow {
    double weight;
    double flow;
  };
  using OutLinks = std::map<unsigned int, WeightAndFlow>;

  bool addToMap(unsigned int sourceId, unsigned int targetId, double weight);
  void makeEditable();
  void buildFromList();
  void buildFromMap();
  void buildFactored();

  std::vector<LinkTriple> m_entered;
  std::map<unsigned int, OutLinks> m_editable;
  CsrLinks m_rows;
  // Shared with the search, which reads the links from it instead of keeping a copy of
  // each, also after the network has released its links
  std::shared_ptr<ImplicitLinks> m_factored;

  std::vector<unsigned int> m_nodeIds; // that the links are built for
  std::map<unsigned int, double> m_outWeights; // derived when read, but kept up to date if editable
  Totals m_totals;
  bool m_isEditable = false;
  bool m_isBuilt = false;
};

} // namespace infomap

#endif // STATE_LINKS_H_
