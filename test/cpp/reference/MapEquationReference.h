/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MAP_EQUATION_REFERENCE_H_
#define MAP_EQUATION_REFERENCE_H_

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <utility>
#include <vector>

/**
 * The map equation written from its derivation, for tests to compare the objectives with.
 *
 * It uses nothing from src/, and must not: it is only worth something as long as it can not have the
 * same fault. It takes the walk itself (how often each node is visited, how often each step is taken)
 * and prices each codebook from the leaf nodes in it. Nothing is carried over from one partition or
 * level to the next, so it is slow, and has none of the bookkeeping that a fast search can get wrong.
 *
 * A module has one codebook, with a codeword for each child and one to leave the module. If the
 * codewords are used at the rates u, the codebook takes
 *
 *     C(u) = plogp(sum u) - sum plogp(u)
 *
 * bits per step of the walk, and the codelength of a tree is the sum over its codebooks.
 *
 * What a search has to minimize follows from that. A search groups atoms, which are nodes or whole
 * modules, that together are the leaf nodes U. How they are grouped changes no codebook but the one
 * of U and those of the groups, so the codelengths of two trees that differ in it differ by
 *
 *     L_U(groups) = C(enter rate of each group, exit rate of U)
 *                 + sum over groups C(codeword rate of each atom in it, exit rate of the group)
 *
 * The rate of an atom is its visit rate if it is a node, and its enter rate if it is a module.
 */
namespace infomap {
namespace reference {

  using Leaves = std::vector<unsigned int>; // The numbers of some leaf nodes

  inline double plogp(double p) { return p > 0.0 ? p * std::log2(p) : 0.0; }

  // One leaf node: a node, or a state node in a network of higher order
  struct Leaf {
    double flow = 0.0;
    unsigned int physicalId = 0;
    unsigned int layer = 0;
    int category = -1; // Its meta data
    bool isOnRightSide = false; // Of a bipartite network
    // How often the walk teleports from here, and the share of the teleportation that lands here:
    // of all in the network, or of that within the layer
    double teleportFlow = 0.0;
    double teleportWeight = 0.0;
  };

  // How often a step from one leaf node to another is coded
  struct Step {
    unsigned int from;
    unsigned int to;
    double rate;
  };

  // What the code is, beside the map equation
  struct Coding {
    bool teleportationIsCoded = false;
    bool teleportsWithinLayers = false;
    // State nodes of one physical node share a codeword in a module at the bottom
    bool sharesPhysicalCodewords = false;
    // Meta data: this times the codebook of the categories in each module at the bottom
    double metaDataRate = 0.0;
    bool metaDataIsWeightedByFlow = true;
    // Entropy correction: bits for each codeword but one, in each codebook
    double bitsPerParameter = 0.0;
    // One bit for each top module more or fewer than this
    unsigned int preferredNumModules = 0;
    // Lossy: a module at the bottom can be a noise module, that does not name its nodes
    bool isLossy = false;
    double lambda = 0.0;
    // The coder knows which side of a bipartite network the walk is on, and is wrong at this rate
    bool remembersSides = false;
    double flippingRate = 0.0;
  };

  // The rate of a codeword, divided on the side that the walk steps to
  struct Rate {
    double left = 0.0;
    double right = 0.0;

    void add(double rate, bool toRightSide) { (toRightSide ? right : left) += rate; }
    double sum() const { return left + right; }
  };

  struct Crossings {
    Rate enter;
    Rate exit;
  };

  class MapEquation {
  public:
    MapEquation(std::vector<Leaf> leaves, std::vector<Step> steps, Coding coding)
        : m_leaves(std::move(leaves)), m_steps(std::move(steps)), m_coding(coding)
    {
      // The entropy of the next step from each node, per visit
      std::vector<std::map<unsigned int, double>> next(m_leaves.size());
      for (const Step& step : m_steps) {
        if (step.from != step.to)
          next[step.from][step.to] += step.rate;
      }
      for (const auto& rates : next) {
        std::vector<double> codewords;
        for (const auto& rate : rates)
          codewords.push_back(rate.second);
        const double use = sum(codewords);
        m_nextStepEntropy.push_back(use > 0.0 ? codebook(codewords) / use : 0.0);
      }
    }

