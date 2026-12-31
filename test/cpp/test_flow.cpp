#include "vendor/doctest.h"

#include "Infomap.h"
#include "utils/InfomapError.h"

#include "TestUtils.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace {

using infomap::InfomapWrapper;

#ifdef _OPENMP
struct ScopedOmpThreadCount {
  explicit ScopedOmpThreadCount(int numThreads) : previousThreads(omp_get_max_threads())
  {
    omp_set_num_threads(numThreads);
  }

  ~ScopedOmpThreadCount()
  {
    omp_set_num_threads(previousThreads);
  }

  int previousThreads = 0;
};
#endif

struct FlowRunResult {
  std::map<unsigned int, unsigned int> modules;
  std::vector<std::vector<unsigned int>> partition;
  double codelength = 0.0;
  double indexCodelength = 0.0;
  unsigned int numTopModules = 0;
};

struct RegularizedMultilayerEgoFlow {
  double egoStateFlow = 0.0;
  double presentPeripheralStateFlow = 0.0;
  double absentPeripheralStateFlow = 0.0;
  double codelength = 0.0;
};

struct MultilayerIntraLink {
  unsigned int layer = 0;
  unsigned int source = 0;
  unsigned int target = 0;
  double weight = 0.0;
};

struct AnalyticStateFlow {
  unsigned int layer = 0;
  unsigned int physicalId = 0;
  double flow = 0.0;
};

struct AnalyticMultilayerFlow {
  std::vector<AnalyticStateFlow> stateFlows;
  std::map<unsigned int, double> physicalFlows;
  double codelength = 0.0;
};

double plogp(double value)
{
  return value <= 0.0 ? 0.0 : value * std::log2(value);
}

unsigned int findStateIndex(const std::vector<AnalyticStateFlow>& states, unsigned int layer, unsigned int physicalId)
{
  for (unsigned int i = 0; i < states.size(); ++i) {
    if (states[i].layer == layer && states[i].physicalId == physicalId) {
      return i;
    }
  }
  throw std::logic_error("Missing analytic multilayer state");
}

// Mirrors calcDirectedRegularizedMultilayerFlow for a network without self-link
// suppression. With skipAbsentNodes the prior spans only what each layer holds, the
// way --multilayer-skip-absent-nodes builds the state network; otherwise every layer
// holds every physical node. The two agree whenever the input fills the grid.
AnalyticMultilayerFlow analyticRegularizedMultilayerFlow(const std::vector<MultilayerIntraLink>& intraLinks, bool skipAbsentNodes = false, double intraStrength = 1.0, double interStrength = 1.0)
{
  std::map<unsigned int, unsigned int> layers;
  std::map<unsigned int, unsigned int> physicalIds;
  std::set<std::pair<unsigned int, unsigned int>> observed;
  for (const auto& link : intraLinks) {
    layers.emplace(link.layer, layers.size());
    physicalIds.emplace(link.source, physicalIds.size());
    physicalIds.emplace(link.target, physicalIds.size());
    observed.emplace(link.layer, link.source);
    observed.emplace(link.layer, link.target);
  }

  std::vector<AnalyticStateFlow> states;
  states.reserve(layers.size() * physicalIds.size());
  for (const auto& layer : layers) {
    for (const auto& physicalId : physicalIds) {
      if (!skipAbsentNodes || observed.count({ layer.first, physicalId.first }) > 0) {
        states.push_back({ layer.first, physicalId.first, 0.0 });
      }
    }
  }

  const auto numStates = states.size();
  const auto numLayers = layers.size();
  const auto numPhysicalIds = physicalIds.size();

  // How many nodes a layer holds, and how many layers hold a node.
  std::map<unsigned int, unsigned int> numNodesInLayer;
  std::map<unsigned int, unsigned int> numLayersOfPhysNode;
  for (const auto& state : states) {
    ++numNodesInLayer[state.layer];
    ++numLayersOfPhysNode[state.physicalId];
  }

  std::vector<double> sOut(numStates, 0.0);
  std::vector<double> sIn(numStates, 0.0);
  std::vector<unsigned int> kOut(numStates, 0);
  std::vector<unsigned int> kIn(numStates, 0);
  std::vector<std::vector<std::pair<unsigned int, double>>> intraProb(numStates);
  for (const auto& link : intraLinks) {
    const auto source = findStateIndex(states, link.layer, link.source);
    const auto target = findStateIndex(states, link.layer, link.target);
    sOut[source] += link.weight;
    ++kOut[source];
    sIn[target] += link.weight;
    ++kIn[target];
    intraProb[source].push_back({ target, link.weight });
  }

  const double meanLinkWeight = std::accumulate(sOut.begin(), sOut.end(), 0.0) / static_cast<double>(intraLinks.size());

  // Continuous configuration model, per layer: c_ij = (sum_kappa/sum_sigma) u_out(i) u_in(j).
  std::map<unsigned int, double> minUOut;
  std::map<unsigned int, double> minUIn;
  for (unsigned int i = 0; i < numStates; ++i) {
    const auto layer = states[i].layer;
    if (kOut[i] > 0) {
      const double u = sOut[i] / kOut[i];
      auto it = minUOut.find(layer);
      minUOut[layer] = it == minUOut.end() ? u : std::min(it->second, u);
    }
    if (kIn[i] > 0) {
      const double u = sIn[i] / kIn[i];
      auto it = minUIn.find(layer);
      minUIn[layer] = it == minUIn.end() ? u : std::min(it->second, u);
    }
  }

  std::vector<double> uOut(numStates, 0.0);
  std::vector<double> uIn(numStates, 0.0);
  std::map<unsigned int, double> sumUIn;
  std::map<unsigned int, double> sumDegree;
  std::map<unsigned int, double> sumStrength;
  std::map<unsigned int, double> sumSOut;
  for (unsigned int i = 0; i < numStates; ++i) {
    const auto layer = states[i].layer;
    uOut[i] = kOut[i] == 0 ? (minUOut.count(layer) ? minUOut.at(layer) : 1.0) : sOut[i] / kOut[i];
    uIn[i] = kIn[i] == 0 ? (minUIn.count(layer) ? minUIn.at(layer) : 1.0) : sIn[i] / kIn[i];
    sumUIn[layer] += uIn[i];
    sumDegree[layer] += kIn[i] + kOut[i];
    sumStrength[layer] += sIn[i] + sOut[i];
    sumSOut[layer] += sOut[i];
  }

  std::vector<double> intraPriorOutWeight(numStates, 0.0);
  std::vector<double> teleportWeight(numStates, 0.0);
  std::vector<double> interOutWeight(numStates, 0.0);
  std::vector<std::vector<unsigned int>> interTargets(numStates);
  for (unsigned int i = 0; i < numStates; ++i) {
    const auto layer = states[i].layer;
    const auto numLayersForNode = numLayersOfPhysNode.at(states[i].physicalId);
    const double lambdaIntra = intraStrength * std::log(static_cast<double>(numPhysicalIds)) / (static_cast<double>(numLayersForNode) * numPhysicalIds);
    const double invMeanWeight = sumStrength.at(layer) > 0 ? sumDegree.at(layer) / sumStrength.at(layer) : 1.0;

    intraPriorOutWeight[i] = lambdaIntra * invMeanWeight * uOut[i] * sumUIn.at(layer);
    if (intraStrength == 0.0) {
      // No prior to spread: teleportation falls back to the unregularized model and
      // follows the layer's out-link weights.
      teleportWeight[i] = sumSOut.at(layer) > 0 ? sOut[i] / sumSOut.at(layer) : 1.0 / numNodesInLayer.at(layer);
    } else {
      teleportWeight[i] = sumUIn.at(layer) > 0 ? uIn[i] / sumUIn.at(layer) : 1.0 / numNodesInLayer.at(layer);
    }
    // A node in a single layer has no inter-layer prior: ln(1) = 0.
    // The other layers get a link each of weight ln(L) / L.
    interOutWeight[i] = interStrength * meanLinkWeight * std::log(static_cast<double>(numLayersForNode)) * (numLayersForNode - 1) / numLayersForNode;
    for (unsigned int j = 0; j < numStates; ++j) {
      if (j != i && states[j].physicalId == states[i].physicalId) {
        interTargets[i].push_back(j);
      }
    }
  }
  for (unsigned int source = 0; source < numStates; ++source) {
    if (sOut[source] == 0.0) {
      continue;
    }
    for (auto& link : intraProb[source]) {
      link.second /= sOut[source];
    }
  }

  std::vector<double> alpha(numStates, 0.0);
  std::vector<double> alphaInter(numStates, 0.0);
  for (unsigned int i = 0; i < numStates; ++i) {
    alpha[i] = sOut[i] == 0.0 ? 1.0 : intraPriorOutWeight[i] / (intraPriorOutWeight[i] + sOut[i]);
    double intraOutTotal = sOut[i] + intraPriorOutWeight[i];
    if (intraStrength == 0.0 && kOut[i] == 0) {
      // The unrecorded teleportation replaces the missing out-links, so it carries the
      // out-strength of a typical node of the layer against the inter-layer step.
      const auto layer = states[i].layer;
      intraOutTotal = sumSOut.at(layer) / numNodesInLayer.at(layer);
    }
    const double sumOut = interOutWeight[i] + intraOutTotal;
    alphaInter[i] = sumOut == 0.0 ? 0.0 : interOutWeight[i] / sumOut;
  }

  std::vector<double> stateFlow(numStates, 1.0 / static_cast<double>(numStates));
  std::vector<double> nextFlow(numStates, 0.0);
  std::vector<double> unrecordedInterFlow(numStates, 0.0);
  std::vector<double> layerTeleFlow(numLayers, 0.0);

  for (unsigned int iteration = 0; iteration < 1000; ++iteration) {
    std::fill(nextFlow.begin(), nextFlow.end(), 0.0);
    std::fill(unrecordedInterFlow.begin(), unrecordedInterFlow.end(), 0.0);
    std::fill(layerTeleFlow.begin(), layerTeleFlow.end(), 0.0);

    for (unsigned int source = 0; source < numStates; ++source) {
      const auto& targets = interTargets[source];
      if (interOutWeight[source] == 0.0) {
        continue;
      }
      for (const auto target : targets) {
        unrecordedInterFlow[target] += alphaInter[source] * stateFlow[source] / static_cast<double>(targets.size());
      }
    }

    for (unsigned int i = 0; i < numStates; ++i) {
      const auto layerIndex = layers.at(states[i].layer);
      layerTeleFlow[layerIndex] += alpha[i] * ((1.0 - alphaInter[i]) * stateFlow[i] + unrecordedInterFlow[i]);
    }

    for (unsigned int i = 0; i < numStates; ++i) {
      const auto layerIndex = layers.at(states[i].layer);
      nextFlow[i] += layerTeleFlow[layerIndex] * teleportWeight[i];
    }

    for (unsigned int source = 0; source < numStates; ++source) {
      const double sourceFlow = (1.0 - alphaInter[source]) * stateFlow[source] + unrecordedInterFlow[source];
      for (const auto& link : intraProb[source]) {
        nextFlow[link.first] += (1.0 - alpha[source]) * link.second * sourceFlow;
      }
    }

    double error = 0.0;
    double sumFlow = 0.0;
    for (unsigned int i = 0; i < numStates; ++i) {
      error += std::abs(nextFlow[i] - stateFlow[i]);
      sumFlow += nextFlow[i];
    }
    for (auto& flow : nextFlow) {
      flow /= sumFlow;
    }
    stateFlow = nextFlow;
    if (error < 1e-15 && iteration >= 50) {
      break;
    }
  }

  if (intraStrength == 0.0) {
    // Teleportation is unrecorded here, so a visit is an intra-layer link step: take one
    // last step without teleportation and renormalize to the flow that moves along links.
    std::vector<double> interStep(numStates, 0.0);
    for (unsigned int source = 0; source < numStates; ++source) {
      const auto& targets = interTargets[source];
      if (interOutWeight[source] == 0.0) {
        continue;
      }
      for (const auto target : targets) {
        interStep[target] += alphaInter[source] * stateFlow[source] / static_cast<double>(targets.size());
      }
    }

    std::vector<double> intraStepFlow(numStates, 0.0);
    double movingFlow = 0.0;
    for (unsigned int i = 0; i < numStates; ++i) {
      intraStepFlow[i] = (1.0 - alphaInter[i]) * stateFlow[i] + interStep[i];
      if (kOut[i] > 0) {
        movingFlow += intraStepFlow[i];
      }
    }

    if (movingFlow > 0.0) {
      std::fill(stateFlow.begin(), stateFlow.end(), 0.0);
      for (unsigned int source = 0; source < numStates; ++source) {
        for (const auto& link : intraProb[source]) {
          stateFlow[link.first] += (1.0 - alpha[source]) * link.second * intraStepFlow[source] / movingFlow;
        }
      }
    }
  }

  AnalyticMultilayerFlow result;
  result.stateFlows = states;
  for (unsigned int i = 0; i < numStates; ++i) {
    result.stateFlows[i].flow = stateFlow[i];
    result.physicalFlows[states[i].physicalId] += stateFlow[i];
  }
  for (const auto& physicalFlow : result.physicalFlows) {
    result.codelength -= plogp(physicalFlow.second);
  }
  return result;
}

void addMultilayerIntraLinks(InfomapWrapper& im, const std::vector<MultilayerIntraLink>& intraLinks)
{
  for (const auto& link : intraLinks) {
    im.addMultilayerIntraLink(link.layer, link.source, link.target, link.weight);
  }
}

void checkRegularizedMultilayerFlow(InfomapWrapper& im, const AnalyticMultilayerFlow& expected)
{
  infomap::test::checkRunSanity(im);
  infomap::test::checkApproxCodelength(im.codelength(), expected.codelength, 1e-9);

  std::map<std::pair<unsigned int, unsigned int>, double> expectedStateFlows;
  for (const auto& stateFlow : expected.stateFlows) {
    expectedStateFlows[{ stateFlow.layer, stateFlow.physicalId }] = stateFlow.flow;
  }

  unsigned int numStates = 0;
  for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
    const auto& node = *it;
    const auto expectedFlow = expectedStateFlows.at({ node.layerId, node.physicalId });
    CHECK(node.data.flow == doctest::Approx(expectedFlow).epsilon(1e-10));
    ++numStates;
  }
  // Catches a state node the model should not have built, which an .at() lookup over
  // the expected set cannot see.
  CHECK(numStates == expectedStateFlows.size());
}

struct LayerLink {
  unsigned int sourceLayer = 0;
  unsigned int source = 0;
  unsigned int targetLayer = 0;
  unsigned int target = 0;
  double weight = 0.0;
};

using Matrix = std::vector<std::vector<double>>;

// The regularized flow from the full matrix of weights between all state nodes, with nodes 1 to N in
// all layers 1 to L. The prior within a layer has weight ln(N) / (L N) c_ij between each pair of
// nodes. A coupling has its weight spread over the links that the node has in the other layer. The
// prior from a node to each other layer has weight ln(L) / L times the mean link weight, spread over
// the links and the prior in that layer. The walk takes the last kind in two steps, of which the
// first, to the node itself in the other layer, is not a visit but may change module.
void checkFlowOfTransitionMatrix(InfomapWrapper& im, unsigned int numLayers, unsigned int numNodes, std::vector<LayerLink> within, std::vector<LayerLink> couplings, std::vector<LayerLink> across, bool isUndirected)
{
  if (isUndirected) {
    for (auto* links : { &within, &couplings, &across }) {
      const auto given = *links;
      for (const auto& link : given) {
        if (link.sourceLayer != link.targetLayer || link.source != link.target)
          links->push_back({ link.targetLayer, link.target, link.sourceLayer, link.source, link.weight });
      }
    }
  }
  const auto numStates = numLayers * numNodes;
  const auto stateOf = [&](unsigned int layer, unsigned int node) { return (layer - 1) * numNodes + node - 1; };
  const auto layerOf = [&](unsigned int state) { return state / numNodes; };
  Matrix weight(numStates, std::vector<double>(numStates, 0.0));
  Matrix numLinks = weight;
  double sumWeight = 0.0;
  for (const auto* links : { &within, &across }) {
    for (const auto& link : *links) {
      weight[stateOf(link.sourceLayer, link.source)][stateOf(link.targetLayer, link.target)] += link.weight;
      sumWeight += link.weight;
    }
  }
  double sumLinks = 0.0;
  for (unsigned int i = 0; i < numStates; ++i) {
    for (unsigned int j = 0; j < numStates; ++j) {
      numLinks[i][j] = weight[i][j] > 0 ? 1.0 : 0.0;
      sumLinks += numLinks[i][j];
    }
  }

  // Steps within a layer, with the prior
  Matrix inLayer(numStates, std::vector<double>(numStates, 0.0));
  for (unsigned int layer = 0; layer < numLayers; ++layer) {
    const auto first = layer * numNodes;
    std::vector<double> meanOut(numNodes, 0.0);
    std::vector<double> meanIn(numNodes, 0.0);
    double strength = 0.0;
    double degree = 0.0;
    for (unsigned int i = 0; i < numNodes; ++i) {
      double out = 0.0;
      double in = 0.0;
      double outDegree = 0.0;
      double inDegree = 0.0;
      for (unsigned int j = 0; j < numNodes; ++j) {
        out += weight[first + i][first + j];
        in += weight[first + j][first + i];
        outDegree += numLinks[first + i][first + j];
        inDegree += numLinks[first + j][first + i];
      }
      strength += out;
      degree += outDegree;
      meanOut[i] = outDegree > 0 ? out / outDegree : 0.0;
      meanIn[i] = inDegree > 0 ? in / inDegree : 0.0;
    }
    // An unobserved node takes the smallest mean of the others
    for (auto* means : { &meanOut, &meanIn }) {
      double smallest = std::numeric_limits<double>::max();
      for (const double mean : *means)
        smallest = mean > 0 ? std::min(smallest, mean) : smallest;
      std::replace(means->begin(), means->end(), 0.0, smallest);
    }
    for (unsigned int i = 0; i < numNodes; ++i) {
      for (unsigned int j = 0; j < numNodes; ++j)
        inLayer[first + i][first + j] = weight[first + i][first + j] + std::log(numNodes) / (numLayers * numNodes) * degree / strength * meanOut[i] * meanIn[j];
    }
  }

  // Steps between the layers that the input gives
  Matrix given = weight;
  for (unsigned int i = 0; i < numStates; ++i) {
    for (unsigned int j = 0; j < numStates; ++j) {
      if (layerOf(i) == layerOf(j))
        given[i][j] = 0.0;
    }
  }
  for (const auto& coupling : couplings) {
    const auto there = stateOf(coupling.targetLayer, coupling.source);
    const auto first = stateOf(coupling.targetLayer, 1);
    const double out = std::accumulate(weight[there].begin() + first, weight[there].begin() + first + numNodes, 0.0);
    for (unsigned int j = first; out > 0 && j < first + numNodes; ++j)
      given[stateOf(coupling.sourceLayer, coupling.source)][j] += coupling.weight * weight[there][j] / out;
  }

  const double prior = std::log(numLayers) / numLayers * sumWeight / sumLinks;
  std::vector<double> flow(numStates, 1.0 / numStates);
  Matrix coupled; // The flow of the first of the two steps, and that of the visits
  Matrix visits;
  for (unsigned int iteration = 0; iteration < 2000; ++iteration) {
    coupled.assign(numStates, std::vector<double>(numStates, 0.0));
    visits = coupled;
    std::vector<double> flowInLayer(numStates, 0.0);
    std::vector<double> outInLayer(numStates, 0.0);
    for (unsigned int i = 0; i < numStates; ++i) {
      outInLayer[i] = std::accumulate(inLayer[i].begin(), inLayer[i].end(), 0.0);
      const double out = outInLayer[i] + std::accumulate(given[i].begin(), given[i].end(), 0.0) + (numLayers - 1) * prior;
      flowInLayer[i] += flow[i] * outInLayer[i] / out;
      for (unsigned int j = i % numNodes; j < numStates; j += numNodes) {
        if (j == i)
          continue;
        coupled[i][j] = flow[i] * prior / out;
        flowInLayer[j] += coupled[i][j];
      }
      for (unsigned int j = 0; j < numStates; ++j)
        visits[i][j] = flow[i] * given[i][j] / out;
    }
    std::fill(flow.begin(), flow.end(), 0.0);
    for (unsigned int i = 0; i < numStates; ++i) {
      for (unsigned int j = 0; j < numStates; ++j) {
        visits[i][j] += flowInLayer[i] * inLayer[i][j] / outInLayer[i];
        flow[j] += visits[i][j];
      }
    }
  }

  // Modules that split both the layers and the copies of a node
  const auto moduleOf = [&](unsigned int state) { return (layerOf(state) + state % numNodes / 2) % 2; };
  std::vector<unsigned int> layerIds;
  std::vector<unsigned int> nodeIds;
  std::vector<unsigned int> moduleIds;
  for (unsigned int i = 0; i < numStates; ++i) {
    layerIds.push_back(layerOf(i) + 1);
    nodeIds.push_back(i % numNodes + 1);
    moduleIds.push_back(moduleOf(i) + 1);
  }
  im.setMultilayerInitialPartition(layerIds, nodeIds, moduleIds);
  im.run();
  infomap::test::checkRunSanity(im);
  REQUIRE(im.numTopModules() == 2);

  unsigned int numLeafs = 0;
  for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it, ++numLeafs)
    CHECK((*it).data.flow == doctest::Approx(flow[stateOf((*it).layerId, (*it).physicalId)]).epsilon(1e-8));
  CHECK(numLeafs == numStates);

  std::array<double, 2> enter {};
  std::array<double, 2> exit {};
  std::array<double, 2> flowOfModule {};
  std::map<std::pair<unsigned int, unsigned int>, double> flowInModule;
  for (unsigned int i = 0; i < numStates; ++i) {
    flowOfModule[moduleOf(i)] += flow[i];
    flowInModule[{ moduleOf(i), i % numNodes }] += flow[i];
    for (unsigned int j = 0; j < numStates; ++j) {
      if (moduleOf(i) != moduleOf(j)) {
        exit[moduleOf(i)] += coupled[i][j] + visits[i][j];
        enter[moduleOf(j)] += coupled[i][j] + visits[i][j];
      }
    }
  }
  double codelength = plogp(enter[0] + enter[1]);
  for (unsigned int m = 0; m < 2; ++m)
    codelength += plogp(exit[m] + flowOfModule[m]) - plogp(enter[m]) - plogp(exit[m]);
  for (const auto& it : flowInModule)
    codelength -= plogp(it.second);
  CHECK(im.codelength() == doctest::Approx(codelength).epsilon(1e-8));
}

