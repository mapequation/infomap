/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "GroupSearchRun.h"
#include "../config/Config.h"
#include "../core/ColumnarLeafLevel.h"
#include "../core/ReleasedLeafNodes.h"
#include "../network/Network.h"
#include "../search/PartitionSearch.h"
#include "../search/columnar/GroupSearch.h"
#include "../utils/Console.h"
#include "../utils/Log.h"

#include <limits>
#include <unordered_map>
#include <utility>

namespace infomap {

namespace {

  // Only the checks of how the tree is made from the modules read the links from their other end
#if INFOMAP_CHECK_INVARIANTS
  constexpr bool withIncomingLinks = true;
#else
  constexpr bool withIncomingLinks = false;
#endif

  // Of each state node, numbered from 0 in the order they first appear. Empty without state nodes.
  IdVector<int> numberPhysicalNodes(const PartitionTree& tree)
  {
    IdVector<int> numbers;
    if (!tree.config().haveMemory())
      return numbers;
    std::unordered_map<unsigned int, int> numberOf;
    numbers.reserve(tree.leafNodes().size());
    for (const InfoNode* node : tree.leafNodes())
      numbers.push_back(numberOf.emplace(node->physicalId, static_cast<int>(numberOf.size())).first->second);
    return numbers;
  }

  class GroupTrialSearch final : public TrialSearch {
  public:
    GroupTrialSearch(PartitionSearch& search, const ColumnarLevel& leaves) : m_search(search), m_leaves(leaves) {}

    void run(unsigned int trialIndex) override;
    void scoreTree() override { m_search.tree().scoreTree(); }

  private:
    ModuleHierarchy findModules();

    PartitionSearch& m_search;
    const ColumnarLevel& m_leaves;
  };

  ModuleHierarchy GroupTrialSearch::findModules()
  {
    const Config& config = m_search.getConfig();
    GroupSearchOptions options;
    options.twoLevel = config.twoLevel;
    options.seed = m_search.random().randInt(0, std::numeric_limits<int>::max());
    options.pollInterrupt = [this] { m_search.pollInterrupt(); };

    ModuleTree& tree = m_search.tree().moduleTree();
    const IdVector<int> physicalNodes = numberPhysicalNodes(m_search.tree());
    // The search has no use for the nodes. They are back for the tree that is made of what it finds.
    std::unique_ptr<ReleasedLeafNodes> released;
    if (ReleasedLeafNodes::isWorthwhile(tree) && ReleasedLeafNodes::supports(tree))
      released = std::make_unique<ReleasedLeafNodes>(tree);
    return searchGroups(makeFlowGraph(m_leaves, config.isUndirectedClustering(), physicalNodes), options);
  }

  void GroupTrialSearch::run(unsigned int /*trialIndex*/)
  {
    PartitionTree& tree = m_search.tree();
    auto progress = Console().progress("Columnar");
    progress.update("working…");
    const ModuleHierarchy found = findModules();
    {
      // initTree() tells about the tree as the initial partition of a search
      Log::ScopedMute mute;
      m_search.initTree(found.moduleOf);
    }

    // Modules of single nodes often tie with one module but for rounding, so they only lose to it past a
    // margin
    const double tieMargin = tree.haveNonTrivialModules() ? 0.0 : m_search.getConfig().minimumCodelengthImprovement;
    if (tree.getHierarchicalCodelength() > tree.getOneLevelCodelength() + tieMargin) {
      tree.putAllNodesInOneModule(tree.getOneLevelCodelength());
      tree.setIndexCodelengthOfTree(0.0);
    }
  }

} // namespace

bool GroupSearchRun::supports(const PartitionSearch& search, const Network& network, bool haveInitialPartition)
{
  const Config& config = search.getConfig();
  if (config.columnarClassic || config.noInfomap || haveInitialPartition || network.numLinks() == 0)
    return false;
  // Other objectives than the standard one
  if (config.nonRedundant || config.entropyBiasCorrection || config.preferredNumberOfModules != 0 || config.haveMetaData() || network.numMetaDataColumns() != 0)
    return false;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  if (config.lossy)
    return false;
#endif
  if (config.recordsTeleportation() || config.usesRegularizedFlow())
    return false;
  // Settings of the search
  return !config.innerParallelization && !config.preferModularSolution && config.fastHierarchicalSolution == 0
      && config.tuneIterationLimit == 0 && !config.isOptionGiven("tune-iteration-relative-threshold")
      && config.minimumRelativeTuneIterationImprovement == Config().minimumRelativeTuneIterationImprovement;
}

GroupSearchRun::GroupSearchRun(PartitionSearch& search, const Network& network)
    : m_leaves(std::make_shared<const ColumnarLevel>(makeColumnarLeafLevel(network, search.getConfig(), withIncomingLinks))),
      m_mainSearch(makeTrialSearch(search)) {}

GroupSearchRun::~GroupSearchRun() = default;

std::unique_ptr<TrialSearch> GroupSearchRun::makeTrialSearch(PartitionSearch& search) { return std::make_unique<GroupTrialSearch>(search, *m_leaves); }

} // namespace infomap
