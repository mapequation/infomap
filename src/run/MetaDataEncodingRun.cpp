/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#if INFOMAP_FEATURE_METADATA_ENCODING

#include "MetaDataEncodingRun.h"
#include "../config/Config.h"
#include "../flow/MetaDataEncodingFlow.h"
#include "../network/Network.h"
#include "../search/PartitionSearch.h"
#include "../search/tree/MetaDataEncodingSearch.h"
#include "../utils/Console.h"
#include "../utils/InfomapError.h"
#include "../utils/TimingRegistry.h"
#include "../utils/format.h"

#include <cstddef>
#include <string>

namespace infomap {

namespace {

  class MetaDataEncodingTrialSearch final : public TrialSearch {
  public:
    explicit MetaDataEncodingTrialSearch(PartitionSearch& search) : m_search(search) {}

    // The starts from the cells and from the modules without meta data are the same in every
    // trial, so the first one makes them
    void run(unsigned int trialIndex) override { MetaDataEncodingSearch(m_search).run(trialIndex == 0); }
    void scoreTree() override { m_search.tree().scoreTree(); }

  private:
    PartitionSearch& m_search;
  };

  std::shared_ptr<const MetaDataEncodingFlow> calculateCodedFlow(const PartitionSearch& search, const Network& network, TimingRegistry& timing)
  {
    const Config& config = search.getConfig();
    // The search asks its objective when it makes the leaf nodes, which is after the flow that
    // they are made from
    search.tree().objective().checkSupported(config);
    if (network.numMetaDataColumns() != 1)
      throw InfomapError(ExitCode::InvalidArguments, "--meta-data-encoding requires meta data with one value per node");

    auto timer = timing.scope("meta_data_encoding_flow_s");
    // The coded flow is kept per cell, the nodes of one class in one module of the network as it
    // is without the meta data
    const auto plainModules = searchModulesWithoutMetaData(search, network);
    auto codedFlow = flow::calculateMetaDataEncodingFlow(network, plainModules, config);

    const auto perNode = [&](std::size_t count) { return codedFlow->numNodes > 0 ? static_cast<double>(count) / codedFlow->numNodes : 0.0; };
    const std::string solved = codedFlow->direct ? "nodes from a direct solve" : fmt::format(FMT_STRING("{} from an exact solve, {} sweeps"), codedFlow->exact ? "cells" : "classes", codedFlow->numSweeps);
    Console::detail(1, "meta-data encoding: {} classes, {} cells, {:.1f} links and {:.1f} groups kept per node, flows into the {}", codedFlow->numClasses, codedFlow->numCells, perNode(codedFlow->linkTargets.size()), perNode(codedFlow->groupData.size()), solved);
    if (codedFlow->maxRowSumError > 1e-6)
      Console::warn(0, "--meta-data-encoding: the walkers of some node are not all coded, {:g} of them are left. The coded flow does not sum to the node flow.", codedFlow->maxRowSumError);
    return codedFlow;
  }

} // namespace

MetaDataEncodingRun::MetaDataEncodingRun(PartitionSearch& search, const Network& network, TimingRegistry& timing)
    : m_flow(calculateCodedFlow(search, network, timing)), m_mainSearch(makeTrialSearch(search))
{
}

std::unique_ptr<TrialSearch> MetaDataEncodingRun::makeTrialSearch(PartitionSearch& search)
{
  search.tree().setMetaDataEncodingFlow(m_flow);
  return std::make_unique<MetaDataEncodingTrialSearch>(search);
}

} // namespace infomap

#endif // INFOMAP_FEATURE_METADATA_ENCODING
