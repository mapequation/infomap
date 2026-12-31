/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef FLOW_REFERENCE_H_
#define FLOW_REFERENCE_H_

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

/**
 * The flow models written from their definitions, for tests to compare the flow of a run with.
 *
 * It uses nothing from src/, and must not: it is only worth something as long as it can not have the
 * same fault. Every model is written as a full matrix of the probability to step from each node to
 * each other one, teleportation and priors too, and its stationary flow is solved as a system of
 * linear equations. That is slow, but there is no iteration that can stop too early, and no sum over
 * the teleportation that can be taken over the wrong nodes.
 *
 * Sources:
 * - Teleportation: Lambiotte & Rosvall, PRE 85, 056107 (2012)
 * - Regularized: Smiljanic, Blocker, Edler & Rosvall, J. Complex Netw. 9, cnab044 (2021)
 * - Relaxation between layers: De Domenico, Lancichinetti, Arenas & Rosvall, PRX 5, 011027 (2015)
 * - Markov time: Kheirkhahzadeh, Lancichinetti & Rosvall, PRE 93, 032309 (2016)
 * What is not in them is a choice of Infomap's, and is said where it is used.
 */
namespace infomap {
namespace reference {

  using Vector = std::vector<double>;

  class Matrix {
  public:
    explicit Matrix(std::size_t size = 0) : m_size(size), m_values(size * size, 0.0) {}

    std::size_t size() const { return m_size; }
    double& operator()(std::size_t row, std::size_t column) { return m_values[row * m_size + column]; }
    double operator()(std::size_t row, std::size_t column) const { return m_values[row * m_size + column]; }

    double rowSum(std::size_t row) const
    {
      double sum = 0.0;
      for (std::size_t column = 0; column < m_size; ++column)
        sum += (*this)(row, column);
      return sum;
    }

    double columnSum(std::size_t column) const
    {
      double sum = 0.0;
      for (std::size_t row = 0; row < m_size; ++row)
        sum += (*this)(row, column);
      return sum;
    }

    double sum() const
    {
      double sum = 0.0;
      for (const double value : m_values)
        sum += value;
      return sum;
    }

  private:
    std::size_t m_size;
    std::vector<double> m_values;
  };

  template <typename T>
  double sumOf(const std::vector<T>& values)
  {
    double sum = 0.0;
    for (const T value : values)
      sum += value;
    return sum;
  }

  // The p with p = p * steps and sum 1, by Gaussian elimination
  inline Vector stationaryFlow(const Matrix& steps)
  {
    const std::size_t n = steps.size();
    // One of the balances follows from the others, and gives way to the sum
    std::vector<Vector> rows(n, Vector(n + 1, 0.0));
    for (std::size_t i = 0; i + 1 < n; ++i) {
      for (std::size_t j = 0; j < n; ++j)
        rows[i][j] = steps(j, i) - (i == j ? 1.0 : 0.0);
    }
    rows[n - 1].assign(n + 1, 1.0);

    for (std::size_t column = 0; column < n; ++column) {
      const auto pivot = std::max_element(rows.begin() + column, rows.end(), [&](const Vector& a, const Vector& b) { return std::abs(a[column]) < std::abs(b[column]); });
      std::swap(rows[column], *pivot);
      if (std::abs(rows[column][column]) < 1e-14)
        throw std::logic_error("FlowReference: the walk has no unique stationary flow");
      for (std::size_t i = 0; i < n; ++i) {
        if (i == column)
          continue;
        const double factor = rows[i][column] / rows[column][column];
        for (std::size_t j = column; j <= n; ++j)
          rows[i][j] -= factor * rows[column][j];
      }
    }
    Vector flow(n);
    for (std::size_t i = 0; i < n; ++i)
      flow[i] = rows[i][n] / rows[i][i];
    return flow;
  }

  // ---------------------------------- The network ----------------------------------

  struct Link {
    unsigned int from;
    unsigned int to;
    double weight;
  };