std::array<double, 3> solve3x3(std::array<std::array<double, 3>, 3> coefficients, std::array<double, 3> rhs)
{
  for (unsigned int pivot = 0; pivot < 3; ++pivot) {
    const auto pivotValue = coefficients[pivot][pivot];
    for (unsigned int col = pivot; col < 3; ++col) {
      coefficients[pivot][col] /= pivotValue;
    }
    rhs[pivot] /= pivotValue;

    for (unsigned int row = 0; row < 3; ++row) {
      if (row == pivot) {
        continue;
      }
      const auto factor = coefficients[row][pivot];
      for (unsigned int col = pivot; col < 3; ++col) {
        coefficients[row][col] -= factor * coefficients[pivot][col];
      }
      rhs[row] -= factor * rhs[pivot];
    }
  }

  return rhs;
}

RegularizedMultilayerEgoFlow analyticRegularizedMultilayerEgoFlow()
{
  constexpr double numPhysicalNodes = 5.0;
  constexpr double numLayers = 2.0;
  constexpr double intraOutWeightPerState = 2.0;

  // The prior within a layer has out-weight log(N_phys) / L, and that between the layers a link of
  // weight log(L) / L to the node in each other layer.
  const double intraPriorOutWeight = std::log(numPhysicalNodes) / numLayers;
  const double interPriorOutWeight = std::log(numLayers) * (numLayers - 1.0) / numLayers;

  const double alpha = intraPriorOutWeight / (intraPriorOutWeight + intraOutWeightPerState);
  const double beta = 1.0 - alpha;
  const double alphaInterPresent = interPriorOutWeight / (interPriorOutWeight + intraOutWeightPerState + intraPriorOutWeight);
  const double alphaInterAbsent = interPriorOutWeight / (interPriorOutWeight + intraPriorOutWeight);

  // Symmetry reduces the ten state-node flows to three variables:
  // x: ego state present in both layers,
  // y: peripheral state present in its triangle layer,
  // z: peripheral state absent from the opposite layer but created by vertical priors.
  //
  // The two-step model first moves unrecorded vertical flow to counterparts, then
  // redistributes recorded intralayer prior flow within each layer.
  const double presentBaseFromY = 1.0 - alphaInterPresent;
  const double presentBaseFromZ = alphaInterAbsent;
  const double absentBaseFromY = alphaInterPresent;
  const double absentBaseFromZ = 1.0 - alphaInterAbsent;

  const std::array<double, 3> layerTeleportFlowCoefficients = {
    alpha,
    2.0 * alpha * presentBaseFromY + 2.0 * absentBaseFromY,
    2.0 * alpha * presentBaseFromZ + 2.0 * absentBaseFromZ,
  };
  const std::array<double, 3> presentBaseCoefficients = { 0.0, presentBaseFromY, presentBaseFromZ };

  std::array<std::array<double, 3>, 3> coefficients = { {
      { {
          1.0 - layerTeleportFlowCoefficients[0] / numPhysicalNodes - beta * presentBaseCoefficients[0],
          -layerTeleportFlowCoefficients[1] / numPhysicalNodes - beta * presentBaseCoefficients[1],
          -layerTeleportFlowCoefficients[2] / numPhysicalNodes - beta * presentBaseCoefficients[2],
      } },
      { {
          -layerTeleportFlowCoefficients[0] / numPhysicalNodes - beta / 2.0,
          1.0 - layerTeleportFlowCoefficients[1] / numPhysicalNodes - beta * presentBaseCoefficients[1] / 2.0,
          -layerTeleportFlowCoefficients[2] / numPhysicalNodes - beta * presentBaseCoefficients[2] / 2.0,
      } },
      { { 2.0, 4.0, 4.0 } },
  } };
  const auto solution = solve3x3(coefficients, { { 0.0, 0.0, 1.0 } });

  const double egoPhysicalFlow = 2.0 * solution[0];
  const double peripheralPhysicalFlow = solution[1] + solution[2];
  const double codelength = -plogp(egoPhysicalFlow) - 4.0 * plogp(peripheralPhysicalFlow);

  return { solution[0], solution[1], solution[2], codelength };
}

FlowRunResult runDirectedFixture(const std::string& extraFlags)
{
  InfomapWrapper im(infomap::test::defaultFlags("--directed " + extraFlags));
  infomap::test::readNetworkFixture(im, "teleport_directed.net");

  im.run();

  auto modules = im.getModules();
  infomap::test::checkRunSanity(im);
  return {
    modules,
    infomap::test::canonicalPartition(modules),
    im.codelength(),
    im.getIndexCodelength(),
    im.numTopModules(),
  };
}

void checkInnerParallelPartitionCodelength(const std::string& extraFlags, const std::string& clusterPath)
{
  const auto result = runDirectedFixture("--inner-parallelization " + extraFlags);
  {
    std::ofstream out(clusterPath.c_str());
    out << "# node_id module\n";
    for (const auto& module : result.modules) {
      out << module.first << " " << module.second << "\n";
    }
  }

  InfomapWrapper check(infomap::test::defaultFlags("--directed --no-infomap --cluster-data " + clusterPath + " " + extraFlags));
  infomap::test::readNetworkFixture(check, "teleport_directed.net");
  check.run();
  std::remove(clusterPath.c_str());

  infomap::test::checkApproxCodelength(check.codelength(), result.codelength, 1e-9);
  infomap::test::checkApproxCodelength(check.getIndexCodelength(), result.indexCodelength, 1e-9);
}

// --inner-parallelization only engages on an active network of at least
// minNetworkSizeForInnerParallelization (10,000) nodes, so the fixtures above take
// the serial path. This directed planted partition is exactly that large: groups
// of 40 nodes, each node with four random draws inside its group (self-links
// skipped, repeats kept) and one link to a random node anywhere.
void addInnerParallelThresholdNetwork(InfomapWrapper& im)
{
  const unsigned int groupSize = 40;
  const unsigned int numNodes = 10000;
  std::mt19937 rng(17);
  for (unsigned int source = 0; source < numNodes; ++source) {
    const unsigned int groupStart = source - source % groupSize;
    for (unsigned int k = 0; k < 4; ++k) {
      unsigned int target = groupStart + rng() % groupSize;
      if (target != source)
        im.addLink(source, target);
    }
    im.addLink(source, rng() % numNodes);
  }
}

struct InnerParallelThresholdRun {
  std::map<unsigned int, unsigned int> modules;
  double codelength = 0.0;
  double indexCodelength = 0.0;
  unsigned long threadsUsed = 0;
};

InnerParallelThresholdRun runInnerParallelThresholdNetwork(
    const std::string& flags,
    const std::function<void(InfomapWrapper&)>& addNetwork = addInnerParallelThresholdNetwork)
{
  const std::string reportPath = "inner_parallel_threshold_report.json";
  std::remove(reportPath.c_str());
  // Without tuning, the inner parallel sweep is the only part of a two-level run that
  // starts threads: coarse-tune searches the modules in parallel whatever the objective.
  InfomapWrapper im(infomap::test::defaultFlags("--directed --two-level --tune-iteration-limit 1 --no-file-output --timing-json " + reportPath + " " + flags));
  addNetwork(im);
  im.run();
  infomap::test::checkRunSanity(im);

  const auto report = nlohmann::json::parse(infomap::test::readTextFile(reportPath));
  std::remove(reportPath.c_str());
  return { im.getModules(1, im.getConfig().haveMemory()), im.codelength(), im.getIndexCodelength(), report.at("threads_used").get<unsigned long>() };
}

TEST_CASE("Recorded teleportation stays stable across trial counts for the directed fixture [fast][core][flow]")
{
  const auto oneTrial = runDirectedFixture("--recorded-teleportation --num-trials 1");
  const auto twoTrials = runDirectedFixture("--recorded-teleportation --num-trials 2");

  CHECK(oneTrial.partition == std::vector<std::vector<unsigned int>> { { 1, 2, 3 }, { 4, 5, 6 } });
  CHECK(oneTrial.partition == twoTrials.partition);
  CHECK(oneTrial.codelength == doctest::Approx(twoTrials.codelength));
  CHECK(oneTrial.indexCodelength == doctest::Approx(twoTrials.indexCodelength));
}

TEST_CASE("Directed to-nodes teleportation keeps the expected coarse partition [fast][core][flow]")
{
  const auto result = runDirectedFixture("--to-nodes");

  CHECK(result.numTopModules == 2);
  CHECK(result.partition == std::vector<std::vector<unsigned int>> { { 1, 2, 3 }, { 4, 5, 6 } });
}

TEST_CASE("Node weights set through addNode reach the flow like weights from a file [fast][core][flow]")
{
  // postProcessInputData used to reset addNode(id, weight) to the physical node's
  // default weight 1, so --to-nodes and --use-node-weights-as-flow saw uniform
  // weights for a network built through the API (#1183). Node 9 has no links.
  const std::string path = "api_node_weights.net";
  {
    std::ofstream out(path.c_str());
    out << "*Vertices 4\n1 \"1\"\n2 \"2\"\n3 \"3\"\n9 \"9\" 3\n"
        << "*Arcs\n1 2 1.5\n2 1 2\n2 3 1\n3 3 1\n";
  }
  auto addLinks = [](InfomapWrapper& im) {
    im.addLink(1, 2, 1.5);
    im.addLink(2, 1, 2.0);
    im.addLink(2, 3, 1.0);
    im.addLink(3, 3, 1.0);
  };
  auto leafFlows = [](InfomapWrapper& im) {
    std::map<unsigned int, double> flows;
    for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
      flows[it->physicalId] = it->data.flow;
    }
    return flows;
  };

  for (const std::string flags : { std::string("--directed --to-nodes --recorded-teleportation"),
                                   std::string("--directed --use-node-weights-as-flow") }) {
    CAPTURE(flags);
    InfomapWrapper fromFile(infomap::test::defaultFlags(flags));
    fromFile.readInputData(path);
    fromFile.run();

    InfomapWrapper fromApi(infomap::test::defaultFlags(flags));
    fromApi.addNode(9, 3.0);
    addLinks(fromApi);
    fromApi.run();

    const auto expected = leafFlows(fromFile);
    const auto actual = leafFlows(fromApi);
    REQUIRE(actual.size() == expected.size());
    for (const auto& entry : expected) {
      CHECK(actual.at(entry.first) == doctest::Approx(entry.second).epsilon(1e-12));
    }
    CHECK(fromApi.codelength() == doctest::Approx(fromFile.codelength()).epsilon(1e-12));
  }

  // --use-node-weights-as-flow gives node 9 its share of the weight directly.
  InfomapWrapper asFlow(infomap::test::defaultFlags("--directed --use-node-weights-as-flow"));
  asFlow.addNode(9, 3.0);
  addLinks(asFlow);
  asFlow.run();
  CHECK(leafFlows(asFlow).at(9) == doctest::Approx(0.5));

  // A weight read from a file after addNode replaces it: the last one given wins.
  InfomapWrapper overridden(infomap::test::defaultFlags("--directed --use-node-weights-as-flow"));
  overridden.addNode(9, 7.0);
  overridden.readInputData(path, true);
  overridden.run();
  CHECK(leafFlows(overridden).at(9) == doctest::Approx(0.5));

  std::remove(path.c_str());
}

TEST_CASE("Directed regularization remains numerically sane on the teleportation fixture [fast][core][flow]")
{
  const auto result = runDirectedFixture("--regularized");

  CHECK(result.numTopModules == 1);
  CHECK(result.partition == std::vector<std::vector<unsigned int>> { { 1, 2, 3, 4, 5, 6 } });
  CHECK(result.codelength > result.indexCodelength);
  infomap::test::checkApproxCodelength(result.codelength, 2.575842872);
}

TEST_CASE("Undirected regularization remains stable on the two-triangles fixture [fast][core][flow]")
{
  InfomapWrapper im(infomap::test::defaultFlags("--regularized"));
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.numTopModules() == 1);
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3, 4, 5, 6 } });
  infomap::test::checkApproxCodelength(im.codelength(), 2.575767408, 1e-9);
}

TEST_CASE("Directed regularization on both directions of a link with a self-link is the undirected one [fast][core][flow]")
{
  // The directed prior's average link weight counted a self-link once, as an undirected
  // link end, while its out- and in-weights count it as both an out-link and an in-link (#1204).
  const auto run = [](bool directed) {
    InfomapWrapper im(infomap::test::defaultFlags(std::string("--regularized --two-level -N 1 --seed 1") + (directed ? " --directed" : "")));
    for (const auto& link : std::vector<std::pair<unsigned int, unsigned int>> { { 1, 2 }, { 1, 3 }, { 2, 3 }, { 3, 4 }, { 4, 5 }, { 4, 6 }, { 5, 6 } }) {
      im.addLink(link.first, link.second);
      if (directed) im.addLink(link.second, link.first);
    }
    im.addLink(5, 5, 2.0);
    im.run();
    std::map<unsigned int, double> flow;
    for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
      flow[it->physicalId] = it->data.flow;
    }
    return std::make_pair(im.codelength(), flow);
  };

  const auto undirected = run(false);
  const auto directed = run(true);
  CHECK(undirected.second.at(5) == doctest::Approx(0.233721).epsilon(1e-5));
  for (const auto& entry : undirected.second) {
    CAPTURE(entry.first);
    CHECK(directed.second.at(entry.first) == doctest::Approx(entry.second).epsilon(1e-12));
  }
  infomap::test::checkApproxCodelength(directed.first, undirected.first, 1e-12);
}

namespace {

  // Two triangles joined by the link 3 4. With split, the links 1 2 and 3 4 are each listed as
  // half the weight in both directions, the second one reverse first.
  void addPairTriangles(InfomapWrapper& im, bool split)
  {
    for (const auto& link : std::vector<std::pair<unsigned int, unsigned int>> { { 1, 3 }, { 2, 3 }, { 4, 5 }, { 4, 6 }, { 5, 6 } }) {
      im.addLink(link.first, link.second, 1.0);
    }
    if (split) {
      im.addLink(1, 2, 0.5);
      im.addLink(2, 1, 0.5);
      im.addLink(4, 3, 0.5);
      im.addLink(3, 4, 0.5);
    } else {
      im.addLink(1, 2, 1.0);
      im.addLink(3, 4, 1.0);
    }
  }

} // namespace

TEST_CASE("A link a b and its opposite link b a are one link of an undirected run [fast][core][flow]")
{
  // Duplicate links are summed on input only when they have the same direction. An undirected
  // run sums opposite links itself, so every degree it uses counts them once (#1366).
  for (const std::string flags : { "", "--entropy-corrected", "--regularized", "--variable-markov-time" }) {
    CAPTURE(flags);
    InfomapWrapper single(infomap::test::defaultFlags(flags));
    addPairTriangles(single, false);
    single.run();
    InfomapWrapper split(infomap::test::defaultFlags(flags));
    addPairTriangles(split, true);
    split.run();

    CHECK(split.network().numLinks() == 7);
    CHECK(split.network().numLinks() == single.network().numLinks());
    CHECK(split.codelength() == single.codelength());
    CHECK(split.getModules() == single.getModules());
  }
}

TEST_CASE("Flow divides by the weight of the links the network holds, after remove_link too (#1543) [fast][core][flow]")
{
  // Above 2^53 doubles are 2 apart, so a running total of the link weights rounds each
  // weight 1.5 added after the heavy link up to 2, and removing the heavy link leaves
  // 10 for links that weigh 7.5. With weights 1 after a link of 1e20 it leaves 0.
  struct Case {
    double heavyWeight;
    double weight;
  };
  for (const auto& c : { Case { 9007199254740992.0, 1.5 }, Case { 1e20, 1.0 } }) {
    for (const std::string flags : { "--flow-model undirected", "--directed", "--flow-model rawdir", "--directed --regularized" }) {
      CAPTURE(c.heavyWeight);
      CAPTURE(flags);
      const auto run = [&](bool throughHeavyLink) {
        auto im = std::make_unique<InfomapWrapper>(infomap::test::defaultFlags(flags + " --two-level"));
        if (throughHeavyLink) {
          im->addLink(1, 3, c.heavyWeight);
        }
        for (const auto& link : std::vector<std::pair<unsigned int, unsigned int>> { { 1, 2 }, { 2, 3 }, { 3, 1 }, { 3, 4 }, { 4, 1 } }) {
          im->addLink(link.first, link.second, c.weight);
        }
        if (throughHeavyLink) {
          CHECK(im->removeLink(1, 3));
        }
        im->run();
        return im;
      };
      const auto plain = run(false);
      const auto removed = run(true);

      double sumFlow = 0.0;
      for (auto it = removed->iterLeafNodes(); !it.isEnd(); ++it) {
        sumFlow += (*it).data.flow;
      }
      CHECK(sumFlow == doctest::Approx(1.0).epsilon(1e-12));
      CHECK(removed->codelength() == doctest::Approx(plain->codelength()).epsilon(1e-12));
    }
  }
}

namespace {
  std::map<unsigned int, double> leafFlows(InfomapWrapper& im)
  {
    std::map<unsigned int, double> flows;
    for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
      flows[it->physicalId] = it->data.flow;
    }
    return flows;
  }
} // namespace

TEST_CASE("Directed flow is PageRank for targets with equal and unequal numbers of links [fast][core][flow]")
{
  // The step sums eight targets with the same number of links at a time. Of the 40 nodes,
  // 0-18 have two in-links each (two groups and three left over), 19-28 one, 29 all the
  // rest and 30-39 none. Node 29 has no out-links.
  constexpr unsigned int numNodes = 40;
  std::vector<std::tuple<unsigned int, unsigned int, double>> links;
  for (unsigned int i = 0; i < 19; ++i) {
    links.emplace_back(30 + i % 10, i, 1.0 + i);
    links.emplace_back((i + 1) % 19, i, 2.0);
  }
  for (unsigned int i = 19; i < 29; ++i) {
    links.emplace_back(i - 19, i, 0.5 * i);
  }
  for (unsigned int i = 0; i < numNodes; ++i) {
    if (i != 29)
      links.emplace_back(i, 29, 1.0);
  }

  InfomapWrapper im(infomap::test::defaultFlags("--directed --to-nodes --recorded-teleportation --teleportation-probability 0.2"));
  std::vector<double> outWeight(numNodes, 0.0);
  for (const auto& link : links) {
    im.addLink(std::get<0>(link), std::get<1>(link), std::get<2>(link));
    outWeight[std::get<0>(link)] += std::get<2>(link);
  }
  im.run();

  std::vector<double> flow(numNodes, 1.0 / numNodes);
  for (unsigned int iteration = 0; iteration < 200; ++iteration) {
    std::vector<double> next(numNodes, (0.2 + 0.8 * flow[29]) / numNodes);
    for (const auto& link : links) {
      next[std::get<1>(link)] += 0.8 * flow[std::get<0>(link)] * std::get<2>(link) / outWeight[std::get<0>(link)];
    }
    flow = next;
  }

  const auto actual = leafFlows(im);
  REQUIRE(actual.size() == numNodes);
  for (unsigned int i = 0; i < numNodes; ++i) {
    CAPTURE(i);
    CHECK(actual.at(i) == doctest::Approx(flow[i]).epsilon(1e-10));
  }
}

TEST_CASE("A link removed after a run is gone from the links the next run reads (#1570) [fast][core][flow]")
{
  // A removal before the first run leaves the links in the nested map. The run builds its
  // arrays from the map, and a removal after it has to send the next run back to the map.
  for (const bool removeExisting : { false, true }) {
    CAPTURE(removeExisting);
    InfomapWrapper im(infomap::test::defaultFlags("--two-level"));
    im.addLink(1, 2);
    if (removeExisting) {
      im.addLink(4, 5);
      CHECK(im.removeLink(4, 5));
    } else {
      CHECK_FALSE(im.removeLink(3, 4));
    }
    im.addLink(3, 2);
    im.run();
    CHECK(im.removeLink(3, 2));
    im.run();
    CHECK(im.network().numLinks() == 1);

    InfomapWrapper fresh(infomap::test::defaultFlags("--two-level"));
    fresh.addLink(1, 2);
    if (removeExisting) {
      fresh.addLink(4, 5);
      fresh.removeLink(4, 5);
    }
    fresh.addLink(3, 2);
    fresh.removeLink(3, 2);
    fresh.run();

    const auto flows = leafFlows(im);
    const auto freshFlows = leafFlows(fresh);
    REQUIRE(flows.size() == freshFlows.size());
    for (const auto& flow : freshFlows) {
      CHECK(flows.at(flow.first) == doctest::Approx(flow.second).epsilon(1e-12));
    }
    CHECK(im.codelength() == doctest::Approx(fresh.codelength()).epsilon(1e-12));
  }
}

TEST_CASE("A run leaves the node weights as entered for the next run (#1571) [fast][core][flow]")
{
  SUBCASE("a node added after a run gets its share of the teleportation to nodes")
  {
    for (const std::string flags : { "--directed --to-nodes", "--directed --to-nodes --recorded-teleportation" }) {
      CAPTURE(flags);
      const auto build = [&](bool runBeforeNewNode) {
        auto im = std::make_unique<InfomapWrapper>(infomap::test::defaultFlags(flags + " --two-level"));
        im->addLink(1, 2);
        im->addLink(2, 3);
        im->addLink(3, 1);
        if (runBeforeNewNode) {
          im->run();
        }
        im->addLink(4, 1);
        im->run();
        return im;
      };
      const auto rerun = build(true);
      const auto fresh = build(false);
      const auto flows = leafFlows(*rerun);
      for (const auto& flow : leafFlows(*fresh)) {
        CHECK(flows.at(flow.first) == doctest::Approx(flow.second).epsilon(1e-12));
      }
      CHECK(rerun->codelength() == doctest::Approx(fresh->codelength()).epsilon(1e-12));
    }
  }

  SUBCASE("node weights used as flow are read again by a second run")
  {
    InfomapWrapper im(infomap::test::defaultFlags("--use-node-weights-as-flow --two-level"));
    im.addNode(1, 5.0);
    im.addNode(2);
    im.addNode(3);
    im.addLink(1, 2);
    im.addLink(2, 3);
    im.addLink(3, 1);
    im.addLink(1, 3);
    im.run();
    const auto first = leafFlows(im);
    const double firstCodelength = im.codelength();
    CHECK(first.at(1) == doctest::Approx(5.0 / 7.0));
    im.run();
    const auto second = leafFlows(im);
    for (const auto& flow : first) {
      CHECK(second.at(flow.first) == doctest::Approx(flow.second).epsilon(1e-12));
    }
    CHECK(im.codelength() == doctest::Approx(firstCodelength).epsilon(1e-12));
    CHECK(im.network().nodes().at(1).weight == 5.0);
  }
}

TEST_CASE("Opposite links a b and b a stay two links for the directed codings [fast][core][flow]")
{
  for (const std::string flags : { "--directed", "--flow-model undirdir" }) {
    CAPTURE(flags);
    InfomapWrapper im(infomap::test::defaultFlags(flags));
    addPairTriangles(im, true);
    im.run();
    CHECK(im.network().numLinks() == 9);
  }
}

