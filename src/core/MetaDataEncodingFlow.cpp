/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#if INFOMAP_FEATURE_METADATA_ENCODING

#include "MetaDataEncodingFlow.h"
#include "StateNetwork.h"
#include "../io/Config.h"
#include "../utils/infomath.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  const unsigned int noIndex = std::numeric_limits<unsigned int>::max();

  // A node whose walkers are always coded on arrival has no unknown in the solve
  const double alwaysCoded = 1.0 - 1e-12;

  // The network as the walk steps on it: a link from each of its ends, a self-link once.
  struct WalkLinks {
    unsigned int numNodes = 0;
    std::vector<unsigned int> offsets;
    std::vector<unsigned int> targets;
    std::vector<double> weights;
    std::vector<double> strength;
  };

  WalkLinks readWalkLinks(const StateNetwork& network)
  {
    struct Half {
      unsigned int source;
      unsigned int target;
      double weight;
    };
    std::vector<Half> halves;
    halves.reserve(2 * static_cast<std::size_t>(network.numLinks()));
    network.forEachLink([&halves](unsigned int source, unsigned int target, double weight, double&) {
      halves.push_back({ source, target, weight });
      if (source != target)
        halves.push_back({ target, source, weight });
    });
    std::sort(halves.begin(), halves.end(), [](const Half& a, const Half& b) { return a.source != b.source ? a.source < b.source : a.target < b.target; });

    WalkLinks links;
    links.numNodes = network.numNodes();
    links.offsets.assign(links.numNodes + 1, 0);
    links.strength.assign(links.numNodes, 0.0);
    links.targets.reserve(halves.size());
    links.weights.reserve(halves.size());
    for (std::size_t i = 0; i < halves.size(); ++i) {
      const auto& half = halves[i];
      // A link entered in both directions is one link of the walk
      if (i > 0 && halves[i - 1].source == half.source && halves[i - 1].target == half.target) {
        links.weights.back() += half.weight;
      } else {
        links.targets.push_back(half.target);
        links.weights.push_back(half.weight);
        ++links.offsets[half.source + 1];
      }
      links.strength[half.source] += half.weight;
    }
    for (unsigned int i = 0; i < links.numNodes; ++i)
      links.offsets[i + 1] += links.offsets[i];
    return links;
  }

  // The classes in the order of their metadata value. Nodes without a value share a class.
  std::vector<unsigned int> readClasses(const StateNetwork& network, unsigned int& numClasses)
  {
    const auto& metaData = network.metaData();
    std::map<int, unsigned int> classOfValue;
    std::vector<int> values;
    values.reserve(network.numNodes());
    for (const auto& nodeIt : network.nodes()) {
      const auto meta = metaData.find(nodeIt.second.id);
      const int value = meta != metaData.end() && !meta->second.empty() ? meta->second[0] : -1;
      values.push_back(value);
      classOfValue[value] = 0;
    }
    numClasses = 0;
    for (auto& it : classOfValue)
      it.second = numClasses++;
    std::vector<unsigned int> classes(values.size());
    for (std::size_t i = 0; i < values.size(); ++i)
      classes[i] = classOfValue[values[i]];
    return classes;
  }

  // Lower Cholesky factor of a symmetric positive definite matrix, in place, row by row.
  void choleskyFactor(std::vector<double>& matrix, unsigned int size)
  {
    for (unsigned int j = 0; j < size; ++j) {
      double* rowJ = &matrix[static_cast<std::size_t>(j) * size];
      double diagonal = rowJ[j];
      for (unsigned int k = 0; k < j; ++k)
        diagonal -= rowJ[k] * rowJ[k];
      if (!(diagonal > 0.0))
        throw std::domain_error("The coded flow of --meta-data-encoding has no solution: some walkers are never coded.");
      diagonal = std::sqrt(diagonal);
      rowJ[j] = diagonal;
      for (unsigned int i = j + 1; i < size; ++i) {
        double* rowI = &matrix[static_cast<std::size_t>(i) * size];
        double sum = rowI[j];
        for (unsigned int k = 0; k < j; ++k)
          sum -= rowI[k] * rowJ[k];
        rowI[j] = sum / diagonal;
      }
    }
  }

  // Solve with the factor for several right-hand sides at once, one per column of `values`.
  void choleskySolve(const std::vector<double>& factor, unsigned int size, double* values, unsigned int width)
  {
    for (unsigned int i = 0; i < size; ++i) {
      const double* rowI = &factor[static_cast<std::size_t>(i) * size];
      double* valuesI = values + static_cast<std::size_t>(i) * width;
      for (unsigned int k = 0; k < i; ++k) {
        const double factorIK = rowI[k];
        const double* valuesK = values + static_cast<std::size_t>(k) * width;
        for (unsigned int col = 0; col < width; ++col)
          valuesI[col] -= factorIK * valuesK[col];
      }
      const double inverse = 1.0 / rowI[i];
      for (unsigned int col = 0; col < width; ++col)
        valuesI[col] *= inverse;
    }
    for (unsigned int i = size; i-- > 0;) {
      const double* rowI = &factor[static_cast<std::size_t>(i) * size];
      double* valuesI = values + static_cast<std::size_t>(i) * width;
      const double inverse = 1.0 / rowI[i];
      for (unsigned int col = 0; col < width; ++col)
        valuesI[col] *= inverse;
      for (unsigned int k = 0; k < i; ++k) {
        const double factorIK = rowI[k];
        double* valuesK = values + static_cast<std::size_t>(k) * width;
        for (unsigned int col = 0; col < width; ++col)
          valuesK[col] -= factorIK * valuesI[col];
      }
    }
  }

  /**
   * Where the walkers of one class are coded.
   *
   * With e_j the probability that such a walker is coded when it arrives at node j, the
   * probability U(j, c) that a walker arriving at j is coded in cell c solves
   *
   *   U(j, c) = e_j [j in c] + (1 - e_j) sum_k P(j, k) U(k, c)
   *
   * and a walker that starts at node i is coded in cell c with probability
   * sum_j P(i, j) U(j, c). Scaled by strength / (1 - e), the system is symmetric and positive
   * definite on an undirected network: the Laplacian of the links plus a leak
   * strength * e / (1 - e) at every node. It is solved by conjugate gradients, for a block of
   * cells at a time, preconditioned by the diagonal plus an exact solve on a coarse space with
   * one unknown per group of `coarseOf`. Walkers mix fast inside a module and slowly between
   * modules, and the coarse space carries the slow part.
   *
   * Fills `potentials`, one row over the cells for each node in `sources`, and returns the
   * most iterations a block took.
   */
  unsigned int solvePotentials(const WalkLinks& links,
                               const std::vector<double>& codeProbability,
                               const std::vector<unsigned int>& cellOf,
                               unsigned int numCells,
                               const std::vector<unsigned int>& coarseOf,
                               const std::vector<unsigned int>& sources,
                               std::vector<double>& potentials)
  {
    const unsigned int numNodes = links.numNodes;
    potentials.assign(sources.size() * static_cast<std::size_t>(numCells), 0.0);

    std::vector<unsigned int> freeIndex(numNodes, noIndex);
    std::vector<unsigned int> freeNodes;
    for (unsigned int j = 0; j < numNodes; ++j) {
      if (codeProbability[j] < alwaysCoded && links.strength[j] > 0.0) {
        freeIndex[j] = static_cast<unsigned int>(freeNodes.size());
        freeNodes.push_back(j);
      }
    }
    const unsigned int numFree = static_cast<unsigned int>(freeNodes.size());

    // The links between free nodes, and each free node's links to nodes where every walker is coded
    std::vector<unsigned int> freeOffsets(numFree + 1, 0);
    std::vector<unsigned int> freeTargets;
    std::vector<double> freeWeights;
    std::vector<double> leak(numFree);
    std::vector<double> diagonal(numFree);
    std::vector<double> jacobi(numFree);
    for (unsigned int f = 0; f < numFree; ++f) {
      const unsigned int j = freeNodes[f];
      const double odds = codeProbability[j] / (1.0 - codeProbability[j]);
      leak[f] = links.strength[j] * odds;
      diagonal[f] = links.strength[j] + leak[f];
      jacobi[f] = diagonal[f];
      for (unsigned int e = links.offsets[j]; e < links.offsets[j + 1]; ++e) {
        const unsigned int k = links.targets[e];
        if (freeIndex[k] == noIndex)
          continue;
        freeTargets.push_back(freeIndex[k]);
        freeWeights.push_back(links.weights[e]);
        if (k == j)
          jacobi[f] -= links.weights[e];
      }
      freeOffsets[f + 1] = static_cast<unsigned int>(freeTargets.size());
    }

    // Coarse space: one unknown per group that holds a free node
    std::vector<unsigned int> coarseIndex(numFree);
    unsigned int numCoarse = 0;
    {
      std::map<unsigned int, unsigned int> indexOfGroup;
      for (unsigned int f = 0; f < numFree; ++f) {
        const auto inserted = indexOfGroup.insert(std::make_pair(coarseOf[freeNodes[f]], numCoarse));
        if (inserted.second)
          ++numCoarse;
        coarseIndex[f] = inserted.first->second;
      }
    }
    std::vector<double> coarseFactor(static_cast<std::size_t>(numCoarse) * numCoarse, 0.0);
    for (unsigned int f = 0; f < numFree; ++f) {
      double* row = &coarseFactor[static_cast<std::size_t>(coarseIndex[f]) * numCoarse];
      row[coarseIndex[f]] += diagonal[f];
      for (unsigned int e = freeOffsets[f]; e < freeOffsets[f + 1]; ++e)
        row[coarseIndex[freeTargets[e]]] -= freeWeights[e];
    }
    if (numCoarse > 0)
      choleskyFactor(coarseFactor, numCoarse);

    const unsigned int blockWidth = 64;
    const std::size_t blockSize = static_cast<std::size_t>(numFree) * blockWidth;
    std::vector<double> solution(blockSize), residual(blockSize), preconditioned(blockSize), direction(blockSize), product(blockSize);
    std::vector<double> coarseValues(static_cast<std::size_t>(numCoarse) * blockWidth);
    std::vector<double> rz(blockWidth), rzNew(blockWidth), step(blockWidth);

    const auto applyCoarse = [&](const std::vector<double>& in, std::vector<double>& out, unsigned int width) {
      std::fill(coarseValues.begin(), coarseValues.begin() + static_cast<std::size_t>(numCoarse) * width, 0.0);
      for (unsigned int f = 0; f < numFree; ++f) {
        double* target = &coarseValues[static_cast<std::size_t>(coarseIndex[f]) * width];
        const double* source = &in[static_cast<std::size_t>(f) * width];
        for (unsigned int col = 0; col < width; ++col)
          target[col] += source[col];
      }
      choleskySolve(coarseFactor, numCoarse, coarseValues.data(), width);
      for (unsigned int f = 0; f < numFree; ++f) {
        const double* source = &coarseValues[static_cast<std::size_t>(coarseIndex[f]) * width];
        double* target = &out[static_cast<std::size_t>(f) * width];
        for (unsigned int col = 0; col < width; ++col)
          target[col] = source[col];
      }
    };

    const auto applyMatrix = [&](const std::vector<double>& in, std::vector<double>& out, unsigned int width) {
      for (unsigned int f = 0; f < numFree; ++f) {
        double* target = &out[static_cast<std::size_t>(f) * width];
        const double* own = &in[static_cast<std::size_t>(f) * width];
        const double diagonalF = diagonal[f];
        for (unsigned int col = 0; col < width; ++col)
          target[col] = diagonalF * own[col];
        for (unsigned int e = freeOffsets[f]; e < freeOffsets[f + 1]; ++e) {
          const double weight = freeWeights[e];
          const double* neighbour = &in[static_cast<std::size_t>(freeTargets[e]) * width];
          for (unsigned int col = 0; col < width; ++col)
            target[col] -= weight * neighbour[col];
        }
      }
    };

    const auto precondition = [&](unsigned int width) {
      applyCoarse(residual, preconditioned, width);
      for (unsigned int f = 0; f < numFree; ++f) {
        double* target = &preconditioned[static_cast<std::size_t>(f) * width];
        const double* source = &residual[static_cast<std::size_t>(f) * width];
        const double inverse = 1.0 / jacobi[f];
        for (unsigned int col = 0; col < width; ++col)
          target[col] += inverse * source[col];
      }
    };

    const auto columnDots = [&](const std::vector<double>& a, const std::vector<double>& b, std::vector<double>& dots, unsigned int width) {
      std::fill(dots.begin(), dots.begin() + width, 0.0);
      for (unsigned int f = 0; f < numFree; ++f) {
        const double* rowA = &a[static_cast<std::size_t>(f) * width];
        const double* rowB = &b[static_cast<std::size_t>(f) * width];
        for (unsigned int col = 0; col < width; ++col)
          dots[col] += rowA[col] * rowB[col];
      }
    };

    const double relativeTolerance = 1e-12;
    const unsigned int iterationLimit = 2000;
    unsigned int maxIterations = 0;

    for (unsigned int firstCell = 0; firstCell < numCells; firstCell += blockWidth) {
      const unsigned int width = std::min(blockWidth, numCells - firstCell);
      const std::size_t used = static_cast<std::size_t>(numFree) * width;

      if (numFree > 0) {
        // Right-hand side into `product`: the leak of the nodes in each cell, and the links to
        // nodes in the cell where every walker is coded
        std::fill(product.begin(), product.begin() + used, 0.0);
        double scale = 0.0;
        for (unsigned int f = 0; f < numFree; ++f) {
          const unsigned int j = freeNodes[f];
          double* row = &product[static_cast<std::size_t>(f) * width];
          if (cellOf[j] >= firstCell && cellOf[j] < firstCell + width)
            row[cellOf[j] - firstCell] += leak[f];
          for (unsigned int e = links.offsets[j]; e < links.offsets[j + 1]; ++e) {
            const unsigned int k = links.targets[e];
            if (freeIndex[k] == noIndex && cellOf[k] >= firstCell && cellOf[k] < firstCell + width)
              row[cellOf[k] - firstCell] += links.weights[e];
          }
          for (unsigned int col = 0; col < width; ++col)
            scale = std::max(scale, row[col]);
        }

        // Start from the solution on the coarse space
        std::copy(product.begin(), product.begin() + used, residual.begin());
        applyCoarse(residual, solution, width);
        applyMatrix(solution, product, width);
        for (std::size_t i = 0; i < used; ++i)
          residual[i] -= product[i];
        precondition(width);
        std::copy(preconditioned.begin(), preconditioned.begin() + used, direction.begin());
        columnDots(residual, preconditioned, rz, width);

        unsigned int iterations = 0;
        const auto residualNorm = [&]() {
          double norm = 0.0;
          for (std::size_t i = 0; i < used; ++i)
            norm = std::max(norm, std::abs(residual[i]));
          return norm;
        };
        while (scale > 0.0 && residualNorm() > relativeTolerance * scale) {
          if (++iterations > iterationLimit)
            throw std::domain_error("The coded flow of --meta-data-encoding did not converge.");
          applyMatrix(direction, product, width);
          columnDots(direction, product, step, width);
          for (unsigned int col = 0; col < width; ++col)
            step[col] = step[col] > 0.0 ? rz[col] / step[col] : 0.0;
          for (unsigned int f = 0; f < numFree; ++f) {
            const std::size_t rowOffset = static_cast<std::size_t>(f) * width;
            for (unsigned int col = 0; col < width; ++col) {
              solution[rowOffset + col] += step[col] * direction[rowOffset + col];
              residual[rowOffset + col] -= step[col] * product[rowOffset + col];
            }
          }
          precondition(width);
          columnDots(residual, preconditioned, rzNew, width);
          for (unsigned int col = 0; col < width; ++col)
            step[col] = rz[col] > 0.0 ? rzNew[col] / rz[col] : 0.0;
          for (unsigned int f = 0; f < numFree; ++f) {
            const std::size_t rowOffset = static_cast<std::size_t>(f) * width;
            for (unsigned int col = 0; col < width; ++col)
              direction[rowOffset + col] = preconditioned[rowOffset + col] + step[col] * direction[rowOffset + col];
          }
          std::swap(rz, rzNew);
        }
        maxIterations = std::max(maxIterations, iterations);
      }

      // One step from each source node to where its walkers stand next
      for (std::size_t r = 0; r < sources.size(); ++r) {
        const unsigned int i = sources[r];
        double* row = &potentials[r * numCells + firstCell];
        for (unsigned int e = links.offsets[i]; e < links.offsets[i + 1]; ++e) {
          const unsigned int j = links.targets[e];
          const double probability = links.weights[e] / links.strength[i];
          if (freeIndex[j] == noIndex) {
            if (cellOf[j] >= firstCell && cellOf[j] < firstCell + width)
              row[cellOf[j] - firstCell] += probability;
          } else {
            const double* values = &solution[static_cast<std::size_t>(freeIndex[j]) * width];
            for (unsigned int col = 0; col < width; ++col)
              row[col] += probability * values[col];
          }
        }
      }
    }
    return maxIterations;
  }

  // What one node knows about its flow into each group, while its groups are chosen
  struct GroupRow {
    std::vector<double> flow;
    std::vector<double> restDensity;
    std::vector<double> keptFlow;
    std::vector<double> keptRate;
    std::vector<char> kept;

    explicit GroupRow(unsigned int numGroups) : flow(numGroups), restDensity(numGroups), keptFlow(numGroups), keptRate(numGroups), kept(numGroups) {}
  };

  /**
   * Choose the groups a node keeps its flow into.
   *
   * On entry `row.flow` holds the node's flow into every cell and `row.kept` marks the cells
   * that are kept whatever they receive. Level by level from the cells, a group is kept when
   * its flow differs by the tolerance from its share of what its parent has left for the
   * groups that are not kept, or when one of its own parts is kept. On return `row.flow`
   * holds the flow into every group, `row.kept` the groups kept below the coarsest level, and
   * `row.restDensity` of a kept or coarsest group the flow per visit rate left for its parts
   * that are not kept.
   */
  void keepGroups(const MetaDataEncodingFlow& flow, double tolerance, GroupRow& row)
  {
    const unsigned int numLevels = static_cast<unsigned int>(flow.levelOffsets.size()) - 1;
    const auto& parent = flow.groupParent;
    const auto& rate = flow.groupVisitRate;
    for (unsigned int g = flow.numCells; g < flow.numGroups(); ++g) {
      row.flow[g] = 0.0;
      row.kept[g] = 0;
    }
    for (unsigned int level = 0; level + 1 < numLevels; ++level) {
      const unsigned int first = flow.levelOffsets[level];
      const unsigned int last = flow.levelOffsets[level + 1];
      const unsigned int lastParent = flow.levelOffsets[level + 2];
      for (unsigned int g = first; g < last; ++g)
        row.flow[parent[g]] += row.flow[g];

      bool changed = true;
      while (changed) {
        for (unsigned int g = last; g < lastParent; ++g)
          row.keptFlow[g] = row.keptRate[g] = 0.0;
        for (unsigned int g = first; g < last; ++g) {
          if (row.kept[g]) {
            row.keptFlow[parent[g]] += row.flow[g];
            row.keptRate[parent[g]] += rate[g];
          }
        }
        for (unsigned int g = last; g < lastParent; ++g) {
          const double restRate = rate[g] - row.keptRate[g];
          row.restDensity[g] = restRate > 1e-15 ? std::max(row.flow[g] - row.keptFlow[g], 0.0) / restRate : 0.0;
        }
        changed = false;
        for (unsigned int g = first; g < last; ++g) {
          if (!row.kept[g] && std::abs(row.flow[g] - row.restDensity[parent[g]] * rate[g]) >= tolerance) {
            row.kept[g] = 1;
            changed = true;
          }
        }
      }
      // A group with a kept part is kept itself, so that the part has a parent to differ from
      for (unsigned int g = first; g < last; ++g) {
        if (row.kept[g])
          row.kept[parent[g]] = 1;
      }
    }
  }

} // namespace

