/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "ColumnarStack.h"
#include "ColumnarIds.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <unordered_map>
#include <utility>

namespace infomap {

namespace {

  std::uint64_t nextVersion()
  {
    static std::atomic<std::uint64_t> last { 0 };
    return ++last;
  }

  struct Modules {
    IdVector<int> ofLeaf;
    int count = 0;
  };

  // The modules of the leaf nodes one level below `parents`, numbered in the order they first
  // appear. Two leaf nodes are in the same one if they have the same parent and the same number in
  // their paths at this depth.
  Modules modulesBelow(const Modules& parents, const std::vector<std::vector<int>>& leafPaths, std::size_t depth)
  {
    Modules modules;
    modules.ofLeaf.reserve(leafPaths.size());
    std::unordered_map<std::uint64_t, int> numberOf;
    numberOf.reserve(leafPaths.size());
    for (std::size_t leaf = 0; leaf < leafPaths.size(); ++leaf) {
      const auto parent = static_cast<std::uint32_t>(parents.ofLeaf[leaf]);
      const auto inPath = static_cast<std::uint32_t>(leafPaths[leaf][depth]);
      const std::uint64_t parentAndPath = static_cast<std::uint64_t>(parent) << 32U | inPath;
      modules.ofLeaf.push_back(numberOf.emplace(parentAndPath, static_cast<int>(numberOf.size())).first->second);
    }
    modules.count = static_cast<int>(numberOf.size());
    return modules;
  }