TEST_CASE("A directed run after an undirected one reads the links as entered [fast][core][flow]")
{
  // The bindings choose the flow model per run, after the links are added, so the undirected
  // run must not sum opposite links in the stored links (#1366).
  InfomapWrapper fresh(infomap::test::defaultFlags("--directed"));
  addPairTriangles(fresh, true);
  fresh.run();

  InfomapWrapper im(infomap::test::defaultFlags());
  addPairTriangles(im, true);
  im.run();
  CHECK(im.network().numLinks() == 7);
  im.run("--directed");
  CHECK(im.network().numLinks() == 9);
  CHECK(im.codelength() == fresh.codelength());
  CHECK(im.getModules() == fresh.getModules());
  im.run();
  CHECK(im.network().numLinks() == 7);
}

TEST_CASE("A directed run after an undirected one gets uneven opposite weights back exactly [fast][core][flow]")
{
  // The undirected view sums 0.1 into 0.2, and 0.3000000000000000444 - 0.2 is not 0.1, so the
  // links as entered must come back from what was set aside, not by subtracting (#1366). The
  // dropped links 5 1, 6 3 and 7 4 sit at the start, middle and end of their rows.
  const auto addLinks = [](InfomapWrapper& im) {
    im.addLink(1, 5, 0.1);
    im.addLink(5, 1, 0.2);
    im.addLink(5, 6, 1.0);
    im.addLink(3, 6, 0.1);
    im.addLink(6, 2, 1.0);
    im.addLink(6, 3, 0.2);
    im.addLink(6, 7, 1.0);
    im.addLink(4, 7, 0.1);
    im.addLink(7, 2, 1.0);
    im.addLink(7, 4, 0.7);
  };
  using Link = std::tuple<unsigned int, unsigned int, double>;
  const auto linksOf = [](InfomapWrapper& im) {
    std::vector<Link> links;
    im.network().forEachLink([&](unsigned int s, unsigned int t, double weight, double) { links.emplace_back(s, t, weight); });
    return links;
  };

  InfomapWrapper fresh(infomap::test::defaultFlags("--directed"));
  addLinks(fresh);
  fresh.run();

  InfomapWrapper im(infomap::test::defaultFlags());
  addLinks(im);
  im.run();
  CHECK(im.network().numLinks() == 7);
  // Node indices follow the sorted node ids, so index 0 is node 1 and index 4 is node 5
  const auto view = linksOf(im);
  CHECK(std::find(view.begin(), view.end(), Link { 0, 4, 0.1 + 0.2 }) != view.end());
  CHECK(std::find(view.begin(), view.end(), Link { 3, 6, 0.1 + 0.7 }) != view.end());

  im.run("--directed");
  CHECK(im.network().numLinks() == 10);
  CHECK(linksOf(im) == linksOf(fresh));
  CHECK(im.codelength() == fresh.codelength());
  CHECK(im.getModules() == fresh.getModules());
}

TEST_CASE("The prior of a state network has its strength for any number of physical nodes [fast][core][flow]")
{
  // The cube was taken in 32 bits, which wrap at 1626 physical nodes. It came out as 0 at
  // 2048, so the flow was NaN and the run stopped.
  for (const unsigned int numPhysNodes : { 1000u, 1625u, 1626u, 2048u, 5000u }) {
    for (const bool directed : { true, false }) {
      CAPTURE(numPhysNodes);
      CAPTURE(directed);
      InfomapWrapper im(infomap::test::defaultFlags(std::string("--regularized --no-infomap") + (directed ? " --directed" : "")));
      // A cycle over one state per physical node and a second state for the first one
      const unsigned int numStates = numPhysNodes + 1;
      for (unsigned int i = 0; i < numStates; ++i) {
        im.addStateNode(i, i % numPhysNodes);
      }
      for (unsigned int i = 0; i < numStates; ++i) {
        im.addLink(i, (i + 1) % numStates);
      }
      im.run();

      // Every link has weight 1, so a state spreads the prior times the number of states. If the prior
      // follows the memory, that is to one state of each node, and the strength is ln(N) / N^2.
      const double n = numPhysNodes;
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
      const double priorWeight = directed ? std::log(n) / n : std::log(n) / (n * n * n) * numStates;
#else
      const double priorWeight = std::log(n) / (n * n * n) * numStates;
#endif
      const double linkWeight = directed ? 1 : 2;
      for (const auto& node : im.network().nodes()) {
        if (node.first >= numStates)
          continue; // Stands for the states that are not in the input, which only have the prior
        REQUIRE(node.second.teleFlow / node.second.flow == doctest::Approx(priorWeight / (linkWeight + priorWeight)).epsilon(1e-9));
      }
    }
  }
}

TEST_CASE("Regularization strength 0 matches its small-strength limit with dangling nodes [fast][core][flow]")
{
  // At strength 0 the prior out-weight t_i is zero, so alpha = t_i / (s_i + t_i) was
  // 0/0 for a node without out-links. Directed flow went NaN and the run was rejected
  // as degenerate; undirected flow left a NaN teleport flow on the isolated node, which
  // blocked moves and returned a worse partition with a successful exit (#1144).
  // Strength 0 is the limit of small strengths, so it has to agree with one.
  const auto run = [](const std::string& flags, const std::string& strength) {
    InfomapWrapper im(infomap::test::defaultFlags("--regularized --regularization-strength " + strength + " " + flags));
    im.addLink(1, 2);
    im.addLink(2, 3);
    im.addLink(3, 1);
    im.addLink(4, 5);
    im.addLink(5, 6);
    im.addLink(6, 4);
    im.addLink(3, 4);
    im.addLink(6, 7); // 7 has no out-links in directed flow
    im.addNode(8); // isolated
    im.run();
    auto modules = im.getModules(1);
    // Undirected flow gives 8 no flow at strength 0, so every module fits it equally well.
    modules.erase(8);
    return std::make_pair(im.codelength(), infomap::test::canonicalPartition(modules));
  };

  for (const std::string flags : { "--directed", "--directed --no-self-links", "", "--no-self-links" }) {
    CAPTURE(flags);
    const auto atZero = run(flags, "0");
    const auto nearZero = run(flags, "1e-12");

    CHECK(std::isfinite(atZero.first));
    infomap::test::checkApproxCodelength(atZero.first, nearZero.first, 1e-9);
    CHECK(atZero.second == nearZero.second);
  }
}

TEST_CASE("Multilayer skip-absent-nodes needs a prior to restrict [fast][core][flow]")
{
  CHECK_THROWS_WITH_AS(
      InfomapWrapper(infomap::test::defaultFlags("--multilayer-skip-absent-nodes --two-level")),
      "--multilayer-skip-absent-nodes requires --regularized",
      std::runtime_error);
}

#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
// examples/networks/multilayer_intra_inter.net -- a network we ship -- used to fail
// its flow-imbalance check under --regularized (#1019). Its layers were given 3 of the 5
// physical nodes each, while the flow model spread teleportation over all 5, so each
// layer kept only 3/5 of the teleport flow it handed out and the rest vanished. The
// model now reads the per-layer node count off the state network it is given, and
// --multilayer-skip-absent-nodes tells whether that is all nodes or those with links.
//
// The throw itself has to stay reachable as an error the caller can handle:
// calcDirectedRegularizedMultilayerFlow was noexcept, so a throw called
// std::terminate and the process died on SIGABRT with a raw libc++abi line instead
// of Infomap's own message. If the noexcept comes back, a future imbalance aborts
// the whole test binary rather than failing an assertion.
TEST_CASE("Regularized multilayer flow balances over each layer's own nodes [fast][core][flow]")
{
  for (const bool skipAbsentNodes : { false, true }) {
    CAPTURE(skipAbsentNodes);
    InfomapWrapper im(infomap::test::defaultFlags(std::string("--regularized --two-level") + (skipAbsentNodes ? " --multilayer-skip-absent-nodes" : "")));
    im.readInputData(infomap::test::repoPath("examples/networks/multilayer_intra_inter.net"));

    CHECK_NOTHROW(im.run());
    infomap::test::checkRunSanity(im);

    // The input mentions 6 (node, layer) pairs, and i is the one node in both layers.
    // Flow summing to 1 is what the imbalance check would have caught.
    double sumFlow = 0.0;
    unsigned int numStates = 0;
    for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
      sumFlow += (*it).data.flow;
      ++numStates;
    }
    CHECK(numStates == (skipAbsentNodes ? 6 : 10));
    CHECK(sumFlow == doctest::Approx(1.0).epsilon(1e-12));
  }
}

TEST_CASE("Regularized multilayer flow without self-links sums to 1 and balances each state (#1363) [fast][core][flow]")
{
  // --no-self-links inflates a state's teleportation rate to alpha / (1 - w) and leaves out
  // the part that lands on the state itself. The power iteration left it out of the state's
  // flow instead of its intra-step flow, so on multilayer_intra.net the total drifted from 1
  // and the run stopped. The link flows written after it followed the links at 1 - alpha with
  // the inflated rate, short of the walk's 1 - alpha (1 - w), so on multilayer_intra_inter.net
  // a state's enter and exit flow differed by up to 0.01.
  for (const std::string network : { "multilayer_intra.net", "multilayer_intra_inter.net" }) {
    for (const std::string flags : { "--regularized --no-self-links", "--regularized --no-self-links --directed" }) {
      CAPTURE(network);
      CAPTURE(flags);
      InfomapWrapper im(infomap::test::defaultFlags(flags + " --no-infomap --two-level"));
      im.readInputData(infomap::test::repoPath("examples/networks/" + network));
      REQUIRE_NOTHROW(im.run());

      double sumFlow = 0.0;
      double maxImbalance = 0.0;
      for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
        sumFlow += (*it).data.flow;
        maxImbalance = std::max(maxImbalance, std::abs((*it).data.enterFlow - (*it).data.exitFlow));
      }
      CHECK(sumFlow == doctest::Approx(1.0).epsilon(1e-12));
      CHECK(maxImbalance < 1e-12);
    }
  }
}

TEST_CASE("Regularized multilayer flow supports non-dense matchable state ids [fast][core][flow]")
{
  InfomapWrapper im(infomap::test::defaultFlags(
      "--directed --regularized --matchable-multilayer-ids 2 --no-infomap --two-level"));
  im.addMultilayerIntraLink(1, 10, 20, 1.0);
  im.addMultilayerIntraLink(2, 10, 20, 1.0);
  im.addMultilayerInterLink(1, 10, 2, 1.0);
  im.addMultilayerInterLink(2, 10, 1, 1.0);

  CHECK_NOTHROW(im.run());
  infomap::test::checkRunSanity(im);
}

TEST_CASE("Regularized multilayer ego flow matches analytic prior-strength sample [fast][core][flow]")
{
  InfomapWrapper im(infomap::test::defaultFlags("--directed --regularized --no-infomap --two-level"));

  auto addDirectedTriangle = [&im](unsigned int layer, unsigned int ego, unsigned int first, unsigned int second) {
    im.addMultilayerIntraLink(layer, ego, first, 1.0);
    im.addMultilayerIntraLink(layer, first, ego, 1.0);
    im.addMultilayerIntraLink(layer, ego, second, 1.0);
    im.addMultilayerIntraLink(layer, second, ego, 1.0);
    im.addMultilayerIntraLink(layer, first, second, 1.0);
    im.addMultilayerIntraLink(layer, second, first, 1.0);
  };
  addDirectedTriangle(1, 1, 2, 3);
  addDirectedTriangle(2, 1, 4, 5);

  im.run();

  const auto expected = analyticRegularizedMultilayerEgoFlow();
  infomap::test::checkRunSanity(im);
  infomap::test::checkApproxCodelength(im.codelength(), expected.codelength);

  for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
    const auto& node = *it;
    const bool presentInLayer = node.physicalId == 1
        || (node.layerId == 1 && (node.physicalId == 2 || node.physicalId == 3))
        || (node.layerId == 2 && (node.physicalId == 4 || node.physicalId == 5));
    const double expectedFlow = node.physicalId == 1
        ? expected.egoStateFlow
        : presentInLayer ? expected.presentPeripheralStateFlow
                         : expected.absentPeripheralStateFlow;

    CHECK(node.data.flow == doctest::Approx(expectedFlow).epsilon(1e-10));
  }
}

TEST_CASE("Regularized multilayer flow with links between the layers matches the transition matrix [fast][core][flow]")
{
  // Links within the layers, among them a self-link (#1471), a node without out-links and one that
  // is in the last layer only
  const std::vector<LayerLink> within {
    { 1, 1, 1, 2, 2.0 },
    { 1, 2, 1, 3, 1.0 },
    { 1, 3, 1, 1, 0.5 },
    { 1, 1, 1, 1, 5.0 },
    { 2, 1, 2, 3, 1.0 },
    { 2, 3, 2, 2, 3.0 },
    { 2, 2, 2, 1, 1.0 },
    { 2, 2, 2, 3, 0.5 },
    { 3, 4, 3, 1, 0.25 },
    { 3, 2, 3, 4, 6.0 },
    { 3, 1, 3, 2, 1.0 },
  };
  // From a node to itself in another layer, to follow the links it has there. Node 4 has none in
  // layer 1, so the last one leads from there only if the links are undirected.
  const std::vector<LayerLink> couplings { { 1, 1, 2, 1, 1.5 }, { 2, 2, 1, 2, 0.5 }, { 1, 1, 3, 1, 0.1 }, { 3, 4, 1, 4, 2.0 } };
  // To any node in another layer, among them to the node itself
  const std::vector<LayerLink> across { { 1, 1, 2, 3, 4.0 }, { 2, 1, 3, 1, 0.1 }, { 3, 2, 1, 2, 7.0 }, { 3, 3, 1, 4, 1.0 } };

  for (const bool isUndirected : { false, true }) {
    CAPTURE(isUndirected);
    const std::string flags = std::string("--regularized --two-level --no-infomap ") + (isUndirected ? "" : "--directed");
    SUBCASE("none are given")
    {
      InfomapWrapper im(infomap::test::defaultFlags(flags));
      for (const auto& link : within)
        im.addMultilayerIntraLink(link.sourceLayer, link.source, link.target, link.weight);
      checkFlowOfTransitionMatrix(im, 3, 4, within, {}, {}, isUndirected);
    }
    SUBCASE("couplings are given")
    {
      for (const std::string relaxToSelf : { "", " --multilayer-relax-to-self" }) {
        InfomapWrapper im(infomap::test::defaultFlags(flags + relaxToSelf));
        for (const auto& link : within)
          im.addMultilayerIntraLink(link.sourceLayer, link.source, link.target, link.weight);
        for (const auto& link : couplings)
          im.addMultilayerInterLink(link.sourceLayer, link.source, link.targetLayer, link.weight);
        checkFlowOfTransitionMatrix(im, 3, 4, within, couplings, {}, isUndirected);
      }
    }
    SUBCASE("links between state nodes are given")
    {
      InfomapWrapper im(infomap::test::defaultFlags(flags));
      for (const auto* links : { &within, &across }) {
        for (const auto& link : *links)
          im.addMultilayerLink(link.sourceLayer, link.source, link.targetLayer, link.target, link.weight);
      }
      checkFlowOfTransitionMatrix(im, 3, 4, within, {}, across, isUndirected);
    }
  }
}

TEST_CASE("A multilayer network runs again with and without the regularized flow [fast][core][flow][lifecycle]")
{
  // Each run is compared with the same run on a new network
  struct Run {
    double codelength;
    std::map<std::pair<unsigned int, unsigned int>, double> flow;
  };
  const auto run = [](InfomapWrapper& im, const std::string& flags) {
    im.run("--two-level --no-infomap " + flags);
    Run result { im.codelength(), {} };
    for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
      // A node that only the prior put in its layer is there without links in the runs after
      if ((*it).data.flow > 0)
        result.flow[{ (*it).layerId, (*it).physicalId }] = (*it).data.flow;
    }
    return result;
  };
  for (const std::string network : { "multilayer.net", "multilayer_intra_inter.net", "multilayer_intra.net" }) {
    CAPTURE(network);
    const auto path = infomap::test::repoPath("examples/networks/" + network);
    InfomapWrapper im(infomap::test::defaultFlags());
    im.readInputData(path);
    for (const std::string flags : { "--regularized", "", "--regularized --directed", "--directed", "", "--regularized --regularization-strength 3", "--regularized" }) {
      CAPTURE(flags);
      InfomapWrapper fresh(infomap::test::defaultFlags());
      fresh.readInputData(path);
      const auto expected = run(fresh, flags);
      const auto again = run(im, flags);
      CHECK(again.codelength == doctest::Approx(expected.codelength).epsilon(1e-10));
      REQUIRE(again.flow.size() == expected.flow.size());
      for (const auto& it : expected.flow)
        CHECK(again.flow.at(it.first) == doctest::Approx(it.second).epsilon(1e-10));
    }
  }
}

// A step i -> j -> k of a walk that remembers one node, and how many times it was seen
struct MemoryStep {
  unsigned int from, at, to;
  double weight;
};

struct MemoryNetwork {
  unsigned int numNodes;
  std::vector<MemoryStep> steps;
  std::map<std::pair<unsigned int, unsigned int>, unsigned int> stateIds; // Of (i, j), at j and from i

  // Add the state nodes and links to im. A link of weight 0 tells what a state remembers that no step
  // leads to, if some state of that node can be its source.
  void addTo(InfomapWrapper& im)
  {
    for (const auto& step : steps) {
      stateIds.emplace(std::make_pair(step.from, step.at), 0);
      stateIds.emplace(std::make_pair(step.at, step.to), 0);
    }
    unsigned int id = 0;
    for (auto& state : stateIds) {
      state.second = ++id;
      im.addStateNode(state.second, state.first.second + 1);
    }
    for (const auto& step : steps)
      im.addLink(stateIds.at({ step.from, step.at }), stateIds.at({ step.at, step.to }), step.weight);
    for (const auto& state : stateIds) {
      const auto isAtRemembered = [&](const auto& other) { return other.first.second == state.first.first; };
      const auto source = std::find_if(stateIds.begin(), stateIds.end(), isAtRemembered);
      REQUIRE(source != stateIds.end());
      im.addLink(source->second, state.second, 0.0);
    }
  }
};

// The flow on the links between all N^2 states (i, j), also those that are not in the input. The prior
// link from (i, j) to (j, k) has weight ln(N) / N^2, times the mean weight of the links out of j and
// that of the links into k, relative to that of all links.
Matrix flowBetweenAllMemoryStates(const MemoryNetwork& network, double strength)
{
  const unsigned int N = network.numNodes;
  std::vector<double> meanOut(N, 0.0);
  std::vector<double> meanIn(N, 0.0);
  double meanWeight = 0.0;
  const auto numSteps = static_cast<double>(network.steps.size());
  for (unsigned int j = 0; j < N; ++j) {
    double numOut = 0;
    double numIn = 0;
    for (const auto& step : network.steps) {
      meanOut[j] += step.at == j ? step.weight : 0.0;
      meanIn[j] += step.to == j ? step.weight : 0.0;
      numOut += step.at == j ? 1 : 0;
      numIn += step.to == j ? 1 : 0;
    }
    REQUIRE(numOut > 0);
    REQUIRE(numIn > 0);
    meanOut[j] /= numOut;
    meanIn[j] /= numIn;
  }
  for (const auto& step : network.steps)
    meanWeight += step.weight / numSteps;

  Matrix transition(N * N, std::vector<double>(N * N, 0.0));
  for (const auto& step : network.steps)
    transition[step.from * N + step.at][step.at * N + step.to] = step.weight;
  for (unsigned int i = 0; i < N; ++i) {
    for (unsigned int j = 0; j < N; ++j) {
      auto& row = transition[i * N + j];
      for (unsigned int k = 0; k < N; ++k)
        row[j * N + k] += strength * std::log(N) / (N * N) / meanWeight * meanOut[j] * meanIn[k];
      const double sum = std::accumulate(row.begin(), row.end(), 0.0);
      for (auto& weight : row)
        weight /= sum;
    }
  }
  std::vector<double> flow(N * N, 1.0 / (N * N));
  for (unsigned int iteration = 0; iteration < 5000; ++iteration) {
    std::vector<double> next(N * N, 0.0);
    for (unsigned int s = 0; s < N * N; ++s) {
      for (unsigned int t = 0; t < N * N; ++t)
        next[t] += flow[s] * transition[s][t];
    }
    flow = next;
  }
  for (unsigned int s = 0; s < N * N; ++s) {
    for (auto& step : transition[s])
      step *= flow[s];
  }
  return transition;
}

// The two-level codelength of a walk with this flow between its states
double twoLevelCodelength(const Matrix& flow, const std::vector<unsigned int>& moduleOf, const std::vector<unsigned int>& nodeOf)
{
  std::map<unsigned int, double> enter;
  std::map<unsigned int, double> exit;
  std::map<unsigned int, std::map<unsigned int, double>> visits;
  for (std::size_t s = 0; s < flow.size(); ++s) {
    for (std::size_t t = 0; t < flow.size(); ++t) {
      visits[moduleOf[t]][nodeOf[t]] += flow[s][t];
      if (moduleOf[s] != moduleOf[t]) {
        exit[moduleOf[s]] += flow[s][t];
        enter[moduleOf[t]] += flow[s][t];
      }
    }
  }
  double sumEnter = 0.0;
  double codelength = 0.0;
  for (const auto& module : visits) {
    const double exitFlow = exit[module.first];
    sumEnter += enter[module.first];
    codelength -= infomap::infomath::plogp(enter[module.first]) + infomap::infomath::plogp(exitFlow);
    double use = exitFlow;
    for (const auto& node : module.second) {
      codelength -= infomap::infomath::plogp(node.second);
      use += node.second;
    }
    codelength += infomap::infomath::plogp(use);
  }
  return codelength + infomap::infomath::plogp(sumEnter);
}