std::shared_ptr<const MetaDataEncodingFlow> calculateMetaDataEncodingFlow(const StateNetwork& network, const std::vector<unsigned int>& plainModules, const Config& config)
{
  const WalkLinks links = readWalkLinks(network);
  const unsigned int numNodes = links.numNodes;
  if (plainModules.size() != numNodes)
    throw std::invalid_argument("--meta-data-encoding needs a module for every node of the network.");

  auto result = std::make_shared<MetaDataEncodingFlow>();
  auto& flow = *result;
  flow.numNodes = numNodes;
  flow.nodeClass = readClasses(network, flow.numClasses);
  flow.visitRate.reserve(numNodes);
  for (const auto& nodeIt : network.nodes())
    flow.visitRate.push_back(nodeIt.second.flow);

  // Cells: the nodes of one class in one module
  flow.nodeCell.resize(numNodes);
  flow.nodePlainModule = plainModules;
  std::vector<unsigned int> cellClass;
  {
    std::map<std::pair<unsigned int, unsigned int>, unsigned int> cellIndex;
    for (unsigned int i = 0; i < numNodes; ++i)
      cellIndex[std::make_pair(flow.nodeClass[i], plainModules[i])] = 0;
    for (auto& it : cellIndex) {
      it.second = static_cast<unsigned int>(cellClass.size());
      cellClass.push_back(it.first.first);
    }
    for (unsigned int i = 0; i < numNodes; ++i)
      flow.nodeCell[i] = cellIndex[std::make_pair(flow.nodeClass[i], plainModules[i])];
  }
  flow.numCells = static_cast<unsigned int>(cellClass.size());

  // Groups: the cells, then the classes
  const unsigned int numGroups = flow.numCells + flow.numClasses;
  flow.levelOffsets = { 0, flow.numCells, numGroups };
  flow.groupParent.resize(numGroups);
  flow.groupVisitRate.assign(numGroups, 0.0);
  for (unsigned int c = 0; c < flow.numCells; ++c)
    flow.groupParent[c] = flow.numCells + cellClass[c];
  for (unsigned int g = flow.numCells; g < numGroups; ++g)
    flow.groupParent[g] = g;
  for (unsigned int i = 0; i < numNodes; ++i) {
    for (unsigned int g = flow.nodeCell[i];; g = flow.groupParent[g]) {
      flow.groupVisitRate[g] += flow.visitRate[i];
      if (flow.isCoarsest(g))
        break;
    }
  }

  flow.linkOffsets = links.offsets;
  flow.linkTargets = links.targets;
  flow.linkWeights = links.weights;
  flow.linkFlows.assign(links.targets.size(), 0.0);

  const double sameProbability = config.metaDataEncodingProb;
  const double otherProbability = config.metaDataEncodingProb / config.metaDataEncodingRatio;
  const double tolerance = config.metaDataEncodingTolerance;

  // Where one step from each node lands, by cell: sorted pairs of cell and probability
  std::vector<unsigned int> stepOffsets(numNodes + 1, 0);
  std::vector<unsigned int> stepCells;
  std::vector<double> stepProbabilities;
  {
    std::vector<std::pair<unsigned int, double>> steps;
    for (unsigned int j = 0; j < numNodes; ++j) {
      steps.clear();
      for (unsigned int e = links.offsets[j]; e < links.offsets[j + 1]; ++e)
        steps.emplace_back(flow.nodeCell[links.targets[e]], links.weights[e] / links.strength[j]);
      std::sort(steps.begin(), steps.end());
      for (const auto& step : steps) {
        if (stepCells.size() > stepOffsets[j] && stepCells.back() == step.first) {
          stepProbabilities.back() += step.second;
        } else {
          stepCells.push_back(step.first);
          stepProbabilities.push_back(step.second);
        }
      }
      stepOffsets[j + 1] = static_cast<unsigned int>(stepCells.size());
    }
  }
  const auto stepInto = [&](unsigned int node, unsigned int cell) {
    const auto first = stepCells.begin() + stepOffsets[node];
    const auto last = stepCells.begin() + stepOffsets[node + 1];
    const auto it = std::lower_bound(first, last, cell);
    return it != last && *it == cell ? stepProbabilities[it - stepCells.begin()] : 0.0;
  };

  std::vector<std::vector<LayerTeleFlowData>> nodeGroups(numNodes);
  std::vector<double> codeProbability(numNodes);
  std::vector<double> potentials;
  std::vector<unsigned int> sources;
  GroupRow row(numGroups);
  std::vector<double> value(numGroups);
  std::vector<char> holdsNode(numGroups);

  for (unsigned int walkerClass = 0; walkerClass < flow.numClasses; ++walkerClass) {
    sources.clear();
    for (unsigned int i = 0; i < numNodes; ++i) {
      codeProbability[i] = flow.nodeClass[i] == walkerClass ? sameProbability : otherProbability;
      if (flow.nodeClass[i] == walkerClass && links.strength[i] > 0.0)
        sources.push_back(i);
    }
    if (sources.empty())
      continue;

    const unsigned int iterations = solvePotentials(links, codeProbability, flow.nodeCell, flow.numCells, plainModules, sources, potentials);
    flow.numSolverIterations = std::max(flow.numSolverIterations, iterations);

    for (std::size_t r = 0; r < sources.size(); ++r) {
      const unsigned int i = sources[r];
      const unsigned int ownCell = flow.nodeCell[i];
      const double* potential = &potentials[r * flow.numCells];

      double rowSum = 0.0;
      for (unsigned int c = 0; c < flow.numCells; ++c) {
        rowSum += potential[c];
        row.flow[c] = potential[c];
        row.kept[c] = 0;
      }
      flow.maxRowSumError = std::max(flow.maxRowSumError, std::abs(rowSum - 1.0));

      // Take out the steps that are coded at once, and keep the cells the node has links into.
      // Two steps that end in the node's own cell are exact from the links alone.
      double selfProbability = 0.0;
      double backProbability = 0.0;
      double twoStepsToOwnCell = 0.0;
      for (unsigned int e = links.offsets[i]; e < links.offsets[i + 1]; ++e) {
        const unsigned int j = links.targets[e];
        const double probability = links.weights[e] / links.strength[i];
        const double uncoded = probability * (1.0 - codeProbability[j]);
        row.flow[flow.nodeCell[j]] -= probability * codeProbability[j];
        row.kept[flow.nodeCell[j]] = 1;
        if (j == i)
          selfProbability = probability;
        backProbability += uncoded * links.weights[e] / links.strength[j];
        twoStepsToOwnCell += uncoded * stepInto(j, ownCell);
      }
      row.kept[ownCell] = 1;
      for (unsigned int c = 0; c < flow.numCells; ++c)
        row.flow[c] = std::max(row.flow[c], 0.0);

      keepGroups(flow, tolerance, row);

      // Flow into the node's own cell: back at the node after two steps, coded at another node
      // of the cell at the second step, and later. The first is the walker's own return, the
      // second is spread over the other nodes and the third over the whole cell.
      const double returnAfterTwo = sameProbability * backProbability;
      const double otherAfterTwo = std::max(sameProbability * (twoStepsToOwnCell - backProbability), 0.0);
      const double later = std::max(row.flow[ownCell] - returnAfterTwo - otherAfterTwo, 0.0);
      const double share = flow.groupVisitRate[ownCell] > 0.0 ? flow.visitRate[i] / flow.groupVisitRate[ownCell] : 1.0;
      const bool alone = share >= alwaysCoded;
      const double ownCellFlow = later + (alone ? 0.0 : otherAfterTwo / (1.0 - share));
      const double returnProbability = returnAfterTwo + later * share;

      // A walker that comes back to its start node uncoded starts over, so the node sends its
      // visit rate out through the walks that are coded elsewhere.
      const double codedElsewhere = 1.0 - selfProbability * sameProbability - returnProbability;
      const double sourceStrength = codedElsewhere > 1e-12 ? flow.visitRate[i] / codedElsewhere : 0.0;

      for (unsigned int e = links.offsets[i]; e < links.offsets[i + 1]; ++e) {
        const unsigned int j = links.targets[e];
        if (j != i)
          flow.linkFlows[e] = sourceStrength * links.weights[e] / links.strength[i] * codeProbability[j];
      }

      std::fill(holdsNode.begin(), holdsNode.end(), 0);
      for (unsigned int g = ownCell;; g = flow.groupParent[g]) {
        holdsNode[g] = 1;
        if (flow.isCoarsest(g))
          break;
      }
      auto& groups = nodeGroups[i];
      for (unsigned int g = 0; g < numGroups; ++g) {
        const double rate = flow.groupVisitRate[g];
        const bool coarsest = flow.isCoarsest(g);
        if (!(rate > 0.0) || !(coarsest || row.kept[g])) {
          value[g] = 0.0;
          continue;
        }
        value[g] = flow.isCell(g) ? (g == ownCell ? ownCellFlow : row.flow[g]) / rate : row.restDensity[g];
      }
      for (unsigned int g = 0; g < numGroups; ++g) {
        const double rate = flow.groupVisitRate[g];
        const bool coarsest = flow.isCoarsest(g);
        if (!(rate > 0.0) || !(coarsest || row.kept[g]))
          continue;
        const double density = coarsest ? value[g] : value[g] - value[flow.groupParent[g]];
        if (density == 0.0 && !holdsNode[g])
          continue;
        groups.emplace_back(g, sourceStrength * density * rate, holdsNode[g] ? flow.visitRate[i] / rate : 0.0);
      }
    }
  }

  flow.groupOffsets.assign(numNodes + 1, 0);
  flow.groupTotal.assign(numGroups, LayerTeleFlowData());
  for (unsigned int g = 0; g < numGroups; ++g)
    flow.groupTotal[g].layerId = g;
  for (unsigned int i = 0; i < numNodes; ++i) {
    for (const auto& group : nodeGroups[i]) {
      flow.groupData.push_back(group);
      flow.groupTotal[group.layerId] += group;
    }
    flow.groupOffsets[i + 1] = static_cast<unsigned int>(flow.groupData.size());
  }

  // A node's coded flow: what arrives on its links and through its groups from the other nodes
  flow.codedFlow.assign(numNodes, 0.0);
  flow.enterFlow.assign(numNodes, 0.0);
  flow.exitFlow.assign(numNodes, 0.0);
  for (unsigned int i = 0; i < numNodes; ++i) {
    for (unsigned int e = flow.linkOffsets[i]; e < flow.linkOffsets[i + 1]; ++e) {
      flow.exitFlow[i] += flow.linkFlows[e];
      flow.enterFlow[flow.linkTargets[e]] += flow.linkFlows[e];
    }
  }
  for (unsigned int i = 0; i < numNodes; ++i) {
    for (unsigned int k = flow.groupOffsets[i]; k < flow.groupOffsets[i + 1]; ++k) {
      const auto& group = flow.groupData[k];
      const auto& total = flow.groupTotal[group.layerId];
      flow.exitFlow[i] += group.teleportFlow * (total.teleportWeight - group.teleportWeight);
      flow.enterFlow[i] += (total.teleportFlow - group.teleportFlow) * group.teleportWeight;
    }
    flow.codedFlow[i] = flow.enterFlow[i];
  }

  return result;
}

