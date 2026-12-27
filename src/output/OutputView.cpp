/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "OutputView.h"
#include "../core/InfoNode.h"
#include "../core/iterators/InfomapIterator.h"
#include "../network/StateNetwork.h"
#include "../utils/convert.h"

namespace infomap {

namespace {

  template <typename Iterator, typename Visit>
  void visitNodes(Iterator it, Visit visit)
  {
    for (; !it.isEnd(); ++it)
      visit(it);
  }

} // namespace

bool OutputView::isHigherOrderPhysicalLevel() const
{
  return m_result.config().haveMemory() && !m_states;
}

bool OutputView::isMultilayer() const
{
  return m_result.config().isMultilayerNetwork();
}

bool OutputView::hasMetaData() const
{
  return m_result.config().haveMetaData();
}

const char* OutputView::nodeIdHeaderName() const
{
  return m_states ? "state_id" : "node_id";
}

unsigned int OutputView::leafId(const OutputLeafRow& row) const
{
  return m_states ? row.stateId : row.physicalId;
}

unsigned int OutputView::leafId(const OutputTreeRow& row) const
{
  return m_states ? row.stateId : row.physicalId;
}

void OutputView::forEachLeaf(int moduleIndexLevel, OutputLeafPolicy filter, const LeafCallback& callback)
{
  const auto visit = [&](const auto& it) {
    const InfoNode& node = *it;
    if (node.isLeaf() && shouldIncludeLeaf(node, filter))
      callback(leafRow(node, it.path(), it.moduleId(), it.modularCentrality()));
  };
  if (isHigherOrderPhysicalLevel())
    visitNodes(InfomapIteratorPhysical(&m_result.root(), moduleIndexLevel), visit);
  else
    visitNodes(InfomapIterator(&m_result.root(), moduleIndexLevel), visit);
}

std::vector<unsigned int> OutputView::multilevelModules(unsigned int numModuleLevels, OutputLeafPolicy filter)
{
  std::vector<unsigned int> modules(static_cast<std::size_t>(numModuleLevels) * m_result.tree().numLeafNodes());
  for (unsigned int level = 1; level <= numModuleLevels; ++level) {
    std::size_t i = level - 1;
    for (InfomapIterator it(&m_result.root(), static_cast<int>(level)); !it.isEnd(); ++it) {
      if (it->isLeaf() && shouldIncludeLeaf(*it, filter)) {
        modules[i] = it.moduleId();
        i += numModuleLevels;
      }
    }
  }
  return modules;
}

void OutputView::forEachTreeNode(const TreeCallback& callback)
{
  const auto visit = [&](const auto& it) { callback(treeRow(*it, it.depth())); };
  if (isHigherOrderPhysicalLevel())
    visitNodes(InfomapIteratorPhysical(&m_result.root(), 1), visit);
  else
    visitNodes(InfomapIterator(&m_result.root(), 1), visit);
}

void OutputView::forEachModule(const ModuleCallback& callback)
{
  const auto linksByModulePath = moduleLinks();
  const OutputModuleLinkFlows emptyLinks;
  for (InfomapModuleIterator it(&m_result.root(), 1); !it.isEnd(); ++it) {
    const auto path = text::stringify(it.path(), ":");
    const auto& module = *it;
    const auto linksIt = linksByModulePath.find(path);
    const auto& links = linksIt == linksByModulePath.end() ? emptyLinks : linksIt->second;
    callback({
        it.path(),
        module.data.enterFlow,
        module.data.exitFlow,
        module.childDegree(),
        module.codelength,
        links,
    });
  }
}

bool OutputView::shouldIncludeLeaf(const InfoNode& node, OutputLeafPolicy filter) const
{
  const auto shouldHideBipartiteNodes = filter == OutputLeafPolicy::HideBipartite
      && m_result.config().isBipartite() && m_result.config().hideBipartiteNodes;

  return !shouldHideBipartiteNodes || node.physicalId < m_result.network.bipartiteStartId();
}

OutputLeafRow OutputView::leafRow(const InfoNode& node,
                                  const std::vector<unsigned int>& path,
                                  unsigned int moduleId,
                                  double modularCentrality) const
{
  return { node, path, moduleId, modularCentrality, node.stateId, node.physicalId, node.layerId, node.data.flow, nodeName(node) };
}

OutputTreeRow OutputView::treeRow(const InfoNode& node, unsigned int depth) const
{
  return { node, depth, node.stateId, node.physicalId, node.data.flow };
}

std::string OutputView::nodeName(const InfoNode& node) const
{
  const std::string* name = m_result.network.findName(node.physicalId);
  return name ? *name : text::stringify(node.physicalId);
}

} // namespace infomap