TEST_CASE("The regularized flow of a memory network is that of the walk between all its possible states [fast][core][flow][mem]")
{
  // Two groups of nodes, 0 to 3 and 3 to 6, where what comes to node 3 from a group goes back to it.
  // Nothing leads to (0, 2), which the links of weight 0 tell the memory of.
  MemoryNetwork network { 7, {}, {} };
  for (const unsigned int first : { 0u, 3u }) {
    for (unsigned int i = 0; i < 4; ++i) {
      network.steps.push_back({ first + i, first + (i + 1) % 4, first + (i + 2) % 4, 3.0 + i });
      network.steps.push_back({ first + (i + 1) % 4, first + i, first + (i + 3) % 4, 2.0 });
      network.steps.push_back({ first + i, first + (i + 1) % 4, first + i, 1.0 });
    }
  }
  network.steps.push_back({ 0, 2, 1, 4.0 });

  for (const std::string engine : { "", " --columnar" }) {
    for (const double strength : { 1.0, 0.1 }) {
      for (const double unit : { 1.0, 1000.0 }) {
        CAPTURE(engine);
        CAPTURE(strength);
        CAPTURE(unit);
        MemoryNetwork scaled = network;
        for (auto& step : scaled.steps)
          step.weight *= unit;
        InfomapWrapper im(infomap::test::defaultFlags("--directed --regularized --two-level --regularization-strength " + std::to_string(strength) + engine));
        scaled.addTo(im);
        REQUIRE(scaled.stateIds.count({ 0, 2 }) == 1);
        im.run();
        infomap::test::checkRunSanity(im);
        CHECK(im.numLeafNodes() == scaled.stateIds.size() + scaled.numNodes);

        // The states that are not in the input are one state of their node
        const unsigned int N = scaled.numNodes;
        std::map<unsigned int, unsigned int> unobservedStateAt;
        std::map<unsigned int, double> flowOfState;
        std::map<unsigned int, unsigned int> moduleOfState;
        for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
          flowOfState[(*it).stateId] = (*it).data.flow;
          moduleOfState[(*it).stateId] = it.moduleIndex();
          if ((*it).stateId > scaled.stateIds.size())
            unobservedStateAt[(*it).physicalId - 1] = (*it).stateId;
        }
        REQUIRE(unobservedStateAt.size() == N);

        const Matrix expected = flowBetweenAllMemoryStates(scaled, strength);
        std::map<unsigned int, double> expectedFlow;
        std::vector<unsigned int> moduleOf;
        std::vector<unsigned int> nodeOf;
        for (unsigned int s = 0; s < N * N; ++s) {
          const auto state = scaled.stateIds.find({ s / N, s % N });
          const auto id = state != scaled.stateIds.end() ? state->second : unobservedStateAt.at(s % N);
          for (unsigned int t = 0; t < N * N; ++t)
            expectedFlow[id] += expected[t][s];
          moduleOf.push_back(moduleOfState.at(id));
          nodeOf.push_back(s % N);
        }
        for (const auto& state : expectedFlow)
          CHECK(flowOfState.at(state.first) == doctest::Approx(state.second).epsilon(1e-9));
        CHECK(im.codelength() == doctest::Approx(twoLevelCodelength(expected, moduleOf, nodeOf)).epsilon(1e-9));
        if (strength < 1.0)
          CHECK(im.numTopModules() > 1);
      }
    }
  }
}

TEST_CASE("The prior of a memory network divides a node between the states that can remember the source [fast][core][flow][mem]")
{
  // Physical node 1 has states 1 and 2, and node 2 has states 3 to 6. States 3 and 4 have links from
  // node 1, with weight 3 and 1. Nothing leads to state 5, and state 6 has no links.
  for (const bool noSelfLinks : { false, true }) {
    CAPTURE(noSelfLinks);
    InfomapWrapper im(infomap::test::defaultFlags(std::string("--directed --regularized --no-infomap") + (noSelfLinks ? " --no-self-links" : "")));
    im.addStateNode(1, 1);
    im.addStateNode(2, 1);
    for (unsigned int id = 3; id <= 6; ++id)
      im.addStateNode(id, 2);
    const std::vector<std::array<double, 3>> links { { 1, 3, 1.0 }, { 2, 3, 2.0 }, { 2, 4, 1.0 }, { 3, 1, 2.0 }, { 4, 1, 2.0 }, { 4, 2, 1.0 }, { 5, 2, 5.0 } };
    for (const auto& link : links)
      im.addLink(static_cast<unsigned int>(link[0]), static_cast<unsigned int>(link[1]), link[2]);
    im.run();

    // State 6 stands for the states that are not in the input, and node 1 gets one for that, state 7
    REQUIRE(im.network().numNodes() == 7);
    CHECK(im.network().nodes().at(7).physicalId == 1);

    // Links out of node 1 have mean weight 4/3, and out of node 2 they have 10/4. Into the nodes it is the
    // other way around.
    const double meanWeight = 14.0 / 7;
    const std::array<double, 2> meanOut { 4.0 / 3, 10.0 / 4 };
    const std::array<double, 2> meanIn { 10.0 / 4, 4.0 / 3 };
    // From node 1 to its own states: none remembers it but the one that is not in the input. To node 2:
    // state 5 can remember either of the two nodes, and states 3 and 4 divide the rest. From node 2 the same way.
    const std::array<std::array<double, 7>, 2> share { { { 0, 0, 0.5 * 3 / 4, 0.5 / 4, 0.5, 0, 1 }, { 4.0 / 10, 6.0 / 10, 0, 0, 0.5, 0.5, 0 } } };
    const std::array<unsigned int, 7> nodeOf { 0, 0, 1, 1, 1, 1, 0 };
    Matrix transition(7, std::vector<double>(7, 0.0));
    for (const auto& link : links)
      transition[static_cast<unsigned int>(link[0]) - 1][static_cast<unsigned int>(link[1]) - 1] = link[2];
    for (unsigned int s = 0; s < 7; ++s) {
      for (unsigned int t = 0; t < 7; ++t) {
        // An unobserved state stands for several, so that its links to itself are between different states
        if (!noSelfLinks || s != t || s >= 5)
          transition[s][t] += std::log(2) / 4 / meanWeight * meanOut[nodeOf[s]] * meanIn[nodeOf[t]] * share[nodeOf[s]][t];
      }
    }

    double sumFlow = 0.0;
    for (unsigned int t = 0; t < 7; ++t) {
      double landing = 0.0;
      for (unsigned int s = 0; s < 7; ++s)
        landing += im.network().nodes().at(s + 1).flow * transition[s][t] / std::accumulate(transition[s].begin(), transition[s].end(), 0.0);
      const double flow = im.network().nodes().at(t + 1).flow;
      CAPTURE(t);
      CHECK(flow == doctest::Approx(landing).epsilon(1e-9));
      sumFlow += flow;
    }
    CHECK(sumFlow == doctest::Approx(1.0));
  }
}

TEST_CASE("A memory network runs again with and without the regularized flow [fast][core][flow][mem][lifecycle]")
{
  const auto run = [](InfomapWrapper& im, const std::string& flags) {
    im.run("--two-level --no-infomap --directed " + flags);
    std::map<unsigned int, double> flow;
    for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
      // The states that the regularized flow added are there without links in the runs after
      if ((*it).data.flow > 0)
        flow[(*it).stateId] = (*it).data.flow;
    }
    return std::make_pair(im.codelength(), flow);
  };
  const auto path = infomap::test::repoPath("examples/networks/states.net");
  InfomapWrapper im(infomap::test::defaultFlags());
  im.readInputData(path);
  for (const std::string flags : { "--regularized", "", "--to-nodes --recorded-teleportation", "--regularized", "--regularized --regularization-strength 3" }) {
    CAPTURE(flags);
    InfomapWrapper fresh(infomap::test::defaultFlags());
    fresh.readInputData(path);
    const auto expected = run(fresh, flags);
    const auto again = run(im, flags);
    CHECK(again.first == doctest::Approx(expected.first).epsilon(1e-10));
    REQUIRE(again.second.size() == expected.second.size());
    for (const auto& state : expected.second)
      CHECK(again.second.at(state.first) == doctest::Approx(state.second).epsilon(1e-10));
  }
}

TEST_CASE("The regularized flow of a memory network refuses what it can not do [fast][core][flow][mem]")
{
  SUBCASE("no ids left for more states")
  {
    InfomapWrapper im(infomap::test::defaultFlags("--directed --regularized"));
    im.addStateNode(1, 1);
    im.addStateNode(std::numeric_limits<unsigned int>::max(), 1);
    im.addStateNode(2, 2);
    im.addLink(1, 2);
    im.addLink(2, 1);
    im.addLink(2, std::numeric_limits<unsigned int>::max());
    CHECK_THROWS_WITH_AS(im.run(), doctest::Contains("no state ids left"), std::runtime_error);
  }
  SUBCASE("meta data")
  {
    InfomapWrapper im(infomap::test::defaultFlags("--directed --regularized"));
    im.readInputData(infomap::test::repoPath("examples/networks/states.net"));
    im.network().addMetaData(1, 1);
    CHECK_THROWS_WITH(im.run(), doctest::Contains("does not support meta data"));
  }
}

TEST_CASE("Regularized multilayer asymmetric flow matches analytic prior-strength sample [fast][core][flow]")
{
  const std::vector<MultilayerIntraLink> intraLinks = {
    { 1, 1, 2, 2.0 },
    { 1, 2, 1, 1.0 },
    { 1, 1, 3, 1.0 },
    { 1, 3, 1, 1.0 },
    { 2, 1, 2, 1.0 },
    { 2, 2, 3, 3.0 },
    { 2, 3, 1, 1.0 },
  };

  InfomapWrapper im(infomap::test::defaultFlags("--directed --regularized --no-infomap --two-level"));
  addMultilayerIntraLinks(im, intraLinks);

  im.run();

  checkRegularizedMultilayerFlow(im, analyticRegularizedMultilayerFlow(intraLinks));
}

TEST_CASE("Regularized multilayer flow does not depend on the unit of the weights [fast][core][flow]")
{
  const std::vector<MultilayerIntraLink> intraLinks {
    { 1, 1, 2, 2.0 },
    { 1, 2, 3, 1.0 },
    { 1, 3, 1, 0.5 },
    { 1, 3, 4, 4.0 },
    { 2, 1, 3, 1.0 },
    { 2, 2, 4, 3.0 },
    { 3, 4, 1, 0.25 },
    { 3, 2, 1, 6.0 },
  };
  for (const std::string flags : { "--directed", "--flow-model undirected", "--directed --no-self-links", "--directed --multilayer-skip-absent-nodes", "--directed --intra-regularization-strength 0" }) {
    CAPTURE(flags);
    std::vector<std::map<unsigned int, double>> flows;
    std::vector<double> codelengths;
    for (const double unit : { 1.0, 1000.0, 0.001 }) {
      InfomapWrapper im(infomap::test::defaultFlags("--regularized --no-infomap --two-level " + flags));
      for (const auto& link : intraLinks)
        im.addMultilayerIntraLink(link.layer, link.source, link.target, unit * link.weight);
      im.run();
      flows.emplace_back();
      for (const auto& node : im.network().nodes())
        flows.back()[node.first] = node.second.flow;
      codelengths.push_back(im.codelength());
    }
    for (std::size_t i = 1; i < flows.size(); ++i) {
      REQUIRE(flows[i].size() == flows[0].size());
      for (const auto& node : flows[0])
        CHECK(flows[i].at(node.first) == doctest::Approx(node.second).epsilon(1e-9));
      CHECK(codelengths[i] == doctest::Approx(codelengths[0]).epsilon(1e-9));
    }
  }
}

TEST_CASE("Regularized multilayer flow without self-links is that of the network without them [fast][core][flow]")
{
  // The self-links weigh more than the others, so they show if they count in the mean link weight
  const std::vector<MultilayerIntraLink> intraLinks {
    { 1, 1, 2, 2.0 }, { 1, 2, 3, 1.0 }, { 1, 3, 1, 0.5 }, { 1, 2, 2, 20.0 }, { 2, 1, 3, 1.0 }, { 2, 3, 2, 3.0 }, { 2, 2, 1, 1.5 }, { 2, 3, 3, 40.0 }
  };
  for (const std::string flags : { "--directed", "--flow-model undirected" }) {
    CAPTURE(flags);
    std::vector<std::map<unsigned int, double>> flows;
    for (const bool haveSelfLinks : { true, false }) {
      InfomapWrapper im(infomap::test::defaultFlags("--regularized --no-self-links --no-infomap --two-level " + flags));
      for (const auto& link : intraLinks) {
        if (haveSelfLinks || link.source != link.target)
          im.addMultilayerIntraLink(link.layer, link.source, link.target, link.weight);
      }
      im.run();
      flows.emplace_back();
      for (const auto& node : im.network().nodes())
        flows.back()[node.first] = node.second.flow;
    }
    REQUIRE(flows[0].size() == flows[1].size());
    for (const auto& node : flows[1])
      CHECK(flows[0].at(node.first) == doctest::Approx(node.second).epsilon(1e-9));
  }
}

TEST_CASE("Regularized multilayer matchable state-id flow matches analytic prior-strength sample [fast][core][flow]")
{
  const std::vector<MultilayerIntraLink> intraLinks = {
    { 1, 10, 20, 1.0 },
    { 1, 20, 10, 2.0 },
    { 2, 10, 30, 3.0 },
    { 2, 30, 10, 1.0 },
  };

  InfomapWrapper im(infomap::test::defaultFlags(
      "--directed --regularized --matchable-multilayer-ids 2 --no-infomap --two-level"));
  addMultilayerIntraLinks(im, intraLinks);

  im.run();

  checkRegularizedMultilayerFlow(im, analyticRegularizedMultilayerFlow(intraLinks));
}

TEST_CASE("Multilayer skip-absent-nodes flow matches analytic prior-strength sample [fast][core][flow]")
{
  // Node 2 is in both layers, node 3 only in layer 1 and node 4 only in layer 2.
  const std::vector<MultilayerIntraLink> intraLinks = {
    { 1, 1, 2, 2.0 },
    { 1, 2, 1, 1.0 },
    { 1, 1, 3, 1.0 },
    { 1, 3, 1, 1.0 },
    { 2, 1, 2, 1.0 },
    { 2, 2, 4, 3.0 },
    { 2, 4, 1, 1.0 },
  };

  InfomapWrapper im(infomap::test::defaultFlags(
      "--directed --regularized --multilayer-skip-absent-nodes --no-infomap --two-level"));
  addMultilayerIntraLinks(im, intraLinks);

  im.run();

  checkRegularizedMultilayerFlow(im, analyticRegularizedMultilayerFlow(intraLinks, true));
}

TEST_CASE("Multilayer skip-absent-nodes drops the state nodes a layer never observes [fast][core][flow]")
{
  const std::vector<MultilayerIntraLink> intraLinks = {
    { 1, 1, 2, 1.0 },
    { 1, 2, 1, 1.0 },
    { 1, 1, 3, 1.0 },
    { 1, 3, 1, 1.0 },
    { 2, 1, 2, 1.0 },
    { 2, 2, 1, 1.0 },
  };

  auto stateNodes = [&intraLinks](const std::string& extraFlags) {
    InfomapWrapper im(infomap::test::defaultFlags(
        "--directed --regularized --no-infomap --two-level " + extraFlags));
    addMultilayerIntraLinks(im, intraLinks);
    im.run();

    std::set<std::pair<unsigned int, unsigned int>> states;
    double sumFlow = 0.0;
    for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
      states.emplace((*it).layerId, (*it).physicalId);
      sumFlow += (*it).data.flow;
    }
    CHECK(sumFlow == doctest::Approx(1.0).epsilon(1e-12));
    return states;
  };

  // Node 3 has no link in layer 2. By default it is assumed to be there but
  // unobserved, so the prior still gives it a state node and a share of the flow.
  const auto assumedPresent = stateNodes("");
  CHECK(assumedPresent.size() == 6);
  CHECK(assumedPresent.count({ 2, 3 }) == 1);

  // Told that the absence is real, the prior spans only what layer 2 holds.
  const auto absent = stateNodes("--multilayer-skip-absent-nodes");
  CHECK(absent.size() == 5);
  CHECK(absent.count({ 2, 3 }) == 0);
}

TEST_CASE("Separate regularization strengths match analytic prior-strength samples [fast][core][flow]")
{
  const std::vector<MultilayerIntraLink> intraLinks = {
    { 1, 1, 2, 3.0 },
    { 1, 2, 1, 1.0 },
    { 1, 1, 3, 1.0 },
    { 1, 3, 1, 1.0 },
    { 2, 1, 2, 1.0 },
    { 2, 2, 3, 5.0 },
    { 2, 3, 1, 1.0 },
  };

  auto run = [&intraLinks](const std::string& extraFlags) {
    auto im = std::make_unique<InfomapWrapper>(infomap::test::defaultFlags(
        "--directed --regularized --no-infomap --two-level " + extraFlags));
    addMultilayerIntraLinks(*im, intraLinks);
    im->run();
    return im;
  };

  SUBCASE("no intra-layer prior")
  {
    auto im = run("--intra-regularization-strength 0");
    checkRegularizedMultilayerFlow(*im, analyticRegularizedMultilayerFlow(intraLinks, false, 0.0, 1.0));
  }

  SUBCASE("no inter-layer prior")
  {
    auto im = run("--inter-regularization-strength 0");
    checkRegularizedMultilayerFlow(*im, analyticRegularizedMultilayerFlow(intraLinks, false, 1.0, 0.0));
  }

  SUBCASE("the two strengths scale independently")
  {
    auto im = run("--intra-regularization-strength 0.5 --inter-regularization-strength 2");
    checkRegularizedMultilayerFlow(*im, analyticRegularizedMultilayerFlow(intraLinks, false, 0.5, 2.0));
  }

  SUBCASE("they compose with the overall strength")
  {
    // Halving both parts has to land exactly where halving the whole prior lands.
    auto split = run("--intra-regularization-strength 0.5 --inter-regularization-strength 0.5");
    auto whole = run("--regularization-strength 0.5");
    CHECK(split->codelength() == doctest::Approx(whole->codelength()).epsilon(1e-12));
  }
}

TEST_CASE("A zero intra-layer prior records no teleport flow at all [fast][core][flow]")
{
  // Every state node here has an observed out-link in its own layer.
  const std::vector<MultilayerIntraLink> connected = {
    { 1, 1, 2, 1.0 },
    { 1, 2, 1, 1.0 },
    { 2, 1, 2, 1.0 },
    { 2, 2, 1, 1.0 },
  };

  // Node 3 is in layer 1 only, and only as a link target, so its layer-1 state node has
  // no out-link to follow.
  auto dangling = connected;
  dangling.push_back({ 1, 1, 3, 1.0 });

  struct LayerTeleportUse {
    double sumFlow = 0.0;
    unsigned int nodesCarryingData = 0;
  };

  auto layerTeleportUse = [](const std::vector<MultilayerIntraLink>& links, const std::string& extraFlags) {
    InfomapWrapper im(infomap::test::defaultFlags(
        "--directed --regularized --multilayer-skip-absent-nodes --no-infomap --two-level " + extraFlags));
    addMultilayerIntraLinks(im, links);
    im.run();

    LayerTeleportUse use;
    for (const infomap::InfoNode* leaf : im.leafNodes()) {
      const auto& layerFlows = im.search().tree().moduleTree().extras(*leaf).layerTeleFlowData;
      if (!layerFlows.empty()) {
        ++use.nodesCarryingData;
      }
      for (const auto& layerFlow : layerFlows) {
        use.sumFlow += layerFlow.teleportFlow;
      }
    }
    return use;
  };

  auto sumLayerTeleportFlow = [&layerTeleportUse](const std::vector<MultilayerIntraLink>& links, const std::string& extraFlags) {
    return layerTeleportUse(links, extraFlags).sumFlow;
  };

  // With the prior on, every state node teleports a little.
  CHECK(sumLayerTeleportFlow(connected, "") > 1e-6);
  CHECK(sumLayerTeleportFlow(dangling, "") > 1e-6);

  // Turning the intra-layer prior off leaves nothing recorded to teleport. Where every
  // node has an out-link that is because none teleports at all; where one does not, its
  // flow is still passed on, but as unrecorded teleportation the codelength is not
  // charged for, exactly as in the unregularized flow model. Either way the per-layer
  // teleport bookkeeping is all zeros and could be skipped.
  CHECK(sumLayerTeleportFlow(connected, "--intra-regularization-strength 0") == doctest::Approx(0.0).epsilon(1e-12));
  CHECK(sumLayerTeleportFlow(dangling, "--intra-regularization-strength 0") == doctest::Approx(0.0).epsilon(1e-12));

  // Nothing teleports, so the per-layer bookkeeping is not built at all: no node carries
  // layer teleport data, which is what saves the allocation and the per-move lookup.
  CHECK(layerTeleportUse(connected, "").nodesCarryingData > 0);
  CHECK(layerTeleportUse(connected, "--intra-regularization-strength 0").nodesCarryingData == 0);
  CHECK(layerTeleportUse(dangling, "--intra-regularization-strength 0").nodesCarryingData == 0);
}

TEST_CASE("Skipping the per-layer teleport bookkeeping leaves the partition unchanged [fast][core][flow]")
{
  // Two triangles joined by a weak link, in two layers, so the optimizer has a real
  // choice of modules to make while the bookkeeping is skipped.
  std::vector<MultilayerIntraLink> intraLinks;
  for (unsigned int layer = 1; layer <= 2; ++layer) {
    for (const auto& pair : std::vector<std::pair<unsigned int, unsigned int>> {
             { 1, 2 }, { 2, 3 }, { 3, 1 }, { 4, 5 }, { 5, 6 }, { 6, 4 } }) {
      intraLinks.push_back({ layer, pair.first, pair.second, 1.0 });
      intraLinks.push_back({ layer, pair.second, pair.first, 1.0 });
    }
    intraLinks.push_back({ layer, 3, 4, 0.01 });
    intraLinks.push_back({ layer, 4, 3, 0.01 });
  }

  InfomapWrapper im(infomap::test::defaultFlags(
      "--directed --regularized --intra-regularization-strength 0 --two-level"));
  addMultilayerIntraLinks(im, intraLinks);

  CHECK_NOTHROW(im.run());
  infomap::test::checkRunSanity(im);
  // The optimizer still separates the two triangles without the teleport terms.
  CHECK(im.numTopModules() == 2);
}

TEST_CASE("Inner parallelization with regularized multilayer input falls back to stable serial optimization [fast][core][flow][openmp]")
{
#ifdef _OPENMP
  ScopedOmpThreadCount ompThreads(8);
  CHECK(omp_get_max_threads() > 1);
#endif

  const std::vector<MultilayerIntraLink> intraLinks = {
    { 1, 1, 2, 2.0 },
    { 1, 2, 1, 1.0 },
    { 1, 1, 3, 1.0 },
    { 1, 3, 1, 1.0 },
    { 2, 1, 2, 1.0 },
    { 2, 2, 3, 3.0 },
    { 2, 3, 1, 1.0 },
  };

  auto runRegularizedMultilayer = [&intraLinks](const std::string& extraFlags) {
    InfomapWrapper im(infomap::test::defaultFlags("--directed --regularized --two-level " + extraFlags));
    addMultilayerIntraLinks(im, intraLinks);

    im.run();

    infomap::test::checkRunSanity(im);
    FlowRunResult result;
    result.modules = im.getModules(1, true);
    result.partition = infomap::test::canonicalPartition(result.modules);
    result.codelength = im.codelength();
    result.indexCodelength = im.getIndexCodelength();
    result.numTopModules = im.numTopModules();
    return result;
  };

  const auto serial = runRegularizedMultilayer("");
  const auto requestedInner = runRegularizedMultilayer("--inner-parallelization");

  CHECK(requestedInner.modules == serial.modules);
  CHECK(requestedInner.partition == serial.partition);
  CHECK(requestedInner.numTopModules == serial.numTopModules);
  infomap::test::checkApproxCodelength(requestedInner.codelength, serial.codelength, 1e-12);
  infomap::test::checkApproxCodelength(requestedInner.indexCodelength, serial.indexCodelength, 1e-12);
}
#else
TEST_CASE("Regularized multilayer flow requires compile-time feature [fast][core][flow]")
{
  InfomapWrapper im(infomap::test::defaultFlags("--directed --regularized --no-infomap --two-level"));
  im.addMultilayerIntraLink(1, 1, 2, 1.0);
  im.addMultilayerIntraLink(1, 2, 1, 1.0);

  CHECK_THROWS_WITH_AS(
      im.run(),
      "Regularized multilayer flow requires building with FEATURES=regularized-multilayer.",
      std::runtime_error);
}
#endif