  // The weight of the links between each pair of nodes, as the walk can take them, and how many
  // links each node has
  struct WalkedNetwork {
    Matrix weight;
    std::vector<unsigned int> numOutLinks;
    std::vector<unsigned int> numInLinks;
    unsigned int numLinks = 0;
    unsigned int sumDegree = 0; // Two for each link, and one for a self-link

    WalkedNetwork(unsigned int numNodes, const std::vector<Link>& links, bool isUndirected)
        : weight(numNodes), numOutLinks(numNodes, 0), numInLinks(numNodes, 0)
    {
      // Links between the same nodes are one link, also a -> b and b -> a if they have no direction
      std::map<std::pair<unsigned int, unsigned int>, double> merged;
      for (const Link& link : links)
        merged[isUndirected && link.to < link.from ? std::make_pair(link.to, link.from) : std::make_pair(link.from, link.to)] += link.weight;
      for (const auto& link : merged) {
        const unsigned int from = link.first.first;
        const unsigned int to = link.first.second;
        add(from, to, link.second);
        if (isUndirected && from != to)
          add(to, from, link.second);
        ++numLinks;
        sumDegree += from == to ? 1 : 2;
      }
    }

  private:
    void add(unsigned int from, unsigned int to, double linkWeight)
    {
      weight(from, to) += linkWeight;
      ++numOutLinks[from];
      ++numInLinks[to];
    }
  };

  // ------------------------------------- The flow -------------------------------------

  struct Flow {
    Vector visits; // How often the walk visits each node
    Matrix steps; // How often it steps along the links from one node to another
    // How often it teleports from each node, if that is coded, and the share of the teleportation
    // that lands on each node: of all in the network, or of that within its layer
    Vector teleports;
    Vector landings;
    // How often it teleports from one node to another, if where it lands depends on where it starts.
    // Empty otherwise.
    Matrix teleportSteps;
  };

  // Each step is taken in proportion to the weights
  inline Matrix stepProbabilities(const Matrix& weight)
  {
    Matrix steps(weight.size());
    for (std::size_t a = 0; a < weight.size(); ++a) {
      const double sum = weight.rowSum(a);
      for (std::size_t b = 0; b < weight.size() && sum > 0.0; ++b)
        steps(a, b) = weight(a, b) / sum;
    }
    return steps;
  }

  // The visits are the steps that end at each node
  inline Flow flowOfSteps(Matrix steps)
  {
    Flow flow;
    const double sum = steps.sum();
    for (std::size_t b = 0; b < steps.size(); ++b) {
      flow.visits.push_back(steps.columnSum(b) / sum);
      for (std::size_t a = 0; a < steps.size(); ++a)
        steps(a, b) /= sum;
    }
    flow.steps = std::move(steps);
    return flow;
  }

  // Without directions every link is walked as often both ways, and each node is visited in
  // proportion to the weight of its links. With --flow-model rawdir and the like, the weights of the
  // directed links are how often they are walked. Both follow from the weights alone.
  inline Flow weightsAsFlow(const WalkedNetwork& network) { return flowOfSteps(network.weight); }

  struct Teleportation {
    double rate = 0.15;
    bool isCoded = false;
    bool isToNodes = false; // And not to links
  };

  // The walk along the given steps, that teleports to land on the nodes in proportion to the landings
  inline Flow teleportingFlow(const Matrix& alongLinks, Vector landings, const Teleportation& teleportation)
  {
    const std::size_t n = alongLinks.size();
    const double sumLandings = sumOf(landings);
    for (double& landing : landings)
      landing /= sumLandings;

    Vector rate(n);
    Matrix all(n);
    for (std::size_t a = 0; a < n; ++a) {
      rate[a] = alongLinks.rowSum(a) > 0.0 ? teleportation.rate : 1.0;
      for (std::size_t b = 0; b < n; ++b)
        all(a, b) = (1 - rate[a]) * alongLinks(a, b) + rate[a] * landings[b];
    }
    const Vector visits = stationaryFlow(all);

    Matrix steps(n);
    for (std::size_t a = 0; a < n; ++a) {
      for (std::size_t b = 0; b < n; ++b)
        steps(a, b) = visits[a] * (1 - rate[a]) * alongLinks(a, b);
    }
    if (!teleportation.isCoded)
      return flowOfSteps(std::move(steps));

    Flow flow;
    flow.visits = visits;
    flow.steps = std::move(steps);
    flow.landings = landings;
    for (std::size_t a = 0; a < n; ++a)
      flow.teleports.push_back(visits[a] * rate[a]);
    return flow;
  }