double MetaDataEncodingFlow::codelength(const std::vector<unsigned int>& modules) const
{
  if (modules.size() != numNodes)
    throw std::invalid_argument("The partition must hold a module for every node.");
  unsigned int numModules = 0;
  for (unsigned int module : modules)
    numModules = std::max(numModules, module + 1);

  std::vector<double> moduleFlow(numModules, 0.0), enter(numModules, 0.0), exit(numModules, 0.0);
  double nodeFlowLogNodeFlow = 0.0;
  for (unsigned int i = 0; i < numNodes; ++i) {
    moduleFlow[modules[i]] += codedFlow[i];
    nodeFlowLogNodeFlow += infomath::plogp(codedFlow[i]);
    for (unsigned int e = linkOffsets[i]; e < linkOffsets[i + 1]; ++e) {
      const unsigned int j = linkTargets[e];
      if (modules[j] != modules[i]) {
        exit[modules[i]] += linkFlows[e];
        enter[modules[j]] += linkFlows[e];
      }
    }
  }

  // Sum the groups of each module in turn, then take what leaves and enters it through them
  std::vector<unsigned int> firstNode(numModules + 1, 0);
  for (unsigned int module : modules)
    ++firstNode[module + 1];
  for (unsigned int m = 0; m < numModules; ++m)
    firstNode[m + 1] += firstNode[m];
  std::vector<unsigned int> nodesByModule(numNodes);
  {
    std::vector<unsigned int> next(firstNode.begin(), firstNode.end() - 1);
    for (unsigned int i = 0; i < numNodes; ++i)
      nodesByModule[next[modules[i]]++] = i;
  }
  std::vector<LayerTeleFlowData> sum(numGroups());
  std::vector<unsigned int> groupsInModule;
  for (unsigned int m = 0; m < numModules; ++m) {
    groupsInModule.clear();
    for (unsigned int n = firstNode[m]; n < firstNode[m + 1]; ++n) {
      const unsigned int i = nodesByModule[n];
      for (unsigned int k = groupOffsets[i]; k < groupOffsets[i + 1]; ++k) {
        const unsigned int group = groupData[k].layerId;
        if (sum[group].isEmpty())
          groupsInModule.push_back(group);
        sum[group] += groupData[k];
      }
    }
    for (unsigned int group : groupsInModule) {
      const auto& total = groupTotal[group];
      exit[m] += sum[group].teleportFlow * (total.teleportWeight - sum[group].teleportWeight);
      enter[m] += (total.teleportFlow - sum[group].teleportFlow) * sum[group].teleportWeight;
      sum[group] = LayerTeleFlowData();
    }
  }

  double sumEnter = 0.0;
  double enterLogEnter = 0.0;
  double exitLogExit = 0.0;
  double flowLogFlow = 0.0;
  for (unsigned int m = 0; m < numModules; ++m) {
    sumEnter += enter[m];
    enterLogEnter += infomath::plogp(enter[m]);
    exitLogExit += infomath::plogp(exit[m]);
    flowLogFlow += infomath::plogp(exit[m] + moduleFlow[m]);
  }
  return infomath::plogp(sumEnter) - enterLogEnter - exitLogExit + flowLogFlow - nodeFlowLogNodeFlow;
}

} // namespace infomap

#endif // INFOMAP_FEATURE_METADATA_ENCODING