TEST_CASE("Directed regularized codelength matches analytic multi-level tree [fast][core][flow]")
{
  InfomapWrapper im(infomap::test::defaultFlags(
      "--directed --regularized --no-infomap --cluster-data "
      + infomap::test::clusterFixturePath("regularized_four_pairs_three_level.tree")));
  im.addLink(1, 2);
  im.addLink(2, 1);
  im.addLink(3, 4);
  im.addLink(4, 3);
  im.addLink(5, 6);
  im.addLink(6, 5);
  im.addLink(7, 8);
  im.addLink(8, 7);
  im.run();

  CHECK(im.numLevels() == 3);
  infomap::test::checkApproxCodelength(im.codelength(), 4.051270346886);
}

TEST_CASE("Inner parallelization remains runnable and numerically sane on the directed fixture [fast][core][flow][openmp]")
{
  const auto result = runDirectedFixture("--inner-parallelization");

  CHECK(result.numTopModules >= 1);
  CHECK(result.numTopModules <= 6);
  CHECK(result.partition.size() == result.numTopModules);
  CHECK(result.codelength >= result.indexCodelength);
}

TEST_CASE("Inner parallelization codelength matches its emitted partition [fast][core][flow][openmp]")
{
#ifdef _OPENMP
  ScopedOmpThreadCount ompThreads(8);
  CHECK(omp_get_max_threads() > 1);
#endif

  checkInnerParallelPartitionCodelength("", "inner_parallel_partition_check.clu");
}

TEST_CASE("Inner parallelization codelength matches recorded-teleportation partition [fast][core][flow][openmp]")
{
#ifdef _OPENMP
  ScopedOmpThreadCount ompThreads(8);
  CHECK(omp_get_max_threads() > 1);
#endif

  checkInnerParallelPartitionCodelength("--recorded-teleportation", "inner_parallel_recorded_partition_check.clu");
}

TEST_CASE("Inner parallelization is deterministic for a fixed seed and thread count [fast][core][flow][openmp]")
{
#ifdef _OPENMP
  ScopedOmpThreadCount ompThreads(8);
  CHECK(omp_get_max_threads() > 1);
#endif

  const auto first = runDirectedFixture("--inner-parallelization");
  const auto second = runDirectedFixture("--inner-parallelization");

  CHECK(first.partition == second.partition);
  CHECK(first.codelength == doctest::Approx(second.codelength));
  CHECK(first.indexCodelength == doctest::Approx(second.indexCodelength));
}

TEST_CASE("Inner parallelization above the size threshold reports the codelength of its partition [fast][core][flow][openmp]")
{
  // The commit phase rechecks conflicting moves with the non-hoisted move delta,
  // which nothing else calls. #830/#904 was in the guard of that delta, so run
  // with and without each term it switches on.
  for (const std::string flags : {
           "",
           "--recorded-teleportation",
           "--entropy-corrected",
           "--preferred-number-of-modules 200",
           "--entropy-corrected --preferred-number-of-modules 200",
           "--recorded-teleportation --entropy-corrected --preferred-number-of-modules 200",
       }) {
    CAPTURE(flags);
    const auto result = runInnerParallelThresholdNetwork("--inner-parallelization --num-threads 4 " + flags);
#ifdef _OPENMP
    CHECK(result.threadsUsed > 1);
#else
    CHECK(result.threadsUsed == 1);
#endif

    InfomapWrapper check(infomap::test::defaultFlags("--directed --two-level --no-infomap " + flags));
    addInnerParallelThresholdNetwork(check);
    infomap::test::setInitialPartition(check, result.modules);
    check.run();

    CHECK(check.getModules() == result.modules);
    infomap::test::checkApproxCodelength(check.codelength(), result.codelength, 1e-9);
    infomap::test::checkApproxCodelength(check.getIndexCodelength(), result.indexCodelength, 1e-9);
  }
}

TEST_CASE("Inner parallelization stays serial above the size threshold for meta data and memory input [fast][core][flow][openmp]")
{
  // The meta and memory objectives opt out of the parallel sweep in
  // supportsParallelMoves(), as their move deltas are not thread-safe.
  // The two fallback tests below run far below minNetworkSizeForInnerParallelization,
  // where every objective takes the serial path, so they pass without the opt-out.
  // On this network the plain map equation uses more than one thread (test above).
  const auto withMetaData = [](InfomapWrapper& im) {
    addInnerParallelThresholdNetwork(im);
    for (unsigned int node = 0; node < 10000; ++node)
      im.addMetaData(node, static_cast<int>(node / 40 % 5));
  };
  const auto withStates = [](InfomapWrapper& im) {
    // Two state nodes per physical node, the links between state nodes.
    for (unsigned int state = 0; state < 10000; ++state)
      im.addStateNode(state, state / 2);
    addInnerParallelThresholdNetwork(im);
  };

  const std::vector<std::pair<std::string, std::function<void(InfomapWrapper&)>>> inputs = {
    { "meta data", withMetaData },
    { "memory", withStates },
  };
  for (const auto& input : inputs) {
    CAPTURE(input.first);
    const auto result = runInnerParallelThresholdNetwork("--inner-parallelization --num-threads 4", input.second);
    CHECK(result.threadsUsed == 1);
  }
}

TEST_CASE("Inner parallelization with meta data falls back to stable serial optimization [fast][core][flow][openmp]")
{
#ifdef _OPENMP
  ScopedOmpThreadCount ompThreads(8);
  CHECK(omp_get_max_threads() > 1);
#endif

  InfomapWrapper im(infomap::test::defaultFlags(
      "--inner-parallelization --meta-data " + infomap::test::fixturePath("meta/states.meta") + " --meta-data-rate 2"));
  infomap::test::readNetworkFixture(im, "states.net");

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.codelength() > 0.0);
  CHECK(im.codelength() >= im.getIndexCodelength());
  CHECK(im.getMetaCodelength() >= 0.0);
  for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
    REQUIRE_FALSE(it->metaData().empty());
    CHECK(it->metaData()[0] != -1);
  }
}

TEST_CASE("Inner parallelization with memory input falls back to stable serial optimization [fast][core][flow][openmp]")
{
#ifdef _OPENMP
  ScopedOmpThreadCount ompThreads(8);
  CHECK(omp_get_max_threads() > 1);
#endif

  InfomapWrapper im(infomap::test::defaultFlags("--inner-parallelization"));
  infomap::test::readNetworkFixture(im, "states.net");

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.codelength() > 0.0);
  CHECK(im.codelength() >= im.getIndexCodelength());
}

TEST_CASE("Precomputed flow rejects first-order input without vertex flows [fast][core][flow][parser]")
{
  InfomapWrapper im(infomap::test::defaultFlags("--flow-model precomputed"));
  im.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net"));

  CHECK_THROWS_WITH_AS(
      im.run(),
      "Missing node flow in input data. Should be passed as a third field under a *Vertices section.",
      infomap::InfomapError);
}

TEST_CASE("Precomputed flow rejects higher-order input without state flows [fast][core][flow][parser]")
{
  InfomapWrapper im(infomap::test::defaultFlags("--flow-model precomputed"));
  infomap::test::readNetworkFixture(im, "states.net");

  CHECK_THROWS_WITH_AS(
      im.run(),
      "Missing node flow in input data. Should be passed as a third field under a *States section.",
      infomap::InfomapError);
}

TEST_CASE("Precomputed flow fixture remains runnable in C++ tests [fast][core][flow]")
{
  InfomapWrapper im(infomap::test::defaultFlags("--flow-model precomputed"));
  infomap::test::readNetworkFixture(im, "twotriangles_flow.net");

  im.run();

  infomap::test::checkRunSanity(im);
  CHECK(im.numTopModules() == 2);
  CHECK(im.numLevels() == 2);
  infomap::test::checkApproxCodelength(im.codelength(), 1.889659695224);
  infomap::test::checkCanonicalPartition(im, { { 1, 2, 3 }, { 4, 5, 6 } });
}

TEST_CASE("multilayer-relax-to-self reproduces spread's codelength bit-exactly [fast][core][flow][multilayer]")
{
  // Two communities (1,2,3) and (4,5,6) present in two layers, weakly bridged.
  std::vector<MultilayerIntraLink> intraLinks;
  const auto both = [&](unsigned int layer, unsigned int a, unsigned int b) {
    intraLinks.push_back({ layer, a, b, 1.0 });
    intraLinks.push_back({ layer, b, a, 1.0 });
  };
  for (unsigned int layer = 1; layer <= 2; ++layer) {
    both(layer, 1, 2);
    both(layer, 2, 3);
    both(layer, 1, 3);
    both(layer, 4, 5);
    both(layer, 5, 6);
    both(layer, 4, 6);
    both(layer, 3, 4); // bridge
  }

  const auto run = [&](const std::string& extra) {
    InfomapWrapper im(infomap::test::defaultFlags("--two-level -N 5 " + extra));
    addMultilayerIntraLinks(im, intraLinks);
    im.run();
    return std::make_pair(im.numTopModules(), im.codelength());
  };

  const auto spread = run("");
  const auto toself = run("--multilayer-relax-to-self");

  CHECK(spread.first == 2);
  CHECK(toself.first == spread.first);
  // The two-step relax flow reconstructs spread's flow, so the same partition
  // has bit-identical codelength on the compact network.
  infomap::test::checkApproxCodelength(toself.second, spread.second, 1e-9);
}

TEST_CASE("multilayer-relax-to-self spreads relaxed flow over self-links too [fast][core][flow][multilayer]")
{
  // As above, with links from the bridge nodes to themselves in the second layer. A walker that
  // relaxes to that layer can follow them, which leaves less of its flow for the bridge.
  std::vector<MultilayerIntraLink> intraLinks { { 2, 3, 3, 2.0 }, { 2, 4, 4, 5.0 } };
  for (unsigned int layer = 1; layer <= 2; ++layer) {
    for (const auto& link : std::vector<std::pair<unsigned int, unsigned int>> { { 1, 2 }, { 2, 3 }, { 1, 3 }, { 4, 5 }, { 5, 6 }, { 4, 6 }, { 3, 4 } }) {
      intraLinks.push_back({ layer, link.first, link.second, 1.0 });
      intraLinks.push_back({ layer, link.second, link.first, 1.0 });
    }
  }

  const auto run = [&](const std::string& extra) {
    InfomapWrapper im(infomap::test::defaultFlags("--directed --two-level -N 5 " + extra));
    addMultilayerIntraLinks(im, intraLinks);
    im.run();
    return std::make_pair(im.numTopModules(), im.codelength());
  };

  const auto spread = run("");
  const auto toself = run("--multilayer-relax-to-self");

  // No state node is in another module than the others of its physical node, where the two agree
  CHECK(spread.first == 2);
  CHECK(toself.first == spread.first);
  infomap::test::checkApproxCodelength(toself.second, spread.second, 1e-9);
}

TEST_CASE("multilayer-relax-to-self matches spread on a single-node overlap [fast][core][flow][multilayer]")
{
  // Two triangles sharing only the central ego node (1): layer 1 = {1,2,3},
  // layer 2 = {1,4,5}. The optimum splits the ego's two copies into the two
  // layer-local communities -- a genuine overlap (the point of state nodes).
  // Keeping the inter-layer link flow makes couple-to-self charge the ego's
  // layer switch exactly like spread (its copies are co-modular with their own
  // neighbours), so the same partition has bit-identical codelength.
  std::vector<MultilayerIntraLink> intraLinks;
  const auto both = [&](unsigned int layer, unsigned int a, unsigned int b) {
    intraLinks.push_back({ layer, a, b, 1.0 });
    intraLinks.push_back({ layer, b, a, 1.0 });
  };
  both(1, 1, 2);
  both(1, 1, 3);
  both(1, 2, 3); // layer 1 triangle {1,2,3}
  both(2, 1, 4);
  both(2, 1, 5);
  both(2, 4, 5); // layer 2 triangle {1,4,5}

  const auto run = [&](const std::string& extra) {
    InfomapWrapper im(infomap::test::defaultFlags("--two-level -N 20 " + extra));
    addMultilayerIntraLinks(im, intraLinks);
    im.run();
    return std::make_pair(im.numTopModules(), im.codelength());
  };

  const auto spread = run("");
  const auto toself = run("--multilayer-relax-to-self");

  CHECK(spread.first == 2); // the two triangles
  CHECK(toself.first == spread.first);
  infomap::test::checkApproxCodelength(toself.second, spread.second, 1e-9);
}

TEST_CASE("multilayer-relax-to-self gives spread's state flow for every teleportation mode (#1313, #1314) [fast][core][flow][multilayer]")
{
  // Node 3 is missing from layer 3. With recorded teleportation to links the
  // teleport weights must be spread's in-weights (#1313), and an explicit
  // inter-layer link to node 3 in layer 3 must be dropped as spread drops it,
  // not lose the flow that crosses it (#1314). Node 2 has only a self-link in
  // layer 4. When --no-self-links leaves it out, a walker that relaxes to that
  // layer stays at the node, and its flow was lost.
  const std::vector<MultilayerIntraLink> intraLinks {
    { 1, 1, 2, 1.0 },
    { 1, 2, 3, 2.0 },
    { 1, 3, 1, 1.0 },
    { 1, 3, 4, 0.5 },
    { 1, 4, 1, 1.0 },
    { 2, 1, 3, 1.0 },
    { 2, 3, 2, 1.0 },
    { 2, 2, 1, 3.0 },
    { 2, 2, 4, 1.0 },
    { 2, 4, 3, 2.0 },
    { 3, 4, 1, 1.0 },
    { 3, 1, 2, 2.0 },
    { 3, 2, 4, 1.0 },
    { 4, 2, 2, 1.0 },
    { 4, 1, 3, 1.0 },
  };
  const std::vector<MultilayerIntraLink> interLinks {
    { 1, 1, 2, 0.5 }, { 2, 1, 1, 0.5 }, { 2, 4, 1, 1.0 }, { 1, 3, 3, 0.3 }, // layer, node, target layer, weight
  };

  const auto flows = [&](const std::string& flags, bool withInterLinks) {
    InfomapWrapper im(infomap::test::defaultFlags("--no-infomap --two-level " + flags));
    addMultilayerIntraLinks(im, intraLinks);
    if (withInterLinks) {
      for (const auto& link : interLinks) {
        im.addMultilayerInterLink(link.layer, link.source, link.target, link.weight);
      }
    }
    im.run();
    std::map<std::pair<unsigned int, unsigned int>, double> stateFlows;
    for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
      stateFlows[{ it->layerId, it->physicalId }] += it->data.flow;
    }
    return std::make_pair(stateFlows, im.codelength());
  };

  for (const std::string model : { "--directed", "--flow-model undirected" }) {
    for (const std::string teleportation : { "", "--to-nodes", "--recorded-teleportation", "--recorded-teleportation --to-nodes", "--no-self-links", "--no-self-links --recorded-teleportation" }) {
      for (const bool withInterLinks : { false, true }) {
        const auto flags = model + " " + teleportation;
        CAPTURE(flags);
        CAPTURE(withInterLinks);
        const auto spread = flows(flags, withInterLinks);
        const auto toself = flows(flags + " --multilayer-relax-to-self", withInterLinks);

        double sumFlow = 0.0;
        for (const auto& state : toself.first) {
          sumFlow += state.second;
        }
        CHECK(sumFlow == doctest::Approx(1.0).epsilon(1e-12));
        CHECK(toself.first.size() == spread.first.size());
        for (const auto& state : spread.first) {
          const auto it = toself.first.find(state.first);
          REQUIRE(it != toself.first.end());
          CHECK(it->second == doctest::Approx(state.second).epsilon(1e-10));
        }
        infomap::test::checkApproxCodelength(toself.second, spread.second, 1e-9);
      }
    }
  }
}

namespace {

  // Layers 1, 2 and 5 with different links and weights. Node 3 has no links in layer 5,
  // node 4 has out-links in layer 5 only, node 6 has none at all, and node 2 has a
  // self-link in layer 2.
  const std::vector<MultilayerIntraLink> relaxLayersIntraLinks {
    { 1, 1, 2, 1.0 },
    { 1, 2, 3, 2.0 },
    { 1, 3, 1, 0.5 },
    { 1, 3, 4, 1.5 },
    { 1, 3, 6, 0.25 },
    { 2, 1, 3, 3.0 },
    { 2, 2, 1, 1.0 },
    { 2, 2, 2, 0.25 },
    { 2, 3, 4, 2.0 },
    { 5, 1, 4, 1.0 },
    { 5, 2, 1, 0.75 },
    { 5, 4, 2, 1.25 },
  };

  // A relax limit that reaches every layer changes no link, and takes the expansion of the
  // simulated inter-layer links to links of their own instead of their factored form.
  const std::string expandMultilayerFlags = " --multilayer-relax-limit 10";

  struct MultilayerFlowResult {
    std::map<std::pair<unsigned int, unsigned int>, infomap::FlowData> stateFlows; // by layer and node
    std::map<std::pair<unsigned int, unsigned int>, bool> dangling;
    std::map<unsigned int, std::array<double, 3>> networkFlows; // flow, enter flow and exit flow by state id
    std::map<std::pair<unsigned int, unsigned int>, double> linkWeights;
    std::map<std::pair<unsigned int, unsigned int>, double> linkFlows;
    double codelength = 0.0;
    bool factored = false;
  };

  MultilayerFlowResult multilayerFlow(const std::string& flags, const std::vector<MultilayerIntraLink>& intraLinks)
  {
    InfomapWrapper im(infomap::test::defaultFlags("--no-infomap --two-level " + flags));
    addMultilayerIntraLinks(im, intraLinks);
    im.run();
    MultilayerFlowResult result;
    for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it) {
      result.stateFlows[{ it->layerId, it->physicalId }] = it->data;
      result.dangling[{ it->layerId, it->physicalId }] = im.network().isDangling(it->treeNode().number);
    }
    for (const auto& node : im.network().nodes()) {
      result.networkFlows[node.first] = { { node.second.flow, node.second.enterFlow, node.second.exitFlow } };
    }
    result.linkWeights = im.getLinks(false);
    result.linkFlows = im.getLinks(true);
    result.codelength = im.codelength();
    result.factored = im.network().haveImplicitLinks();
    return result;
  }

} // namespace

TEST_CASE("Flow on multilayer relax links in factored form is the flow on the expanded links [fast][core][flow][multilayer]")
{
  for (const std::string model : { "--directed", "--flow-model undirected" }) {
    for (const std::string teleportation : { "", "--to-nodes", "--recorded-teleportation", "--recorded-teleportation --to-nodes" }) {
      for (const std::string relaxRate : { "", "--multilayer-relax-rate 0.5", "--multilayer-relax-rate 0", "--multilayer-relax-rate 1" }) {
        const auto flags = model + " " + teleportation + " " + relaxRate;
        CAPTURE(flags);
        const auto factored = multilayerFlow(flags, relaxLayersIntraLinks);
        const auto expanded = multilayerFlow(flags + expandMultilayerFlags, relaxLayersIntraLinks);
        REQUIRE(factored.factored);
        REQUIRE_FALSE(expanded.factored);

        double sumFlow = 0.0;
        for (const auto& state : factored.stateFlows) {
          sumFlow += state.second.flow;
        }
        CHECK(sumFlow == doctest::Approx(1.0).epsilon(1e-12));

        REQUIRE(factored.stateFlows.size() == expanded.stateFlows.size());
        for (const auto& state : expanded.stateFlows) {
          CAPTURE(state.first.first);
          CAPTURE(state.first.second);
          const auto it = factored.stateFlows.find(state.first);
          REQUIRE(it != factored.stateFlows.end());
          CHECK(it->second.flow == doctest::Approx(state.second.flow).epsilon(1e-10));
          CHECK(it->second.enterFlow == doctest::Approx(state.second.enterFlow).epsilon(1e-10));
          CHECK(it->second.exitFlow == doctest::Approx(state.second.exitFlow).epsilon(1e-10));
          CHECK(it->second.teleportWeight == doctest::Approx(state.second.teleportWeight).epsilon(1e-10));
          CHECK(it->second.teleportFlow == doctest::Approx(state.second.teleportFlow).epsilon(1e-10));
        }
        CHECK(factored.dangling == expanded.dangling);

        // The flow the network keeps for each state node, which its links enter and exit with
        REQUIRE(factored.networkFlows.size() == expanded.networkFlows.size());
        for (const auto& node : expanded.networkFlows) {
          CAPTURE(node.first);
          const auto it = factored.networkFlows.find(node.first);
          REQUIRE(it != factored.networkFlows.end());
          for (std::size_t i = 0; i < 3; ++i) {
            CAPTURE(i);
            CHECK(it->second[i] == doctest::Approx(node.second[i]).epsilon(1e-10));
          }
        }

        CHECK(factored.linkWeights == expanded.linkWeights);
        REQUIRE(factored.linkFlows.size() == expanded.linkFlows.size());
        for (const auto& link : expanded.linkFlows) {
          CAPTURE(link.first.first);
          CAPTURE(link.first.second);
          const auto it = factored.linkFlows.find(link.first);
          REQUIRE(it != factored.linkFlows.end());
          CHECK(it->second == doctest::Approx(link.second).epsilon(1e-10));
        }
        infomap::test::checkApproxCodelength(factored.codelength, expanded.codelength, 1e-10);
      }
    }
  }
}

TEST_CASE("Multilayer state nodes entered before the links keep their ids in factored form [fast][core][flow][multilayer]")
{
  bool sharedId = false;
  SUBCASE("each with an id of its own") {}
  SUBCASE("two with the same id, which has no factored form") { sharedId = true; }

  std::map<std::pair<unsigned int, unsigned int>, double> linkWeights[2];
  for (const bool expand : { false, true }) {
    InfomapWrapper im(infomap::test::defaultFlags("--no-infomap --two-level" + (expand ? expandMultilayerFlags : std::string())));
    im.network().addMultilayerNode(100, 1, 2, 1.0);
    im.network().addMultilayerNode(sharedId ? 100 : 101, 2, 3, 1.0);
    addMultilayerIntraLinks(im, relaxLayersIntraLinks);
    im.run();
    CHECK(im.network().haveImplicitLinks() == (!expand && !sharedId));
    CHECK(im.network().nodes().count(100) == 1);
    linkWeights[expand ? 1 : 0] = im.getLinks(false);
  }
  CHECK(linkWeights[0] == linkWeights[1]);
}