  inline Flow directedFlow(const Matrix& weight, const Teleportation& teleportation)
  {
    const std::size_t n = weight.size();
    // To teleport to a link is to land where it starts, and then walk it. If the teleportation is
    // coded, it lands where the link ends.
    Vector landings(n, 1.0);
    if (!teleportation.isToNodes) {
      for (std::size_t a = 0; a < n; ++a)
        landings[a] = teleportation.isCoded ? weight.columnSum(a) : weight.rowSum(a);
    }
    return teleportingFlow(stepProbabilities(weight), std::move(landings), teleportation);
  }

  // ------------------------------------ Regularized ------------------------------------

  // The mean weight of the links of each node in a group. The paper leaves open what it is for a
  // node without links. Infomap takes the smallest one in the group, or 1 if none there has links.
  inline Vector meanWeights(const Vector& sums, const std::vector<unsigned int>& numLinks, const std::vector<unsigned int>& groups)
  {
    std::map<unsigned int, double> smallest;
    for (std::size_t a = 0; a < sums.size(); ++a) {
      const auto entry = smallest.emplace(groups[a], std::numeric_limits<double>::infinity()).first;
      if (numLinks[a] > 0)
        entry->second = std::min(entry->second, sums[a] / numLinks[a]);
    }
    Vector means(sums.size());
    for (std::size_t a = 0; a < sums.size(); ++a)
      means[a] = numLinks[a] > 0 ? sums[a] / numLinks[a] : std::isinf(smallest[groups[a]]) ? 1.0
                                                                                           : smallest[groups[a]];
    return means;
  }

  struct Prior {
    double strength = 1.0;
    bool haveSelfLinks = true;
  };

  // A weak link from every node to every other one in its group, that stands for links that are not
  // observed. Its weight is connectivity * (mean out-weight of the one) * (mean in-weight of the
  // other) / (mean weight of all links of the group), with the connectivity of each node given.
  struct PriorLinks {
    Matrix weight;
    Vector landings; // Where a step along them ends, if it could end anywhere in the group

    PriorLinks(const WalkedNetwork& network, const std::vector<unsigned int>& groups, const Vector& connectivity, bool haveSelfLinks)
        : weight(network.weight.size()), landings(network.weight.size())
    {
      const std::size_t n = weight.size();
      Vector outWeights(n), inWeights(n);
      std::map<unsigned int, double> sumWeight, numLinks, sumMeans;
      for (std::size_t a = 0; a < n; ++a) {
        outWeights[a] = network.weight.rowSum(a);
        inWeights[a] = network.weight.columnSum(a);
        sumWeight[groups[a]] += outWeights[a];
        numLinks[groups[a]] += network.numOutLinks[a];
      }
      const Vector meanOut = meanWeights(outWeights, network.numOutLinks, groups);
      const Vector meanIn = meanWeights(inWeights, network.numInLinks, groups);
      for (std::size_t a = 0; a < n; ++a)
        sumMeans[groups[a]] += meanIn[a];
      for (std::size_t a = 0; a < n; ++a) {
        landings[a] = meanIn[a] / sumMeans[groups[a]];
        const double meanWeight = numLinks[groups[a]] > 0 ? sumWeight[groups[a]] / numLinks[groups[a]] : 1.0;
        for (std::size_t b = 0; b < n; ++b) {
          if (groups[a] == groups[b] && (haveSelfLinks || a != b))
            weight(a, b) = connectivity[a] * meanOut[a] * meanIn[b] / meanWeight;
        }
      }
    }
  };

