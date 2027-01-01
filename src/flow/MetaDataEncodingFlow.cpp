/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#if INFOMAP_FEATURE_METADATA_ENCODING

#include "MetaDataEncodingFlow.h"
#include "NetworkFlow.h"
#include "../network/StateNetwork.h"
#include "../config/Config.h"
#include "../utils/infomath.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  const unsigned int noIndex = std::numeric_limits<unsigned int>::max();

  // A node whose walkers are always coded on arrival has no unknown in the solve
  const double alwaysCoded = 1.0 - 1e-12;

  // Less than this is no visit rate at all, only rounding
  const double minRate = 1e-15;

  // What is left per visit rate for the nodes or cells that are not kept
  inline double restDensity(double flow, double rate) { return rate > minRate ? std::max(flow, 0.0) / rate : 0.0; }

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
    network.forEachLink([&halves](unsigned int source, unsigned int target, double weight) {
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
   */
  class PotentialSolver {
  public:
    PotentialSolver(const WalkLinks& links, const std::vector<double>& codeProbability, const std::vector<unsigned int>& cellOf, const std::vector<unsigned int>& coarseOf)
        : m_links(links), m_codeProbability(codeProbability), m_cellOf(cellOf)
    {
      listFreeNodes();
      linkFreeNodes();
      factorCoarseSpace(coarseOf);

      const std::size_t blockSize = std::size_t { m_numFree } * blockWidth;
      for (auto* block : { &m_solution, &m_residual, &m_preconditioned, &m_direction, &m_product })
        block->resize(blockSize);
      m_coarseValues.resize(std::size_t { m_numCoarse } * blockWidth);
    }

    // Fills `potentials`, one row over the cells for each node in `sources`, and returns the
    // most iterations a block took.
    unsigned int solve(unsigned int numCells, const std::vector<unsigned int>& sources, std::vector<double>& potentials)
    {
      potentials.assign(sources.size() * static_cast<std::size_t>(numCells), 0.0);
      unsigned int maxIterations = 0;
      for (unsigned int firstCell = 0; firstCell < numCells; firstCell += blockWidth) {
        m_firstCell = firstCell;
        m_width = std::min(numCells - firstCell, static_cast<unsigned int>(blockWidth));
        if (m_numFree > 0)
          maxIterations = std::max(maxIterations, solveBlock());
        for (std::size_t r = 0; r < sources.size(); ++r)
          stepFrom(sources[r], &potentials[r * numCells + firstCell]);
      }
      return maxIterations;
    }

  private:
    static constexpr unsigned int blockWidth = 64;
    static constexpr unsigned int iterationLimit = 2000;

    using Block = std::vector<double>; // A row for each free node, over the cells that are solved for
    using Columns = std::array<double, blockWidth>; // A value for each of those cells

    // --- The system ---

    void listFreeNodes()
    {
      m_freeIndex.assign(m_links.numNodes, noIndex);
      for (unsigned int j = 0; j < m_links.numNodes; ++j) {
        if (m_codeProbability[j] < alwaysCoded && m_links.strength[j] > 0.0) {
          m_freeIndex[j] = static_cast<unsigned int>(m_freeNodes.size());
          m_freeNodes.push_back(j);
        }
      }
      m_numFree = static_cast<unsigned int>(m_freeNodes.size());
    }

    // The links between free nodes, and each free node's links to nodes where every walker is coded
    void linkFreeNodes()
    {
      m_offsets.assign(1, 0);
      for (const unsigned int j : m_freeNodes) {
        const double odds = m_codeProbability[j] / (1.0 - m_codeProbability[j]);
        m_leak.push_back(m_links.strength[j] * odds);
        m_diagonal.push_back(m_links.strength[j] + m_leak.back());
        m_jacobi.push_back(m_diagonal.back());
        for (unsigned int e = m_links.offsets[j]; e < m_links.offsets[j + 1]; ++e) {
          const unsigned int k = m_links.targets[e];
          if (m_freeIndex[k] == noIndex)
            continue;
          m_targets.push_back(m_freeIndex[k]);
          m_weights.push_back(m_links.weights[e]);
          if (k == j)
            m_jacobi.back() -= m_links.weights[e];
        }
        m_offsets.push_back(static_cast<unsigned int>(m_targets.size()));
      }
    }

    // Coarse space: one unknown per group that holds a free node
    void factorCoarseSpace(const std::vector<unsigned int>& coarseOf)
    {
      std::map<unsigned int, unsigned int> indexOfGroup;
      for (const unsigned int j : m_freeNodes)
        m_coarseIndex.push_back(indexOfGroup.emplace(coarseOf[j], static_cast<unsigned int>(indexOfGroup.size())).first->second);
      m_numCoarse = static_cast<unsigned int>(indexOfGroup.size());

      m_coarseFactor.assign(std::size_t { m_numCoarse } * m_numCoarse, 0.0);
      for (unsigned int f = 0; f < m_numFree; ++f) {
        double* row = &m_coarseFactor[std::size_t { m_coarseIndex[f] } * m_numCoarse];
        row[m_coarseIndex[f]] += m_diagonal[f];
        for (unsigned int e = m_offsets[f]; e < m_offsets[f + 1]; ++e)
          row[m_coarseIndex[m_targets[e]]] -= m_weights[e];
      }
      if (m_numCoarse > 0)
        choleskyFactor(m_coarseFactor, m_numCoarse);
    }

    // --- The solve for a block of cells ---

    // Returns the number of iterations
    unsigned int solveBlock()
    {
      const double largestStart = setRightHandSide(m_product);
      const double tolerance = 1e-12 * largestStart;
      startFromCoarseSolution();
      unsigned int iterations = 0;
      while (largestStart > 0.0 && largestResidual() > tolerance) {
        if (++iterations > iterationLimit)
          throw std::domain_error("The coded flow of --meta-data-encoding did not converge.");
        iterate();
      }
      return iterations;
    }

    // The leak of the nodes in each cell, and the links to nodes in the cell where every walker is
    // coded. Returns the largest value.
    double setRightHandSide(Block& out) const
    {
      std::fill_n(out.begin(), blockSize(), 0.0);
      double largest = 0.0;
      for (unsigned int f = 0; f < m_numFree; ++f) {
        const unsigned int j = m_freeNodes[f];
        double* row = rowOf(out, f);
        if (isInBlock(m_cellOf[j]))
          row[m_cellOf[j] - m_firstCell] += m_leak[f];
        for (unsigned int e = m_links.offsets[j]; e < m_links.offsets[j + 1]; ++e) {
          const unsigned int k = m_links.targets[e];
          if (m_freeIndex[k] == noIndex && isInBlock(m_cellOf[k]))
            row[m_cellOf[k] - m_firstCell] += m_links.weights[e];
        }
        largest = std::max(largest, *std::max_element(row, row + m_width));
      }
      return largest;
    }

    // With the right-hand side in m_product
    void startFromCoarseSolution()
    {
      std::copy_n(m_product.begin(), blockSize(), m_residual.begin());
      applyCoarse(m_residual, m_solution);
      applyMatrix(m_solution, m_product);
      for (std::size_t i = 0; i < blockSize(); ++i)
        m_residual[i] -= m_product[i];
      precondition();
      std::copy_n(m_preconditioned.begin(), blockSize(), m_direction.begin());
      m_residualProduct = columnDots(m_residual, m_preconditioned);
    }

    double largestResidual() const
    {
      double largest = 0.0;
      for (std::size_t i = 0; i < blockSize(); ++i)
        largest = std::max(largest, std::abs(m_residual[i]));
      return largest;
    }

    // One step of the conjugate gradients
    void iterate()
    {
      const unsigned int width = m_width;
      applyMatrix(m_direction, m_product);
      const Columns length = quotients(m_residualProduct, columnDots(m_direction, m_product));
      for (unsigned int f = 0; f < m_numFree; ++f) {
        double* solution = rowOf(m_solution, f);
        double* residual = rowOf(m_residual, f);
        const double* direction = rowOf(m_direction, f);
        const double* product = rowOf(m_product, f);
        for (unsigned int col = 0; col < width; ++col) {
          solution[col] += length[col] * direction[col];
          residual[col] -= length[col] * product[col];
        }
      }

      precondition();
      const Columns previous = m_residualProduct;
      m_residualProduct = columnDots(m_residual, m_preconditioned);
      const Columns share = quotients(m_residualProduct, previous);
      for (unsigned int f = 0; f < m_numFree; ++f) {
        double* direction = rowOf(m_direction, f);
        const double* preconditioned = rowOf(m_preconditioned, f);
        for (unsigned int col = 0; col < width; ++col)
          direction[col] = preconditioned[col] + share[col] * direction[col];
      }
    }

    // --- Operations on blocks ---

    std::size_t blockSize() const { return std::size_t { m_numFree } * m_width; }
    bool isInBlock(unsigned int cell) const { return cell >= m_firstCell && cell < m_firstCell + m_width; }
    double* rowOf(Block& block, unsigned int f) const { return &block[std::size_t { f } * m_width]; }
    const double* rowOf(const Block& block, unsigned int f) const { return &block[std::size_t { f } * m_width]; }

    // Zero where there is nothing to divide by, as in a column that is solved already
    Columns quotients(const Columns& numerator, const Columns& denominator) const
    {
      Columns result {};
      for (unsigned int col = 0; col < m_width; ++col)
        result[col] = denominator[col] > 0.0 ? numerator[col] / denominator[col] : 0.0;
      return result;
    }

    Columns columnDots(const Block& a, const Block& b) const
    {
      const unsigned int width = m_width;
      Columns dots {};
      for (unsigned int f = 0; f < m_numFree; ++f) {
        const double* rowA = rowOf(a, f);
        const double* rowB = rowOf(b, f);
        for (unsigned int col = 0; col < width; ++col)
          dots[col] += rowA[col] * rowB[col];
      }
      return dots;
    }

    void applyMatrix(const Block& in, Block& out) const
    {
      const unsigned int width = m_width;
      for (unsigned int f = 0; f < m_numFree; ++f) {
        double* target = rowOf(out, f);
        const double* own = rowOf(in, f);
        const double diagonal = m_diagonal[f];
        for (unsigned int col = 0; col < width; ++col)
          target[col] = diagonal * own[col];
        for (unsigned int e = m_offsets[f]; e < m_offsets[f + 1]; ++e) {
          const double weight = m_weights[e];
          const double* neighbour = rowOf(in, m_targets[e]);
          for (unsigned int col = 0; col < width; ++col)
            target[col] -= weight * neighbour[col];
        }
      }
    }

    // The exact solution on the coarse space
    void applyCoarse(const Block& in, Block& out)
    {
      const unsigned int width = m_width;
      std::fill_n(m_coarseValues.begin(), std::size_t { m_numCoarse } * width, 0.0);
      for (unsigned int f = 0; f < m_numFree; ++f) {
        double* target = rowOf(m_coarseValues, m_coarseIndex[f]);
        const double* source = rowOf(in, f);
        for (unsigned int col = 0; col < width; ++col)
          target[col] += source[col];
      }
      choleskySolve(m_coarseFactor, m_numCoarse, m_coarseValues.data(), width);
      for (unsigned int f = 0; f < m_numFree; ++f)
        std::copy_n(rowOf(m_coarseValues, m_coarseIndex[f]), width, rowOf(out, f));
    }

    void precondition()
    {
      const unsigned int width = m_width;
      applyCoarse(m_residual, m_preconditioned);
      for (unsigned int f = 0; f < m_numFree; ++f) {
        double* target = rowOf(m_preconditioned, f);
        const double* source = rowOf(m_residual, f);
        const double inverse = 1.0 / m_jacobi[f];
        for (unsigned int col = 0; col < width; ++col)
          target[col] += inverse * source[col];
      }
    }

    // One step from a source node to where its walkers stand next. Adds the potential into each
    // cell of the block to the row.
    void stepFrom(unsigned int source, double* row) const
    {
      for (unsigned int e = m_links.offsets[source]; e < m_links.offsets[source + 1]; ++e) {
        const unsigned int j = m_links.targets[e];
        const double probability = m_links.weights[e] / m_links.strength[source];
        if (m_freeIndex[j] == noIndex) {
          if (isInBlock(m_cellOf[j]))
            row[m_cellOf[j] - m_firstCell] += probability;
          continue;
        }
        const double* values = rowOf(m_solution, m_freeIndex[j]);
        for (unsigned int col = 0; col < m_width; ++col)
          row[col] += probability * values[col];
      }
    }

    const WalkLinks& m_links;
    const std::vector<double>& m_codeProbability;
    const std::vector<unsigned int>& m_cellOf;

    // The free nodes, which are those that pass a walker on uncoded, and the links between them
    unsigned int m_numFree = 0;
    std::vector<unsigned int> m_freeNodes;
    std::vector<unsigned int> m_freeIndex; // Of each node, or noIndex
    std::vector<unsigned int> m_offsets;
    std::vector<unsigned int> m_targets;
    std::vector<double> m_weights;
    std::vector<double> m_leak;
    std::vector<double> m_diagonal;
    std::vector<double> m_jacobi;

    unsigned int m_numCoarse = 0;
    std::vector<unsigned int> m_coarseIndex; // Of each free node
    std::vector<double> m_coarseFactor;

    // The block that is solved for
    unsigned int m_firstCell = 0;
    unsigned int m_width = 0;
    Block m_solution, m_residual, m_preconditioned, m_direction, m_product;
    Block m_coarseValues; // With a row for each coarse group
    Columns m_residualProduct {}; // The residual times the preconditioned residual
  };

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

  // How much nodes differ from their share, with the node
  struct Differences {
    std::vector<std::pair<double, unsigned int>> nodes;
    double sum = 0.0;

    void clear()
    {
      nodes.clear();
      sum = 0.0;
    }

    void add(double difference, unsigned int node)
    {
      nodes.emplace_back(difference, node);
      sum += difference;
    }
  };

  // Keep the nodes that differ the most from their share of what the kept ones leave, until the
  // ones left differ by less than the tolerance in all. A limit per node would let many small
  // differences of one sign add up. Returns whether it kept any.
  template <typename Keep>
  bool keepMostDifferent(Differences& differences, double tolerance, Keep keep)
  {
    double left = differences.sum;
    if (left < tolerance)
      return false;

    std::sort(differences.nodes.begin(), differences.nodes.end(), std::greater<std::pair<double, unsigned int>>());
    bool keptAny = false;
    for (const auto& difference : differences.nodes) {
      if (left < tolerance)
        break;
      keep(difference.second);
      left -= difference.first;
      keptAny = true;
    }
    return keptAny;
  }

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
   */
  class NearFieldSweeps {
  public:
    NearFieldSweeps(const WalkLinks& links,
                    const std::vector<double>& codeProbability,
                    const MetaDataEncodingFlow& flow,
                    const std::vector<unsigned int>& cellClass,
                    const std::vector<double>& totals,
                    bool totalsPerCell,
                    double tolerance,
                    std::vector<NearField>& fields,
                    std::vector<double>& classRest)
        : m_links(links), m_codeProbability(codeProbability), m_numCells(flow.numCells), m_numClasses(flow.numClasses), m_rate(flow.groupVisitRate), m_visitRate(flow.visitRate), m_nodeCell(flow.nodeCell), m_cellClass(cellClass), m_totals(totals), m_totalsPerCell(totalsPerCell), m_tolerance(tolerance), m_fields(fields), m_classRest(classRest), m_nodeFlow(links.numNodes), m_flowBefore(links.numNodes), m_nodeState(links.numNodes, isUntouched), m_nextCandidate(links.numNodes), m_cells(flow.numCells), m_classSum(flow.numClasses), m_keptFlow(flow.numClasses), m_keptRate(flow.numClasses), m_newClassRest(flow.numClasses)
    {
    }

    // Returns the number of sweeps
    unsigned int run()
    {
      const unsigned int sweepLimit = 1000;
      // Changes well below the tolerance are inside what the kept values leave out
      const double settled = std::max(0.05 * m_tolerance, 1e-10);

      startFields();
      // A node is visited again only after one of its neighbours has changed
      std::vector<char> visitNow(m_links.numNodes, 1), visitNext(m_links.numNodes, 0);
      unsigned int numSweeps = 0;
      for (bool anyChange = true; anyChange && numSweeps < sweepLimit; ++numSweeps) {
        anyChange = false;
        for (unsigned int i = 0; i < m_links.numNodes; ++i) {
          if (!visitNow[i] || !(m_links.strength[i] > 0.0) || visit(i) < settled)
            continue;
          anyChange = true;
          for (unsigned int e = m_links.offsets[i]; e < m_links.offsets[i + 1]; ++e)
            visitNext[m_links.targets[e]] = 1;
        }
        visitNow.swap(visitNext);
        std::fill(visitNext.begin(), visitNext.end(), 0);
      }
      return numSweeps;
    }

  private:
    // What a visit to a node has found out about another node or a cell: nothing, that a neighbour
    // keeps it, or that the node keeps it from now on or did before
    enum State : char {
      isUntouched,
      isCandidate,
      isNew,
      isKept,
    };

    struct CellValues {
      double flow = 0.0;
      double flowBefore = 0.0;
      double firstStep = 0.0; // The flow that is coded there at once
      double beyondRest = 0.0; // What the neighbours have for single nodes beyond their share
      double density = 0.0; // What the neighbours hand on per visit rate
      double keptFlow = 0.0; // Of the nodes that are kept
      double keptRate = 0.0;
      double rest = 0.0; // Per visit rate for the other nodes
      unsigned int firstCandidate = noIndex;
      State state = isUntouched;
    };

    double total(unsigned int node, unsigned int group) const { return m_totals[node * (m_totalsPerCell ? m_numCells : m_numClasses) + group]; }
    double* classRestOf(unsigned int node) const { return &m_classRest[static_cast<std::size_t>(node) * m_numClasses]; }

    // What a node holds per visit rate for the nodes of a cell it does not keep
    double spread(unsigned int node, unsigned int cell) const
    {
      if (m_totalsPerCell)
        return m_rate[cell] > minRate ? total(node, cell) / m_rate[cell] : 0.0;
      return classRestOf(node)[m_cellClass[cell]];
    }

    // --- The start ---

    // Start from the totals spread by visit rate, with the node itself, its neighbours and
    // their cells kept
    void startFields()
    {
      m_fields.assign(m_links.numNodes, NearField());
      if (!m_totalsPerCell)
        m_classRest.assign(static_cast<std::size_t>(m_links.numNodes) * m_numClasses, 0.0);
      for (unsigned int i = 0; i < m_links.numNodes; ++i) {
        keepNeighbourhood(i);
        spreadTotals(i);
      }
    }

    void keepNeighbourhood(unsigned int i)
    {
      auto& field = m_fields[i];
      const auto sortUnique = [](std::vector<unsigned int>& ids) {
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
      };
      std::vector<unsigned int>& ids = m_ids;
      ids.assign(1, i);
      ids.insert(ids.end(), m_links.targets.begin() + m_links.offsets[i], m_links.targets.begin() + m_links.offsets[i + 1]);
      sortUnique(ids);
      for (unsigned int node : ids)
        field.nodes.push_back(KeptNode { node, 0.0, 0.0 });
      for (unsigned int& id : ids)
        id = m_nodeCell[id];
      sortUnique(ids);
      for (unsigned int cell : ids)
        field.cells.push_back(KeptCell { cell, 0.0, 0.0 });
    }

    void spreadTotals(unsigned int i)
    {
      auto& field = m_fields[i];
      std::fill(m_keptFlow.begin(), m_keptFlow.end(), 0.0);
      std::fill(m_keptRate.begin(), m_keptRate.end(), 0.0);
      for (auto& cell : field.cells) {
        const unsigned int c = m_cellClass[cell.cell];
        const double cellRate = m_rate[cell.cell];
        const double classRate = m_rate[m_numCells + c];
        cell.flow = m_totalsPerCell ? total(i, cell.cell) : (classRate > minRate ? total(i, c) * cellRate / classRate : 0.0);
        cell.rest = cellRate > minRate ? cell.flow / cellRate : 0.0;
        m_keptFlow[c] += cell.flow;
        m_keptRate[c] += cellRate;
      }
      for (auto& node : field.nodes) {
        const auto cell = std::lower_bound(field.cells.begin(), field.cells.end(), m_nodeCell[node.node], [](const KeptCell& kept, unsigned int id) { return kept.cell < id; });
        node.flow = cell->rest * m_visitRate[node.node];
      }
      if (!m_totalsPerCell)
        spreadWithinClasses(i, classRestOf(i));
    }

    // What each class has left per visit rate for its cells that are not kept
    void spreadWithinClasses(unsigned int i, double* rest) const
    {
      for (unsigned int c = 0; c < m_numClasses; ++c)
        rest[c] = restDensity(total(i, c) - m_keptFlow[c], m_rate[m_numCells + c] - m_keptRate[c]);
    }

    // --- A visit to a node ---

    // Gives the node the potentials that its neighbours hold. Returns the largest change.
    double visit(unsigned int i)
    {
      readField(i);
      gatherFromNeighbours(i);
      addDensities(i);
      listCandidates();
      keepWhereDifferent(i);
      const double change = storeNodes(m_fields[i].nodes);
      return std::max(change, storeCells(i, m_fields[i].cells));
    }

    void touchNode(unsigned int node, State state)
    {
      if (m_nodeState[node] == isUntouched)
        m_touchedNodes.push_back(node);
      m_nodeState[node] = std::max(m_nodeState[node], state);
    }

    void touchCell(unsigned int cell, State state)
    {
      if (m_cells[cell].state == isUntouched)
        m_touchedCells.push_back(cell);
      m_cells[cell].state = std::max(m_cells[cell].state, state);
    }

    void readField(unsigned int i)
    {
      m_touchedNodes.clear();
      m_touchedCells.clear();
      for (const auto& node : m_fields[i].nodes) {
        touchNode(node.node, isKept);
        m_flowBefore[node.node] = node.flow;
      }
      for (const auto& cell : m_fields[i].cells) {
        touchCell(cell.cell, isKept);
        m_cells[cell.cell].flowBefore = cell.flow;
      }
    }

    void gatherFromNeighbours(unsigned int i)
    {
      std::fill(m_classSum.begin(), m_classSum.end(), 0.0);
      for (unsigned int e = m_links.offsets[i]; e < m_links.offsets[i + 1]; ++e) {
        const unsigned int j = m_links.targets[e];
        const double probability = m_links.weights[e] / m_links.strength[i];
        const double coded = probability * m_codeProbability[j];
        m_nodeFlow[j] += coded;
        m_cells[m_nodeCell[j]].firstStep += coded;
        const double uncoded = probability * (1.0 - m_codeProbability[j]);
        if (uncoded > 0.0)
          gatherFrom(j, uncoded);
      }
    }

    void gatherFrom(unsigned int neighbour, double uncoded)
    {
      if (!m_totalsPerCell) {
        const double* restOfNeighbour = classRestOf(neighbour);
        for (unsigned int c = 0; c < m_numClasses; ++c)
          m_classSum[c] += uncoded * restOfNeighbour[c];
      }
      for (const auto& cell : m_fields[neighbour].cells) {
        touchCell(cell.cell, isCandidate);
        m_cells[cell.cell].density += uncoded * (cell.rest - spread(neighbour, cell.cell));
      }
      // The innermost loop. With the addresses at hand they are not read again for each node.
      double* const nodeFlow = m_nodeFlow.data();
      State* const nodeState = m_nodeState.data();
      CellValues* const cells = m_cells.data();
      const unsigned int* const nodeCell = m_nodeCell.data();
      for (const auto& node : m_fields[neighbour].nodes) {
        if (nodeState[node.node] == isUntouched) {
          m_touchedNodes.push_back(node.node);
          nodeState[node.node] = isCandidate;
        }
        nodeFlow[node.node] += uncoded * node.excess;
        cells[nodeCell[node.node]].beyondRest += uncoded * node.excess;
      }
    }

    // What the neighbours hand on per visit rate for the nodes of a cell, and with it
    // the potential into each node and cell
    void addDensities(unsigned int i)
    {
      for (unsigned int id : m_touchedCells) {
        auto& cell = m_cells[id];
        if (m_totalsPerCell) {
          cell.density += m_rate[id] > minRate ? (total(i, id) - cell.firstStep) / m_rate[id] : 0.0;
          cell.flow = total(i, id);
        } else {
          cell.density += m_classSum[m_cellClass[id]];
          cell.flow = std::max(cell.firstStep + cell.beyondRest + cell.density * m_rate[id], 0.0);
        }
      }
      for (unsigned int node : m_touchedNodes)
        m_nodeFlow[node] = std::max(m_nodeFlow[node] + m_cells[m_nodeCell[node]].density * m_visitRate[node], 0.0);
    }

    // The nodes that are not kept, listed by cell
    void listCandidates()
    {
      for (unsigned int node : m_touchedNodes) {
        if (m_nodeState[node] == isCandidate) {
          auto& cell = m_cells[m_nodeCell[node]];
          m_nextCandidate[node] = cell.firstCandidate;
          cell.firstCandidate = node;
        }
      }
    }

    // Until no more cell is kept, as each one changes what is left for the others in its class
    void keepWhereDifferent(unsigned int i)
    {
      for (bool changed = true; changed;) {
        changed = !m_totalsPerCell && keepCells(i);
        sumKeptNodes();
        for (unsigned int cell : m_touchedCells) {
          if (m_cells[cell].firstCandidate != noIndex && keepNodesOf(cell))
            changed = true;
        }
        for (unsigned int cell : m_touchedCells)
          m_cells[cell].rest = restOf(cell);
      }
    }

    // Returns whether it kept any more
    bool keepCells(unsigned int i)
    {
      std::fill(m_keptFlow.begin(), m_keptFlow.end(), 0.0);
      std::fill(m_keptRate.begin(), m_keptRate.end(), 0.0);
      for (unsigned int cell : m_touchedCells) {
        if (m_cells[cell].state >= isNew) {
          m_keptFlow[m_cellClass[cell]] += m_cells[cell].flow;
          m_keptRate[m_cellClass[cell]] += m_rate[cell];
        }
      }
      spreadWithinClasses(i, m_newClassRest.data());

      bool keptAny = false;
      for (unsigned int cell : m_touchedCells) {
        if (m_cells[cell].state == isCandidate && std::abs(m_cells[cell].flow - m_newClassRest[m_cellClass[cell]] * m_rate[cell]) >= m_tolerance) {
          m_cells[cell].state = isNew;
          keptAny = true;
        }
      }
      return keptAny;
    }

    void sumKeptNodes()
    {
      for (unsigned int cell : m_touchedCells)
        m_cells[cell].keptFlow = m_cells[cell].keptRate = 0.0;
      for (unsigned int node : m_touchedNodes) {
        if (m_nodeState[node] >= isNew)
          addKeptNode(node);
      }
    }

    void addKeptNode(unsigned int node)
    {
      auto& cell = m_cells[m_nodeCell[node]];
      cell.keptFlow += m_nodeFlow[node];
      cell.keptRate += m_visitRate[node];
    }

    double restOf(unsigned int cell) const { return restDensity(m_cells[cell].flow - m_cells[cell].keptFlow, m_rate[cell] - m_cells[cell].keptRate); }

    // A cell with a kept node is kept itself. Returns whether it was not before.
    bool keepNodesOf(unsigned int id)
    {
      auto& cell = m_cells[id];
      bool isNewCell = false;
      for (bool added = true; added;) {
        const bool isCellKept = m_totalsPerCell || cell.state >= isNew;
        listDifferences(id, isCellKept ? restOf(id) : m_newClassRest[m_cellClass[id]]);
        added = keepMostDifferent(m_differences, m_tolerance, [&](unsigned int node) {
          m_nodeState[node] = isNew;
          addKeptNode(node);
        });
        if (added && !isCellKept) {
          cell.state = isNew;
          isNewCell = true;
        }
      }
      return isNewCell;
    }

    void listDifferences(unsigned int cell, double density)
    {
      m_differences.clear();
      for (unsigned int node = m_cells[cell].firstCandidate; node != noIndex; node = m_nextCandidate[node]) {
        if (m_nodeState[node] == isCandidate)
          m_differences.add(std::abs(m_nodeFlow[node] - density * m_visitRate[node]), node);
      }
    }

    // What is stored is taken from the working values, which are left as they were before the
    // visit. Both return the largest change, which is the tolerance for what is new.

    double storeNodes(std::vector<KeptNode>& kept)
    {
      double largestChange = 0.0;
      kept.clear();
      for (unsigned int node : m_touchedNodes) {
        const double flow = m_nodeFlow[node];
        if (m_nodeState[node] >= isNew) {
          auto& cell = m_cells[m_nodeCell[node]];
          kept.push_back(KeptNode { node, flow, flow - cell.rest * m_visitRate[node] });
          largestChange = std::max(largestChange, m_nodeState[node] == isKept ? std::abs(flow - m_flowBefore[node]) : m_tolerance);
          // With totals per cell a cell is only listed for its kept nodes
          cell.state = std::max(cell.state, isNew);
        }
        m_nodeFlow[node] = 0.0;
        m_nodeState[node] = isUntouched;
      }
      std::sort(kept.begin(), kept.end(), [](const KeptNode& a, const KeptNode& b) { return a.node < b.node; });
      return largestChange;
    }

    double storeCells(unsigned int i, std::vector<KeptCell>& kept)
    {
      double largestChange = 0.0;
      kept.clear();
      for (unsigned int id : m_touchedCells) {
        auto& cell = m_cells[id];
        if (cell.state >= isNew) {
          kept.push_back(KeptCell { id, cell.flow, cell.rest });
          // The totals per cell are exact and do not change
          if (!m_totalsPerCell)
            largestChange = std::max(largestChange, cell.state == isKept ? std::abs(cell.flow - cell.flowBefore) : m_tolerance);
        }
        cell.firstStep = cell.beyondRest = cell.density = 0.0;
        cell.state = isUntouched;
        cell.firstCandidate = noIndex;
      }
      std::sort(kept.begin(), kept.end(), [](const KeptCell& a, const KeptCell& b) { return a.cell < b.cell; });
      if (!m_totalsPerCell)
        std::copy(m_newClassRest.begin(), m_newClassRest.end(), classRestOf(i));
      return largestChange;
    }

    const WalkLinks& m_links;
    const std::vector<double>& m_codeProbability;
    unsigned int m_numCells;
    unsigned int m_numClasses;
    const std::vector<double>& m_rate; // Of each cell, then of each class
    const std::vector<double>& m_visitRate;
    const std::vector<unsigned int>& m_nodeCell;
    const std::vector<unsigned int>& m_cellClass;
    const std::vector<double>& m_totals;
    bool m_totalsPerCell;
    double m_tolerance;
    std::vector<NearField>& m_fields;
    std::vector<double>& m_classRest;

    // The working values of a visit
    std::vector<double> m_nodeFlow, m_flowBefore;
    std::vector<State> m_nodeState;
    std::vector<unsigned int> m_nextCandidate; // The next node of the same cell
    std::vector<CellValues> m_cells;
    std::vector<unsigned int> m_touchedNodes, m_touchedCells;
    std::vector<double> m_classSum, m_keptFlow, m_keptRate, m_newClassRest;
    Differences m_differences;
    std::vector<unsigned int> m_ids;
  };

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

  // The nodes that pass a walker on uncoded
  struct PassingNodes {
    PassingNodes(const WalkLinks& links, const std::vector<double>& codeProbability) : position(links.numNodes, noIndex), scale(links.numNodes, 0.0)
    {
      for (unsigned int j = 0; j < links.numNodes; ++j) {
        if (links.strength[j] > 0.0 && codeProbability[j] < alwaysCoded) {
          position[j] = static_cast<unsigned int>(nodes.size());
          nodes.push_back(j);
          scale[j] = std::sqrt((1.0 - codeProbability[j]) / links.strength[j]);
        }
      }
    }

    std::size_t size() const { return nodes.size(); }

    std::vector<unsigned int> nodes;
    std::vector<unsigned int> position; // Of each node, or noIndex
    std::vector<double> scale; // Of each node, the root of D over the strength
  };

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
   */
  class DirectSolve {
  public:
    // The factor only lends its memory
    DirectSolve(const WalkLinks& links, const std::vector<double>& codeProbability, std::vector<double>& factor)
        : m_links(links), m_codeProbability(codeProbability), m_passing(links, codeProbability), m_factor(factor)
    {
      setMatrix();
      factorMatrix();
      setCodedSteps();
    }

    // Fills a row of `potentials` per source
    void solve(const std::vector<unsigned int>& sources, std::vector<double>& potentials)
    {
      const std::size_t numNodes = m_links.numNodes;
      potentials.assign(sources.size() * numNodes, 0.0);
      m_visits.resize(blockSize * m_passing.size());
      for (std::size_t first = 0; first < sources.size(); first += blockSize) {
        m_numSources = std::min(sources.size() - first, static_cast<std::size_t>(blockSize));
        takeFirstSteps(&sources[first], &potentials[first * numNodes]);
        solveWithFactor();
        addCodedSteps(&potentials[first * numNodes]);
      }
    }

  private:
    // Rows that stay in the cache while the rows before them pass by
    static constexpr std::size_t blockSize = 16;

    // The lower half of I - C
    void setMatrix()
    {
      const std::size_t size = m_passing.size();
      m_factor.assign(size * size, 0.0);
      for (std::size_t a = 0; a < size; ++a) {
        const unsigned int j = m_passing.nodes[a];
        double* row = &m_factor[a * size];
        row[a] = 1.0;
        for (unsigned int e = m_links.offsets[j]; e < m_links.offsets[j + 1]; ++e) {
          const unsigned int target = m_links.targets[e];
          const unsigned int b = m_passing.position[target];
          if (b != noIndex && b <= a)
            row[b] -= m_passing.scale[j] * m_links.weights[e] * m_passing.scale[target];
        }
      }
    }

    // Into its Cholesky factor
    void factorMatrix()
    {
      const std::size_t size = m_passing.size();
      for (std::size_t first = 0; first < size; first += blockSize) {
        const std::size_t last = std::min(size, first + blockSize);
        for (std::size_t b = 0; b < last; ++b) {
          const double* column = &m_factor[b * size];
          for (std::size_t a = std::max(first, b); a < last; ++a) {
            double* row = &m_factor[a * size];
            const double rest = row[b] - dotProduct(row, column, b);
            row[b] = a == b ? std::sqrt(rest) : rest / column[b];
          }
        }
      }
    }

    // A coded first step from each of the passing nodes, as full rows: most nodes are linked
    void setCodedSteps()
    {
      const std::size_t numNodes = m_links.numNodes;
      m_codedStep.assign(m_passing.size() * numNodes, 0.0);
      for (std::size_t a = 0; a < m_passing.size(); ++a) {
        const unsigned int j = m_passing.nodes[a];
        double* step = &m_codedStep[a * numNodes];
        for (unsigned int e = m_links.offsets[j]; e < m_links.offsets[j + 1]; ++e)
          step[m_links.targets[e]] += m_links.weights[e] / m_links.strength[j] * m_codeProbability[m_links.targets[e]];
      }
    }

    // The row of a source over the passing nodes, which is empty if every walker is coded on arrival
    double* visitsOf(std::size_t source) { return m_visits.data() + source * m_passing.size(); }

    void takeFirstSteps(const unsigned int* sources, double* potentials)
    {
      std::fill(m_visits.begin(), m_visits.end(), 0.0);
      for (std::size_t s = 0; s < m_numSources; ++s) {
        const unsigned int i = sources[s];
        double* visits = visitsOf(s);
        double* potential = potentials + s * m_links.numNodes;
        for (unsigned int e = m_links.offsets[i]; e < m_links.offsets[i + 1]; ++e) {
          const unsigned int j = m_links.targets[e];
          const double probability = m_links.weights[e] / m_links.strength[i];
          potential[j] += probability * m_codeProbability[j];
          if (m_passing.position[j] != noIndex)
            visits[m_passing.position[j]] += probability * m_passing.scale[j];
        }
      }
    }

    // One triangular solve forwards and one backwards
    void solveWithFactor()
    {
      const std::size_t size = m_passing.size();
      for (std::size_t a = 0; a < size; ++a) {
        const double* factorRow = &m_factor[a * size];
        for (std::size_t s = 0; s < m_numSources; ++s) {
          double* visits = visitsOf(s);
          visits[a] = (visits[a] - dotProduct(factorRow, visits, a)) / factorRow[a];
        }
      }
      for (std::size_t a = size; a-- > 0;) {
        const double* factorRow = &m_factor[a * size];
        for (std::size_t s = 0; s < m_numSources; ++s) {
          double* visits = visitsOf(s);
          const double value = visits[a] / factorRow[a];
          visits[a] = value;
          for (std::size_t b = 0; b < a; ++b)
            visits[b] -= value * factorRow[b];
        }
      }
    }

    // The expected uncoded visits to each node, and from there one coded step
    void addCodedSteps(double* potentials)
    {
      const std::size_t numNodes = m_links.numNodes;
      for (std::size_t a = 0; a < m_passing.size(); ++a) {
        const unsigned int j = m_passing.nodes[a];
        const double* step = &m_codedStep[a * numNodes];
        for (std::size_t s = 0; s < m_numSources; ++s) {
          const double uncodedVisits = visitsOf(s)[a] * (1.0 - m_codeProbability[j]) / m_passing.scale[j];
          if (uncodedVisits == 0.0)
            continue;
          double* potential = potentials + s * numNodes;
          for (std::size_t node = 0; node < numNodes; ++node)
            potential[node] += uncodedVisits * step[node];
        }
      }
    }

    const WalkLinks& m_links;
    const std::vector<double>& m_codeProbability;
    const PassingNodes m_passing;
    std::vector<double>& m_factor;
    std::vector<double> m_codedStep;

    // The sources that are solved for together
    std::size_t m_numSources = 0;
    std::vector<double> m_visits;
  };

  /**
   * What the source nodes keep of their exact potentials into every node, by the rule of the
   * sweeps: the node itself, its neighbours and, cell by cell, the nodes that differ the most
   * from their share of what the kept ones leave.
   */
  class ExactNearFields {
  public:
    ExactNearFields(const WalkLinks& links, const MetaDataEncodingFlow& flow, double tolerance)
        : m_links(links), m_flow(flow), m_tolerance(tolerance), m_nodesOfCell(flow.numCells), m_isKept(flow.numNodes), m_keptFlow(flow.numCells), m_keptRate(flow.numCells)
    {
      for (unsigned int node = 0; node < flow.numNodes; ++node)
        m_nodesOfCell[flow.nodeCell[node]].push_back(node);
    }

    // `cellFlow` is the potential of the source into every cell
    NearField keep(unsigned int source, const double* potential, const double* cellFlow)
    {
      m_potential = potential;
      m_cellFlow = cellFlow;
      std::fill(m_isKept.begin(), m_isKept.end(), 0);
      std::fill(m_keptFlow.begin(), m_keptFlow.end(), 0.0);
      std::fill(m_keptRate.begin(), m_keptRate.end(), 0.0);

      keepNode(source);
      for (unsigned int e = m_links.offsets[source]; e < m_links.offsets[source + 1]; ++e)
        keepNode(m_links.targets[e]);
      for (unsigned int cell = 0; cell < m_flow.numCells; ++cell)
        keepNodesOf(cell);
      return keptField();
    }

  private:
    void keepNode(unsigned int node)
    {
      if (m_isKept[node])
        return;
      m_isKept[node] = 1;
      m_keptFlow[m_flow.nodeCell[node]] += m_potential[node];
      m_keptRate[m_flow.nodeCell[node]] += m_flow.visitRate[node];
    }

    double restOf(unsigned int cell) const { return restDensity(m_cellFlow[cell] - m_keptFlow[cell], m_flow.groupVisitRate[cell] - m_keptRate[cell]); }

    void keepNodesOf(unsigned int cell)
    {
      for (bool added = true; added;) {
        const double density = restOf(cell);
        m_differences.clear();
        for (const unsigned int node : m_nodesOfCell[cell]) {
          if (!m_isKept[node])
            m_differences.add(std::abs(m_potential[node] - density * m_flow.visitRate[node]), node);
        }
        added = keepMostDifferent(m_differences, m_tolerance, [&](unsigned int node) { keepNode(node); });
      }
    }

    NearField keptField() const
    {
      NearField field;
      for (unsigned int cell = 0; cell < m_flow.numCells; ++cell) {
        if (m_keptRate[cell] > 0.0)
          field.cells.push_back(KeptCell { cell, m_cellFlow[cell], restOf(cell) });
      }
      for (unsigned int node = 0; node < m_flow.numNodes; ++node) {
        if (m_isKept[node])
          field.nodes.push_back(KeptNode { node, m_potential[node], m_potential[node] - restOf(m_flow.nodeCell[node]) * m_flow.visitRate[node] });
      }
      return field;
    }

    const WalkLinks& m_links;
    const MetaDataEncodingFlow& m_flow;
    double m_tolerance;
    std::vector<std::vector<unsigned int>> m_nodesOfCell;

    // Of the source
    const double* m_potential = nullptr;
    const double* m_cellFlow = nullptr;
    std::vector<char> m_isKept; // Each node
    std::vector<double> m_keptFlow, m_keptRate; // In each cell
    Differences m_differences;
  };

  // Fills `totals` with the potential of each source into every cell
  void keepNearFields(const WalkLinks& links,
                      const MetaDataEncodingFlow& flow,
                      const std::vector<unsigned int>& sources,
                      const std::vector<double>& potentials,
                      double tolerance,
                      std::vector<double>& totals,
                      std::vector<NearField>& fields)
  {
    totals.assign(static_cast<std::size_t>(flow.numNodes) * flow.numCells, 0.0);
    fields.assign(flow.numNodes, NearField());
    ExactNearFields nearFields(links, flow, tolerance);
    const double* potential = potentials.data();
    for (const unsigned int source : sources) {
      double* cellFlow = &totals[static_cast<std::size_t>(source) * flow.numCells];
      for (unsigned int node = 0; node < flow.numNodes; ++node)
        cellFlow[flow.nodeCell[node]] += potential[node];
      fields[source] = nearFields.keep(source, potential, cellFlow);
      potential += flow.numNodes;
    }
  }

  // Cells: the nodes of one class in one module. Returns the class of each cell.
  std::vector<unsigned int> makeCells(const std::vector<unsigned int>& plainModules, MetaDataEncodingFlow& flow)
  {
    const auto cellKey = [&](unsigned int node) { return std::make_pair(flow.nodeClass[node], plainModules[node]); };
    std::map<std::pair<unsigned int, unsigned int>, unsigned int> cellIndex;
    for (unsigned int i = 0; i < flow.numNodes; ++i)
      cellIndex[cellKey(i)] = 0;
    std::vector<unsigned int> cellClass;
    cellClass.reserve(cellIndex.size());
    for (auto& it : cellIndex) {
      it.second = static_cast<unsigned int>(cellClass.size());
      cellClass.push_back(it.first.first);
    }

    flow.numCells = static_cast<unsigned int>(cellClass.size());
    flow.nodePlainModule = plainModules;
    flow.nodeCell.resize(flow.numNodes);
    for (unsigned int i = 0; i < flow.numNodes; ++i)
      flow.nodeCell[i] = cellIndex[cellKey(i)];
    return cellClass;
  }

  // Groups: the cells, then the classes
  void makeGroups(const std::vector<unsigned int>& cellClass, MetaDataEncodingFlow& flow)
  {
    const unsigned int numGroups = flow.numCells + flow.numClasses;
    flow.levelOffsets = { 0, flow.numCells, numGroups };
    flow.groupParent.resize(numGroups);
    for (unsigned int c = 0; c < flow.numCells; ++c)
      flow.groupParent[c] = flow.numCells + cellClass[c];
    for (unsigned int g = flow.numCells; g < numGroups; ++g)
      flow.groupParent[g] = g;

    flow.groupVisitRate.assign(numGroups, 0.0);
    for (unsigned int i = 0; i < flow.numNodes; ++i) {
      flow.groupVisitRate[flow.nodeCell[i]] += flow.visitRate[i];
      flow.groupVisitRate[flow.numCells + flow.nodeClass[i]] += flow.visitRate[i];
    }
  }

  // The sweeps take the square of a node's number of links per node and sweep, the direct
  // solve the cube of the number of nodes once. The factor between them is measured.
  bool isDirectSolveFaster(const WalkLinks& links)
  {
    double squaredLinks = 0.0;
    for (unsigned int i = 0; i < links.numNodes; ++i) {
      const double numLinks = links.offsets[i + 1] - links.offsets[i];
      squaredLinks += numLinks * numLinks;
    }
    const double cubedNodes = static_cast<double>(links.numNodes) * links.numNodes * links.numNodes;
    return cubedNodes <= 256.0 * squaredLinks;
  }

  // The solver's coarse space: the modules, joined in runs where there are many of them, as
  // the exact solve on it takes the square of their number per column
  std::vector<unsigned int> makeCoarseGroups(const std::vector<unsigned int>& plainModules)
  {
    const unsigned int maxCoarse = 1000;
    unsigned int numModules = 0;
    for (unsigned int module : plainModules)
      numModules = std::max(numModules, module + 1);

    std::vector<unsigned int> coarseOf = plainModules;
    if (numModules > maxCoarse) {
      for (auto& group : coarseOf)
        group = static_cast<unsigned int>(static_cast<std::uint64_t>(group) * maxCoarse / numModules);
    }
    return coarseOf;
  }

  // The nodes of a class that a walker can leave
  std::vector<unsigned int> findSources(const WalkLinks& links, const std::vector<unsigned int>& nodeClass, unsigned int walkerClass)
  {
    std::vector<unsigned int> sources;
    for (unsigned int i = 0; i < links.numNodes; ++i) {
      if (nodeClass[i] == walkerClass && links.strength[i] > 0.0)
        sources.push_back(i);
    }
    return sources;
  }

  // Where the walkers from the nodes of one class are coded. The memory is kept from one class to
  // the next.
  class SourcePotentials {
  public:
    SourcePotentials(const WalkLinks& links, const std::vector<unsigned int>& cellClass, const std::vector<unsigned int>& plainModules, double tolerance, MetaDataEncodingFlow& flow)
        : m_links(links), m_cellClass(cellClass), m_coarseOf(makeCoarseGroups(plainModules)), m_allNodes(links.numNodes), m_tolerance(tolerance), m_flow(flow)
    {
      std::iota(m_allNodes.begin(), m_allNodes.end(), 0);
    }

    void solve(const std::vector<unsigned int>& sources, const std::vector<double>& codeProbability)
    {
      if (m_flow.direct) {
        DirectSolve(m_links, codeProbability, m_factor).solve(sources, m_potentials);
        keepNearFields(m_links, m_flow, sources, m_potentials, m_tolerance, m_totals, m_fields);
        return;
      }
      // The exact probability of every node to be coded in each cell, or for a large network
      // in each class, and from sweeps what the nodes close to each node take of it
      const unsigned int iterations = m_flow.exact
          ? PotentialSolver(m_links, codeProbability, m_flow.nodeCell, m_coarseOf).solve(m_flow.numCells, m_allNodes, m_totals)
          : PotentialSolver(m_links, codeProbability, m_flow.nodeClass, m_coarseOf).solve(m_flow.numClasses, m_allNodes, m_totals);
      const unsigned int sweeps = NearFieldSweeps(m_links, codeProbability, m_flow, m_cellClass, m_totals, m_flow.exact, m_tolerance, m_fields, m_classRest).run();
      m_flow.numSolverIterations = std::max(m_flow.numSolverIterations, iterations);
      m_flow.numSweeps = std::max(m_flow.numSweeps, sweeps);
    }

    // What the node keeps of its potentials
    const NearField& fieldOf(unsigned int node) const { return m_fields[node]; }

    // The potential of the node into every cell, or for a large network into every class
    const double* totalsOf(unsigned int node) const { return &m_totals[node * totalsWidth()]; }

    // How far the walkers from the node are from all being coded
    double rowSumErrorOf(unsigned int node) const
    {
      const double* total = totalsOf(node);
      return std::abs(std::accumulate(total, total + totalsWidth(), 0.0) - 1.0);
    }

  private:
    std::size_t totalsWidth() const { return m_flow.exact ? m_flow.numCells : m_flow.numClasses; }

    const WalkLinks& m_links;
    const std::vector<unsigned int>& m_cellClass;
    const std::vector<unsigned int> m_coarseOf;
    std::vector<unsigned int> m_allNodes;
    double m_tolerance;
    MetaDataEncodingFlow& m_flow;

    std::vector<double> m_factor, m_potentials; // Of the direct solve
    std::vector<double> m_classRest; // Of the sweeps
    std::vector<double> m_totals;
    std::vector<NearField> m_fields;
  };

  struct CodedLink {
    unsigned int target;
    double flow;
  };

  using NodeGroups = std::vector<MetaDataEncodingFlow::GroupFlow>;

  /**
   * Makes the potentials of a node into the flow that it sends out: on links of its own to the
   * nodes that it keeps, and through the groups to the others.
   *
   * The steps that are coded at once run along the links and are taken out first. What is left,
   * the late flow, is spread by visit rate: a class shares what its kept cells leave among its
   * other cells, and a cell what its kept nodes leave among its other nodes.
   */
  class NodeFlowRecorder {
  public:
    NodeFlowRecorder(const WalkLinks& links, const std::vector<double>& codeProbability, const std::vector<unsigned int>& cellClass, double tolerance, const MetaDataEncodingFlow& flow)
        : m_links(links), m_codeProbability(codeProbability), m_cellClass(cellClass), m_tolerance(tolerance), m_flow(flow), m_row(flow.levelOffsets.back()), m_classRestDensity(flow.numClasses), m_keptFlow(flow.numClasses), m_keptRate(flow.numClasses)
    {
    }

    void record(unsigned int node, const NearField& field, const double* totals, std::vector<CodedLink>& codedLinks, NodeGroups& groups)
    {
      start(field, totals);
      takeOutFirstSteps(node, field);
      spreadWithinCells(field);
      if (m_flow.exact)
        keepCells(field);
      else
        spreadWithinClasses(field);

      const double strength = sourceStrength(node, field);
      addCells(node, field, strength, groups);
      addClasses(node, strength, groups);
      addLinks(node, field, strength, codedLinks);
    }

  private:
    static std::size_t positionOfNode(const NearField& field, unsigned int node)
    {
      return static_cast<std::size_t>(std::lower_bound(field.nodes.begin(), field.nodes.end(), node, [](const KeptNode& kept, unsigned int id) { return kept.node < id; }) - field.nodes.begin());
    }

    static std::size_t positionOfCell(const NearField& field, unsigned int cell)
    {
      return static_cast<std::size_t>(std::lower_bound(field.cells.begin(), field.cells.end(), cell, [](const KeptCell& kept, unsigned int id) { return kept.cell < id; }) - field.cells.begin());
    }

    void start(const NearField& field, const double* totals)
    {
      m_nodeLate.clear();
      for (const auto& kept : field.nodes)
        m_nodeLate.push_back(kept.flow);
      m_nodeCoded.assign(field.nodes.size(), 0.0);
      m_nodeWeight.assign(field.nodes.size(), 0.0);
      m_cellLate.clear();
      for (const auto& kept : field.cells)
        m_cellLate.push_back(kept.flow);

      if (m_flow.exact) {
        std::copy_n(totals, m_flow.numCells, m_row.flow.begin());
        std::fill_n(m_row.kept.begin(), m_flow.numCells, 0);
      } else {
        m_classLate.assign(totals, totals + m_flow.numClasses);
      }
    }

    void takeOutFirstSteps(unsigned int node, const NearField& field)
    {
      for (unsigned int e = m_links.offsets[node]; e < m_links.offsets[node + 1]; ++e) {
        const unsigned int target = m_links.targets[e];
        const double coded = m_links.weights[e] / m_links.strength[node] * m_codeProbability[target];
        const std::size_t n = positionOfNode(field, target);
        m_nodeLate[n] -= coded;
        m_nodeCoded[n] += coded;
        m_nodeWeight[n] += m_links.weights[e];
        m_cellLate[positionOfCell(field, m_flow.nodeCell[target])] -= coded;
        if (m_flow.exact)
          m_row.flow[m_flow.nodeCell[target]] -= coded;
        else
          m_classLate[m_flow.nodeClass[target]] -= coded;
      }
    }

    // What each kept cell has left per visit rate for its nodes that are not kept
    void spreadWithinCells(const NearField& field)
    {
      m_cellKeptLate.assign(field.cells.size(), 0.0);
      m_cellKeptRate.assign(field.cells.size(), 0.0);
      for (std::size_t n = 0; n < field.nodes.size(); ++n) {
        m_nodeLate[n] = std::max(m_nodeLate[n], 0.0);
        const std::size_t c = positionOfCell(field, m_flow.nodeCell[field.nodes[n].node]);
        m_cellKeptLate[c] += m_nodeLate[n];
        m_cellKeptRate[c] += m_flow.visitRate[field.nodes[n].node];
      }
      m_cellRestDensity.resize(field.cells.size());
      for (std::size_t c = 0; c < field.cells.size(); ++c) {
        m_cellLate[c] = std::max(m_cellLate[c], 0.0);
        m_cellRestDensity[c] = restDensity(m_cellLate[c] - m_cellKeptLate[c], m_flow.groupVisitRate[field.cells[c].cell] - m_cellKeptRate[c]);
      }
    }

    // The cells that are kept apart from their class, and what each class has left for the others.
    // With the exact flow into every cell, more cells can be kept than those of the near field.
    void keepCells(const NearField& field)
    {
      for (unsigned int c = 0; c < m_flow.numCells; ++c)
        m_row.flow[c] = std::max(m_row.flow[c], 0.0);
      for (const auto& cell : field.cells)
        m_row.kept[cell.cell] = 1;
      keepGroups(m_flow, m_tolerance, m_row);
      std::copy_n(m_row.restDensity.begin() + m_flow.numCells, m_flow.numClasses, m_classRestDensity.begin());
    }

    // What each class has left per visit rate for its cells that are not kept
    void spreadWithinClasses(const NearField& field)
    {
      std::fill(m_keptFlow.begin(), m_keptFlow.end(), 0.0);
      std::fill(m_keptRate.begin(), m_keptRate.end(), 0.0);
      for (std::size_t c = 0; c < field.cells.size(); ++c) {
        m_keptFlow[m_cellClass[field.cells[c].cell]] += m_cellLate[c];
        m_keptRate[m_cellClass[field.cells[c].cell]] += m_flow.groupVisitRate[field.cells[c].cell];
      }
      for (unsigned int c = 0; c < m_flow.numClasses; ++c)
        m_classRestDensity[c] = restDensity(m_classLate[c] - m_keptFlow[c], m_flow.groupVisitRate[m_flow.numCells + c] - m_keptRate[c]);
    }

    // A walker that comes back to its start node uncoded starts over, so the node sends its
    // visit rate out through the walks that are coded elsewhere
    double sourceStrength(unsigned int node, const NearField& field) const
    {
      const double codedElsewhere = 1.0 - field.nodes[positionOfNode(field, node)].flow;
      return codedElsewhere > 1e-12 ? m_flow.visitRate[node] / codedElsewhere : 0.0;
    }

    // A group's record is its flow per visit rate beyond that of the group above it
    void addGroup(unsigned int node, unsigned int group, bool isOwn, double density, double strength, NodeGroups& groups) const
    {
      const double rate = m_flow.groupVisitRate[group];
      if (rate > 0.0 && (density != 0.0 || isOwn))
        groups.push_back({ group, strength * density * rate, isOwn ? m_flow.visitRate[node] / rate : 0.0 });
    }

    void addCells(unsigned int node, const NearField& field, double strength, NodeGroups& groups) const
    {
      const auto addCell = [&](unsigned int cell, double density) {
        addGroup(node, cell, cell == m_flow.nodeCell[node], density - m_classRestDensity[m_cellClass[cell]], strength, groups);
      };
      if (!m_flow.exact) {
        for (std::size_t c = 0; c < field.cells.size(); ++c)
          addCell(field.cells[c].cell, m_cellRestDensity[c]);
        return;
      }
      // A cell of the near field shares what its kept nodes leave, and any other cell all it has
      std::size_t next = 0;
      for (unsigned int cell = 0; cell < m_flow.numCells; ++cell) {
        const bool isInField = next < field.cells.size() && field.cells[next].cell == cell;
        if (m_row.kept[cell])
          addCell(cell, isInField ? m_cellRestDensity[next] : m_row.flow[cell] / std::max(m_flow.groupVisitRate[cell], minRate));
        if (isInField)
          ++next;
      }
    }

    void addClasses(unsigned int node, double strength, NodeGroups& groups) const
    {
      for (unsigned int c = 0; c < m_flow.numClasses; ++c)
        addGroup(node, m_flow.numCells + c, c == m_flow.nodeClass[node], m_classRestDensity[c], strength, groups);
    }

    // A kept node gets what it receives beyond its share of its cell on a link of its own,
    // together with the steps that are coded at once. The node itself receives none of its
    // own walkers, and what the groups spread to it stays inside every module that holds it.
    void addLinks(unsigned int node, const NearField& field, double strength, std::vector<CodedLink>& codedLinks) const
    {
      for (std::size_t n = 0; n < field.nodes.size(); ++n) {
        const unsigned int target = field.nodes[n].node;
        if (target == node)
          continue;
        const double beyondCell = m_nodeCoded[n] + m_nodeLate[n] - m_cellRestDensity[positionOfCell(field, m_flow.nodeCell[target])] * m_flow.visitRate[target];
        if (beyondCell != 0.0 || m_nodeWeight[n] > 0.0)
          codedLinks.push_back({ target, strength * beyondCell });
      }
    }

    const WalkLinks& m_links;
    const std::vector<double>& m_codeProbability;
    const std::vector<unsigned int>& m_cellClass;
    double m_tolerance;
    const MetaDataEncodingFlow& m_flow;

    // Of the kept nodes, in their order: the late flow, and the flow and the weight of the links
    std::vector<double> m_nodeLate, m_nodeCoded, m_nodeWeight;
    // Of the kept cells, in their order
    std::vector<double> m_cellLate, m_cellKeptLate, m_cellKeptRate, m_cellRestDensity;
    GroupRow m_row; // The late flow into every cell, if it is exact
    // Of the classes
    std::vector<double> m_classLate, m_classRestDensity, m_keptFlow, m_keptRate;
  };

  // Empties the lists as it goes, as both take much memory
  void storeLinks(std::vector<std::vector<CodedLink>>& nodeLinks, MetaDataEncodingFlow& flow)
  {
    flow.linkOffsets.assign(flow.numNodes + 1, 0);
    for (unsigned int i = 0; i < flow.numNodes; ++i) {
      for (const auto& link : nodeLinks[i]) {
        flow.linkTargets.push_back(link.target);
        flow.linkFlows.push_back(link.flow);
      }
      flow.linkOffsets[i + 1] = static_cast<unsigned int>(flow.linkTargets.size());
      std::vector<CodedLink>().swap(nodeLinks[i]);
    }
  }

  void storeGroups(const std::vector<NodeGroups>& nodeGroups, MetaDataEncodingFlow& flow)
  {
    flow.groupTotal.assign(flow.levelOffsets.back(), MetaDataEncodingFlow::GroupFlow());
    for (unsigned int g = 0; g < flow.groupTotal.size(); ++g)
      flow.groupTotal[g].group = g;

    flow.groupOffsets.assign(flow.numNodes + 1, 0);
    for (unsigned int i = 0; i < flow.numNodes; ++i) {
      for (const auto& group : nodeGroups[i]) {
        flow.groupData.push_back(group);
        flow.groupTotal[group.group].flow += group.flow;
        flow.groupTotal[group.group].weight += group.weight;
      }
      flow.groupOffsets[i + 1] = static_cast<unsigned int>(flow.groupData.size());
    }
  }

  // A node's coded flow: what arrives on its links and through its groups from the other nodes
  void sumNodeFlow(MetaDataEncodingFlow& flow)
  {
    flow.enterFlow.assign(flow.numNodes, 0.0);
    flow.exitFlow.assign(flow.numNodes, 0.0);
    for (unsigned int i = 0; i < flow.numNodes; ++i) {
      for (unsigned int e = flow.linkOffsets[i]; e < flow.linkOffsets[i + 1]; ++e) {
        flow.exitFlow[i] += flow.linkFlows[e];
        flow.enterFlow[flow.linkTargets[e]] += flow.linkFlows[e];
      }
    }
    for (unsigned int i = 0; i < flow.numNodes; ++i) {
      for (unsigned int k = flow.groupOffsets[i]; k < flow.groupOffsets[i + 1]; ++k) {
        const auto& group = flow.groupData[k];
        const auto& total = flow.groupTotal[group.group];
        flow.exitFlow[i] += group.flow * (total.weight - group.weight);
        flow.enterFlow[i] += (total.flow - group.flow) * group.weight;
      }
    }
    flow.codedFlow = flow.enterFlow;
  }

} // namespace

std::shared_ptr<const MetaDataEncodingFlow> flow::calculateMetaDataEncodingFlow(const StateNetwork& network, const NetworkFlow& networkFlow, const std::vector<unsigned int>& plainModules, const Config& config)
{
  const WalkLinks links = readWalkLinks(network);
  if (plainModules.size() != links.numNodes)
    throw std::invalid_argument("--meta-data-encoding needs a module for every node of the network.");

  auto result = std::make_shared<MetaDataEncodingFlow>();
  auto& flow = *result;
  flow.numNodes = links.numNodes;
  flow.nodeClass = readClasses(network, flow.numClasses);
  flow.visitRate.reserve(flow.numNodes);
  for (const auto& node : networkFlow.nodes)
    flow.visitRate.push_back(node.flow);
  const std::vector<unsigned int> cellClass = makeCells(plainModules, flow);
  makeGroups(cellClass, flow);
  flow.exact = flow.numNodes <= config.metaDataEncodingExactLimit;
  flow.direct = flow.exact && isDirectSolveFaster(links);

  const double sameProbability = config.metaDataEncodingProb;
  const double otherProbability = config.metaDataEncodingProb / config.metaDataEncodingRatio;
  std::vector<double> codeProbability(flow.numNodes);
  SourcePotentials potentials(links, cellClass, plainModules, config.metaDataEncodingTolerance, flow);
  NodeFlowRecorder recorder(links, codeProbability, cellClass, config.metaDataEncodingTolerance, flow);
  std::vector<std::vector<CodedLink>> nodeLinks(flow.numNodes);
  std::vector<NodeGroups> nodeGroups(flow.numNodes);
  for (unsigned int walkerClass = 0; walkerClass < flow.numClasses; ++walkerClass) {
    const auto sources = findSources(links, flow.nodeClass, walkerClass);
    if (sources.empty())
      continue;
    std::transform(flow.nodeClass.begin(), flow.nodeClass.end(), codeProbability.begin(), [&](unsigned int nodeClass) { return nodeClass == walkerClass ? sameProbability : otherProbability; });
    potentials.solve(sources, codeProbability);
    for (const unsigned int node : sources) {
      recorder.record(node, potentials.fieldOf(node), potentials.totalsOf(node), nodeLinks[node], nodeGroups[node]);
      flow.maxRowSumError = std::max(flow.maxRowSumError, potentials.rowSumErrorOf(node));
    }
  }

  storeLinks(nodeLinks, flow);
  storeGroups(nodeGroups, flow);
  sumNodeFlow(flow);
  return result;
}

} // namespace infomap

#endif // INFOMAP_FEATURE_METADATA_ENCODING