TEST_CASE("A flow model without a factored form runs on the expanded multilayer links [fast][core][flow][multilayer]")
{
  for (const std::string model : { "--flow-model rawdir", "--flow-model outdirdir" }) {
    CAPTURE(model);
    const auto fallback = multilayerFlow(model, relaxLayersIntraLinks);
    const auto expanded = multilayerFlow(model + expandMultilayerFlags, relaxLayersIntraLinks);
    CHECK_FALSE(fallback.factored);
    CHECK_FALSE(expanded.factored);
    CHECK(fallback.linkWeights == expanded.linkWeights);
    CHECK(fallback.linkFlows == expanded.linkFlows);
    CHECK(fallback.codelength == expanded.codelength);
  }

  SUBCASE("also when the model changes after the links are in factored form")
  {
    struct Rerun {
      std::map<std::pair<unsigned int, unsigned int>, double> firstFlows;
      std::map<std::pair<unsigned int, unsigned int>, double> linkWeights;
      std::map<std::pair<unsigned int, unsigned int>, double> linkFlows;
      double codelength = 0.0;
      bool factoredFirst = false;
      bool factored = false;
    };
    const auto rerunWithRawdir = [](const std::string& flags) {
      InfomapWrapper im(infomap::test::defaultFlags("--no-infomap --two-level" + flags));
      addMultilayerIntraLinks(im, relaxLayersIntraLinks);
      im.run();
      Rerun result;
      result.factoredFirst = im.network().haveImplicitLinks();
      result.firstFlows = im.getLinks(true);
      im.run("--flow-model rawdir");
      result.factored = im.network().haveImplicitLinks();
      result.linkWeights = im.getLinks(false);
      result.linkFlows = im.getLinks(true);
      result.codelength = im.codelength();
      return result;
    };
    const auto fallback = rerunWithRawdir("");
    const auto expanded = rerunWithRawdir(expandMultilayerFlags);
    CHECK(fallback.factoredFirst);
    CHECK_FALSE(fallback.factored);
    CHECK_FALSE(expanded.factoredFirst);
    CHECK(fallback.linkWeights == expanded.linkWeights);
    CHECK(fallback.linkFlows != fallback.firstFlows);
    REQUIRE(fallback.linkFlows.size() == expanded.linkFlows.size());
    for (const auto& link : expanded.linkFlows) {
      CHECK(fallback.linkFlows.at(link.first) == doctest::Approx(link.second).epsilon(1e-12));
    }
    infomap::test::checkApproxCodelength(fallback.codelength, expanded.codelength, 1e-12);
  }
}

TEST_CASE("A run after a node is added runs on the links between the nodes they join [fast][core][flow][multilayer]")
{
  struct Run {
    std::vector<std::vector<unsigned int>> partition;
    double codelength = 0.0;
    unsigned int numNodes = 0;
    bool factoredFirst = false;
    bool factored = false;
  };

  SUBCASE("an ordinary network")
  {
    // Node 0 comes before the other nodes and moves the index of each
    const auto run = [](const std::string& flags, bool addBetweenRuns) {
      InfomapWrapper im(infomap::test::defaultFlags("--two-level " + flags));
      for (const auto& link : std::vector<std::pair<unsigned int, unsigned int>> { { 1, 2 }, { 2, 3 }, { 3, 1 }, { 3, 4 }, { 4, 5 }, { 5, 6 }, { 6, 4 } })
        im.addLink(link.first, link.second);
      if (addBetweenRuns)
        im.run();
      im.addNode(0);
      im.addNode(9);
      im.run();
      Run result;
      result.partition = infomap::test::canonicalPartition(im.getModules());
      result.codelength = im.codelength();
      result.numNodes = im.numLeafNodes();
      return result;
    };
    for (const std::string flags : { "", "--directed", "--flow-model undirdir" }) {
      CAPTURE(flags);
      const auto between = run(flags, true);
      const auto before = run(flags, false);
      CHECK(between.numNodes == 8);
      CHECK(between.partition == before.partition);
      CHECK(between.codelength == before.codelength);
    }
  }

  SUBCASE("multilayer links in factored form")
  {
    const auto run = [](const std::string& flags) {
      InfomapWrapper im(infomap::test::defaultFlags("--two-level" + flags));
      addMultilayerIntraLinks(im, relaxLayersIntraLinks);
      im.run();
      Run result;
      result.factoredFirst = im.network().haveImplicitLinks();
      result.numNodes = im.numLeafNodes();
      im.addNode(1000);
      im.run();
      result.factored = im.network().haveImplicitLinks();
      CHECK(im.numLeafNodes() == result.numNodes + 1);
      result.partition = infomap::test::canonicalPartition(im.getModules(1, true));
      result.codelength = im.codelength();
      return result;
    };
    for (const std::string flags : { "", " --directed", " --directed --recorded-teleportation" }) {
      CAPTURE(flags);
      const auto factored = run(flags);
      const auto expanded = run(flags + expandMultilayerFlags);
      CHECK(factored.factoredFirst);
      CHECK_FALSE(factored.factored);
      CHECK_FALSE(expanded.factoredFirst);
      CHECK(factored.partition == expanded.partition);
      infomap::test::checkApproxCodelength(factored.codelength, expanded.codelength, 1e-12);
    }
  }

  SUBCASE("layers whose links all weigh nothing")
  {
    // No link makes a state node, so the nodes of the layers are added as nodes without
    // links once the layers are read
    const auto run = [](const std::string& flags) {
      InfomapWrapper im(infomap::test::defaultFlags("--two-level" + flags));
      im.addMultilayerIntraLink(1, 1, 2, 0.0);
      im.addMultilayerIntraLink(2, 2, 3, 0.0);
      im.run();
      return std::make_pair(im.numLeafNodes(), im.codelength());
    };
    const auto result = run("");
    CHECK(result.first == 3);
    CHECK(result == run(expandMultilayerFlags));
  }
}

// Two communities (1,2,3) and (4,5,6) in three layers, weakly bridged, and a third
// community (7,8,9) in the last layer only.
std::vector<MultilayerIntraLink> threeCommunityLayersIntraLinks()
{
  std::vector<MultilayerIntraLink> intraLinks;
  const auto both = [&](unsigned int layer, unsigned int a, unsigned int b, double weight) {
    intraLinks.push_back({ layer, a, b, weight });
    intraLinks.push_back({ layer, b, a, weight });
  };
  for (unsigned int layer = 1; layer <= 3; ++layer) {
    const double weight = layer;
    both(layer, 1, 2, weight);
    both(layer, 2, 3, weight);
    both(layer, 1, 3, weight);
    both(layer, 4, 5, weight);
    both(layer, 5, 6, weight);
    both(layer, 4, 6, weight);
    both(layer, 3, 4, 0.5); // bridge
  }
  both(3, 7, 8, 1.0);
  both(3, 8, 9, 1.0);
  both(3, 7, 9, 1.0);
  both(3, 6, 7, 0.25); // bridge
  return intraLinks;
}

struct MultilayerSearchResult {
  std::vector<std::vector<unsigned int>> partition;
  std::map<unsigned int, unsigned int> modules; // by state id
  double codelength = 0.0;
  bool factored = false;
  bool edgesOnDemand = false;
  std::string log;
};

MultilayerSearchResult multilayerSearch(const std::vector<MultilayerIntraLink>& intraLinks, const std::string& flags, unsigned int numRuns = 1)
{
  std::ostringstream captured;
  MultilayerSearchResult result;
  {
    infomap::test::ScopedLogCapture capture(captured);
    // Not defaultFlags: it carries --silent, which mutes the trace of the search
    InfomapWrapper im("--seed 123 --no-file-output -v -N 5 " + flags);
    addMultilayerIntraLinks(im, intraLinks);
    for (unsigned int i = 0; i < numRuns; ++i) {
      im.run();
    }
    result.modules = im.getModules(1, true);
    result.partition = infomap::test::canonicalPartition(result.modules);
    result.codelength = im.codelength();
    result.factored = im.network().haveImplicitLinks();
    result.edgesOnDemand = im.search().tree().haveVirtualLeafEdges() || im.search().tree().moduleTree().haveLeafLevelEdges();
  }
  result.log = captured.str();
  return result;
}

TEST_CASE("A search on multilayer relax links in factored form finds the partition of the expanded links [fast][core][flow][multilayer]")
{
  const auto intraLinks = threeCommunityLayersIntraLinks();
  for (const std::string flags : { "--two-level", "", "--directed --two-level", "--two-level --num-trials 4 --parallel-trials" }) {
    CAPTURE(flags);
    const auto factored = multilayerSearch(intraLinks, flags);
    const auto expanded = multilayerSearch(intraLinks, flags + expandMultilayerFlags);
    REQUIRE(factored.factored);
    REQUIRE_FALSE(expanded.factored);
    CHECK(factored.edgesOnDemand);
    CHECK_FALSE(expanded.edgesOnDemand);
    CHECK(factored.partition.size() == 3);
    CHECK(factored.partition == expanded.partition);
    infomap::test::checkApproxCodelength(factored.codelength, expanded.codelength, 1e-10);

    // A second run on the same instance computes the flow in factored form again
    const auto rerun = multilayerSearch(intraLinks, flags, 2);
    CHECK(rerun.factored);
    CHECK(rerun.partition == factored.partition);
    CHECK(rerun.codelength == factored.codelength);
  }
}

// An edge of a leaf node, seen from the node: the state id at its other end
struct LeafEdge {
  unsigned int node = 0;
  double flow = 0.0;
  bool operator==(const LeafEdge& other) const { return node == other.node && flow == other.flow; }
};

// The leaf nodes of a run on links in factored form store no edges and make those that
// edges stored for the listed links hold: no self-links, the flow scaled by the Markov
// time, the out-edges of a node by target and its in-edges by source
void checkLeafEdgesAreThoseOfTheListedLinks(InfomapWrapper& im)
{
  REQUIRE(im.network().haveImplicitLinks());
  REQUIRE(im.search().tree().haveVirtualLeafEdges());

  const auto& leaves = im.leafNodes();
  const infomap::LeafIds& ids = im.search().tree().leafIds();
  std::vector<std::vector<LeafEdge>> outLinks(leaves.size());
  std::vector<std::vector<LeafEdge>> inLinks(leaves.size());
  im.network().forEachLink([&](unsigned int source, unsigned int target, double, double flow) {
    if (source == target)
      return;
    outLinks[source].push_back({ ids.stateId(target), flow * im.getConfig().markovTime });
    inLinks[target].push_back({ ids.stateId(source), flow * im.getConfig().markovTime });
  });

  infomap::EdgeScratch scratch;
  std::size_t numEdges = 0;
  for (std::size_t i = 0; i < leaves.size(); ++i) {
    CAPTURE(i);
    infomap::InfoNode& leaf = *leaves[i];
    CHECK(im.search().tree().moduleTree().hasVirtualEdges(leaf));
    CHECK(leaf.outDegree() == 0);
    CHECK(leaf.inDegree() == 0);

    std::vector<LeafEdge> outEdges;
    for (const infomap::InfoEdge& edge : im.search().tree().outEdges(leaf, scratch))
      outEdges.push_back({ ids.stateId(edge.neighbour), edge.flow() });
    CHECK(outEdges == outLinks[i]);
    CHECK(im.search().tree().outDegree(leaf) == outLinks[i].size());

    std::vector<LeafEdge> inEdges;
    for (const infomap::InfoEdge& edge : im.search().tree().inEdges(leaf, scratch))
      inEdges.push_back({ ids.stateId(edge.neighbour), edge.flow() });
    CHECK(inEdges == inLinks[i]);
    CHECK(im.search().tree().inDegree(leaf) == inLinks[i].size());
    numEdges += outEdges.size();
  }
  // The module nodes store edges, as do the leaf nodes of the expansion
  CHECK(numEdges > 0);
}

TEST_CASE("Leaf nodes on multilayer relax links in factored form store no edges and make those of the listed links [fast][core][flow][multilayer]")
{
  for (const std::string flags : { "", "--directed", "--multilayer-relax-rate 0", "--multilayer-relax-rate 1", "--directed --recorded-teleportation", "--markov-time 2" }) {
    CAPTURE(flags);
    InfomapWrapper im(infomap::test::defaultFlags("--no-infomap --two-level " + flags));
    addMultilayerIntraLinks(im, relaxLayersIntraLinks);
    im.run();
    checkLeafEdgesAreThoseOfTheListedLinks(im);
  }
}

TEST_CASE("The edges to a leaf node are in the order of their sources, however many they are [fast][core][flow][multilayer]")
{
  // The order of the links to a node is kept in one, two or four bytes for each link,
  // by the number of links to it. A node that all others link to in two
  // layers has twice their number of links to each of its two state nodes.
  struct Star {
    unsigned int numOthers;
    std::string flags;
  };
  for (const Star& star : { Star { 100, "" }, Star { 100, "--directed" }, Star { 128, "--directed" }, Star { 129, "--directed" }, Star { 140, "" }, Star { 140, "--directed" }, Star { 33000, "--directed" } }) {
    CAPTURE(star.numOthers);
    CAPTURE(star.flags);
    InfomapWrapper im(infomap::test::defaultFlags("--no-infomap --two-level " + star.flags));
    for (unsigned int layer = 1; layer <= 2; ++layer) {
      // In an order that leaves the state ids of the two layers mixed
      for (unsigned int i = 0; i < star.numOthers; ++i) {
        const unsigned int other = 2 + (i * 7919U) % star.numOthers;
        im.addMultilayerIntraLink(layer, other, 1, 1.0 + (other % 5) * 0.25);
      }
    }
    im.run();
    checkLeafEdgesAreThoseOfTheListedLinks(im);
  }
}

TEST_CASE("The edges of a leaf node within its layer are its edges to and from the nodes of that layer [fast][core][flow][multilayer]")
{
  using Scope = infomap::EdgeScope;
  for (const std::string flags : { "", "--directed", "--multilayer-relax-rate 0", "--multilayer-relax-rate 1" }) {
    CAPTURE(flags);
    InfomapWrapper im(infomap::test::defaultFlags("--no-infomap --two-level " + flags));
    addMultilayerIntraLinks(im, relaxLayersIntraLinks);
    im.run();
    REQUIRE(im.network().haveImplicitLinks());

    const auto& leaves = im.leafNodes();
    const infomap::VirtualLeafEdges edges(im.network().sharedImplicitLinks(), 1.0);
    const infomap::LeafIds& ids = im.search().tree().leafIds();
    const auto stateLayer = [&](unsigned int stateId) {
      for (const infomap::InfoNode* leaf : leaves) {
        if (ids.stateId(leaf->number) == stateId)
          return ids.layerId(leaf->number);
      }
      FAIL("No leaf node has state id " << stateId);
      return 0u;
    };

    infomap::EdgeScratch scratch;
    std::size_t numEdges = 0;
    std::size_t numEdgesWithinLayers = 0;
    for (infomap::InfoNode* leaf : leaves) {
      CAPTURE(leaf->number);
      for (const bool out : { true, false }) {
        CAPTURE(out);
        const auto collect = [&](Scope scope) {
          std::vector<LeafEdge> collected;
          for (const infomap::InfoEdge& edge : out ? edges.outEdges(leaf->number, scratch, scope) : edges.inEdges(leaf->number, scratch, scope))
            collected.push_back({ ids.stateId(edge.neighbour), edge.flow() });
          return collected;
        };
        const auto all = collect(Scope::All);
        const auto withinLayer = collect(Scope::WithinLayer);
        std::vector<LeafEdge> expected;
        for (const LeafEdge& edge : all) {
          if (stateLayer(edge.node) == ids.layerId(leaf->number))
            expected.push_back(edge);
        }
        CHECK(withinLayer == expected);
        const unsigned int degree = out ? edges.outDegree(leaf->number, Scope::WithinLayer) : edges.inDegree(leaf->number, Scope::WithinLayer);
        CHECK(degree == withinLayer.size());
        numEdges += all.size();
        numEdgesWithinLayers += withinLayer.size();
      }
    }
    CHECK(numEdgesWithinLayers > 0);
    // Without relaxation no link leaves its layer
    const bool relaxes = flags != "--multilayer-relax-rate 0";
    CHECK((numEdgesWithinLayers < numEdges) == relaxes);
  }
}

TEST_CASE("A search stores the edges of links in factored form where it cannot make them on demand [fast][core][flow][multilayer]")
{
  const auto intraLinks = threeCommunityLayersIntraLinks();
  struct Case {
    std::string flags;
    bool edgesOnDemand;
  };
  const std::vector<Case> cases {
    { "--two-level", true },
    { "--two-level --markov-time 1.5", true },
    // Rescales single edges
    { "--two-level --variable-markov-time", false },
    // Reads the edges from several threads
    { "--two-level --inner-parallelization", false },
    // State ids too far apart to look a leaf node up by its id
    { "--two-level --matchable-multilayer-ids 100000", false },
  };
  for (const auto& testCase : cases) {
    CAPTURE(testCase.flags);
    const auto factored = multilayerSearch(intraLinks, testCase.flags);
    const auto expanded = multilayerSearch(intraLinks, testCase.flags + expandMultilayerFlags);
    REQUIRE(factored.factored);
    REQUIRE_FALSE(expanded.factored);
    CHECK(factored.edgesOnDemand == testCase.edgesOnDemand);
    CHECK(factored.partition == expanded.partition);
    infomap::test::checkApproxCodelength(factored.codelength, expanded.codelength, 1e-10);
  }
}

// The columnar search builds its links from the network, which gives them in either form
TEST_CASE("The columnar engine reads multilayer links in factored form as the listed links [fast][core][flow][multilayer]")
{
  const auto intraLinks = threeCommunityLayersIntraLinks();
  for (const std::string flags : { "--columnar --two-level", "--columnar", "--columnar --directed --markov-time 1.5", "--columnar --non-redundant" }) {
    CAPTURE(flags);
    const auto factored = multilayerSearch(intraLinks, flags);
    const auto expanded = multilayerSearch(intraLinks, flags + expandMultilayerFlags);
    REQUIRE(factored.factored);
    REQUIRE_FALSE(expanded.factored);
    CHECK(factored.edgesOnDemand);
    CHECK(factored.partition == expanded.partition);
    infomap::test::checkApproxCodelength(factored.codelength, expanded.codelength, 1e-10);
  }
}

const std::string layerwiseStartFlag = " --multilayer-layerwise-start";
const std::string layerwiseStartTrace = "within the layers:";
const std::string layerwiseStartWarning = "--multilayer-layerwise-start has no effect on this run";

TEST_CASE("A search that starts within the layers finds the modules of a search on all links at once [fast][core][flow][multilayer]")
{
  const auto intraLinks = threeCommunityLayersIntraLinks();
  for (const std::string flags : { "--two-level", "", "--directed --two-level", "--directed --recorded-teleportation --two-level", "--two-level --num-trials 4 --parallel-trials" }) {
    CAPTURE(flags);
    const auto atOnce = multilayerSearch(intraLinks, flags);
    const auto layerwise = multilayerSearch(intraLinks, flags + layerwiseStartFlag);
    REQUIRE(layerwise.edgesOnDemand);
    CHECK(layerwise.log.find(layerwiseStartWarning) == std::string::npos);
    CHECK(atOnce.log.find(layerwiseStartTrace) == std::string::npos);
    // Trials that run in parallel write no trace, and a build without threads runs them in turn
    if (flags.find("--parallel-trials") == std::string::npos)
      CHECK(layerwise.log.find(layerwiseStartTrace) != std::string::npos);
    CHECK(layerwise.partition.size() == 3);
    CHECK(layerwise.partition == atOnce.partition);
    infomap::test::checkApproxCodelength(layerwise.codelength, atOnce.codelength, 1e-10);

    // A second run on the same instance starts within the layers again
    const auto rerun = multilayerSearch(intraLinks, flags + layerwiseStartFlag, 2);
    CHECK(rerun.partition == layerwise.partition);
    CHECK(rerun.codelength == layerwise.codelength);
  }
}

// The search within the layers prices its moves on the intra-layer links alone. That is
// exact only if everything else is in the enter and exit flow of the nodes, so the
// codelength it ends on is compared with its modules priced on the expanded links.
TEST_CASE("The codelength of a search that starts within the layers is that of its modules on the expanded links [fast][core][flow][multilayer]")
{
  const std::vector<std::vector<MultilayerIntraLink>> networks { threeCommunityLayersIntraLinks(), relaxLayersIntraLinks };
  for (const auto& intraLinks : networks) {
    CAPTURE(intraLinks.size());
    for (const std::string flags : {
             "--two-level",
             // Ends on the modules found within the layers, merged across them but not tuned
             "--two-level --tune-iteration-limit 1",
             "--two-level --multilayer-relax-rate 0.6",
             "--two-level --directed",
             "--two-level --directed --recorded-teleportation",
             "--two-level --markov-time 0.7",
             "--two-level --preferred-number-of-modules 4" }) {
      CAPTURE(flags);
      const auto layerwise = multilayerSearch(intraLinks, flags + layerwiseStartFlag);
      REQUIRE(layerwise.log.find(layerwiseStartTrace) != std::string::npos);

      InfomapWrapper priced(infomap::test::defaultFlags("--no-infomap " + flags + expandMultilayerFlags));
      addMultilayerIntraLinks(priced, intraLinks);
      infomap::test::setInitialPartition(priced, layerwise.modules);
      priced.run();
      REQUIRE_FALSE(priced.network().haveImplicitLinks());
      CHECK(infomap::test::canonicalPartition(priced.getModules(1, true)) == layerwise.partition);
      infomap::test::checkApproxCodelength(layerwise.codelength, priced.codelength(), 1e-10);
    }
  }
}

