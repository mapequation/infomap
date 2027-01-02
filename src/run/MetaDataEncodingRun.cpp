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
#include "../core/columnar/ColumnarLeafLevel.h"
#include "../core/InfoNode.h"
#include "../flow/MetaDataEncodingFlow.h"
#include "../network/Network.h"
#include "../search/PartitionSearch.h"
#include "../search/PartitionTree.h"
#include "../search/columnar/ColumnarProblem.h"
#include "../search/columnar/ColumnarTwoLevel.h"
#include "../search/columnar/LeafPartition.h"
#include "../utils/Console.h"
#include "../utils/InfomapError.h"
#include "../utils/Log.h"
#include "../utils/Random.h"
#include "../utils/TimingRegistry.h"
#include "../utils/convert.h"
#include "../utils/format.h"
#include "../utils/infomath.h"

#include <cstddef>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace infomap {

namespace {

  using infomath::plogp;

  unsigned long drawSeed(Random& random) { return static_cast<unsigned long>(random.randInt(0, std::numeric_limits<int>::max())); }

  ColumnarRunContext runContextOf(PartitionSearch& search)
  {
    return { [&search] { search.pollInterrupt(); }, false, [&search](unsigned int threads) { search.recordTeamSize(threads); } };
  }

  // The modules of the network as it is without the meta data, by the same search as the trials
  std::vector<unsigned int> searchModulesWithoutMetaData(const Network& network, const NetworkFlow& flow, const Config& config)
  {
    ColumnarLevel leaves = makeColumnarLeafLevel(network, flow, config);
    const ColumnarBoundaryFlow boundary = ColumnarBoundaryFlow::forLeaves(leaves, config.isUndirectedClustering(), config.recordsTeleportation());
    const ColumnarProblem problem(std::move(leaves), boundary, config.seedToRandomNumberGenerator);
    const LeafPartition found = ColumnarTwoLevel(problem).optimize();
    return { found.module.begin(), found.module.end() };
  }

  void refuseUnsupported(const Network& network, const Config& config)
  {
    // The kind of network is known when it is read, and directed input changes the flow model
    if (config.haveMemory() || config.isMultilayerNetwork())
      throw InfomapError(ExitCode::InvalidArguments, "--meta-data-encoding requires a first-order network");
    if (!config.isUndirectedClustering())
      throw InfomapError(ExitCode::InvalidArguments, "--meta-data-encoding requires undirected flow");
    if (network.numMetaDataColumns() != 1)
      throw InfomapError(ExitCode::InvalidArguments, "--meta-data-encoding requires meta data with one value per node");
  }

  void logCodedFlow(const MetaDataEncodingFlow& flow)
  {
    const auto perNode = [&](std::size_t count) { return flow.numNodes > 0 ? static_cast<double>(count) / flow.numNodes : 0.0; };
    const std::string solved = flow.direct ? "nodes from a direct solve" : fmt::format(FMT_STRING("{} from an exact solve, {} sweeps"), flow.exact ? "cells" : "classes", flow.numSweeps);
    Console::detail(1, "meta-data encoding: {} classes, {} cells, {:.1f} links and {:.1f} groups kept per node, flows into the {}", flow.numClasses, flow.numCells, perNode(flow.linkTargets.size()), perNode(flow.groupData.size()), solved);
    if (flow.maxRowSumError > 1e-6)
      Console::warn(0, "--meta-data-encoding: the walkers of some node are not all coded, {:g} of them are left. The coded flow does not sum to the node flow.", flow.maxRowSumError);
  }

  std::shared_ptr<const MetaDataEncodingFlow> calculateCodedFlow(const Network& network, const NetworkFlow& flow, const Config& config, TimingRegistry& timing)
  {
    refuseUnsupported(network, config);
    auto timer = timing.scope("meta_data_encoding_flow_s");
    auto codedFlow = calculateMetaDataEncodingFlow(network, flow, config);
    logCodedFlow(*codedFlow);
    return codedFlow;
  }

  ColumnarLevel leafLevelOf(const MetaDataEncodingFlow& flow)
  {
    ColumnarLevel leaves;
    leaves.n = static_cast<int>(flow.numNodes);
    leaves.flow.assign(flow.codedFlow.begin(), flow.codedFlow.end());
    leaves.enter.assign(flow.enterFlow.begin(), flow.enterFlow.end());
    leaves.exit.assign(flow.exitFlow.begin(), flow.exitFlow.end());
    leaves.teleFlow.assign(leaves.n, 0.0);
    leaves.teleWeight.assign(leaves.n, 0.0);

    leaves.layerStart.assign(flow.groupOffsets.begin(), flow.groupOffsets.end());
    leaves.layerId.reserve(flow.groupData.size());
    leaves.layerTeleFlow.reserve(flow.groupData.size());
    leaves.layerTeleWeight.reserve(flow.groupData.size());
    for (const auto& inGroup : flow.groupData) {
      leaves.layerId.push_back(static_cast<int>(inGroup.group));
      leaves.layerTeleFlow.push_back(inGroup.flow);
      leaves.layerTeleWeight.push_back(inGroup.weight);
    }

    leaves.outStart.assign(flow.linkOffsets.begin(), flow.linkOffsets.end());
    leaves.outTarget.assign(flow.linkTargets.begin(), flow.linkTargets.end());
    leaves.outFlow.assign(flow.linkFlows.begin(), flow.linkFlows.end());
    leaves.fillIncomingLinks();
    return leaves;
  }