    std::size_t numLeaves() const { return m_leaves.size(); }
    const Leaf& leaf(unsigned int i) const { return m_leaves[i]; }
    const Coding& coding() const { return m_coding; }

    // The bits per step of a codebook with codewords used at these rates
    static double codebook(const std::vector<double>& rates)
    {
      double sumTerms = 0.0;
      for (const double rate : rates)
        sumTerms += plogp(rate);
      return plogp(sum(rates)) - sumTerms;
    }

    /**
     * How often the walk enters and exits each group of leaf nodes. A leaf node in no group has the
     * number of groups. Teleporting is a step as any other, from a to b with the rate t_a w_b, so
     * that from group M to the rest is a product of sums.
     */
    std::vector<Crossings> crossings(const std::vector<unsigned int>& groupOf, unsigned int numGroups) const
    {
      std::vector<Crossings> groups(numGroups + 1);
      for (const Step& step : m_steps) {
        const unsigned int from = groupOf[step.from];
        const unsigned int to = groupOf[step.to];
        if (from == to)
          continue;
        const bool toRightSide = m_leaves[step.to].isOnRightSide;
        groups[from].exit.add(step.rate, toRightSide);
        groups[to].enter.add(step.rate, toRightSide);
      }
      if (m_coding.teleportationIsCoded)
        addTeleportation(groupOf, groups);
      groups.pop_back();
      return groups;
    }

    Crossings crossings(const Leaves& group) const
    {
      std::vector<unsigned int> groupOf(m_leaves.size(), 1);
      for (const unsigned int leaf : group)
        groupOf[leaf] = 0;
      return crossings(groupOf, 1)[0];
    }

    // The walk can leave any module but one that has all nodes, on whichever level that is
    bool canBeLeft(const Leaves& module) const { return module.size() < m_leaves.size(); }

    // The codebook of a module of modules. The root is a module that has all nodes.
    double indexCodebook(const Leaves& module, const std::vector<Leaves>& children) const
    {
      return indexCodebook(module, crossings(module).exit, crossingsOf(children));
    }

    // The codebook of a module of nodes
    double leafCodebook(const Leaves& module) const { return leafCodebook(module, crossings(module).exit); }

    // What it takes to name the nodes of a module when the walk is on one of them
    double codelengthOfNames(const Leaves& module) const { return codebook(codewordsOfNodes(module)); }

    // What a partition with this many top modules costs beside its codebooks
    double preferenceCost(unsigned int numTopModules) const
    {
      if (m_coding.preferredNumModules == 0)
        return 0.0;
      return std::abs(static_cast<double>(numTopModules) - static_cast<double>(m_coding.preferredNumModules));
    }

    std::vector<Crossings> crossingsOf(const std::vector<Leaves>& groups) const
    {
      const auto numGroups = static_cast<unsigned int>(groups.size());
      std::vector<unsigned int> groupOf(m_leaves.size(), numGroups);
      for (unsigned int i = 0; i < numGroups; ++i) {
        for (const unsigned int leaf : groups[i])
          groupOf[leaf] = i;
      }
      return crossings(groupOf, numGroups);
    }

    double indexCodebook(const Leaves& module, const Rate& exit, const std::vector<Crossings>& children) const
    {
      std::vector<Rate> codewords;
      codewords.reserve(children.size() + 1);
      for (const Crossings& child : children)
        codewords.push_back(child.enter);
      codewords.push_back(exit);
      return codebook(codewords) + parameterCost(children.size(), canBeLeft(module));
    }

    double leafCodebook(const Leaves& module, const Rate& exit) const
    {
      std::vector<Rate> codewords = codewordsOfNodes(module);
      codewords.push_back(exit);
      return codebook(codewords) + parameterCost(module.size(), canBeLeft(module)) + metaDataCost(module) - noiseGain(module);
    }

