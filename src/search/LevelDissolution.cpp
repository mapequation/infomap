/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "LevelDissolution.h"
#include "ColumnarProblem.h"
#include "LeafPartition.h"
#include "../core/ColumnarStack.h"
#include "../utils/infomath.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace infomap {

using infomath::plogp;

LevelDissolution::LevelDissolution(const ColumnarStack& stack, const ColumnarProblem& problem)
    : m_problem(problem)
{
  const int top = stack.topLevel();
  m_firstOfLevel.assign(top + 2, 1);
  for (int level = 1; level <= top; ++level)
    m_firstOfLevel[level + 1] = m_firstOfLevel[level] + stack.size(level);
  const int numNodes = m_firstOfLevel[top + 1];

  bool keepsTopModules = false;
  for (const auto& correction : problem.corrections()) {
    keepsTopModules = keepsTopModules || correction->chargesTopLevelOnly();
    m_correctionGain += correction->dissolveGainPerInternalNode();
  }
  m_endOfCandidates = keepsTopModules ? m_firstOfLevel[top] : numNodes;

  m_parent.assign(numNodes, -1);
  m_enter.assign(numNodes, 0.0);
  m_exit.assign(numNodes, 0.0); // Nothing leaves the root
  m_children.resize(numNodes);
  m_numChildren.assign(numNodes, 0);
  m_isDissolved.assign(numNodes, 0);
  m_sumEnter.assign(numNodes, 0.0);
  m_sumEnterLogEnter.assign(numNodes, 0.0);
  m_version.assign(numNodes, 0);
  for (int level = 1; level <= top; ++level) {
    for (int module = 0; module < stack.size(level); ++module) {
      const int node = nodeOf(level, module);
      const int parent = level == top ? 0 : nodeOf(level + 1, stack.parent(level, module));
      m_enter[node] = stack.level(level).enter[module];
      m_exit[node] = stack.level(level).exit[module];
      m_parent[node] = parent;
      m_children[parent].push_back(node);
      ++m_numChildren[parent];
      m_sumEnter[parent] += m_enter[node];
      m_sumEnterLogEnter[parent] += plogp(m_enter[node]);
    }
  }
}

// A dissolved module makes the gains of its siblings smaller. To find them all again each time is
// slow for a root with very many children, so a gain in the queue is taken as an upper bound, and is
// found again when it comes first. It is one: of the parent it depends on how often the index
// codebook is used, u, through plogp(u) - plogp(u + d), where d is how much more the children of the
// module are entered than the module. All flow into a module enters one of its children, so d is not
// negative, and the difference falls as u grows, which it does by each module that is dissolved.
double LevelDissolution::run()
{
  // Only a module of modules has an index codebook
  const int firstModuleOfModules = m_firstOfLevel[2];
  for (int node = firstModuleOfModules; node < numNodes(); ++node)
    offer(node);

  double totalGain = 0.0;
  while (!m_queue.empty()) {
    m_problem.pollInterrupt();
    const Candidate first = m_queue.top();
    m_queue.pop();
    if (first.version != m_version[first.node] || m_isDissolved[first.node])
      continue;
    const Candidate current { gainOf(first.node), first.version, first.node };
    if (current.gain <= minImprovement)
      continue;
    if (!m_queue.empty() && current < m_queue.top()) {
      m_queue.push(current);
      continue;
    }
    dissolve(current.node);
    totalGain += current.gain;
  }
  return totalGain;
}

void LevelDissolution::offer(int node)
{
  ++m_version[node];
  if (node < m_firstOfLevel[2] || node >= m_endOfCandidates)
    return;
  const double gain = gainOf(node);
  if (gain > minImprovement)
    m_queue.push({ gain, m_version[node], node });
}

double LevelDissolution::gainOf(int node) const
{
  const int parent = m_parent[node];
  const double exit = m_exit[parent];
  const double after = plogp(exit + m_sumEnter[parent] - m_enter[node] + m_sumEnter[node])
      - (m_sumEnterLogEnter[parent] - plogp(m_enter[node]) + m_sumEnterLogEnter[node])
      - plogp(exit);
  // The children keep the exit codewords they had. A module without one of its own had nothing more
  // to save.
  const double correctionGain = m_correctionGain != 0.0 && hasExitCodeword(node) ? m_correctionGain : 0.0;
  return indexCodelength(parent) + indexCodelength(node) - after + correctionGain;
}

void LevelDissolution::dissolve(int node)
{
  const int parent = m_parent[node];
  m_isDissolved[node] = 1;
  m_dissolved.push_back(node);
  m_sumEnter[parent] += m_sumEnter[node] - m_enter[node];
  m_sumEnterLogEnter[parent] += m_sumEnterLogEnter[node] - plogp(m_enter[node]);
  m_numChildren[parent] += m_numChildren[node] - 1;

  IdVector<int> lifted;
  lifted.swap(m_children[node]);
  lifted.erase(std::remove_if(lifted.begin(), lifted.end(), [&](int child) { return m_isDissolved[child] != 0; }), lifted.end());
  for (const int child : lifted)
    m_parent[child] = parent;
  m_children[parent].insert(m_children[parent].end(), lifted.begin(), lifted.end());

  // The parent has other children, and the children another parent, so their gains can grow
  offer(parent);
  for (const int child : lifted)
    offer(child);
}

double LevelDissolution::indexCodelength(int node) const
{
  return plogp(m_exit[node] + m_sumEnter[node]) - m_sumEnterLogEnter[node] - plogp(m_exit[node]);
}

// Whether a module is ever left: not if it has all leaf nodes in it, as it and each module above it
// then is an only child
bool LevelDissolution::hasExitCodeword(int node) const
{
  for (; node != 0; node = m_parent[node])
    if (m_numChildren[m_parent[node]] > 1)
      return true;
  return false;
}

double LevelDissolution::correctionOf(int node) const
{
  const bool hasExit = hasExitCodeword(node);
  double sum = 0.0;
  for (const auto& correction : m_problem.corrections())
    sum += correction->dissolveNodeCharge(m_numChildren[node], hasExit);
  return sum;
}

IdVector<double> LevelDissolution::codelengthOfNodes(const ColumnarStack& stack, const StackBreakdown& before) const
{
  // The top modules stay if a correction depends on them, and so does what it charges the root
  double topLevelCharge = 0.0;
  for (const auto& correction : m_problem.corrections()) {
    if (!correction->chargesTopLevelOnly())
      continue;
    StackBreakdown charges(stack);
    correction->termOf(stack, &charges);
    topLevelCharge += charges.rootTerm;
  }

  IdVector<double> codelength(numNodes(), std::numeric_limits<double>::quiet_NaN());
  codelength[0] = indexCodelength(0) + correctionOf(0) + topLevelCharge;
  std::copy(before.moduleTerm[1].begin(), before.moduleTerm[1].end(), codelength.begin() + m_firstOfLevel[1]);
  for (int node = m_firstOfLevel[2]; node < numNodes(); ++node)
    if (!m_isDissolved[node])
      codelength[node] = indexCodelength(node) + correctionOf(node);
  return codelength;
}

} // namespace infomap
