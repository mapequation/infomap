/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarTwoLevel.h"
#include "ColumnarProblem.h"
#include "RegroupLadder.h"

#include <algorithm>
#include <utility>

namespace infomap {

namespace {

  // A pass that gains a smaller share of the codelength is the last, as the ones after it would only
  // move a few units each
  constexpr double minPassGain = 1e-4;

  // The ladder is for parts of a network with at least one in so many of its leaf nodes. A large
  // module can hide in those. There can be very many smaller parts, and it gives nothing there.
  constexpr int maxPartsToRegroup = 10;

  // How much longer the codelength of a partition can be, as a share, for its leaf nodes to be tuned
  // to compare it with a collapsed one. Tuning gains less than this.
  constexpr double maxTuningGain = 0.05;

} // namespace

LeafPartition ColumnarTwoLevel::optimize(const TwoLevelOptions& options)
{
  m_mover.setFindsTopModules(options.findsTopModules);
  LeafPartition best = search(options);
  m_mover.setFindsTopModules(true);
  return best;
}

LeafPartition ColumnarTwoLevel::search(const TwoLevelOptions& options)
{
  ColumnarLevel modules;
  LeafPartition best = moveLeaves(options, modules);
  m_leafBlocks = best.module;

  LeafPartition notCollapsed;
  if (modules.n > 0) {
    const IdVector<LeafGroups> groups = moveModules(best, std::move(modules), options.maxPasses);
    moveSmallerGroups(best, groups);
    const bool isLargePart = m_problem.numLeaves() * maxPartsToRegroup >= m_problem.numLeavesOfWhole();
    if (options.maxPasses == 0 && isLargePart && m_problem.hasAttributeCorrections()) {
      RegroupLadder ladder(m_problem, m_mover);
      if (ladder.improve(best, groups.front()))
        m_foundRegrouping = true;
      notCollapsed = ladder.bestNotCollapsed();
    }
    m_mover.useLeaves();
  }

  if (!options.tunesLeaves)
    return best;
  best = tuneLeaves(std::move(best), options.maxTunePasses);

  // The ladder compares partitions of groups, and a group can have nodes that belong elsewhere. A
  // partition with several modules pays for that until its leaf nodes are tuned, but a collapsed one
  // does not, as it has them all in one module. So the two are compared again.
  if (!notCollapsed.module.empty() && notCollapsed.codelength <= best.codelength * (1.0 + maxTuningGain) && RegroupLadder::isCollapsed(best, m_problem.leaves())) {
    LeafPartition tuned = tuneLeaves(std::move(notCollapsed), options.maxTunePasses);
    if (tuned.isBetterThan(best))
      return tuned;
  }
  return best;
}

// The first pass. Sets `modules` to the level above if there is to be another pass.
LeafPartition ColumnarTwoLevel::moveLeaves(const TwoLevelOptions& options, ColumnarLevel& modules)
{
  m_mover.useLeaves();
  const auto hasNextPass = [&](const LeafPartition& blocks) {
    return blocks.numModules > 1 && blocks.numModules != m_problem.numLeaves() && options.maxPasses != 1;
  };
  if (m_startAfter != nullptr && options.start == nullptr) {
    const auto firstPass = std::move(m_startAfter);
    m_startAfter = nullptr;
    if (hasNextPass(firstPass->blocks))
      modules = firstPass->partition.aggregate(m_problem.leaves(), m_problem);
    return firstPass->blocks;
  }

  m_problem.pollInterrupt();
  LeafPartition blocks = m_mover.improve(options.start);
  if (hasNextPass(blocks))
    modules = m_mover.aggregate();
  if (m_keepsFirstPass && m_firstPass == nullptr && options.start == nullptr)
    m_firstPass = std::make_shared<const FirstPass>(FirstPass { blocks, m_mover.takePartition(), m_problem.seed(), options.findsTopModules });
  return blocks;
}

void ColumnarTwoLevel::startAfter(std::shared_ptr<const FirstPass> firstPass)
{
  if (firstPass == nullptr || firstPass->seed != m_problem.seed() || static_cast<int>(firstPass->blocks.module.size()) != m_problem.numLeaves())
    return;
  const auto& corrections = m_problem.corrections();
  if (!firstPass->findsTopModules && std::any_of(corrections.begin(), corrections.end(), [](const auto& c) { return c->participatesInMoveLoop() && c->chargesTopLevelOnly(); }))
    return;
  m_startAfter = std::move(firstPass);
}

// Move modules, then the modules of those, until it gives no more. Returns the units of each pass
// if groups of leaf nodes have corrections, and of the last pass alone if not.
IdVector<LeafGroups> ColumnarTwoLevel::moveModules(LeafPartition& best, ColumnarLevel modules, unsigned int maxPasses)
{
  const bool keepsAll = m_mover.correctsGroups();
  IdVector<LeafGroups> groups;
  for (unsigned int pass = 2;; ++pass) {
    m_problem.pollInterrupt();
    if (!keepsAll)
      groups.clear();
    groups.push_back({ std::move(modules), best.module });
    m_mover.useGroups(groups.back());
    LeafPartition result = m_mover.improve(nullptr);
    if (!result.isBetterThan(best))
      break;
    const bool isLast = best.codelength - result.codelength < minPassGain * best.codelength;
    best = std::move(result);
    if (isLast || pass == maxPasses || best.numModules <= 1 || best.numModules == groups.back().level.n)
      break;
    modules = m_mover.aggregate();
  }
  return groups;
}

// Undo merges that went too far. A module that was made of smaller ones moves as one unit in the
// passes after that, but here they can leave it, first the larger ones.
void ColumnarTwoLevel::moveSmallerGroups(LeafPartition& best, const IdVector<LeafGroups>& groups)
{
  for (int i = static_cast<int>(groups.size()) - 2; i >= 0; --i) {
    m_problem.pollInterrupt();
    IdVector<int> moduleOfGroup(groups[i].level.n);
    for (int leaf = 0; leaf < m_problem.numLeaves(); ++leaf)
      moduleOfGroup[groups[i].leafToGroup[leaf]] = best.module[leaf];
    m_mover.useGroups(groups[i]);
    LeafPartition result = m_mover.improve(&moduleOfGroup);
    if (result.isBetterThan(best))
      best = std::move(result);
  }
}

LeafPartition ColumnarTwoLevel::tuneLeaves(LeafPartition best, int maxPasses)
{
  m_mover.useLeaves();
  for (int pass = 0; maxPasses == 0 || pass < maxPasses; ++pass) {
    m_problem.pollInterrupt();
    LeafPartition result = m_mover.improve(&best.module);
    if (!result.isBetterThan(best))
      break;
    best = std::move(result);
  }
  return best;
}

} // namespace infomap
