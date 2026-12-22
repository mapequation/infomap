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
#include <functional>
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
    for (unsigned int g = flow.numCells; g < flow.levelOffsets.back(); ++g) {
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

  struct KeptNode {
    unsigned int node;
    double flow; // the potential into the node
    double excess; // beyond the node's share of what its cell has left for the nodes that are not kept
  };

  struct KeptCell {
    unsigned int cell;
    double flow; // the potential into the whole cell
    double rest; // per visit rate, for the nodes of the cell that are not kept
  };

  // What a node keeps of its potentials: single nodes close to it and whole cells further
  // away. The cell of every kept node is kept.
  struct NearField {
    std::vector<KeptNode> nodes; // sorted on node
    std::vector<KeptCell> cells; // sorted on cell
  };

  /**
   * The potentials of every node from sweeps over the nodes, in time that grows with the
   * number of links and not with the number of nodes or cells a walker can reach.
   *
   * A node's walkers are coded where its neighbours' walkers are, one step later:
   *
   *   H(i, v) = sum_j P(i, j) (e_j [j = v] + (1 - e_j) H(j, v))
   *
   * Each node holds its potential for the nodes and the cells it keeps. Inside a kept cell
   * the nodes that are not kept share what the kept ones leave, by visit rate, and the cells
   * that are not kept share what is left of the exact total above them in the same way. A
   * sweep gives every node the potentials that its neighbours hold, and the node keeps the
   * nodes and cells where they differ by the tolerance from that spread. What is kept once
   * stays kept, without which values at the tolerance flip in and out and the sweeps do not
   * settle.
   *
   * What a neighbour does not keep is lost to the node, so the result is an approximation.
   * Its error grows with the length of the walks.
   *
   * `totals` holds the exact probability of each node to be coded in each cell, or with
   * `totalsPerCell` off in each class. With totals per cell only the potentials of single
   * nodes come from the sweeps. Fills `fields` for every node, and without totals per cell
   * `classRest` with what each node has left per visit rate for the cells it does not keep.
   * Returns the number of sweeps.
   */
  unsigned int sweepNearFields(const WalkLinks& links,
                               const std::vector<double>& codeProbability,
                               const MetaDataEncodingFlow& flow,
                               const std::vector<unsigned int>& cellClass,
                               const std::vector<double>& totals,
                               bool totalsPerCell,
                               double tolerance,
                               std::vector<NearField>& fields,
                               std::vector<double>& classRest)
  {
    const unsigned int numNodes = links.numNodes;
    const unsigned int numCells = flow.numCells;
    const unsigned int numClasses = flow.numClasses;
    const auto& rate = flow.groupVisitRate;
    const auto& visitRate = flow.visitRate;
    const auto& nodeCell = flow.nodeCell;
    const unsigned int sweepLimit = 1000;
    const double minRate = 1e-15;
    // Changes well below the tolerance are inside what the kept values leave out
    const double settled = std::max(0.05 * tolerance, 1e-10);
    const std::size_t totalsWidth = totalsPerCell ? numCells : numClasses;

    const auto total = [&](unsigned int node, unsigned int group) { return totals[node * totalsWidth + group]; };
    // What a node holds per visit rate for the nodes of a cell it does not keep
    const auto spread = [&](unsigned int node, unsigned int cell) {
      if (totalsPerCell)
        return rate[cell] > minRate ? total(node, cell) / rate[cell] : 0.0;
      return classRest[static_cast<std::size_t>(node) * numClasses + cellClass[cell]];
    };

    // Start from the totals spread by visit rate, with the node itself, its neighbours and
    // their cells kept
    fields.assign(numNodes, NearField());
    if (!totalsPerCell)
      classRest.assign(static_cast<std::size_t>(numNodes) * numClasses, 0.0);
    {
      std::vector<unsigned int> ids;
      std::vector<double> keptFlow(numClasses), keptRate(numClasses);
      for (unsigned int i = 0; i < numNodes; ++i) {
        auto& field = fields[i];
        ids.assign(1, i);
        for (unsigned int e = links.offsets[i]; e < links.offsets[i + 1]; ++e)
          ids.push_back(links.targets[e]);
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        for (unsigned int node : ids)
          field.nodes.push_back(KeptNode { node, 0.0, 0.0 });
        for (unsigned int& id : ids)
          id = nodeCell[id];
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        std::fill(keptFlow.begin(), keptFlow.end(), 0.0);
        std::fill(keptRate.begin(), keptRate.end(), 0.0);
        for (unsigned int cell : ids) {
          const unsigned int c = cellClass[cell];
          const double classRate = rate[numCells + c];
          const double cellFlow = totalsPerCell ? total(i, cell) : (classRate > minRate ? total(i, c) * rate[cell] / classRate : 0.0);
          field.cells.push_back(KeptCell { cell, cellFlow, rate[cell] > minRate ? cellFlow / rate[cell] : 0.0 });
          keptFlow[c] += cellFlow;
          keptRate[c] += rate[cell];
        }
        for (auto& node : field.nodes) {
          const auto cell = std::lower_bound(field.cells.begin(), field.cells.end(), nodeCell[node.node], [](const KeptCell& kept, unsigned int id) { return kept.cell < id; });
          node.flow = cell->rest * visitRate[node.node];
        }
        if (!totalsPerCell) {
          for (unsigned int c = 0; c < numClasses; ++c) {
            const double restRate = rate[numCells + c] - keptRate[c];
            classRest[static_cast<std::size_t>(i) * numClasses + c] = restRate > minRate ? std::max(total(i, c) - keptFlow[c], 0.0) / restRate : 0.0;
          }
        }
      }
    }

    const char isCandidate = 1;
    const char isNew = 2;
    const char isKept = 3;
    std::vector<char> nodeState(numNodes, 0), cellState(numCells, 0);
    std::vector<double> nodeFlow(numNodes, 0.0), nodeBefore(numNodes, 0.0);
    std::vector<double> cellFlow(numCells, 0.0), cellBefore(numCells, 0.0), cellFirst(numCells, 0.0), cellPart(numCells, 0.0), cellDensity(numCells, 0.0);
    std::vector<double> cellKeptFlow(numCells, 0.0), cellKeptRate(numCells, 0.0), cellRest(numCells, 0.0);
    std::vector<double> classSum(numClasses), keptFlow(numClasses), keptRate(numClasses), newClassRest(numClasses);
    std::vector<unsigned int> touchedNodes, touchedCells;
    const unsigned int none = std::numeric_limits<unsigned int>::max();
    std::vector<unsigned int> firstCandidate(numCells, none), nextCandidate(numNodes, none);
    std::vector<std::pair<double, unsigned int>> differences; // difference and node
    const auto touchNode = [&](unsigned int node, char state) {
      if (nodeState[node] == 0)
        touchedNodes.push_back(node);
      nodeState[node] = std::max(nodeState[node], state);
    };
    const auto touchCell = [&](unsigned int cell, char state) {
      if (cellState[cell] == 0)
        touchedCells.push_back(cell);
      cellState[cell] = std::max(cellState[cell], state);
    };

    // A node is visited again only after one of its neighbours has changed
    std::vector<char> visitNow(numNodes, 1), visitNext(numNodes, 0);
    unsigned int numSweeps = 0;
    while (numSweeps < sweepLimit) {
      ++numSweeps;
      bool anyChange = false;
      for (unsigned int i = 0; i < numNodes; ++i) {
        if (!visitNow[i] || !(links.strength[i] > 0.0))
          continue;
        double largestChange = 0.0;
        auto& field = fields[i];
        touchedNodes.clear();
        touchedCells.clear();
        std::fill(classSum.begin(), classSum.end(), 0.0);
        for (const auto& node : field.nodes) {
          touchNode(node.node, isKept);
          nodeBefore[node.node] = node.flow;
        }
        for (const auto& cell : field.cells) {
          touchCell(cell.cell, isKept);
          cellBefore[cell.cell] = cell.flow;
        }

        for (unsigned int e = links.offsets[i]; e < links.offsets[i + 1]; ++e) {
          const unsigned int j = links.targets[e];
          const double probability = links.weights[e] / links.strength[i];
          const double coded = probability * codeProbability[j];
          nodeFlow[j] += coded;
          cellFirst[nodeCell[j]] += coded;
          const double uncoded = probability * (1.0 - codeProbability[j]);
          if (!(uncoded > 0.0))
            continue;
          const auto& other = fields[j];
          if (!totalsPerCell) {
            const double* restOfNeighbour = &classRest[static_cast<std::size_t>(j) * numClasses];
            for (unsigned int c = 0; c < numClasses; ++c)
              classSum[c] += uncoded * restOfNeighbour[c];
          }
          for (const auto& cell : other.cells) {
            touchCell(cell.cell, isCandidate);
            cellDensity[cell.cell] += uncoded * (cell.rest - spread(j, cell.cell));
          }
          for (const auto& node : other.nodes) {
            touchNode(node.node, isCandidate);
            nodeFlow[node.node] += uncoded * node.excess;
            cellPart[nodeCell[node.node]] += uncoded * node.excess;
          }
        }

        // What the neighbours hand on per visit rate for the nodes of a cell, and with it
        // the potential into each node and cell
        for (unsigned int cell : touchedCells) {
          if (totalsPerCell) {
            cellDensity[cell] += rate[cell] > minRate ? (total(i, cell) - cellFirst[cell]) / rate[cell] : 0.0;
            cellFlow[cell] = total(i, cell);
          } else {
            cellDensity[cell] += classSum[cellClass[cell]];
            cellFlow[cell] = std::max(cellFirst[cell] + cellPart[cell] + cellDensity[cell] * rate[cell], 0.0);
          }
        }
        for (unsigned int node : touchedNodes)
          nodeFlow[node] = std::max(nodeFlow[node] + cellDensity[nodeCell[node]] * visitRate[node], 0.0);

        // The nodes that are not kept, listed by cell
        for (unsigned int node : touchedNodes) {
          if (nodeState[node] == isCandidate) {
            nextCandidate[node] = firstCandidate[nodeCell[node]];
            firstCandidate[nodeCell[node]] = node;
          }
        }

        for (bool changed = true; changed;) {
          changed = false;
          if (!totalsPerCell) {
            std::fill(keptFlow.begin(), keptFlow.end(), 0.0);
            std::fill(keptRate.begin(), keptRate.end(), 0.0);
            for (unsigned int cell : touchedCells) {
              if (cellState[cell] >= isNew) {
                keptFlow[cellClass[cell]] += cellFlow[cell];
                keptRate[cellClass[cell]] += rate[cell];
              }
            }
            for (unsigned int c = 0; c < numClasses; ++c) {
              const double restRate = rate[numCells + c] - keptRate[c];
              newClassRest[c] = restRate > minRate ? std::max(total(i, c) - keptFlow[c], 0.0) / restRate : 0.0;
            }
            for (unsigned int cell : touchedCells) {
              if (cellState[cell] == isCandidate && std::abs(cellFlow[cell] - newClassRest[cellClass[cell]] * rate[cell]) >= tolerance) {
                cellState[cell] = isNew;
                changed = true;
              }
            }
          }
          for (unsigned int cell : touchedCells)
            cellKeptFlow[cell] = cellKeptRate[cell] = 0.0;
          for (unsigned int node : touchedNodes) {
            if (nodeState[node] >= isNew) {
              cellKeptFlow[nodeCell[node]] += nodeFlow[node];
              cellKeptRate[nodeCell[node]] += visitRate[node];
            }
          }
          // Inside a cell, keep the nodes that differ the most from their share of what the
          // kept ones leave, until the ones left differ by less than the tolerance in all. A
          // limit per node would let many small differences of one sign add up.
          for (unsigned int cell : touchedCells) {
            if (firstCandidate[cell] == none)
              continue;
            for (bool added = true; added;) {
              added = false;
              const bool cellKept = totalsPerCell || cellState[cell] >= isNew;
              const double restRate = rate[cell] - cellKeptRate[cell];
              const double density = !cellKept ? newClassRest[cellClass[cell]] : (restRate > minRate ? std::max(cellFlow[cell] - cellKeptFlow[cell], 0.0) / restRate : 0.0);
              differences.clear();
              double left = 0.0;
              for (unsigned int node = firstCandidate[cell]; node != none; node = nextCandidate[node]) {
                if (nodeState[node] != isCandidate)
                  continue;
                differences.emplace_back(std::abs(nodeFlow[node] - density * visitRate[node]), node);
                left += differences.back().first;
              }
              if (left < tolerance)
                break;
              std::sort(differences.begin(), differences.end(), std::greater<std::pair<double, unsigned int>>());
              for (const auto& difference : differences) {
                if (left < tolerance)
                  break;
                const unsigned int node = difference.second;
                nodeState[node] = isNew;
                cellKeptFlow[cell] += nodeFlow[node];
                cellKeptRate[cell] += visitRate[node];
                left -= difference.first;
                added = true;
              }
              if (!cellKept) {
                cellState[cell] = isNew;
                changed = true;
              }
            }
          }
          for (unsigned int cell : touchedCells) {
            const double restRate = rate[cell] - cellKeptRate[cell];
            cellRest[cell] = restRate > minRate ? std::max(cellFlow[cell] - cellKeptFlow[cell], 0.0) / restRate : 0.0;
          }
        }

        field.nodes.clear();
        for (unsigned int node : touchedNodes) {
          if (nodeState[node] >= isNew) {
            field.nodes.push_back(KeptNode { node, nodeFlow[node], nodeFlow[node] - cellRest[nodeCell[node]] * visitRate[node] });
            largestChange = std::max(largestChange, nodeState[node] == isKept ? std::abs(nodeFlow[node] - nodeBefore[node]) : tolerance);
            // With totals per cell a cell is only listed for its kept nodes
            cellState[nodeCell[node]] = std::max(cellState[nodeCell[node]], isNew);
          }
          nodeFlow[node] = 0.0;
          nodeState[node] = 0;
        }
        field.cells.clear();
        for (unsigned int cell : touchedCells) {
          if (cellState[cell] >= isNew) {
            field.cells.push_back(KeptCell { cell, cellFlow[cell], cellRest[cell] });
            if (!totalsPerCell)
              largestChange = std::max(largestChange, cellState[cell] == isKept ? std::abs(cellFlow[cell] - cellBefore[cell]) : tolerance);
          }
          cellFirst[cell] = cellPart[cell] = cellDensity[cell] = 0.0;
          cellState[cell] = 0;
          firstCandidate[cell] = none;
        }
        std::sort(field.nodes.begin(), field.nodes.end(), [](const KeptNode& a, const KeptNode& b) { return a.node < b.node; });
        std::sort(field.cells.begin(), field.cells.end(), [](const KeptCell& a, const KeptCell& b) { return a.cell < b.cell; });
        if (!totalsPerCell)
          std::copy(newClassRest.begin(), newClassRest.end(), classRest.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(i) * numClasses));
        if (largestChange >= settled) {
          anyChange = true;
          for (unsigned int e = links.offsets[i]; e < links.offsets[i + 1]; ++e)
            visitNext[links.targets[e]] = 1;
        }
      }
      visitNow.swap(visitNext);
      std::fill(visitNext.begin(), visitNext.end(), 0);
      if (!anyChange)
        break;
    }
    return numSweeps;
  }

  // A sum of products in four parts, which the processor can work on side by side
  inline double dotProduct(const double* a, const double* b, std::size_t size)
  {
    double sum0 = 0.0, sum1 = 0.0, sum2 = 0.0, sum3 = 0.0;
    std::size_t k = 0;
    for (; k + 4 <= size; k += 4) {
      sum0 += a[k] * b[k];
      sum1 += a[k + 1] * b[k + 1];
      sum2 += a[k + 2] * b[k + 2];
      sum3 += a[k + 3] * b[k + 3];
    }
    for (; k < size; ++k)
      sum0 += a[k] * b[k];
    return (sum0 + sum1) + (sum2 + sum3);
  }

  /**
   * The potentials of the source nodes into every node from a direct solve. With the first
   * steps B = P E, the probabilities to be coded in E and D = I - E,
   *
   *   H(i, .) = B(i, .) + P(i, .) D (I - P D)^-1 B
   *
   * over the nodes that pass a walker on uncoded. Scaled by the root of D over the strength,
   * I - P D is the symmetric I - C with C = D^1/2 S^-1/2 W S^-1/2 D^1/2, whose values are
   * all positive as a walker goes on uncoded with a probability below one. So one Cholesky
   * factor and two triangular solves per source do. The time grows with the cube of the
   * number of nodes, which on a small network where most nodes are linked is less than the
   * sweeps take: there each node gathers what every neighbour holds for all of its own
   * neighbours, sweep after sweep.
   *
   * Fills a row of `potentials` per source.
   */
  void solveSourcePotentials(const WalkLinks& links,
                             const std::vector<double>& codeProbability,
                             const std::vector<unsigned int>& sources,
                             std::vector<double>& factor,
                             std::vector<double>& potentials)
  {
    const std::size_t numNodes = links.numNodes;
    // Rows that stay in the cache while the rows before them pass by
    const std::size_t blockSize = 16;

    std::vector<unsigned int> passing, position(numNodes, noIndex);
    std::vector<double> scale(numNodes, 0.0);
    for (unsigned int j = 0; j < numNodes; ++j) {
      if (links.strength[j] > 0.0 && codeProbability[j] < alwaysCoded) {
        position[j] = static_cast<unsigned int>(passing.size());
        passing.push_back(j);
        scale[j] = std::sqrt((1.0 - codeProbability[j]) / links.strength[j]);
      }
    }
    const std::size_t size = passing.size();

    // The lower half of I - C, then of its Cholesky factor
    factor.assign(size * size, 0.0);
    for (std::size_t a = 0; a < size; ++a) {
      const unsigned int j = passing[a];
      double* row = &factor[a * size];
      row[a] = 1.0;
      for (unsigned int e = links.offsets[j]; e < links.offsets[j + 1]; ++e) {
        const unsigned int b = position[links.targets[e]];
        if (b != noIndex && b <= a)
          row[b] -= scale[j] * links.weights[e] * scale[links.targets[e]];
      }
    }
    for (std::size_t first = 0; first < size; first += blockSize) {
      const std::size_t last = std::min(first + blockSize, size);
      for (std::size_t b = 0; b < last; ++b) {
        const double* column = &factor[b * size];
        for (std::size_t a = std::max(first, b); a < last; ++a) {
          double* row = &factor[a * size];
          const double rest = row[b] - dotProduct(row, column, b);
          row[b] = a == b ? std::sqrt(rest) : rest / column[b];
        }
      }
    }

    // A coded first step from each of these nodes, as full rows: most nodes are linked
    std::vector<double> codedStep(size * numNodes, 0.0);
    for (std::size_t a = 0; a < size; ++a) {
      const unsigned int j = passing[a];
      double* step = &codedStep[a * numNodes];
      for (unsigned int e = links.offsets[j]; e < links.offsets[j + 1]; ++e)
        step[links.targets[e]] += links.weights[e] / links.strength[j] * codeProbability[links.targets[e]];
    }

    potentials.assign(sources.size() * numNodes, 0.0);
    std::vector<double> visits(blockSize * size);
    for (std::size_t first = 0; first < sources.size(); first += blockSize) {
      const std::size_t last = std::min(first + blockSize, sources.size());
      std::fill(visits.begin(), visits.end(), 0.0);
      for (std::size_t s = first; s < last; ++s) {
        const unsigned int i = sources[s];
        double* row = &visits[(s - first) * size];
        double* potential = &potentials[s * numNodes];
        for (unsigned int e = links.offsets[i]; e < links.offsets[i + 1]; ++e) {
          const unsigned int j = links.targets[e];
          const double probability = links.weights[e] / links.strength[i];
          potential[j] += probability * codeProbability[j];
          if (position[j] != noIndex)
            row[position[j]] += probability * scale[j];
        }
      }
      for (std::size_t a = 0; a < size; ++a) {
        const double* factorRow = &factor[a * size];
        for (std::size_t s = first; s < last; ++s) {
          double* row = &visits[(s - first) * size];
          row[a] = (row[a] - dotProduct(factorRow, row, a)) / factorRow[a];
        }
      }
      for (std::size_t a = size; a-- > 0;) {
        const double* factorRow = &factor[a * size];
        for (std::size_t s = first; s < last; ++s) {
          double* row = &visits[(s - first) * size];
          const double value = row[a] / factorRow[a];
          row[a] = value;
          for (std::size_t b = 0; b < a; ++b)
            row[b] -= value * factorRow[b];
        }
      }

      // The expected uncoded visits to each node, and from there one coded step
      for (std::size_t a = 0; a < size; ++a) {
        const unsigned int j = passing[a];
        const double* step = &codedStep[a * numNodes];
        for (std::size_t s = first; s < last; ++s) {
          const double uncodedVisits = visits[(s - first) * size + a] * (1.0 - codeProbability[j]) / scale[j];
          if (uncodedVisits == 0.0)
            continue;
          double* potential = &potentials[s * numNodes];
          for (std::size_t node = 0; node < numNodes; ++node)
            potential[node] += uncodedVisits * step[node];
        }
      }
    }
  }

  /**
   * What the source nodes keep of their exact potentials into every node, by the rule of the
   * sweeps: the node itself, its neighbours and, cell by cell, the nodes that differ the most
   * from their share of what the kept ones leave. Fills `totals` with the potential of each
   * source into every cell.
   */
  void keepNearFields(const WalkLinks& links,
                      const MetaDataEncodingFlow& flow,
                      const std::vector<unsigned int>& sources,
                      const std::vector<double>& potentials,
                      double tolerance,
                      std::vector<double>& totals,
                      std::vector<NearField>& fields)
  {
    const unsigned int numNodes = links.numNodes;
    const unsigned int numCells = flow.numCells;
    const auto& rate = flow.groupVisitRate;
    const auto& visitRate = flow.visitRate;
    const auto& nodeCell = flow.nodeCell;
    const double minRate = 1e-15;

    std::vector<unsigned int> cellOffsets(numCells + 1, 0), cellNodes(numNodes);
    for (unsigned int node = 0; node < numNodes; ++node)
      ++cellOffsets[nodeCell[node] + 1];
    for (unsigned int cell = 0; cell < numCells; ++cell)
      cellOffsets[cell + 1] += cellOffsets[cell];
    {
      std::vector<unsigned int> next(cellOffsets.begin(), cellOffsets.end() - 1);
      for (unsigned int node = 0; node < numNodes; ++node)
        cellNodes[next[nodeCell[node]]++] = node;
    }

    totals.assign(static_cast<std::size_t>(numNodes) * numCells, 0.0);
    fields.assign(numNodes, NearField());
    std::vector<char> kept(numNodes);
    std::vector<double> keptFlow(numCells), keptRate(numCells);
    std::vector<std::pair<double, unsigned int>> differences; // difference and node
    for (std::size_t s = 0; s < sources.size(); ++s) {
      const unsigned int i = sources[s];
      const double* potential = &potentials[s * numNodes];
      double* cellFlow = &totals[static_cast<std::size_t>(i) * numCells];
      for (unsigned int node = 0; node < numNodes; ++node)
        cellFlow[nodeCell[node]] += potential[node];

      std::fill(kept.begin(), kept.end(), 0);
      std::fill(keptFlow.begin(), keptFlow.end(), 0.0);
      std::fill(keptRate.begin(), keptRate.end(), 0.0);
      const auto keep = [&](unsigned int node) {
        if (kept[node])
          return;
        kept[node] = 1;
        keptFlow[nodeCell[node]] += potential[node];
        keptRate[nodeCell[node]] += visitRate[node];
      };
      keep(i);
      for (unsigned int e = links.offsets[i]; e < links.offsets[i + 1]; ++e)
        keep(links.targets[e]);
      const auto restOf = [&](unsigned int cell) {
        const double restRate = rate[cell] - keptRate[cell];
        return restRate > minRate ? std::max(cellFlow[cell] - keptFlow[cell], 0.0) / restRate : 0.0;
      };

      for (unsigned int cell = 0; cell < numCells; ++cell) {
        for (bool added = true; added;) {
          added = false;
          const double density = restOf(cell);
          differences.clear();
          double left = 0.0;
          for (unsigned int k = cellOffsets[cell]; k < cellOffsets[cell + 1]; ++k) {
            const unsigned int node = cellNodes[k];
            if (kept[node])
              continue;
            differences.emplace_back(std::abs(potential[node] - density * visitRate[node]), node);
            left += differences.back().first;
          }
          if (left < tolerance)
            break;
          std::sort(differences.begin(), differences.end(), std::greater<std::pair<double, unsigned int>>());
          for (const auto& difference : differences) {
            if (left < tolerance)
              break;
            keep(difference.second);
            left -= difference.first;
            added = true;
          }
        }
      }

      auto& field = fields[i];
      for (unsigned int cell = 0; cell < numCells; ++cell) {
        if (keptRate[cell] > 0.0)
          field.cells.push_back(KeptCell { cell, cellFlow[cell], restOf(cell) });
      }
      for (unsigned int node = 0; node < numNodes; ++node) {
        if (kept[node])
          field.nodes.push_back(KeptNode { node, potential[node], potential[node] - restOf(nodeCell[node]) * visitRate[node] });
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
    flow.groupVisitRate[flow.nodeCell[i]] += flow.visitRate[i];
    flow.groupVisitRate[flow.numCells + flow.nodeClass[i]] += flow.visitRate[i];
  }

  const double sameProbability = config.metaDataEncodingProb;
  const double otherProbability = config.metaDataEncodingProb / config.metaDataEncodingRatio;
  const double tolerance = config.metaDataEncodingTolerance;

  struct CodedLink {
    unsigned int target;
    double weight;
    double flow;
  };
  std::vector<std::vector<CodedLink>> nodeLinks(numNodes);
  std::vector<std::vector<LayerTeleFlowData>> nodeGroups(numNodes);
  std::vector<double> codeProbability(numNodes);

  // The solver's coarse space: the modules, joined in runs where there are many of them, as
  // the exact solve on it takes the square of their number per column
  flow.exact = numNodes <= config.metaDataEncodingExactLimit;
  {
    // The sweeps take the square of a node's number of links per node and sweep, the direct
    // solve the cube of the number of nodes once. The factor between them is measured.
    double squaredLinks = 0.0;
    for (unsigned int i = 0; i < numNodes; ++i) {
      const double numLinks = links.offsets[i + 1] - links.offsets[i];
      squaredLinks += numLinks * numLinks;
    }
    const double cubedNodes = static_cast<double>(numNodes) * numNodes * numNodes;
    flow.direct = flow.exact && cubedNodes <= 256.0 * squaredLinks;
  }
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
  std::vector<unsigned int> allNodes(numNodes);
  for (unsigned int i = 0; i < numNodes; ++i)
    allNodes[i] = i;

  const double minRate = 1e-15;
  const std::size_t totalsWidth = flow.exact ? flow.numCells : flow.numClasses;
  std::vector<double> totals, factor, sourcePotentials;
  std::vector<unsigned int> sources;
  std::vector<NearField> fields;
  std::vector<double> sweptClassRest;
  GroupRow row(numGroups);
  std::vector<double> classRestDensity(flow.numClasses), classLate(flow.numClasses), keptFlow(flow.numClasses), keptRate(flow.numClasses);
  std::vector<double> nodeLate, nodeCoded, nodeWeight, cellLate, cellKeptLate, cellKeptRate, cellRestLate;

  for (unsigned int walkerClass = 0; walkerClass < flow.numClasses; ++walkerClass) {
    bool hasSource = false;
    for (unsigned int i = 0; i < numNodes; ++i) {
      codeProbability[i] = flow.nodeClass[i] == walkerClass ? sameProbability : otherProbability;
      hasSource = hasSource || (flow.nodeClass[i] == walkerClass && links.strength[i] > 0.0);
    }
    if (!hasSource)
      continue;

    if (flow.direct) {
      sources.clear();
      for (unsigned int i = 0; i < numNodes; ++i) {
        if (flow.nodeClass[i] == walkerClass && links.strength[i] > 0.0)
          sources.push_back(i);
      }
      solveSourcePotentials(links, codeProbability, sources, factor, sourcePotentials);
      keepNearFields(links, flow, sources, sourcePotentials, tolerance, totals, fields);
    } else {
      // The exact probability of every node to be coded in each cell, or for a large network
      // in each class, and from sweeps what the nodes close to each node take of it
      const unsigned int iterations = flow.exact
          ? solvePotentials(links, codeProbability, flow.nodeCell, flow.numCells, coarseOf, allNodes, totals)
          : solvePotentials(links, codeProbability, flow.nodeClass, flow.numClasses, coarseOf, allNodes, totals);
      flow.numSolverIterations = std::max(flow.numSolverIterations, iterations);
      const unsigned int sweeps = sweepNearFields(links, codeProbability, flow, cellClass, totals, flow.exact, tolerance, fields, sweptClassRest);
      flow.numSweeps = std::max(flow.numSweeps, sweeps);
    }

    for (unsigned int i = 0; i < numNodes; ++i) {
      if (flow.nodeClass[i] != walkerClass || !(links.strength[i] > 0.0))
        continue;
      const auto& field = fields[i];
      const double* total = &totals[i * totalsWidth];
      const auto keptNode = [&](unsigned int node) {
        return static_cast<std::size_t>(std::lower_bound(field.nodes.begin(), field.nodes.end(), node, [](const KeptNode& kept, unsigned int id) { return kept.node < id; }) - field.nodes.begin());
      };
      const auto keptCell = [&](unsigned int cell) {
        return static_cast<std::size_t>(std::lower_bound(field.cells.begin(), field.cells.end(), cell, [](const KeptCell& kept, unsigned int id) { return kept.cell < id; }) - field.cells.begin());
      };

      double rowSum = 0.0;
      for (std::size_t g = 0; g < totalsWidth; ++g)
        rowSum += total[g];
      flow.maxRowSumError = std::max(flow.maxRowSumError, std::abs(rowSum - 1.0));

      // Take out the steps that are coded at once: they run along the links
      nodeLate.resize(field.nodes.size());
      nodeCoded.assign(field.nodes.size(), 0.0);
      nodeWeight.assign(field.nodes.size(), 0.0);
      cellLate.resize(field.cells.size());
      for (std::size_t n = 0; n < field.nodes.size(); ++n)
        nodeLate[n] = field.nodes[n].flow;
      for (std::size_t c = 0; c < field.cells.size(); ++c)
        cellLate[c] = field.cells[c].flow;
      for (unsigned int c = 0; c < flow.numClasses; ++c)
        classLate[c] = 0.0;
      if (flow.exact) {
        for (unsigned int c = 0; c < flow.numCells; ++c) {
          row.flow[c] = total[c];
          row.kept[c] = 0;
        }
      } else {
        for (unsigned int c = 0; c < flow.numClasses; ++c)
          classLate[c] = total[c];
      }
      for (unsigned int e = links.offsets[i]; e < links.offsets[i + 1]; ++e) {
        const unsigned int j = links.targets[e];
        const double coded = links.weights[e] / links.strength[i] * codeProbability[j];
        nodeLate[keptNode(j)] -= coded;
        nodeCoded[keptNode(j)] += coded;
        nodeWeight[keptNode(j)] += links.weights[e];
        cellLate[keptCell(flow.nodeCell[j])] -= coded;
        if (flow.exact)
          row.flow[flow.nodeCell[j]] -= coded;
        else
          classLate[flow.nodeClass[j]] -= coded;
      }

      // A walker that comes back to its start node uncoded starts over, so the node sends its
      // visit rate out through the walks that are coded elsewhere
      const std::size_t self = keptNode(i);
      const double codedElsewhere = 1.0 - field.nodes[self].flow;
      const double sourceStrength = codedElsewhere > 1e-12 ? flow.visitRate[i] / codedElsewhere : 0.0;

      // What each kept cell has left per visit rate for its nodes that are not kept
      cellKeptLate.assign(field.cells.size(), 0.0);
      cellKeptRate.assign(field.cells.size(), 0.0);
      cellRestLate.resize(field.cells.size());
      for (std::size_t n = 0; n < field.nodes.size(); ++n) {
        nodeLate[n] = std::max(nodeLate[n], 0.0);
        const std::size_t c = keptCell(flow.nodeCell[field.nodes[n].node]);
        cellKeptLate[c] += nodeLate[n];
        cellKeptRate[c] += flow.visitRate[field.nodes[n].node];
      }
      for (std::size_t c = 0; c < field.cells.size(); ++c) {
        cellLate[c] = std::max(cellLate[c], 0.0);
        const double restRate = flow.groupVisitRate[field.cells[c].cell] - cellKeptRate[c];
        cellRestLate[c] = restRate > minRate ? std::max(cellLate[c] - cellKeptLate[c], 0.0) / restRate : 0.0;
      }

      // The cells that are kept apart from their class, and what each class has left for the others
      if (flow.exact) {
        for (unsigned int c = 0; c < flow.numCells; ++c)
          row.flow[c] = std::max(row.flow[c], 0.0);
        for (const auto& cell : field.cells)
          row.kept[cell.cell] = 1;
        keepGroups(flow, tolerance, row);
        for (unsigned int c = 0; c < flow.numClasses; ++c)
          classRestDensity[c] = row.restDensity[flow.numCells + c];
      } else {
        std::fill(keptFlow.begin(), keptFlow.end(), 0.0);
        std::fill(keptRate.begin(), keptRate.end(), 0.0);
        for (std::size_t c = 0; c < field.cells.size(); ++c) {
          keptFlow[cellClass[field.cells[c].cell]] += cellLate[c];
          keptRate[cellClass[field.cells[c].cell]] += flow.groupVisitRate[field.cells[c].cell];
        }
        for (unsigned int c = 0; c < flow.numClasses; ++c) {
          const double restRate = flow.groupVisitRate[flow.numCells + c] - keptRate[c];
          classRestDensity[c] = restRate > minRate ? std::max(classLate[c] - keptFlow[c], 0.0) / restRate : 0.0;
        }
      }

      // A group's record is its flow per visit rate beyond that of the group above it
      auto& groups = nodeGroups[i];
      const unsigned int ownCell = flow.nodeCell[i];
      const auto addCell = [&](unsigned int cell, double restDensity) {
        const double rate = flow.groupVisitRate[cell];
        if (!(rate > 0.0))
          return;
        const bool own = cell == ownCell;
        const double density = restDensity - classRestDensity[cellClass[cell]];
        if (density != 0.0 || own)
          groups.emplace_back(cell, sourceStrength * density * rate, own ? flow.visitRate[i] / rate : 0.0);
      };
      if (flow.exact) {
        std::size_t next = 0;
        for (unsigned int cell = 0; cell < flow.numCells; ++cell) {
          const bool swept = next < field.cells.size() && field.cells[next].cell == cell;
          if (row.kept[cell])
            addCell(cell, swept ? cellRestLate[next] : row.flow[cell] / std::max(flow.groupVisitRate[cell], minRate));
          if (swept)
            ++next;
        }
      } else {
        for (std::size_t c = 0; c < field.cells.size(); ++c)
          addCell(field.cells[c].cell, cellRestLate[c]);
      }
      for (unsigned int c = 0; c < flow.numClasses; ++c) {
        const double rate = flow.groupVisitRate[flow.numCells + c];
        if (!(rate > 0.0))
          continue;
        const bool own = c == flow.nodeClass[i];
        if (classRestDensity[c] != 0.0 || own)
          groups.emplace_back(flow.numCells + c, sourceStrength * classRestDensity[c] * rate, own ? flow.visitRate[i] / rate : 0.0);
      }

      // A kept node gets what it receives beyond its share of its cell on a link of its own,
      // together with the steps that are coded at once. The node itself receives none of its
      // own walkers, and what the groups spread to it stays inside every module that holds it.
      auto& codedLinks = nodeLinks[i];
      for (std::size_t n = 0; n < field.nodes.size(); ++n) {
        const unsigned int node = field.nodes[n].node;
        if (node == i)
          continue;
        const double beyondCell = nodeCoded[n] + nodeLate[n] - cellRestLate[keptCell(flow.nodeCell[node])] * flow.visitRate[node];
        if (beyondCell != 0.0 || nodeWeight[n] > 0.0)
          codedLinks.push_back(CodedLink { node, nodeWeight[n], sourceStrength * beyondCell });
      }
    }
  }

  flow.linkOffsets.assign(numNodes + 1, 0);
  for (unsigned int i = 0; i < numNodes; ++i) {
    for (const auto& link : nodeLinks[i]) {
      flow.linkTargets.push_back(link.target);
      flow.linkWeights.push_back(link.weight);
      flow.linkFlows.push_back(link.flow);
    }
    flow.linkOffsets[i + 1] = static_cast<unsigned int>(flow.linkTargets.size());
    std::vector<CodedLink>().swap(nodeLinks[i]);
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