  // The parent of each module, where every leaf node is in one of `modules` and one of `parents`
  IdVector<int> parentsOf(const Modules& modules, const Modules& parents)
  {
    IdVector<int> parentOf(modules.count, -1);
    for (std::size_t leaf = 0; leaf < modules.ofLeaf.size(); ++leaf)
      parentOf[modules.ofLeaf[leaf]] = parents.ofLeaf[leaf];
    return parentOf;
  }

} // namespace

ColumnarStack::Attempt::Attempt(ColumnarStack& stack) : m_stack(&stack)
{
  stack.m_journal.open(stack.m_content);
}

ColumnarStack::Attempt::~Attempt()
{
  if (m_stack != nullptr)
    undo();
}

void ColumnarStack::Attempt::keep()
{
  m_stack->m_journal.keep();
  m_stack = nullptr;
}

void ColumnarStack::Attempt::undo()
{
  m_stack->m_journal.undo(m_stack->m_content);
  m_stack = nullptr;
}

void ColumnarStack::bind(const ColumnarLevel& leaves, const ColumnarBoundaryFlow& flow)
{
  m_leaves = &leaves;
  m_flow = &flow;
  m_content.version = m_content.leafVersion = nextVersion();
}

void ColumnarStack::clear()
{
  aboutToChangeLevels();
  m_content.levels.clear();
  m_content.assign.clear();
  m_journal.numberOfLevelsChanged(m_content);
}

void ColumnarStack::setFlat(IdVector<int> moduleOfLeaf, int numModules)
{
  ColumnarLevel modules = m_flow->aggregate(*m_leaves, moduleOfLeaf, numModules);
  clear();
  m_content.levels.emplace_back(); // In the place of the leaf level
  m_content.levels.push_back(std::move(modules));
  m_content.assign.push_back(std::move(moduleOfLeaf));
  m_journal.numberOfLevelsChanged(m_content);
}

void ColumnarStack::keepBottomLevel()
{
  assert(hasModules());
  if (numLevels() == 2)
    return;
  aboutToChangeLevels();
  m_content.levels.resize(2);
  m_content.assign.resize(1);
  m_journal.numberOfLevelsChanged(m_content);
}

bool ColumnarStack::setFromLeafPaths(const std::vector<std::vector<int>>& leafPaths)
{
  if (leafPaths.empty() || static_cast<int>(leafPaths.size()) != m_leaves->n)
    return false;
  const std::size_t depth = leafPaths.front().size();
  if (depth == 0 || std::any_of(leafPaths.begin(), leafPaths.end(), [&](const auto& path) { return path.size() != depth; }))
    return false;

  Modules root;
  root.ofLeaf.assign(leafPaths.size(), 0);
  std::vector<Modules> modules; // From the top
  modules.reserve(depth);
  for (std::size_t i = 0; i < depth; ++i)
    modules.push_back(modulesBelow(i == 0 ? root : modules.back(), leafPaths, i));

  setFlat(modules.back().ofLeaf, modules.back().count);
  for (std::size_t i = depth - 1; i > 0; --i)
    pushLevel(parentsOf(modules[i], modules[i - 1]), modules[i - 1].count);
  return true;
}

void ColumnarStack::pushLevel(IdVector<int> moduleOfTop, int numModules)
{
  assert(hasModules());
  aboutToChangeLevels();
  m_content.levels.push_back(m_flow->aggregate(level(topLevel()), moduleOfTop, numModules));
  m_content.assign.push_back(std::move(moduleOfTop));
  m_journal.numberOfLevelsChanged(m_content);
}

void ColumnarStack::insertLevel(int k, IdVector<int> assign, int numModules, IdVector<int> parents)
{
  assert(k >= 0 && k < topLevel());
  assert(static_cast<int>(parents.size()) == numModules);
  aboutToChangeLevels();
  m_content.levels.insert(m_content.levels.begin() + (k + 1), m_flow->aggregate(level(k), assign, numModules));
  m_content.assign[k] = std::move(assign);
  m_content.assign.insert(m_content.assign.begin() + (k + 1), std::move(parents));
  m_journal.numberOfLevelsChanged(m_content);
}

void ColumnarStack::removeLevel(int k)
{
  assert(k >= 1 && k <= topLevel() && topLevel() >= 2);
  aboutToChangeLevels();
  if (k < topLevel())
    m_content.assign[k - 1] = columnar::valuesAt(assign(k), assign(k - 1));
  // At the top the units of level k - 1 have no parents any more
  m_content.assign.erase(m_content.assign.begin() + std::min(k, topLevel() - 1));
  m_content.levels.erase(m_content.levels.begin() + k);
  m_journal.numberOfLevelsChanged(m_content);
}

void ColumnarStack::setModules(int k, IdVector<int> assign, int numModules)
{
  assert(k + 1 == topLevel() || numModules == size(k + 1));
  replaceAssign(k, std::move(assign));
  makeLevelAbove(k, numModules);
}

void ColumnarStack::setModules(int k, IdVector<int> assign, int numModules, IdVector<int> parents)
{
  assert(static_cast<int>(parents.size()) == numModules);
  replaceAssign(k, std::move(assign));
  makeLevelAbove(k, numModules);
  replaceAssign(k + 1, std::move(parents));
}

void ColumnarStack::setParents(int k, IdVector<int> parents) { replaceAssign(k, std::move(parents)); }

int ColumnarStack::reaggregateFrom(int k)
{
  int numRemoved = 0;
  // From below, as the parent of a module that is removed can be left without units in turn
  for (; k < topLevel(); ++k) {
    const int numEmpty = removeEmptyModules(k);
    makeLevelAbove(k, size(k + 1) - numEmpty);
    numRemoved += numEmpty;
  }
  return numRemoved;
}

// Number the modules of the units in level k without those that have no units, and take these out
// of the assignment to parents. Returns how many they are.
int ColumnarStack::removeEmptyModules(int k)
{
  const int numModules = size(k + 1);
  IdVector<int> newId(numModules, -1);
  for (const int module : assign(k))
    newId[module] = 0;
  IdVector<int> kept;
  for (int module = 0; module < numModules; ++module) {
    if (newId[module] < 0)
      continue;
    newId[module] = static_cast<int>(kept.size());
    kept.push_back(module);
  }
  const int numEmpty = numModules - static_cast<int>(kept.size());
  if (numEmpty > 0) {
    replaceAssign(k, columnar::valuesAt(newId, assign(k)));
    if (k + 1 < topLevel())
      replaceAssign(k + 1, columnar::valuesAt(assign(k + 1), kept));
  }
  return numEmpty;
}

void ColumnarStack::aboutToChangeLevels()
{
  m_content.version = m_content.leafVersion = nextVersion();
  m_journal.saveAll(m_content);
}

void ColumnarStack::replaceAssign(int k, IdVector<int> assign)
{
  assert(k >= 0 && k < topLevel());
  m_content.version = nextVersion();
  if (k == 0)
    m_content.leafVersion = m_content.version;
  m_journal.saveAssign(m_content, k);
  m_content.assign[k] = std::move(assign);
}

void ColumnarStack::makeLevelAbove(int k, int numModules)
{
  ColumnarLevel modules = m_flow->aggregate(level(k), assign(k), numModules);
  m_content.version = nextVersion();
  m_journal.saveLevel(m_content, k + 1);
  m_content.levels[k + 1] = std::move(modules);
}

} // namespace infomap