  // Walk one step from the given flow, along the links of the network and the prior. A step along a
  // prior link is a teleportation, and is coded.
  //
  // The map equation needs the teleportation as (rate from a) * (share that lands on b). Without
  // prior self-links the steps from a are divided on the others only, by landings[b] / (1 -
  // landings[a]). So the rate from a is the one it steps along the prior at, over (1 - landings[a]).
  inline Flow walkWithPrior(const Vector& from, const Matrix& weight, const PriorLinks& prior, bool haveSelfLinks)
  {
    const std::size_t n = weight.size();
    Flow flow;
    flow.steps = Matrix(n);
    flow.visits.assign(n, 0.0);
    flow.landings = prior.landings;
    for (std::size_t a = 0; a < n; ++a) {
      const double priorWeight = prior.weight.rowSum(a);
      const double sum = weight.rowSum(a) + priorWeight;
      for (std::size_t b = 0; b < n; ++b) {
        flow.steps(a, b) = from[a] * weight(a, b) / sum;
        flow.visits[b] += from[a] * (weight(a, b) + prior.weight(a, b)) / sum;
      }
      flow.teleports.push_back(from[a] * priorWeight / sum / (haveSelfLinks ? 1.0 : 1 - prior.landings[a]));
    }
    return flow;
  }

  inline Matrix sumOf(const Matrix& first, const Matrix& second)
  {
    Matrix sum(first.size());
    for (std::size_t a = 0; a < first.size(); ++a) {
      for (std::size_t b = 0; b < first.size(); ++b)
        sum(a, b) = first(a, b) + second(a, b);
    }
    return sum;
  }

  /**
   * The network and its prior are walked as one network. The prior has the connectivity ln(N) / N,
   * the threshold where a random network becomes connected.
   *
   * In a network of state nodes the prior links them all, whatever their physical nodes, with
   * ln(N) / N^3 for N physical nodes. That is Infomap's choice.
   */
  inline Flow regularizedFlow(const WalkedNetwork& network, unsigned int numPhysicalNodes, const Prior& prior)
  {
    const std::size_t n = network.weight.size();
    const double physical = numPhysicalNodes;
    const double connectivity = numPhysicalNodes < n
        ? std::log(physical) / (physical * physical * physical)
        : std::log(physical) / (prior.haveSelfLinks ? physical : physical - 1);
    const PriorLinks priorLinks(network, std::vector<unsigned int>(n, 0), Vector(n, prior.strength * connectivity), prior.haveSelfLinks);
    const Vector visits = stationaryFlow(stepProbabilities(sumOf(network.weight, priorLinks.weight)));
    return walkWithPrior(visits, network.weight, priorLinks, prior.haveSelfLinks);
  }