TEST_CASE("A start within the layers needs links in factored form and no modules to start from, and a run without them warns [fast][core][flow][multilayer]")
{
  const auto intraLinks = threeCommunityLayersIntraLinks();

  SUBCASE("expanded links")
  {
    const auto atOnce = multilayerSearch(intraLinks, "--two-level" + expandMultilayerFlags);
    const auto layerwise = multilayerSearch(intraLinks, "--two-level" + expandMultilayerFlags + layerwiseStartFlag);
    REQUIRE_FALSE(layerwise.factored);
    CHECK(layerwise.log.find(layerwiseStartTrace) == std::string::npos);
    CHECK(layerwise.log.find(layerwiseStartWarning) != std::string::npos);
    CHECK(atOnce.log.find(layerwiseStartWarning) == std::string::npos);
    CHECK(layerwise.partition == atOnce.partition);
    CHECK(layerwise.codelength == atOnce.codelength);
  }

  SUBCASE("stored edges")
  {
    const auto atOnce = multilayerSearch(intraLinks, "--two-level --variable-markov-time");
    const auto layerwise = multilayerSearch(intraLinks, "--two-level --variable-markov-time" + layerwiseStartFlag);
    REQUIRE(layerwise.factored);
    REQUIRE_FALSE(layerwise.edgesOnDemand);
    CHECK(layerwise.log.find(layerwiseStartTrace) == std::string::npos);
    CHECK(layerwise.log.find(layerwiseStartWarning) != std::string::npos);
    CHECK(layerwise.partition == atOnce.partition);
    CHECK(layerwise.codelength == atOnce.codelength);
  }

  SUBCASE("the columnar search")
  {
    const auto atOnce = multilayerSearch(intraLinks, "--columnar --two-level");
    const auto layerwise = multilayerSearch(intraLinks, "--columnar --two-level" + layerwiseStartFlag);
    REQUIRE(layerwise.edgesOnDemand);
    CHECK(layerwise.log.find(layerwiseStartTrace) == std::string::npos);
    CHECK(layerwise.log.find(layerwiseStartWarning) != std::string::npos);
    CHECK(atOnce.log.find(layerwiseStartWarning) == std::string::npos);
    CHECK(layerwise.partition == atOnce.partition);
    CHECK(layerwise.codelength == atOnce.codelength);
  }

  SUBCASE("a first-order network")
  {
    const auto run = [](const std::string& flags, bool warns) {
      std::ostringstream captured;
      std::pair<std::vector<std::vector<unsigned int>>, double> result;
      {
        infomap::test::ScopedLogCapture capture(captured);
        // Not defaultFlags: it carries --silent, which mutes the warning
        InfomapWrapper im("--seed 123 --num-trials 1 --no-file-output --two-level " + flags);
        for (const auto& link : std::vector<std::pair<unsigned int, unsigned int>> { { 1, 2 }, { 2, 3 }, { 3, 1 }, { 3, 4 }, { 4, 5 }, { 5, 6 }, { 6, 4 } })
          im.addLink(link.first, link.second);
        im.run();
        result = { infomap::test::canonicalPartition(im.getModules()), im.codelength() };
      }
      CHECK((captured.str().find(layerwiseStartWarning) != std::string::npos) == warns);
      return result;
    };
    CHECK(run(layerwiseStartFlag, true) == run("", false));
    // Nothing is searched, so there is no start to speak of
    run("--no-infomap" + layerwiseStartFlag, false);
  }

  SUBCASE("an initial partition")
  {
    // Every state node of physical nodes 1 to 6 in one module, the rest in another
    std::map<unsigned int, unsigned int> initialModules;
    {
      InfomapWrapper im(infomap::test::defaultFlags("--no-infomap --two-level"));
      addMultilayerIntraLinks(im, intraLinks);
      im.run();
      for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it)
        initialModules[it->stateId] = it->physicalId <= 6 ? 1 : 2;
    }
    const auto run = [&](const std::string& flags, bool warns) {
      std::ostringstream captured;
      std::pair<std::vector<std::vector<unsigned int>>, double> result;
      {
        infomap::test::ScopedLogCapture capture(captured);
        InfomapWrapper im("--seed 123 --num-trials 1 --no-file-output -v --two-level " + flags);
        addMultilayerIntraLinks(im, intraLinks);
        infomap::test::setInitialPartition(im, initialModules);
        im.run();
        result = { infomap::test::canonicalPartition(im.getModules(1, true)), im.codelength() };
      }
      CHECK(captured.str().find(layerwiseStartTrace) == std::string::npos);
      CHECK((captured.str().find(layerwiseStartWarning) != std::string::npos) == warns);
      return result;
    };
    CHECK(run(layerwiseStartFlag, true) == run("", false));
  }
}

// Multilayer input with intra-layer links expands them to both directions and runs the directed
// model under undirected flow, and undirdir was replaced by that flow with only a -v note (#1233).
// It now warns. outdirdir and rawdir compute their own flow, and *Multilayer input keeps undirdir.
TEST_CASE("undirdir on multilayer input with intra-layer links warns that it has no effect (#1233) [fast][core][flow][multilayer]")
{
  const std::string warning = "The undirdir flow model has no effect on multilayer input with intra-layer links";
  const auto run = [](const std::string& model, const std::function<void(InfomapWrapper&)>& addInput) {
    std::ostringstream captured;
    double codelength = 0;
    {
      infomap::test::ScopedLogCapture capture(captured);
      // Not defaultFlags: it carries --silent, which mutes the warning under test.
      InfomapWrapper im("--seed 1 --num-trials 1 --no-file-output --flow-model " + model);
      addInput(im);
      im.run();
      codelength = im.codelength();
    }
    return std::make_pair(captured.str(), codelength);
  };
  const auto readFile = [](const std::string& path) {
    return [path](InfomapWrapper& im) { im.readInputData(infomap::test::repoPath(path)); };
  };
  const auto intraLinks = [](InfomapWrapper& im) {
    addMultilayerIntraLinks(im, { { 1, 1, 2, 1.0 }, { 1, 2, 3, 1.0 }, { 2, 3, 1, 1.0 }, { 2, 1, 2, 2.0 } });
  };

  const std::vector<std::pair<std::string, std::function<void(InfomapWrapper&)>>> intraInputs {
    { "multilayer_intra_inter.net", readFile("examples/networks/multilayer_intra_inter.net") },
    { "multilayer_intra.net", readFile("examples/networks/multilayer_intra.net") },
    { "addMultilayerIntraLink", intraLinks },
  };
  for (const auto& input : intraInputs) {
    CAPTURE(input.first);
    const auto undirdir = run("undirdir", input.second);
    CHECK(undirdir.first.find(warning) != std::string::npos);
    CHECK(undirdir.second == run("undirected", input.second).second);
    for (const char* model : { "undirected", "directed", "outdirdir", "rawdir" }) {
      CAPTURE(model);
      CHECK(run(model, input.second).first.find(warning) == std::string::npos);
    }
  }

  CHECK(run("undirdir", readFile("examples/networks/multilayer.net")).first.find(warning) == std::string::npos);
}

// Undirected flow walks every state link in both directions, which a memory network's states
// cannot take: a backward step lands in a state with the wrong memory. State input that is not
// multilayer warns under the two models with undirected flow, and keeps running them (#1384).
TEST_CASE("undirected flow on state input that is not multilayer warns about memory networks (#1384) [fast][core][flow]")
{
  const std::string warning = "flow model walks every state link in both directions";
  const auto warns = [&warning](const std::string& model, const std::function<void(InfomapWrapper&)>& addInput) {
    std::ostringstream captured;
    {
      infomap::test::ScopedLogCapture capture(captured);
      // Not defaultFlags: it carries --silent, which mutes the warning under test.
      InfomapWrapper im("--seed 1 --num-trials 1 --no-file-output --flow-model " + model);
      addInput(im);
      im.run();
      CHECK(std::string(flowModelToString(im.getConfig().flowModel)) == model);
    }
    return captured.str().find(warning) != std::string::npos;
  };
  const auto readFile = [](const std::string& path) {
    return [path](InfomapWrapper& im) { im.readInputData(infomap::test::repoPath(path)); };
  };
  // The second-order path 1 -> 2 -> 3 and back, with each state named by its memory.
  const auto memoryStates = [](InfomapWrapper& im) {
    im.addStateNode(12, 2);
    im.addStateNode(23, 3);
    im.addStateNode(32, 2);
    im.addStateNode(21, 1);
    im.addLink(12, 23);
    im.addLink(23, 32);
    im.addLink(32, 21);
  };

  for (const char* model : { "undirected", "undirdir" }) {
    CAPTURE(model);
    CHECK(warns(model, readFile("examples/networks/states.net")));
    CHECK(warns(model, memoryStates));
    CHECK_FALSE(warns(model, readFile("examples/networks/multilayer.net")));
    CHECK_FALSE(warns(model, readFile("examples/networks/twotriangles.net")));
  }
  for (const char* model : { "directed", "outdirdir", "rawdir" }) {
    CAPTURE(model);
    CHECK_FALSE(warns(model, readFile("examples/networks/states.net")));
  }
}

// The canonical bipartite shape: every link runs primary -> feature, as in
// examples/networks/bipartite.net. Several directed flow models degenerate on
// it (all-zero or non-finite node flow); the map equation is undefined there, so
// the run must fail rather than report a codelength.
void addCanonicalBipartiteLinks(InfomapWrapper& im)
{
  im.network().setBipartiteStartId(4);
  im.addLink(1, 4);
  im.addLink(2, 4);
  im.addLink(2, 5, 0.25);
  im.addLink(3, 5);
}

// The same links as addCanonicalBipartiteLinks plus one from the feature side back to
// the primary side, and without the bipartite declaration. A file whose links all run
// one way leaves the omitted dangling redistribution as a uniform scale factor, which
// the projection's renormalisation cancels; the back-link makes the dangling mass
// matter, which is what #899 is about.
void addBipartiteLinksWithFeedback(InfomapWrapper& im)
{
  im.addLink(1, 4);
  im.addLink(2, 4);
  im.addLink(2, 5, 0.25);
  im.addLink(3, 5);
  im.addLink(4, 1);
}

TEST_CASE("Degenerate flow is rejected instead of reported as a zero codelength [fast][core][flow]")
{
  // Each of these left node flow all-zero or NaN and still reported
  // "Best codelength 0" with a successful exit.
  for (const std::string& flags : { std::string("--directed --recorded-teleportation"),
                                    std::string("--directed --bipartite-teleportation"),
                                    std::string("--directed --recorded-teleportation --bipartite-teleportation") }) {
    InfomapWrapper im(infomap::test::defaultFlags("-N 1 --seed 7 " + flags));
    addCanonicalBipartiteLinks(im);

    CHECK_THROWS_AS(im.run(), infomap::InfomapError);
  }
}

TEST_CASE("Bipartite teleportation names the links it needs [fast][core][flow]")
{
  // The option's second step sends flow from the feature side back to the primary side
  // along explicit links. A canonical bipartite file has none, so that half was a no-op:
  // depending on the teleportation flags the result was zero flow, NaN, or -- with
  // --to-nodes -- the uniform teleport distribution with a plausible codelength and no
  // warning at all, i.e. flow that ignores the network (#899).
  for (const auto* flags : { "-N 1 --seed 7 --directed --bipartite-teleportation",
                             "-N 1 --seed 7 --directed --recorded-teleportation --bipartite-teleportation",
                             "-N 1 --seed 7 --directed --recorded-teleportation --to-nodes --bipartite-teleportation" }) {
    InfomapWrapper im(infomap::test::defaultFlags(flags));
    addCanonicalBipartiteLinks(im);

    try {
      im.run();
      FAIL("expected bipartite teleportation without feature -> primary links to be rejected");
    } catch (const infomap::InfomapError& e) {
      CHECK(e.code() == infomap::ExitCode::InputError);
      const std::string message(e.what());
      // Naming the missing precondition is the point: "degenerate flow" pointed at the
      // flow model when the cause is the input lacking return links.
      CHECK(message.find("--bipartite-teleportation needs links") != std::string::npos);
    }
  }
}

TEST_CASE("Bipartite teleportation runs when the feature side links back [fast][core][flow]")
{
  // One return link per feature node, so the two-step walk can reach both primary
  // nodes. With only one the walk can return to a single node, all flow concentrates
  // there and the codelength collapses to zero -- reported today by the non-convergence
  // and flow-sum warnings, which this PR also puts in the run report.
  InfomapWrapper im(infomap::test::defaultFlags("-N 1 --seed 7 --two-level --directed --bipartite-teleportation"));
  addCanonicalBipartiteLinks(im);
  im.addLink(4, 1);
  im.addLink(5, 3);

  CHECK_NOTHROW(im.run());
  infomap::test::checkRunSanity(im);
  CHECK(im.codelength() > 0.0);
  CHECK(im.network().flowConverged());
}

std::map<unsigned int, double> networkNodeFlows(InfomapWrapper& im)
{
  std::map<unsigned int, double> flows;
  for (const auto& node : im.network().nodes()) {
    flows[node.first] = node.second.flow;
  }
  return flows;
}

std::map<std::pair<unsigned int, unsigned int>, double> networkLinkFlows(InfomapWrapper& im)
{
  std::map<std::pair<unsigned int, unsigned int>, double> flows;
  const auto& network = im.network();
  network.forEachLink([&](unsigned int s, unsigned int t, double, double flow) {
    flows[{ network.nodeId(s), network.nodeId(t) }] = flow;
  });
  return flows;
}

TEST_CASE("Bipartite teleportation gives feature -> primary links the flow through the feature (#1310) [fast][core][flow]")
{
  // Primary nodes 1 and 2 both link to feature 3, which links back to 1 with weight 3 and
  // to 2 with weight 1, so every two-step move ends on 1 with probability 3/4. Recorded
  // teleportation to links teleports by the in-weight from features, also (3/4, 1/4), so
  // the primary flow is p = (3/4, 1/4) and feature 3 gets beta = 0.85 of it. Every link
  // carries the flow of its half of the move, doubled for Markov time 2: 2 * 0.85 * 3/4 =
  // 1.275 and 2 * 0.85 * 1/4 = 0.425 on both sides. The feature -> primary links had
  // zero flow, as the feature flow was reset before it was used.
  //
  // Unrecorded teleportation teleports by out-weight, (1/2, 1/2), so p = 0.15 * (1/2, 1/2) +
  // 0.85 * (3/4, 1/4) = (0.7125, 0.2875), and the node flow is one more move of it, (3/4,
  // 1/4). The links carry p without beta: 2 * 0.7125, 2 * 0.2875, 2 * 3/4 and 2 * 1/4.
  struct Expected {
    std::string flags;
    std::map<unsigned int, double> nodes;
    std::map<std::pair<unsigned int, unsigned int>, double> links;
  };
  for (const auto& expected : {
           Expected { "--recorded-teleportation", { { 1, 0.75 }, { 2, 0.25 }, { 3, 0.0 } }, { { { 1, 3 }, 1.275 }, { { 2, 3 }, 0.425 }, { { 3, 1 }, 1.275 }, { { 3, 2 }, 0.425 } } },
           Expected { "", { { 1, 0.75 }, { 2, 0.25 }, { 3, 0.0 } }, { { { 1, 3 }, 1.425 }, { { 2, 3 }, 0.575 }, { { 3, 1 }, 1.5 }, { { 3, 2 }, 0.5 } } },
       }) {
    CAPTURE(expected.flags);
    InfomapWrapper im(infomap::test::defaultFlags(std::string("-N 1 --seed 7 --directed --bipartite-teleportation ") + expected.flags));
    im.network().setBipartiteStartId(3);
    im.addLink(1, 3);
    im.addLink(2, 3);
    im.addLink(3, 1, 3.0);
    im.addLink(3, 2, 1.0);
    im.run();

    const auto nodes = networkNodeFlows(im);
    for (const auto& node : expected.nodes) {
      CAPTURE(node.first);
      CHECK(nodes.at(node.first) == doctest::Approx(node.second).epsilon(1e-10));
    }
    const auto links = networkLinkFlows(im);
    REQUIRE(links.size() == expected.links.size());
    for (const auto& link : expected.links) {
      CAPTURE(link.first.first);
      CAPTURE(link.first.second);
      CHECK(links.at(link.first) == doctest::Approx(link.second).epsilon(1e-10));
    }
  }
}

TEST_CASE("Unrecorded bipartite teleportation normalizes node flow with a dangling primary node (#1309) [fast][core][flow]")
{
  // The two-step walk runs 1 -> 2 -> 3, and 3 is dangling. Teleportation lands on nodes 1
  // and 2 in equal parts, and on node 3 too with --to-nodes, so either way p2 = p1 + beta * p1.
  // Unrecorded node flow is the flow of one more move, p1 into 2 and p2 into 3, normalized:
  // 1 / (2 + beta) and (1 + beta) / (2 + beta). It summed to p1 + p2 = 1 - p3. The links
  // carry the same flow, doubled for Markov time 2.
  const double beta = 0.85;
  const double flow2 = 1 / (2 + beta);
  const double flow3 = (1 + beta) / (2 + beta);
  for (const auto* flags : { "", "--to-nodes" }) {
    CAPTURE(flags);
    InfomapWrapper im(infomap::test::defaultFlags(std::string("-N 1 --seed 7 --directed --bipartite-teleportation ") + flags));
    im.network().setBipartiteStartId(4);
    im.addLink(1, 4);
    im.addLink(2, 5);
    im.addLink(4, 2);
    im.addLink(5, 3);
    im.run();

    const auto nodes = networkNodeFlows(im);
    CHECK(nodes.at(1) == doctest::Approx(0.0));
    CHECK(nodes.at(2) == doctest::Approx(flow2).epsilon(1e-10));
    CHECK(nodes.at(3) == doctest::Approx(flow3).epsilon(1e-10));
    const auto links = networkLinkFlows(im);
    CHECK(links.at({ 1, 4 }) == doctest::Approx(2 * flow2).epsilon(1e-10));
    CHECK(links.at({ 4, 2 }) == doctest::Approx(2 * flow2).epsilon(1e-10));
    CHECK(links.at({ 2, 5 }) == doctest::Approx(2 * flow3).epsilon(1e-10));
    CHECK(links.at({ 5, 3 }) == doctest::Approx(2 * flow3).epsilon(1e-10));
  }
}

TEST_CASE("Bipartite teleportation teleports from a feature without links back (#1311) [fast][core][flow]")
{
  // Node 1 links to features 3 and 4, node 2 to feature 3, and 3 links back to 2 only.
  // Feature 4 has no links back, so the walker that reaches it teleports, to nodes 1 and 2
  // in equal parts with --to-nodes. Then p1 = alpha/2 + (beta * p1/2)/2, so p1 = 0.075 /
  // 0.7875 = 2/21 and p2 = 19/21. Feature 3 gets beta * (p1/2 + p2) = 17/21. Doubled for
  // Markov time 2, 1 -> 3 and 1 -> 4 carry 2 * beta * p1/2 = 1.7/21, 2 -> 3 carries
  // 2 * beta * p2 = 32.3/21 and 3 -> 2 carries 34/21.
  InfomapWrapper im(infomap::test::defaultFlags("-N 1 --seed 7 --directed --bipartite-teleportation --recorded-teleportation --to-nodes"));
  im.network().setBipartiteStartId(3);
  im.addLink(1, 3);
  im.addLink(1, 4);
  im.addLink(2, 3);
  im.addLink(3, 2);
  im.run();

  const auto nodes = networkNodeFlows(im);
  CHECK(nodes.at(1) == doctest::Approx(2.0 / 21).epsilon(1e-10));
  CHECK(nodes.at(2) == doctest::Approx(19.0 / 21).epsilon(1e-10));
  const auto links = networkLinkFlows(im);
  CHECK(links.at({ 1, 3 }) == doctest::Approx(1.7 / 21).epsilon(1e-10));
  CHECK(links.at({ 1, 4 }) == doctest::Approx(1.7 / 21).epsilon(1e-10));
  CHECK(links.at({ 2, 3 }) == doctest::Approx(32.3 / 21).epsilon(1e-10));
  CHECK(links.at({ 3, 2 }) == doctest::Approx(34.0 / 21).epsilon(1e-10));
}

TEST_CASE("Reaching tolerance on the last allowed iteration counts as converged [fast][core][flow]")
{
  // converged used to mean "the loop stopped before the iteration limit", so a run whose
  // final allowed iteration brought the error to zero was reported as a failure -- with
  // the warning to match. Since the outcome now reaches the run report and the Python
  // Result, a signal that cries wolf is worse than no signal (#899).
  InfomapWrapper im(infomap::test::defaultFlags("-N 1 --seed 7 --directed --max-flow-iterations 2"));
  im.addLink(1, 2);
  im.addLink(2, 3);
  im.addLink(3, 1);
  im.addLink(3, 4);
  im.addLink(4, 5);
  im.addLink(5, 3);

  im.run();

  REQUIRE(im.network().haveFlowConvergence());
  CHECK(im.network().flowIterations() == 2);
  CHECK(im.network().flowError() <= 1e-15);
  CHECK(im.network().flowConverged());
}

TEST_CASE("Degenerate flow reports an input error [fast][core][flow]")
{
  InfomapWrapper im(infomap::test::defaultFlags("-N 1 --seed 7 --directed --recorded-teleportation"));
  addCanonicalBipartiteLinks(im);

  try {
    im.run();
    FAIL("expected the degenerate flow to be rejected");
  } catch (const infomap::InfomapError& e) {
    CHECK(e.code() == infomap::ExitCode::InputError);
    // The message must name the quantity, so a user can tell this from a
    // parse failure or an empty network.
    CHECK(std::string(e.what()).find("flow") != std::string::npos);
  }
}

TEST_CASE("Node weights as flow do not hide a walk without flow [fast][core][flow]")
{
  // The node flow came from the weights, so the node-flow check passed, and the run reported
  // 1.185 bits for a walk that takes no link steps and teleports into no node (#1232).
  InfomapWrapper im(infomap::test::defaultFlags("-N 1 --seed 7 --directed --recorded-teleportation --use-node-weights-as-flow"));
  addCanonicalBipartiteLinks(im);

  try {
    im.run();
    FAIL("expected the walk without flow to be rejected");
  } catch (const infomap::InfomapError& e) {
    CHECK(e.code() == infomap::ExitCode::InputError);
    CHECK(std::string(e.what()).find("Degenerate flow") != std::string::npos);
  }
}

TEST_CASE("Node weights as flow do not hide a walk that never comes to a link [fast][core][flow]")
{
  // Teleportation to nodes never comes to node 3, the only one with an out-link. The link flow was
  // divided by zero, and the run ended with exit code 0, a codelength of 0 or the largest double,
  // and in the latter case no output.
  InfomapWrapper im(infomap::test::defaultFlags("-N 1 --seed 7 --directed --to-nodes --use-node-weights-as-flow"));
  im.addNode(1, 1.0);
  im.addNode(2, 1.0);
  im.addNode(3, 0.0);
  im.addLink(3, 1);

  try {
    im.run();
    FAIL("expected the walk without flow to be rejected");
  } catch (const infomap::InfomapError& e) {
    CHECK(e.code() == infomap::ExitCode::InputError);
    CHECK(std::string(e.what()).find("Degenerate flow") != std::string::npos);
  }
}

TEST_CASE("Node weights as flow do not hide a walk without flow on a link-free network [fast][core][flow]")
{
  // Recorded teleportation to links has no link to land on, so no node is entered, but the
  // node weights still gave the nodes flow. The link-free early return skipped the check above,
  // and the run reported 2 bits against a one-level codelength of 1 (#1253).
  InfomapWrapper im(infomap::test::defaultFlags("-N 1 --seed 7 --directed --recorded-teleportation --use-node-weights-as-flow"));
  im.addNode(1);
  im.addNode(2);

  try {
    im.run();
    FAIL("expected the walk without flow to be rejected");
  } catch (const infomap::InfomapError& e) {
    CHECK(e.code() == infomap::ExitCode::InputError);
    CHECK(std::string(e.what()).find("Degenerate flow") != std::string::npos);
  }
}