  private:
    std::vector<Rate> codewordsOfNodes(const Leaves& module) const
    {
      std::vector<Rate> codewords;
      if (m_coding.sharesPhysicalCodewords) {
        std::map<unsigned int, Rate> physicalNodes;
        for (const unsigned int i : module)
          physicalNodes[m_leaves[i].physicalId].add(m_leaves[i].flow, m_leaves[i].isOnRightSide);
        for (const auto& node : physicalNodes)
          codewords.push_back(node.second);
      } else {
        for (const unsigned int i : module) {
          codewords.emplace_back();
          codewords.back().add(m_leaves[i].flow, m_leaves[i].isOnRightSide);
        }
      }
      return codewords;
    }

    static double sum(const std::vector<double>& values)
    {
      double total = 0.0;
      for (const double value : values)
        total += value;
      return total;
    }

    // With memory of the sides there are two codebooks, one for the steps to each side. The coder
    // takes the wrong one at the flipping rate.
    double codebook(const std::vector<Rate>& rates) const
    {
      std::vector<double> first;
      std::vector<double> second;
      const double wrong = m_coding.flippingRate;
      for (const Rate& rate : rates) {
        if (!m_coding.remembersSides) {
          first.push_back(rate.sum());
          continue;
        }
        first.push_back((1 - wrong) * rate.left + wrong * rate.right);
        second.push_back(wrong * rate.left + (1 - wrong) * rate.right);
      }
      return codebook(first) + codebook(second);
    }

    double parameterCost(std::size_t numChildren, bool hasExitCodeword) const
    {
      const double numCodewords = static_cast<double>(numChildren) + (hasExitCodeword ? 1.0 : 0.0);
      return m_coding.bitsPerParameter * std::max(numCodewords - 1.0, 0.0);
    }

    double metaDataCost(const Leaves& module) const
    {
      if (m_coding.metaDataRate == 0.0)
        return 0.0;
      std::map<int, double> categories;
      for (const unsigned int i : module)
        categories[m_leaves[i].category] += m_coding.metaDataIsWeightedByFlow ? m_leaves[i].flow : 1.0 / static_cast<double>(m_leaves.size());
      std::vector<double> rates;
      for (const auto& category : categories)
        rates.push_back(category.second);
      return m_coding.metaDataRate * codebook(rates);
    }

    // A noise module has one codeword for all of its nodes. It saves their names, and pays lambda
    // for each bit that is then not known of the next step.
    double noiseGain(const Leaves& module) const
    {
      if (!m_coding.isLossy)
        return 0.0;
      std::vector<double> visits;
      double notKnown = 0.0;
      for (const unsigned int i : module) {
        visits.push_back(m_leaves[i].flow);
        notKnown += m_leaves[i].flow * m_nextStepEntropy[i];
      }
      return std::max(0.0, codebook(visits) - m_coding.lambda * notKnown);
    }

    void addTeleportation(const std::vector<unsigned int>& groupOf, std::vector<Crossings>& groups) const
    {
      struct Teleportation {
        double flow = 0.0;
        double weight = 0.0;
      };
      // For each layer, or all of the network as one: of all nodes, and of those in each group
      std::map<unsigned int, Teleportation> layers;
      std::map<std::pair<unsigned int, unsigned int>, Teleportation> groupsInLayers;
      for (std::size_t i = 0; i < m_leaves.size(); ++i) {
        const Leaf& leaf = m_leaves[i];
        const unsigned int layer = m_coding.teleportsWithinLayers ? leaf.layer : 0;
        for (Teleportation* teleportation : { &layers[layer], &groupsInLayers[{ layer, groupOf[i] }] }) {
          teleportation->flow += leaf.teleportFlow;
          teleportation->weight += leaf.teleportWeight;
        }
      }
      for (const auto& entry : groupsInLayers) {
        const Teleportation& layer = layers[entry.first.first];
        const Teleportation& inGroup = entry.second;
        Crossings& group = groups[entry.first.second];
        group.exit.left += inGroup.flow * (layer.weight - inGroup.weight);
        group.enter.left += (layer.flow - inGroup.flow) * inGroup.weight;
      }
    }

    std::vector<Leaf> m_leaves;
    std::vector<Step> m_steps;
    std::vector<double> m_nextStepEntropy;
    Coding m_coding;
  };

} // namespace reference
} // namespace infomap

#endif // MAP_EQUATION_REFERENCE_H_