  /**
   * The same for a memory network, where a state node also tells which physical node the walk came
   * from. That is the node that the links to it come from.
   *
   * The prior is a link from each state node to each physical node. One from node j to node k has the
   * connectivity ln(N) / N^2, as each node has N states if each can be remembered, and the mean weights
   * are those of the links of the physical nodes. It leads to the state nodes of k that remember j. If
   * several do, they divide it by the weight of the links to them from j, and if none does, all state
   * nodes of k divide it equally.
   */
  inline Flow regularizedMemoryFlow(const WalkedNetwork& network, const std::vector<unsigned int>& physicalIds, const Prior& prior)
  {
    const std::size_t n = network.weight.size();
    const std::size_t numIds = *std::max_element(physicalIds.begin(), physicalIds.end()) + 1;
    std::vector<unsigned int> numStates(numIds, 0), numOutLinks(numIds, 0), numInLinks(numIds, 0);
    Vector outWeights(numIds, 0.0), inWeights(numIds, 0.0);
    Matrix fromNode(std::max(n, numIds)); // The weight to each state node from each physical node
    for (std::size_t a = 0; a < n; ++a) {
      const unsigned int j = physicalIds[a];
      ++numStates[j];
      numOutLinks[j] += network.numOutLinks[a];
      numInLinks[j] += network.numInLinks[a];
      outWeights[j] += network.weight.rowSum(a);
      inWeights[j] += network.weight.columnSum(a);
      for (std::size_t b = 0; b < n; ++b)
        fromNode(j, b) += network.weight(a, b);
    }
    const double physical = static_cast<double>(numIds - std::count(numStates.begin(), numStates.end(), 0u));
    const double connectivity = prior.strength * std::log(physical) / (physical * physical);
    const double meanWeight = network.weight.sum() / sumOf(numOutLinks);
    const std::vector<unsigned int> oneGroup(numIds, 0);
    const Vector meanOut = meanWeights(outWeights, numOutLinks, oneGroup);
    const Vector meanIn = meanWeights(inWeights, numInLinks, oneGroup);

    Matrix priorLinks(n);
    for (std::size_t a = 0; a < n; ++a) {
      const unsigned int j = physicalIds[a];
      for (std::size_t b = 0; b < n; ++b) {
        const unsigned int k = physicalIds[b];
        double fromJToK = 0.0;
        for (std::size_t other = 0; other < n; ++other)
          fromJToK += physicalIds[other] == k ? fromNode(j, other) : 0.0;
        const double share = fromJToK > 0.0 ? fromNode(j, b) / fromJToK : 1.0 / numStates[k];
        if (prior.haveSelfLinks || a != b)
          priorLinks(a, b) = connectivity * meanOut[j] * meanIn[k] / meanWeight * share;
      }
    }
    const Matrix all = stepProbabilities(sumOf(network.weight, priorLinks));
    Flow flow;
    flow.visits = stationaryFlow(all);
    flow.steps = Matrix(n);
    flow.teleportSteps = Matrix(n);
    for (std::size_t a = 0; a < n; ++a) {
      const double sum = network.weight.rowSum(a) + priorLinks.rowSum(a);
      for (std::size_t b = 0; b < n; ++b) {
        flow.steps(a, b) = flow.visits[a] * network.weight(a, b) / sum;
        flow.teleportSteps(a, b) = flow.visits[a] * priorLinks(a, b) / sum;
      }
    }
    return flow;
  }

  // ------------------------------------ Multilayer ------------------------------------

  struct StateNode {
    unsigned int physicalId;
    unsigned int layer;
  };

  /**
   * The walk between the state nodes of a network with links within its layers only.
   *
   * With the relax rate, it goes on along the links that its physical node has in any layer, its own
   * too. Otherwise it follows those in its own layer. A state node without out-links in its own layer
   * always relaxes. A physical node has no state node in a layer without links to or from it.
   */
  inline Matrix relaxedSteps(const Matrix& withinLayers, const std::vector<StateNode>& nodes, double relaxRate)
  {
    const std::size_t n = nodes.size();
    Matrix steps(n);
    for (std::size_t a = 0; a < n; ++a) {
      const double sumWithinLayer = withinLayers.rowSum(a);
      const bool isInLayer = sumWithinLayer > 0.0 || withinLayers.columnSum(a) > 0.0;
      double sumInAllLayers = 0.0;
      for (std::size_t other = 0; other < n; ++other) {
        if (nodes[a].physicalId == nodes[other].physicalId)
          sumInAllLayers += withinLayers.rowSum(other);
      }
      if (!isInLayer || sumInAllLayers == 0.0)
        continue;
      const double rate = sumWithinLayer > 0.0 ? relaxRate : 1.0;
      for (std::size_t b = 0; b < n; ++b) {
        if (sumWithinLayer > 0.0)
          steps(a, b) += (1 - rate) * withinLayers(a, b) / sumWithinLayer;
        for (std::size_t other = 0; other < n; ++other) {
          if (nodes[a].physicalId == nodes[other].physicalId)
            steps(a, b) += rate * withinLayers(other, b) / sumInAllLayers;
        }
      }
    }
    return steps;
  }