  // The top module that the node is in, which is the root if the tree has no modules
  InfoNode* topModuleOf(const InfoNode& leaf)
  {
    InfoNode* module = leaf.parent();
    while (module->parent() != nullptr && !module->parent()->isRoot())
      module = module->parent();
    return module;
  }

  /**
   * A trial on the coded flow. The tree of the PartitionSearch is made from the network, so this
   * gives its nodes and modules the flow and the codelength that they have on the coded flow. The
   * links of the tree, and with them its enter and exit flow, stay those of the walk on the
   * network: the coded flow between two modules is not on links alone.
   */
  class MetaDataEncodingTrialSearch final : public TrialSearch {
  public:
    MetaDataEncodingTrialSearch(PartitionSearch& search, std::shared_ptr<const MetaDataEncodingLevel> level)
        : m_search(search), m_level(std::move(level)) {}

    void run(unsigned int trialIndex) override
    {
      const LeafPartition given = useCodedFlow();
      const ColumnarProblem problem = ColumnarProblem::withBorrowedLeaves(m_level->leaves, m_level->boundary, drawSeed(m_search.random()), runContextOf(m_search));
      const bool haveGiven = !given.module.empty();
      LeafPartition best = searchFrom(haveGiven ? &given.module : nullptr, problem, "Two-level");

      // The starts from the cells and from the modules without meta data are the same in every
      // trial, so the first one makes them. The moves from single nodes can end with the cells as
      // modules, where no two of them gain from joining but all of a module do.
      if (trialIndex == 0 && !haveGiven && !m_search.getConfig().metaDataEncodingSingleStart) {
        keepBetter(best, searchFrom(&m_level->cells, problem, "From cells"));
        keepBetter(best, searchFrom(&m_level->plainModules, problem, "From modules"));
      }
      useOneModuleIfShorter(best);
      writeModules(best);
    }

    void scoreTree() override
    {
      const LeafPartition given = useCodedFlow();
      if (given.module.empty())
        m_search.tree().scoreTree();
      else
        writeFlowAndCodelength(given);
    }

    void scoreRestoredTree(double /*codelength*/) override { writeFlowAndCodelength(modulesOfTree()); }

  private:
    // Without a start, from single nodes
    static LeafPartition searchFrom(const IdVector<int>* start, const ColumnarProblem& problem, const char* name)
    {
      TwoLevelOptions options;
      options.start = start;
      LeafPartition found = ColumnarTwoLevel(problem).optimize(options);
      Console().status(name, fmt::format(FMT_STRING("codelength {}, {} modules"), text::toPrecision(found.codelength), found.numModules));
      return found;
    }

    static void keepBetter(LeafPartition& best, LeafPartition found)
    {
      if (found.isBetterThan(best))
        best = std::move(found);
    }

    void useOneModuleIfShorter(LeafPartition& best) const
    {
      const double oneLevelCodelength = m_search.tree().getOneLevelCodelength();
      if (m_search.getConfig().preferModularSolution || !(best.codelength > oneLevelCodelength))
        return;
      Console().status("Fallback", fmt::format(FMT_STRING("one module: the one-level codelength {} is shorter"), text::toPrecision(oneLevelCodelength)));
      best.module.assign(m_level->leaves.n, 0);
      best.numModules = 1;
    }

    // The modules that the tree has, or none if it has no modules
    LeafPartition modulesOfTree() const
    {
      LeafPartition partition;
      const PartitionTree& tree = m_search.tree();
      if (!tree.haveModules())
        return partition;
      std::unordered_map<const InfoNode*, int> numberOf;
      partition.module.reserve(tree.leafNodes().size());
      for (const InfoNode* leaf : tree.leafNodes()) {
        const InfoNode* module = topModuleOf(*leaf);
        partition.module.push_back(numberOf.emplace(module, static_cast<int>(numberOf.size())).first->second);
      }
      partition.numModules = static_cast<int>(numberOf.size());
      return partition;
    }