TEST_CASE("A link-free network keeps its trivial answer when the walk does not need to move [fast][core][flow]")
{
  // The #1253 check applies only when node weights give the nodes flow and teleportation is
  // recorded. Without either, the link-free network still reports its trivial zero-bit answer.
  for (const char* flags : { "--directed --recorded-teleportation", "--directed --use-node-weights-as-flow", "--directed --recorded-teleportation --to-nodes --use-node-weights-as-flow" }) {
    CAPTURE(flags);
    InfomapWrapper im(infomap::test::defaultFlags(std::string("-N 1 --seed 7 ") + flags));
    im.addNode(1);
    im.addNode(2);
    im.run();
    CHECK(im.codelength() <= im.getOneLevelCodelength() + 1e-10);
  }
}

TEST_CASE("skip-adjust-bipartite-flow keeps its documented unnormalized flow [fast][core][flow]")
{
  // The flag is documented as "Keep flow on bipartite nodes instead of
  // distributing it to primary nodes", so flow deliberately sums to less than
  // one here. That is an opt-out, not a defect: the run must still complete.
  InfomapWrapper im(infomap::test::defaultFlags("-N 1 --seed 7 --two-level --directed --skip-adjust-bipartite-flow"));
  addCanonicalBipartiteLinks(im);

  im.run();

  // Raised from 0.04164969778 when #899's dangling redistribution was restored: the
  // link flows now carry the 1/(1 - danglingRank) scaling the node flows already had,
  // so the exit flows -- and with them the module codelength -- are no longer deflated.
  infomap::test::checkApproxCodelength(im.codelength(), 0.2776646519);
}

TEST_CASE("Parallel self-links count once in the regularized prior [fast][core][flow]")
{
  // sumDegree() subtracted every self-link occurrence from the number of distinct links.
  // Two parallel self-loops on a node with no other links made the degree sum 0, so
  // regularized flow took the no-link shortcut and the node got a negative enter flow;
  // three wrapped the unsigned sum around and reported codelength 0. Found by igraph's
  // fuzzer (igraph/igraph#2940). Parallel links are aggregated, so they must give the
  // same result as one link of their summed weight.
  const auto run = [](const std::string& flags, const std::vector<double>& selfLinkWeights) {
    InfomapWrapper im(infomap::test::defaultFlags("--regularized --two-level -N 1 --seed 1 " + flags));
    for (const auto weight : selfLinkWeights) {
      im.addLink(1, 1, weight);
    }
    im.addLink(1, 2);
    im.addLink(2, 3);
    im.addLink(3, 4);
    im.addLink(4, 1);
    for (unsigned int node = 5; node <= 14; ++node) {
      im.addNode(node);
    }
    im.run();
    return std::make_pair(im.codelength(), im.getModules(1));
  };

  for (const std::string flags : { "--directed", "" }) {
    CAPTURE(flags);
    const auto single = run(flags, { 1.0 });
    for (const auto& parallel : { std::vector<double> { 0.5, 0.5 }, std::vector<double> { 0.25, 0.25, 0.5 } }) {
      CAPTURE(parallel.size());
      const auto aggregated = run(flags, parallel);
      infomap::test::checkApproxCodelength(aggregated.first, single.first, 1e-12);
      CHECK(aggregated.second == single.second);
    }
  }

  // The fuzzer's input: one node whose only links are two self-loops, plus isolated nodes.
  for (const std::string flags : { "--directed", "" }) {
    CAPTURE(flags);
    InfomapWrapper im(infomap::test::defaultFlags("--regularized --two-level -N 1 --seed 1 " + flags));
    im.addLink(0, 0, 0.609524);
    im.addLink(0, 0, 0.00952381);
    for (unsigned int node = 1; node <= 13; ++node) {
      im.addNode(node);
    }
    CHECK_NOTHROW(im.run());
    CHECK(std::isfinite(im.codelength()));
    CHECK(im.codelength() > 0);
  }
}

TEST_CASE("A link-free network keeps its trivial zero-flow result [fast][core][flow]")
{
  // No links means no flow to distribute and no structure to find: the trivial
  // partition is the correct answer, so the post-condition must not fire.
  InfomapWrapper isolatedNodes(infomap::test::defaultFlags("-N 1 --seed 7"));
  isolatedNodes.addNode(1);
  isolatedNodes.addNode(2);
  isolatedNodes.run();
  CHECK(isolatedNodes.numLeafNodes() == 2);

  InfomapWrapper singleNode(infomap::test::defaultFlags("-N 1 --seed 7"));
  singleNode.addNode(1);
  singleNode.run();
  CHECK(singleNode.numLeafNodes() == 1);

  // Variable Markov time has no links to rescale; its scale would be log2(0).
  InfomapWrapper variableMarkovTime(infomap::test::defaultFlags("-N 1 --seed 7 --variable-markov-time"));
  variableMarkovTime.addNode(1);
  variableMarkovTime.addNode(2);
  variableMarkovTime.run();
  CHECK(variableMarkovTime.numLeafNodes() == 2);
}

TEST_CASE("Directed bipartite flow matches the same links without the bipartite declaration [fast][core][flow]")
{
  // The bipartite declaration decides how flow is *reported* -- which nodes are the
  // feature side, and whether their flow is folded onto the primary side -- not how
  // the power iteration distributes it. With the fold opted out, the two runs must
  // therefore agree exactly. They did not (#899): the directed model finds its
  // dangling nodes as a prefix of the flow vector, an ordering bipartite input cannot
  // use because its feature side is identified by an index range, so the dangling
  // mass was never redistributed and the iteration converged somewhere else -- or
  // rather did not converge, exhausting --max-flow-iterations on a five-node network.
  //
  // Asserted as an equivalence rather than against pinned numbers, so the test states
  // the property instead of recording today's output.
  InfomapWrapper bipartite(infomap::test::defaultFlags("-N 1 --seed 7 --two-level --directed --skip-adjust-bipartite-flow"));
  bipartite.network().setBipartiteStartId(4);
  addBipartiteLinksWithFeedback(bipartite);
  bipartite.run();

  InfomapWrapper plain(infomap::test::defaultFlags("-N 1 --seed 7 --two-level --directed"));
  addBipartiteLinksWithFeedback(plain);
  plain.run();

  CHECK(bipartite.codelength() == doctest::Approx(plain.codelength()).epsilon(1e-10));

  std::map<unsigned int, double> plainFlow;
  for (auto it = plain.iterLeafNodes(); !it.isEnd(); ++it) {
    const auto& node = *it;
    plainFlow[node.physicalId] = node.data.flow;
  }

  unsigned int comparedNodes = 0;
  for (auto it = bipartite.iterLeafNodes(); !it.isEnd(); ++it) {
    const auto& node = *it;
    REQUIRE(plainFlow.count(node.physicalId) == 1);
    CHECK(node.data.flow == doctest::Approx(plainFlow[node.physicalId]).epsilon(1e-10));
    ++comparedNodes;
  }
  CHECK(comparedNodes == 5);
}

TEST_CASE("A bipartite start id that no node has still splits the sides by id (#1438) [fast][core][flow]")
{
  // The start index was the start id's own index, so when no node had that id the
  // lookup inserted it as index 0: every node became a feature node, the feature side
  // was coded and the primary nodes got zero flow. Ids 1-4 are primary and 6-9 features
  // whether the boundary is written as 5 or 6.
  for (const auto* flags : { "-N 1 --seed 7 --two-level", "-N 1 --seed 7 --two-level --directed" }) {
    std::map<unsigned int, std::map<unsigned int, double>> flowByStartId;
    std::map<unsigned int, double> codelengthByStartId;
    for (const unsigned int startId : { 5u, 6u }) {
      InfomapWrapper im(infomap::test::defaultFlags(flags));
      im.network().setBipartiteStartId(startId);
      const std::vector<std::pair<unsigned int, unsigned int>> links = {
        { 1, 6 }, { 1, 7 }, { 2, 6 }, { 2, 7 }, { 3, 8 }, { 3, 9 }, { 4, 8 }, { 4, 9 }, { 2, 8 }
      };
      for (const auto& link : links)
        im.addLink(link.first, link.second);
      im.run();
      codelengthByStartId[startId] = im.codelength();
      for (auto it = im.iterLeafNodes(); !it.isEnd(); ++it)
        flowByStartId[startId][it->physicalId] = it->data.flow;
    }
    INFO(flags);
    CHECK(codelengthByStartId[5] == doctest::Approx(codelengthByStartId[6]).epsilon(1e-12));
    REQUIRE(flowByStartId[5].size() == flowByStartId[6].size());
    for (const auto& entry : flowByStartId[6]) {
      REQUIRE(flowByStartId[5].count(entry.first) == 1);
      CHECK(flowByStartId[5][entry.first] == doctest::Approx(entry.second).epsilon(1e-12));
    }
    for (unsigned int primary = 1; primary <= 4; ++primary)
      CHECK(flowByStartId[5][primary] > 0.0);
  }
}

TEST_CASE("Undirected regularized flow counts a self-link in one direction (#1452) [fast][core][flow]")
{
  // Every link's flow was doubled for the two directions of an undirected link, so a
  // self-link of weight 2 got the flow of four weight-1 directions. calcUndirectedFlow
  // doubles only links between two nodes, and the regularized model now agrees.
  for (const std::string flags : { "", "--regularized" }) {
    InfomapWrapper im(infomap::test::defaultFlags("-N 1 --seed 7 " + flags));
    im.addLink(1, 2);
    im.addLink(2, 3);
    im.addLink(3, 1);
    im.addLink(3, 4);
    im.addLink(4, 5);
    im.addLink(5, 6);
    im.addLink(6, 4);
    im.addLink(1, 1, 2.0);
    im.run();

    INFO(flags);
    const auto linkFlows = networkLinkFlows(im);
    REQUIRE(linkFlows.count({ 1, 1 }) == 1);
    REQUIRE(linkFlows.count({ 1, 2 }) == 1);
    CHECK(linkFlows.at({ 1, 1 }) == doctest::Approx(linkFlows.at({ 1, 2 })).epsilon(1e-10));
  }
}

TEST_CASE("Ordinary bipartite runs are unaffected by the flow post-condition [fast][core][flow]")
{
  InfomapWrapper undirected(infomap::test::defaultFlags("-N 1 --seed 7"));
  addCanonicalBipartiteLinks(undirected);
  undirected.run();
  infomap::test::checkApproxCodelength(undirected.codelength(), 1.478406227);

  InfomapWrapper directed(infomap::test::defaultFlags("-N 1 --seed 7 --directed"));
  addCanonicalBipartiteLinks(directed);
  directed.run();
  // Raised from 0.4729743142 with #899's fix, for the same reason as above. The node
  // flows are unchanged here -- every link in this network runs one way, so the
  // omitted redistribution was a uniform scale the projection cancelled -- but the
  // link flows were uniformly too small, which is what the codelength reads.
  infomap::test::checkApproxCodelength(directed.codelength(), 1.2649313331);
}

// The directed flow is worked out with the dangling nodes first, so a node's place in it is
// not its place in the network. A partition's codelength cannot depend on the node ids, which
// put the dangling node last here and first when reversed.
TEST_CASE("Variable Markov time scales each node's links by its own flow when a node has no out-links [fast][core][flow]")
{
  const auto codelength = [](bool reversed, const std::string& flags) {
    const auto id = [&](unsigned int node) { return reversed ? 8 - node : node; };
    InfomapWrapper im(infomap::test::defaultFlags("--directed --two-level --no-infomap --variable-markov-time " + flags));
    const std::vector<std::pair<unsigned int, unsigned int>> links { { 1, 2 }, { 2, 3 }, { 3, 1 }, { 1, 3 }, { 2, 1 }, { 3, 4 }, { 4, 5 }, { 5, 6 }, { 6, 4 }, { 5, 2 }, { 6, 7 } };
    for (const auto& link : links)
      im.addLink(id(link.first), id(link.second));
    std::map<unsigned int, unsigned int> modules;
    for (unsigned int node = 1; node <= 7; ++node)
      modules[id(node)] = node <= 3 ? 1 : 2;
    infomap::test::setInitialPartition(im, modules);
    im.run();
    CHECK(im.numTopModules() == 2);
    return im.codelength();
  };
  for (const char* flags : { "", "--variable-markov-damping 0.5", "--to-nodes", "--recorded-teleportation" }) {
    CAPTURE(flags);
    CHECK(codelength(false, flags) == doctest::Approx(codelength(true, flags)).epsilon(1e-9));
  }
}

// The flow calculation gives each node the flow that enters and exits it, and the search reads it
// as it is. It is what the node's own links carry, scaled by the Markov time, and the
// teleportation from and to other nodes.
TEST_CASE("The enter and exit flow of the leaf nodes is that of their coded links and teleportation [fast][core][flow]")
{
  const auto check = [](const std::string& network, const std::string& flags) {
    CAPTURE(network);
    CAPTURE(flags);
    InfomapWrapper im(infomap::test::defaultFlags("--no-infomap --two-level " + flags));
    im.readInputData(infomap::test::repoPath("examples/networks/" + network));
    im.run();
    const auto& leafNodes = im.leafNodes();
    const bool isUndirected = im.getConfig().isUndirectedClustering();
    std::vector<double> enterFlow(leafNodes.size(), 0.0);
    std::vector<double> exitFlow(leafNodes.size(), 0.0);
    im.network().forEachCodedLink([&](unsigned int source, unsigned int target, double flow) {
      if (source == target)
        return;
      exitFlow[source] += isUndirected ? flow / 2 : flow;
      enterFlow[target] += isUndirected ? flow / 2 : flow;
      if (isUndirected) {
        exitFlow[target] += flow / 2;
        enterFlow[source] += flow / 2;
      }
    });
    if (im.getConfig().recordsTeleportation()) {
      std::map<unsigned int, double> teleFlowOfLayer; // Of all nodes, unless they teleport within their layer
      const auto layerOf = [](const infomap::StateNetwork::StateNode& node) { return node.teleportsInGroups ? node.layerId : 0; };
      for (const auto& node : im.network().nodes())
        teleFlowOfLayer[layerOf(node.second)] += node.second.teleFlow;
      std::map<unsigned int, double> teleWeightOfLayer;
      for (const auto& node : im.network().nodes())
        teleWeightOfLayer[layerOf(node.second)] += node.second.teleportWeight;
      std::size_t i = 0;
      for (const auto& it : im.network().nodes()) {
        const auto& node = it.second;
        exitFlow[i] += node.teleFlow * (teleWeightOfLayer[layerOf(node)] - node.teleportWeight);
        enterFlow[i] += (teleFlowOfLayer[layerOf(node)] - node.teleFlow) * node.teleportWeight;
        ++i;
      }
    }
    for (std::size_t i = 0; i < leafNodes.size(); ++i) {
      CAPTURE(i);
      CHECK(std::abs(leafNodes[i]->data.exitFlow - exitFlow[i]) < 1e-12);
      CHECK(std::abs(leafNodes[i]->data.enterFlow - enterFlow[i]) < 1e-12);
    }
  };
  for (const char* flags : { "-d", "-d --recorded-teleportation", "-d --markov-time 2", "-d --recorded-teleportation --markov-time 0.5", "-d --regularized", "-d --regularized --markov-time 2", "-d --regularized --variable-markov-time", "--flow-model undirdir --recorded-teleportation", "--flow-model outdirdir --regularized", "--flow-model rawdir --recorded-teleportation" })
    check("modular_wd.net", flags);
  for (const char* flags : { "", "--recorded-teleportation", "--regularized", "--regularized --markov-time 2", "--variable-markov-time" })
    check("modular_w.net", flags);
  for (const char* flags : { "", "-d", "-d --recorded-teleportation", "-d --markov-time 2", "--variable-markov-time" })
    check("multilayer_intra.net", flags);
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  check("multilayer_intra.net", "-d --regularized");
  check("multilayer_intra_inter.net", "-d --regularized --markov-time 2");
#endif
}

TEST_CASE("Markov time scales the coded link flow and not the reported one [fast][core][flow]")
{
  const auto run = [](InfomapWrapper& im, const std::string& network) {
    im.readInputData(infomap::test::repoPath("examples/networks/" + network));
    im.run();
  };
  for (const char* network : { "modular_wd.net", "modular_w.net" }) {
    for (const std::string model : { "-d", "", "--flow-model undirdir", "-d --regularized" }) {
      InfomapWrapper reference(infomap::test::defaultFlags("--no-infomap --two-level " + model));
      run(reference, network);
      for (const std::string markovTime : { "--markov-time 0.5", "--markov-time 2", "--markov-time 0", "--variable-markov-time" }) {
        CAPTURE(network);
        CAPTURE(model);
        CAPTURE(markovTime);
        InfomapWrapper im(infomap::test::defaultFlags("--no-infomap --two-level " + model + " " + markovTime));
        run(im, network);
        CHECK(im.getLinks(true) == reference.getLinks(true));
        if (im.getConfig().variableMarkovTime)
          continue;
        im.network().forEachLink([&](unsigned int source, unsigned int target, double, double flow) {
          CHECK(im.network().codedLinkFlow(source, target, flow) == im.getConfig().markovTime * flow);
        });
      }
    }
  }
}

TEST_CASE("Variable Markov time is long for nodes with few ways to go [fast][core][flow]")
{
  // Nodes 1 to 4 have 4, 2, 1 and 1 out-links of equal weight, so 2, 1, 0 and 0 bits per step
  const std::vector<std::pair<unsigned int, unsigned int>> links { { 1, 2 }, { 1, 3 }, { 1, 4 }, { 1, 5 }, { 2, 1 }, { 2, 3 }, { 3, 1 }, { 4, 1 }, { 5, 1 } };
  const auto markovTimeFrom = [&](const InfomapWrapper& im, unsigned int source) {
    return im.network().codedLinkFlow(source, source == 0 ? 1 : 0, 1.0);
  };

  SUBCASE("by the entropy of the links with a negative damping")
  {
    InfomapWrapper im(infomap::test::defaultFlags("--directed --no-infomap --two-level --variable-markov-time --markov-time 3"));
    im.getConfig().variableMarkovTimeDamping = -1;
    im.getConfig().variableMarkovTimeMinLocalScale = 0.5;
    for (const auto& link : links)
      im.addLink(link.first, link.second);
    im.run();
    CHECK(markovTimeFrom(im, 0) == doctest::Approx(3.0));
    CHECK(markovTimeFrom(im, 1) == doctest::Approx(3.0 * 2 / 1));
    CHECK(markovTimeFrom(im, 2) == doctest::Approx(3.0 * 2 / 0.5));
  }

  SUBCASE("by the effective degree otherwise, and the smaller of the two ends if undirected")
  {
    InfomapWrapper im(infomap::test::defaultFlags("--no-infomap --two-level --variable-markov-time"));
    // A star of four leaves with one link more between two of them: degrees 4, 2, 2, 1 and 1
    for (const auto& link : std::vector<std::pair<unsigned int, unsigned int>> { { 1, 2 }, { 1, 3 }, { 1, 4 }, { 1, 5 }, { 2, 3 } })
      im.addLink(link.first, link.second);
    im.run();
    CHECK(im.network().codedLinkFlow(0, 3, 1.0) == doctest::Approx(1.0)); // log2(4) / log2(4)
    CHECK(im.network().codedLinkFlow(3, 0, 1.0) == doctest::Approx(1.0));
    CHECK(im.network().codedLinkFlow(1, 2, 1.0) == doctest::Approx(2.0)); // log2(4) / log2(2)
  }
}

// A directed cycle of 20 states over 10 physical nodes, link i -> i+1 of weight i. With a weak
// prior the walk seldom leaves the cycle, so the power iteration shrinks its error slowly.
void addSlowCycle(InfomapWrapper& im)
{
  for (unsigned int s = 1; s <= 20; ++s) {
    im.addStateNode(s, (s - 1) % 10 + 1);
  }
  for (unsigned int s = 1; s <= 20; ++s) {
    im.addLink(s, s % 20 + 1, static_cast<double>(s));
  }
}

TEST_CASE("Regularized flow iterates to convergence with no default iteration cap (#1353) [fast][core][flow]")
{
  // The old default cap of 400 iterations stopped this flow at error 2.6e-9 and scored
  // partitions on a flow that was not stationary. On wikispeedia's state network the
  // same cap left an error of 1e-3, and a partition scored 4.408 bits instead of 3.207.
  InfomapWrapper im(infomap::test::defaultFlags("-N 1 --seed 7 --directed --regularized --regularization-strength 0.1"));
  addSlowCycle(im);

  im.run();

  REQUIRE(im.network().haveFlowConvergence());
  CHECK(im.network().flowConverged());
  CHECK(im.network().flowError() <= 1e-15);
  // The plain iteration's measured contraction, which made it slow enough to accelerate.
  CHECK(im.network().flowAccelerated());
  CHECK(im.network().flowRate() > 0.95);
  CHECK(im.network().flowRate() < 1.0);
}

TEST_CASE("Flow stops at its rounding floor when the tolerance is out of reach (#1353) [fast][core][flow]")
{
  // With --flow-tolerance 0 the change per step never reaches tolerance; it stops falling
  // at the rounding floor instead. That is a converged flow, and the iteration has to end
  // there by itself now that no default cap ends it.
  InfomapWrapper im(infomap::test::defaultFlags("-N 1 --seed 7 --directed --flow-tolerance 0"));
  addSlowCycle(im);

  im.run();

  REQUIRE(im.network().haveFlowConvergence());
  CHECK(im.network().flowConverged());
  CHECK(im.network().flowError() <= 1e3 * std::numeric_limits<double>::epsilon());
  CHECK(im.network().flowIterations() < 1000);
  // Teleporting at 0.15 bounds the contraction by 0.85, too fast to accelerate.
  CHECK_FALSE(im.network().flowAccelerated());
  CHECK(im.network().flowRate() <= 0.85 + 1e-6);
}

TEST_CASE("Flow acceleration stops where it does not pay for its cost (#1478) [fast][core][flow]")
{
  // A directed chain of 200 nodes, each with a self-link of weight 30 and a link of
  // weight 1 to the next. At teleportation 0.001 the plain iteration is slow enough to
  // be accelerated, yet acceleration does not help here: accelerating every step, as
  // before #1478, took 9,861 steps where the plain iteration takes 8,350, and an
  // accelerated step costs about two plain ones. The same happened on web-NotreDame at
  // teleportation 0.01, where the flow took five times as long as the plain iteration.
  InfomapWrapper im(infomap::test::defaultFlags("-N 1 --seed 7 --directed --teleportation-probability 0.001"));
  for (unsigned int i = 1; i <= 200; ++i) {
    im.addLink(i, i, 30.0);
    if (i < 200) {
      im.addLink(i, i + 1, 1.0);
    }
  }

  im.run();

  REQUIRE(im.network().haveFlowConvergence());
  CHECK(im.network().flowConverged());
  // Acceleration was tried and then given up for most of the iteration.
  CHECK(im.network().flowAccelerated());
  CHECK(im.network().flowAcceleratedIterations() < im.network().flowIterations() / 2);
}

} // namespace