  // Teleportation lands on the state nodes in proportion to the weight of their links in their own
  // layers (eq. 4), or if it is coded, where a step from there ends
  inline Flow relaxedFlow(const Matrix& withinLayers, const Matrix& steps, const Teleportation& teleportation)
  {
    const std::size_t n = steps.size();
    Vector landings(n, 0.0);
    for (std::size_t a = 0; a < n; ++a) {
      const double weight = withinLayers.rowSum(a);
      if (!teleportation.isCoded)
        landings[a] = weight;
      for (std::size_t b = 0; b < n && teleportation.isCoded; ++b)
        landings[b] += weight * steps(a, b);
    }
    return teleportingFlow(steps, std::move(landings), teleportation);
  }

  // The same with given links between the layers, from a state node to another one of the same
  // physical node. The walk goes on along the links of that one, in the same step.
  inline Matrix weightsWithInterLinks(const Matrix& withinLayers, const std::vector<Link>& interLinks)
  {
    Matrix weights = withinLayers;
    for (const Link& link : interLinks) {
      const double sum = withinLayers.rowSum(link.to);
      for (std::size_t b = 0; b < weights.size() && sum > 0.0; ++b)
        weights(link.from, b) += link.weight * withinLayers(link.to, b) / sum;
    }
    return weights;
  }

  // The same flow as in two steps, as with --multilayer-relax-to-self: a step to another layer passes
  // the state node there of the same physical node, and goes on along a link from it. That is no
  // visit, but the walk leaves and enters the modules on its way.
  inline Flow stepThroughLayers(Flow flow, const std::vector<StateNode>& nodes)
  {
    const std::size_t n = nodes.size();
    Matrix steps(n);
    for (std::size_t a = 0; a < n; ++a) {
      for (std::size_t b = 0; b < n; ++b) {
        if (nodes[a].layer == nodes[b].layer) {
          steps(a, b) += flow.steps(a, b);
          continue;
        }
        const auto isPassed = [&](const StateNode& node) { return node.physicalId == nodes[a].physicalId && node.layer == nodes[b].layer; };
        const std::size_t passed = static_cast<std::size_t>(std::find_if(nodes.begin(), nodes.end(), isPassed) - nodes.begin());
        if (flow.steps(a, b) > 0.0) {
          steps(a, passed) += flow.steps(a, b);
          steps(passed, b) += flow.steps(a, b);
        }
      }
    }
    flow.steps = std::move(steps);
    return flow;
  }

  struct LayerPriors {
    double withinLayers = 1.0;
    double betweenLayers = 1.0;
    bool haveSelfLinks = true;
  };

