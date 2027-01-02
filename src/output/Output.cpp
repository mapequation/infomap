/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "Output.h"
#include "OutputFile.h"
#include "OutputView.h"
#include "../config/OutputFormats.h"
#include "../core/ResultNode.h"
#include "../utils/RowBuffer.h"
#include "../utils/convert.h"

#include <ostream>
#include <string>
#include <vector>

namespace infomap {

namespace {

  void writeTreeNodes(const PartitionResult& result, std::ostream& out, bool states, OutputLeafPolicy leafPolicy)
  {
    OutputView view(result, states);
    out << outputFileHeader(result, states) << "\n# path flow name " << view.nodeIdHeaderName();
    if (states)
      out << " node_id";
    if (states && view.isMultilayer())
      out << " layer_id";
    out << '\n';

    RowBuffer rows(out);
    view.forEachLeaf(1, leafPolicy, [&](const OutputLeafRow& row) {
      rows << row.path << " " << row.flow << " \"" << row.name << "\" ";
      if (states)
        rows << row.stateId << " ";
      rows << row.physicalId;
      if (states && view.isMultilayer())
        rows << " " << row.layerId;
      rows << '\n';
    });
    rows.flush();
  }

  void writeModuleLinks(const PartitionResult& result, std::ostream& out, bool states)
  {
    OutputView view(result, states);
    RowBuffer rows(out);
    // Follow the clustering, not the flow: under --flow-model undirdir the flow is
    // undirected but the rows are directed flows, like the enter/exit flow beside them.
    if (result.config().isUndirectedClustering())
      rows << "*Links undirected\n# link flow is both directions combined, one row per module pair\n";
    else
      rows << "*Links directed\n";
    rows << "#*Links path enterFlow exitFlow numEdges numChildren\n";

    view.forEachModule([&](const OutputModuleRow& module) {
      rows << "*Links ";
      if (module.path.empty())
        rows << "root";
      else
        rows << module.path;
      rows << " " << module.enterFlow << " " << module.exitFlow << " " << static_cast<unsigned int>(module.links.size()) << " " << module.numChildren << "\n";

      for (const auto& link : module.links)
        rows << link.source << ' ' << link.target << ' ' << link.flow << '\n';
    });
    rows.flush();
  }

  // Writes the nodes of a tree, in the order that they are visited with the children after their
  // parent, in the Newick format, where the flow of a module stands after its children
  class NewickWriter {
  public:
    NewickWriter(const OutputView& view, RowBuffer& rows) : m_view(view), m_rows(rows) {}

    void add(const OutputTreeRow& row)
    {
      // The depth is one less than the number of open modules, with the node itself on top
      if (row.depth + 1 > m_flows.size()) {
        m_rows << "(";
        m_flows.push_back(row.flow);
      } else {
        closeModulesBelow(row.depth);
        m_rows << ",";
        m_flows.back() = row.flow;
      }
      if (row.node.isLeaf())
        m_rows << m_view.leafId(row) << ":" << row.flow;
    }

    void finish()
    {
      closeModulesBelow(0);
      m_rows << ");\n";
    }

  private:
    void closeModulesBelow(unsigned int depth)
    {
      while (m_flows.size() > depth + 1) {
        m_flows.pop_back();
        m_rows << "):" << m_flows.back();
      }
    }

    const OutputView& m_view;
    RowBuffer& m_rows;
    std::vector<double> m_flows; // Of the last node and the modules that it is in, from the root
  };

} // namespace

std::string writeClu(const PartitionResult& result, const std::string& filename, bool states, int moduleIndexLevel)
{
  return writeOutputFile(result, filename, OutputKind::Clu, states, [&](std::ostream& out) {
    OutputView view(result, states);
    out << outputFileHeader(result, states) << "\n# module level " << moduleIndexLevel << "\n# " << view.nodeIdHeaderName() << " module flow";
    if (states)
      out << " node_id";
    if (states && view.isMultilayer())
      out << " layer_id";
    out << '\n';

    RowBuffer rows(out);
    view.forEachLeaf(moduleIndexLevel, OutputLeafPolicy::HideBipartite, [&](const OutputLeafRow& row) {
      rows << view.leafId(row) << " " << row.moduleId << " " << row.flow;
      if (states)
        rows << " " << row.physicalId;
      if (states && view.isMultilayer())
        rows << " " << row.layerId;
      rows << '\n';
    });
    rows.flush();
  });
}

std::string writeTree(const PartitionResult& result, const std::string& filename, bool states)
{
  return writeOutputFile(result, filename, OutputKind::Tree, states, [&](std::ostream& out) {
    writeTreeNodes(result, out, states, OutputLeafPolicy::HideBipartite);
  });
}

std::string writeFlowTree(const PartitionResult& result, const std::string& filename, bool states)
{
  return writeOutputFile(result, filename, OutputKind::FlowTree, states, [&](std::ostream& out) {
    // The links refer to the feature nodes, so they stay in this file
    writeTreeNodes(result, out, states, OutputLeafPolicy::KeepBipartite);
    writeModuleLinks(result, out, states);
  });
}

std::string writeNewickTree(const PartitionResult& result, const std::string& filename, bool states)
{
  return writeOutputFile(result, filename, OutputKind::Newick, states, [&](std::ostream& out) {
    OutputView view(result, states);
    RowBuffer rows(out);
    NewickWriter newick(view, rows);
    view.forEachTreeNode([&](const OutputTreeRow& row) { newick.add(row); });
    newick.finish();
    rows.flush();
  });
}

std::string writeCsvTree(const PartitionResult& result, const std::string& filename, bool states)
{
  return writeOutputFile(result, filename, OutputKind::Csv, states, [&](std::ostream& out) {
    OutputView view(result, states);
    out << "path,flow,name,";
    if (states)
      out << "state_id,";
    if (states && view.isMultilayer())
      out << "layer_id,";
    out << "node_id\n";

    RowBuffer rows(out);
    view.forEachLeaf(1, OutputLeafPolicy::HideBipartite, [&](const OutputLeafRow& row) {
      rows << row.path << ',' << row.flow << ',' << text::csvQuoted(row.name) << ',';
      if (states)
        rows << row.stateId << ',';
      if (states && view.isMultilayer())
        rows << row.layerId << ',';
      rows << row.physicalId << '\n';
    });
    rows.flush();
  });
}

} // namespace infomap
