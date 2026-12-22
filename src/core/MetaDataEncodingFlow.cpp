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
#include <cstdint>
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

  using CellFlows = std::vector<std::pair<unsigned int, double>>; // sorted on cell

  /**
   * The potentials of every node from sweeps over the nodes, in time that grows with the
   * number of links and not with the number of cells.
   *
   * A node's walkers are coded where its neighbours' walkers are, one step later:
   *
   *   H(i, c) = sum_j P(i, j) (e_j [j in c] + (1 - e_j) H(j, c))
   *
   * Each node holds its potential for the cells it keeps, and for the rest of a class what
   * is left of its exact total for the class, spread by visit rate. A sweep gives every node
   * the potentials that its neighbours hold, and the node keeps the cells where they differ
   * by the tolerance from that spread. A cell that is kept once stays kept, without which
   * values at the tolerance flip in and out and the sweeps do not settle.
   *
   * What a neighbour does not keep is lost to the node, so the result is an approximation.
   * Its error grows with the length of the walks.
   *
   * `classTotals` holds, for each node, the exact probability to be coded in each class.
   * Fills `kept` for every node and returns the number of sweeps.
   */
  unsigned int sweepPotentials(const WalkLinks& links,
                               const std::vector<double>& codeProbability,
                               const MetaDataEncodingFlow& flow,
                               const std::vector<unsigned int>& cellClass,
                               const std::vector<double>& classTotals,
                               double tolerance,
                               std::vector<CellFlows>& kept)
  {
    const unsigned int numNodes = links.numNodes;
    const unsigned int numCells = flow.numCells;
    const unsigned int numClasses = flow.numClasses;
    const auto& rate = flow.groupVisitRate;
    const unsigned int sweepLimit = 1000;
    // Changes well below the tolerance are inside what the kept cells leave out
    const double settled = std::max(0.05 * tolerance, 1e-10);

    std::vector<double> rest(static_cast<std::size_t>(numNodes) * numClasses, 0.0);
    std::vector<double> keptFlow(numClasses), keptRate(numClasses), restSum(numClasses), newRest(numClasses);
    const auto restDensities = [&](unsigned int node, const CellFlows& cells, double* densities) {
      std::fill(keptFlow.begin(), keptFlow.end(), 0.0);
      std::fill(keptRate.begin(), keptRate.end(), 0.0);
      for (const auto& cell : cells) {
        keptFlow[cellClass[cell.first]] += cell.second;
        keptRate[cellClass[cell.first]] += rate[cell.first];
      }
      for (unsigned int c = 0; c < numClasses; ++c) {
        const double restRate = rate[numCells + c] - keptRate[c];
        densities[c] = restRate > 1e-15 ? std::max(classTotals[static_cast<std::size_t>(node) * numClasses + c] - keptFlow[c], 0.0) / restRate : 0.0;
      }
    };

    // Start from the totals spread by visit rate, with the node's own cell and the cells it
    // has links into kept
    kept.assign(numNodes, CellFlows());
    for (unsigned int i = 0; i < numNodes; ++i) {
      auto& cells = kept[i];
      cells.emplace_back(flow.nodeCell[i], 0.0);
      for (unsigned int e = links.offsets[i]; e < links.offsets[i + 1]; ++e)
        cells.emplace_back(flow.nodeCell[links.targets[e]], 0.0);
      std::sort(cells.begin(), cells.end());
      cells.erase(std::unique(cells.begin(), cells.end()), cells.end());
      for (auto& cell : cells) {
        const unsigned int c = cellClass[cell.first];
        const double classRate = rate[numCells + c];
        cell.second = classRate > 0.0 ? classTotals[static_cast<std::size_t>(i) * numClasses + c] * rate[cell.first] / classRate : 0.0;
      }
      restDensities(i, cells, &rest[static_cast<std::size_t>(i) * numClasses]);
    }

    const char isCandidate = 1;
    const char isKept = 2;
    std::vector<double> potential(numCells, 0.0);
    std::vector<char> state(numCells, 0);
    std::vector<unsigned int> touched;
    const auto touch = [&](unsigned int cell) {
      if (state[cell] == 0) {
        state[cell] = isCandidate;
        touched.push_back(cell);
      }
    };

    unsigned int numSweeps = 0;
    while (numSweeps < sweepLimit) {
      ++numSweeps;
      double largestChange = 0.0;
      for (unsigned int i = 0; i < numNodes; ++i) {
        if (!(links.strength[i] > 0.0))
          continue;
        touched.clear();
        std::fill(restSum.begin(), restSum.end(), 0.0);
        for (const auto& cell : kept[i])
          touch(cell.first);
        for (unsigned int e = links.offsets[i]; e < links.offsets[i + 1]; ++e) {
          const unsigned int j = links.targets[e];
          const double probability = links.weights[e] / links.strength[i];
          touch(flow.nodeCell[j]);
          potential[flow.nodeCell[j]] += probability * codeProbability[j];
          const double uncoded = probability * (1.0 - codeProbability[j]);
          if (!(uncoded > 0.0))
            continue;
          const double* restOfNeighbour = &rest[static_cast<std::size_t>(j) * numClasses];
          for (unsigned int c = 0; c < numClasses; ++c)
            restSum[c] += uncoded * restOfNeighbour[c];
          for (const auto& cell : kept[j]) {
            touch(cell.first);
            potential[cell.first] += uncoded * (cell.second - restOfNeighbour[cellClass[cell.first]] * rate[cell.first]);
          }
        }
        for (unsigned int cell : touched)
          potential[cell] += restSum[cellClass[cell]] * rate[cell];

        const double* oldRest = &rest[static_cast<std::size_t>(i) * numClasses];
        for (const auto& cell : kept[i]) {
          state[cell.first] = isKept;
          largestChange = std::max(largestChange, std::abs(potential[cell.first] - cell.second));
        }
        for (bool changed = true; changed;) {
          std::fill(keptFlow.begin(), keptFlow.end(), 0.0);
          std::fill(keptRate.begin(), keptRate.end(), 0.0);
          for (unsigned int cell : touched) {
            if (state[cell] == isKept) {
              keptFlow[cellClass[cell]] += potential[cell];
              keptRate[cellClass[cell]] += rate[cell];
            }
          }
          for (unsigned int c = 0; c < numClasses; ++c) {
            const double restRate = rate[numCells + c] - keptRate[c];
            newRest[c] = restRate > 1e-15 ? std::max(classTotals[static_cast<std::size_t>(i) * numClasses + c] - keptFlow[c], 0.0) / restRate : 0.0;
          }
          changed = false;
          for (unsigned int cell : touched) {
            if (state[cell] == isCandidate && std::abs(potential[cell] - newRest[cellClass[cell]] * rate[cell]) >= tolerance) {
              state[cell] = isKept;
              changed = true;
              largestChange = std::max(largestChange, std::abs(potential[cell] - oldRest[cellClass[cell]] * rate[cell]));
            }
          }
        }

        auto& cells = kept[i];
        cells.clear();
        for (unsigned int cell : touched) {
          if (state[cell] == isKept)
            cells.emplace_back(cell, std::max(potential[cell], 0.0));
          potential[cell] = 0.0;
          state[cell] = 0;
        }
        std::sort(cells.begin(), cells.end());
        restDensities(i, cells, &rest[static_cast<std::size_t>(i) * numClasses]);
      }
      if (largestChange < settled)
        break;
    }
    return numSweeps;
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

  // Store what a node sends: the flow on its links and its groups. `keptCells` holds the
  // flow that is coded after the first step into each cell the node keeps, its own cell
  // among them, and `classRestDensity` the flow per visit rate into the rest of each class.
  const auto storeNode = [&](unsigned int i, const CellFlows& keptCells, const std::vector<double>& classRestDensity) {
    const unsigned int ownCell = flow.nodeCell[i];
    // Two steps that end in the node's own cell are exact from the links alone
    double selfProbability = 0.0;
    double backProbability = 0.0;
    double twoStepsToOwnCell = 0.0;
    for (unsigned int e = links.offsets[i]; e < links.offsets[i + 1]; ++e) {
      const unsigned int j = links.targets[e];
      const double probability = links.weights[e] / links.strength[i];
      const double uncoded = probability * (1.0 - codeProbability[j]);
      if (j == i)
        selfProbability = probability;
      backProbability += uncoded * links.weights[e] / links.strength[j];
      twoStepsToOwnCell += uncoded * stepInto(j, ownCell);
    }
    double flowIntoOwnCell = 0.0;
    for (const auto& cell : keptCells) {
      if (cell.first == ownCell)
        flowIntoOwnCell = cell.second;
    }

    // Flow into the node's own cell: back at the node after two steps, coded at another node
    // of the cell at the second step, and later. The first is the walker's own return, the
    // second is spread over the other nodes and the third over the whole cell.
    const double returnAfterTwo = sameProbability * backProbability;
    const double otherAfterTwo = std::max(sameProbability * (twoStepsToOwnCell - backProbability), 0.0);
    const double later = std::max(flowIntoOwnCell - returnAfterTwo - otherAfterTwo, 0.0);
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

    // A group's record is its flow per visit rate beyond that of the group above it
    auto& groups = nodeGroups[i];
    for (const auto& cell : keptCells) {
      const double rate = flow.groupVisitRate[cell.first];
      if (!(rate > 0.0))
        continue;
      const bool own = cell.first == ownCell;
      const double density = (own ? ownCellFlow : cell.second) / rate - classRestDensity[cellClass[cell.first]];
      if (density != 0.0 || own)
        groups.emplace_back(cell.first, sourceStrength * density * rate, own ? flow.visitRate[i] / rate : 0.0);
    }
    for (unsigned int c = 0; c < flow.numClasses; ++c) {
      const double rate = flow.groupVisitRate[flow.numCells + c];
      if (!(rate > 0.0))
        continue;
      const bool own = c == flow.nodeClass[i];
      if (classRestDensity[c] != 0.0 || own)
        groups.emplace_back(flow.numCells + c, sourceStrength * classRestDensity[c] * rate, own ? flow.visitRate[i] / rate : 0.0);
    }
  };

  // The solver's coarse space: the modules, joined in runs where there are many of them, as
  // the exact solve on it takes the square of their number per column
  flow.exact = numNodes <= config.metaDataEncodingExactLimit;
  std::vector<unsigned int> coarseOf = plainModules;
  {
    const unsigned int maxCoarse = 1000;
    unsigned int numModules = 0;
    for (unsigned int module : plainModules)
      numModules = std::max(numModules, module + 1);
    if (numModules > maxCoarse) {
      for (auto& group : coarseOf)
        group = static_cast<unsigned int>(static_cast<std::uint64_t>(group) * maxCoarse / numModules);
    }
  }

  std::vector<double> potentials;
  std::vector<unsigned int> sources;
  CellFlows keptCells;
  std::vector<double> classRestDensity(flow.numClasses);

  for (unsigned int walkerClass = 0; walkerClass < flow.numClasses; ++walkerClass) {
    sources.clear();
    for (unsigned int i = 0; i < numNodes; ++i) {
      codeProbability[i] = flow.nodeClass[i] == walkerClass ? sameProbability : otherProbability;
      if (flow.nodeClass[i] == walkerClass && links.strength[i] > 0.0)
        sources.push_back(i);
    }
    if (sources.empty())
      continue;

    if (flow.exact) {
      GroupRow row(numGroups);
      const unsigned int iterations = solvePotentials(links, codeProbability, flow.nodeCell, flow.numCells, coarseOf, sources, potentials);
      flow.numSolverIterations = std::max(flow.numSolverIterations, iterations);

      for (std::size_t r = 0; r < sources.size(); ++r) {
        const unsigned int i = sources[r];
        const double* potential = &potentials[r * flow.numCells];

        double rowSum = 0.0;
        for (unsigned int c = 0; c < flow.numCells; ++c) {
          rowSum += potential[c];
          row.flow[c] = potential[c];
          row.kept[c] = 0;
        }
        flow.maxRowSumError = std::max(flow.maxRowSumError, std::abs(rowSum - 1.0));

        // Take out the steps that are coded at once, and keep the cells the node has links into
        for (unsigned int e = links.offsets[i]; e < links.offsets[i + 1]; ++e) {
          const unsigned int j = links.targets[e];
          row.flow[flow.nodeCell[j]] -= links.weights[e] / links.strength[i] * codeProbability[j];
          row.kept[flow.nodeCell[j]] = 1;
        }
        row.kept[flow.nodeCell[i]] = 1;
        for (unsigned int c = 0; c < flow.numCells; ++c)
          row.flow[c] = std::max(row.flow[c], 0.0);

        keepGroups(flow, tolerance, row);

        keptCells.clear();
        for (unsigned int c = 0; c < flow.numCells; ++c) {
          if (row.kept[c])
            keptCells.emplace_back(c, row.flow[c]);
        }
        for (unsigned int c = 0; c < flow.numClasses; ++c)
          classRestDensity[c] = row.restDensity[flow.numCells + c];
        storeNode(i, keptCells, classRestDensity);
      }
    } else {
      // The exact probability to be coded in each class, for every node: one column per class
      std::vector<unsigned int> allNodes(numNodes);
      for (unsigned int i = 0; i < numNodes; ++i)
        allNodes[i] = i;
      const unsigned int iterations = solvePotentials(links, codeProbability, flow.nodeClass, flow.numClasses, coarseOf, allNodes, potentials);
      flow.numSolverIterations = std::max(flow.numSolverIterations, iterations);

      std::vector<CellFlows> kept;
      const unsigned int sweeps = sweepPotentials(links, codeProbability, flow, cellClass, potentials, tolerance, kept);
      flow.numSweeps = std::max(flow.numSweeps, sweeps);

      std::vector<double> classFlow(flow.numClasses), keptFlow(flow.numClasses), keptRate(flow.numClasses);
      for (unsigned int i : sources) {
        const double* total = &potentials[static_cast<std::size_t>(i) * flow.numClasses];
        double rowSum = 0.0;
        for (unsigned int c = 0; c < flow.numClasses; ++c) {
          rowSum += total[c];
          classFlow[c] = total[c];
        }
        flow.maxRowSumError = std::max(flow.maxRowSumError, std::abs(rowSum - 1.0));

        // Take out the steps that are coded at once. The cells they end in are kept.
        keptCells = kept[i];
        for (unsigned int e = links.offsets[i]; e < links.offsets[i + 1]; ++e) {
          const unsigned int j = links.targets[e];
          const double coded = links.weights[e] / links.strength[i] * codeProbability[j];
          const auto cell = std::lower_bound(keptCells.begin(), keptCells.end(), std::make_pair(flow.nodeCell[j], -1.0));
          cell->second -= coded;
          classFlow[flow.nodeClass[j]] -= coded;
        }
        std::fill(keptFlow.begin(), keptFlow.end(), 0.0);
        std::fill(keptRate.begin(), keptRate.end(), 0.0);
        for (auto& cell : keptCells) {
          cell.second = std::max(cell.second, 0.0);
          keptFlow[cellClass[cell.first]] += cell.second;
          keptRate[cellClass[cell.first]] += flow.groupVisitRate[cell.first];
        }
        for (unsigned int c = 0; c < flow.numClasses; ++c) {
          const double restRate = flow.groupVisitRate[flow.numCells + c] - keptRate[c];
          classRestDensity[c] = restRate > 1e-15 ? std::max(classFlow[c] - keptFlow[c], 0.0) / restRate : 0.0;
        }
        storeNode(i, keptCells, classRestDensity);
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