  /**
   * The regularized flow of a network with links within its layers only.
   *
   * There are two priors. One links each state node to that of the same physical node in each of its
   * L - 1 other layers, with the connectivity ln(L) / L and the mean weight of the links. The other is
   * that of the regularized flow, within each layer, with the connectivity ln(N) / (L N).
   *
   * A step has two parts. First the walk goes between the layers with a probability in proportion to
   * the weight of the first prior against all weight from the state node. Then it goes on within the
   * layer that it is in. A node that it only passes in the first part is not visited, but the walk
   * still leaves and enters the modules on its way.
   */
  inline Flow regularizedMultilayerFlow(const WalkedNetwork& withinLayers, const std::vector<StateNode>& nodes, const LayerPriors& priors)
  {
    const std::size_t n = nodes.size();
    std::vector<unsigned int> layers;
    std::map<unsigned int, unsigned int> numLayersOf;
    for (const StateNode& node : nodes) {
      layers.push_back(node.layer);
      ++numLayersOf[node.physicalId];
    }
    const double numPhysicalNodes = numLayersOf.size();
    Vector connectivity;
    for (const StateNode& node : nodes)
      connectivity.push_back(priors.withinLayers * std::log(numPhysicalNodes) / (numPhysicalNodes * numLayersOf[node.physicalId]));
    const PriorLinks priorLinks(withinLayers, layers, connectivity, priors.haveSelfLinks);
    const Matrix secondPart = stepProbabilities(sumOf(withinLayers.weight, priorLinks.weight));

    const double meanWeight = withinLayers.weight.sum() / sumOf(withinLayers.numOutLinks);
    Matrix firstPart(n);
    Matrix betweenLayers(n); // Without staying
    for (std::size_t a = 0; a < n; ++a) {
      const double numLayers = numLayersOf[nodes[a].physicalId];
      const double betweenWeight = priors.betweenLayers * meanWeight * std::log(numLayers) / numLayers * (numLayers - 1);
      const double rate = betweenWeight / (betweenWeight + withinLayers.weight.rowSum(a) + priorLinks.weight.rowSum(a));
      for (std::size_t b = 0; b < n; ++b) {
        if (nodes[a].physicalId == nodes[b].physicalId && a != b)
          betweenLayers(a, b) = rate / (numLayers - 1);
        firstPart(a, b) = betweenLayers(a, b) + (a == b ? 1 - rate : 0.0);
      }
    }

    Matrix both(n);
    for (std::size_t a = 0; a < n; ++a) {
      for (std::size_t between = 0; between < n; ++between) {
        for (std::size_t b = 0; b < n && firstPart(a, between) > 0.0; ++b)
          both(a, b) += firstPart(a, between) * secondPart(between, b);
      }
    }
    const Vector visits = stationaryFlow(both);
    Vector afterFirstPart(n, 0.0);
    for (std::size_t a = 0; a < n; ++a) {
      for (std::size_t b = 0; b < n; ++b)
        afterFirstPart[b] += visits[a] * firstPart(a, b);
    }
    Flow flow = walkWithPrior(afterFirstPart, withinLayers.weight, priorLinks, priors.haveSelfLinks);
    for (std::size_t a = 0; a < n; ++a) {
      for (std::size_t b = 0; b < n; ++b)
        flow.steps(a, b) += visits[a] * betweenLayers(a, b);
    }
    return flow;
  }

  // ------------------------------------ Markov time ------------------------------------

  /**
   * The rate at which the steps along the links are coded: scaled by a time of the node they are
   * from. Teleportation and visits are not scaled.
   *
   * With variable Markov time it is longest where the walk has the fewest ways to go. A node has the
   * local scale log2(k), or k with damping 0, for its effective degree k = visits * sum of degrees.
   * The time is the largest scale over that of the node, neither of them below minScale, and k is not
   * either. The two directions of a link without direction take the shorter time of its ends.
   */
  struct MarkovTime {
    double time = 1.0;
    bool isVariable = false;
    double damping = 1.0;
    double minScale = 1.0;
  };

  inline void scaleSteps(Flow& flow, const MarkovTime& markovTime, unsigned int sumDegree, bool isUndirected)
  {
    const std::size_t n = flow.visits.size();
    Vector times(n, markovTime.time);
    if (markovTime.isVariable) {
      const auto localScale = [&](double effectiveDegree) { return markovTime.damping == 0.0 ? effectiveDegree : std::log2(effectiveDegree); };
      double largest = markovTime.minScale;
      for (const double visits : flow.visits)
        largest = std::max(largest, localScale(std::max(1.0, visits * sumDegree)));
      for (std::size_t a = 0; a < n; ++a)
        times[a] *= largest / std::max(markovTime.minScale, localScale(std::max(markovTime.minScale, flow.visits[a] * sumDegree)));
    }
    for (std::size_t a = 0; a < n; ++a) {
      for (std::size_t b = 0; b < n; ++b)
        flow.steps(a, b) *= isUndirected ? std::min(times[a], times[b]) : times[a];
    }
  }

} // namespace reference
} // namespace infomap

#endif // FLOW_REFERENCE_H_