    // Give the leaf nodes of the tree the coded flow, once. Returns the modules that the tree has.
    LeafPartition useCodedFlow()
    {
      LeafPartition given = modulesOfTree();
      if (m_treeHasCodedFlow)
        return given;

      const MetaDataEncodingFlow& flow = *m_level->flow;
      PartitionTree& tree = m_search.tree();
      const auto& leafNodes = tree.leafNodes();
      if (leafNodes.size() != flow.numNodes)
        throw std::logic_error("The coded flow is of another network than the tree");

      // The one-level codelength is that of the leaf nodes alone
      Log::ScopedMute mute;
      if (!given.module.empty())
        m_search.reset();
      for (std::size_t i = 0; i < leafNodes.size(); ++i)
        leafNodes[i]->data.flow = flow.codedFlow[i];
      tree.root().data.flow = std::accumulate(flow.codedFlow.begin(), flow.codedFlow.end(), 0.0);
      tree.scoreLeafNodes();
      if (!given.module.empty())
        m_search.initPartition(std::vector<unsigned int>(given.module.begin(), given.module.end()));
      m_treeHasCodedFlow = true;
      return given;
    }

    void writeModules(const LeafPartition& partition)
    {
      {
        // It tells about the modules as the start of a search
        Log::ScopedMute mute;
        m_search.initPartition(std::vector<unsigned int>(partition.module.begin(), partition.module.end()));
      }
      writeFlowAndCodelength(partition);
    }

    // The tree has these modules. Give them what they have on the coded flow.
    void writeFlowAndCodelength(const LeafPartition& partition)
    {
      const MetaDataEncodingLevel& level = *m_level;
      PartitionTree& tree = m_search.tree();
      const ColumnarLevel modules = level.boundary.aggregate(level.leaves, partition.module, partition.numModules);

      IdVector<InfoNode*> moduleNode(partition.numModules, nullptr);
      IdVector<double> leafTerm(partition.numModules, 0.0);
      const auto& leafNodes = tree.leafNodes();
      for (std::size_t i = 0; i < leafNodes.size(); ++i) {
        const int module = partition.module[i];
        leafTerm[module] += plogp(level.leaves.flow[i]);
        if (moduleNode[module] == nullptr)
          moduleNode[module] = topModuleOf(*leafNodes[i]);
      }

      double sumEnter = 0.0;
      double indexCodelength = 0.0;
      double moduleCodelength = 0.0;
      for (int module = 0; module < partition.numModules; ++module) {
        const double flow = modules.flow[module];
        // One module has no other to exchange flow with
        const double enter = partition.numModules > 1 ? modules.enter[module] : 0.0;
        const double exit = partition.numModules > 1 ? modules.exit[module] : 0.0;
        sumEnter += enter;
        indexCodelength -= plogp(enter);
        const double codelength = plogp(exit + flow) - plogp(exit) - leafTerm[module];
        moduleCodelength += codelength;
        InfoNode& node = *moduleNode[module];
        if (node.isRoot())
          continue;
        node.data.flow = flow;
        node.setCodelength(codelength);
      }
      indexCodelength += plogp(sumEnter);

      const bool rootIsTheModule = !tree.haveModules();
      tree.root().setCodelength(rootIsTheModule ? moduleCodelength : indexCodelength);
      tree.setIndexCodelengthOfTree(rootIsTheModule ? 0.0 : indexCodelength);
      tree.setHierarchicalCodelength(indexCodelength + moduleCodelength);
      tree.updateNumNonTrivialTopModules();
    }

    PartitionSearch& m_search;
    std::shared_ptr<const MetaDataEncodingLevel> m_level;
    bool m_treeHasCodedFlow = false;
  };

} // namespace

MetaDataEncodingLevel::MetaDataEncodingLevel(std::shared_ptr<const MetaDataEncodingFlow> codedFlow)
    : flow(std::move(codedFlow)),
      leaves(leafLevelOf(*flow)),
      // The coded flow has a rate of its own in each direction of a link
      boundary(ColumnarBoundaryFlow::forLeaves(leaves, false, false)),
      cells(flow->nodeCell.begin(), flow->nodeCell.end()),
      plainModules(flow->nodePlainModule.begin(), flow->nodePlainModule.end())
{
}

std::shared_ptr<const MetaDataEncodingFlow> calculateMetaDataEncodingFlow(const Network& network, const NetworkFlow& flow, const Config& config)
{
  // The coded flow is kept per cell, the nodes of one class in one module of the network as it
  // is without the meta data
  return flow::calculateMetaDataEncodingFlow(network, flow, searchModulesWithoutMetaData(network, flow, config), config);
}

MetaDataEncodingRun::MetaDataEncodingRun(PartitionSearch& search, const Network& network, const NetworkFlow& flow, TimingRegistry& timing)
    : m_level(std::make_shared<const MetaDataEncodingLevel>(calculateCodedFlow(network, flow, search.getConfig(), timing))), m_mainSearch(makeTrialSearch(search))
{
}

std::unique_ptr<TrialSearch> MetaDataEncodingRun::makeTrialSearch(PartitionSearch& search)
{
  return std::make_unique<MetaDataEncodingTrialSearch>(search, m_level);
}

} // namespace infomap

#endif // INFOMAP_FEATURE_METADATA_ENCODING
