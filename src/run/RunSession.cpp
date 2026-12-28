/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RunSession.h"
#include "FlowChecks.h"
#include "RunReports.h"
#include "RunSummary.h"
#include "RunWarnings.h"
#include "../search/PartitionInput.h"
#include "../search/SearchInvariants.h"
#include "../core/ColumnarLeafLevel.h"
#include "../core/InfoNode.h"
#include "../flow/FlowCalculator.h"
#include "../core/iterators/InfomapIterator.h"
#include "../utils/InfomapError.h"
#include "../output/PerLevelCodelength.h"
#include "../output/RunMetadata.h"
#include "../network/Network.h"
#include "../utils/Console.h"
#include "../utils/Date.h"
#include "../utils/Log.h"
#include "../utils/OpenMpScopes.h"
#include "../utils/Stopwatch.h"
#include "../utils/convert.h"
#include "../utils/format.h"
#include "../utils/formatters.h"

#include <algorithm>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace infomap {

namespace {

  // Each trial sets the seed in the settings to its own. Everything after the trials reports
  // the seed the user asked for, so give it back, also when a trial throws.
  class ScopedConfigSeed {
  public:
    explicit ScopedConfigSeed(Config& config)
        : m_config(config), m_previous(config.seedToRandomNumberGenerator) {}

    ~ScopedConfigSeed()
    {
      m_config.seedToRandomNumberGenerator = m_previous;
    }

    ScopedConfigSeed(const ScopedConfigSeed&) = delete;
    ScopedConfigSeed& operator=(const ScopedConfigSeed&) = delete;

  private:
    Config& m_config;
    unsigned long m_previous;
  };

  // The identity the reader of `path` recorded. The file is opened again only if this
  // network never read it, as when a caller built the network and also named a file.
  InputIdentity identityFromRead(const InputIdentity& read, const std::string& path)
  {
    return read.path == path ? read : inputIdentity(path);
  }

  // Order every node's children as they come in the tree rows: a leaf by its own row,
  // a module by its first leaf. Returns the row of the first leaf under node.
  std::size_t orderChildrenAsRows(InfoNode& node, const std::unordered_map<unsigned int, std::size_t>& rowOfState)
  {
    if (node.isLeaf()) {
      const auto it = rowOfState.find(node.stateId);
      return it != rowOfState.end() ? it->second : rowOfState.size();
    }
    std::vector<std::pair<std::size_t, NodePtr>> children;
    children.reserve(node.childDegree());
    for (NodePtr& child : node.takeChildren()) {
      const auto firstRow = orderChildrenAsRows(*child, rowOfState);
      children.emplace_back(firstRow, std::move(child));
    }
    std::stable_sort(children.begin(), children.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& child : children)
      node.addChild(std::move(child.second));
    return children.front().first;
  }

  // initTree() makes the modules of a two-level tree in the order of the node ids. Order the
  // tree as the rows it was made from, which are in flow order as the best trial had it. To
  // sort on flow again would not keep the order of modules with the same flow.
  void orderTreeAsRows(InfoNode& root, const NodePaths& tree)
  {
    std::unordered_map<unsigned int, std::size_t> rowOfState;
    rowOfState.reserve(tree.size());
    for (std::size_t row = 0; row < tree.size(); ++row)
      rowOfState.emplace(tree[row].first, row);
    orderChildrenAsRows(root, rowOfState);
  }
} // namespace

NodePaths leafPaths(PartitionSearch& search)
{
  NodePaths paths;
  paths.reserve(search.numLeafNodes());
  for (InfomapLeafIterator it(&search.root(), 1); !it.isEnd(); ++it)
    paths.emplace_back(it->stateId, it.path());
  return paths;
}

void RunSession::run()
{
  Stopwatch totalTimer(true);
  const auto result = findBestPartition();
  m_record.elapsedTime.stop();
  m_record.endDate = Date();

  restoreBestTrial(result);
  {
    auto timer = m_timing.scope("summary_s");
    printRunSummary(result, partitionResult());
  }
  totalTimer.stop();
  m_timing.setPhase("total_s", totalTimer.getElapsedTimeInSec());
  writeRunReports(result, partitionResult(), m_timing);
}

// ===================================================
// The steps of a run
// ===================================================

RunResult RunSession::findBestPartition()
{
#ifdef _OPENMP
  // Every parallel region takes its number of threads from here. The scope gives the process its
  // own number back.
  const ScopedOpenMpNumThreads scopedNumThreads(m_threads.openMpThreads());
#endif
  prepareNetwork();
  readClusterData();
  resolveInitialPartition();
  warnAboutLayerwiseStartNotApplied(m_config, m_search.haveVirtualLeafEdges(), haveInitialPartition());
  m_record.identities.clusterData = m_clusterData.identity();

  Console::detail(2, "run Infomap{}", m_config.haveMemory() ? " with memory" : "");
  m_threads.print(m_config, m_numTrialWorkers);

  RunResult result;
  {
    auto timer = m_timing.scope("trial_optimize_s");
    result = m_numTrialWorkers > 0 ? runParallelTrials() : runTrials();
  }
  if (m_columnar && m_columnar->improveBest(result, trialSeed(0)) && !m_config.noFinalOutput) {
    auto timer = m_timing.scope("output_s");
    writeResultArtifacts(partitionResult());
  }
  result.network = m_networkSize;
  result.threads = m_threads.budget();
  // Measured: serial trials use several threads too, in the recursive partition
  result.numThreadsUsed = m_control.largestTeam();
  return result;
}

void RunSession::prepareNetwork()
{
  checkNetworkNotEmpty();
  // Before anything is written, and when the network is read, which tells if it is higher-order
  preflightOutputTargets(m_config, higherOrderInput());
  recordIdentities();

  // The classification settles which files describe the network and how, so they are written
  // after it, and before the flow.
  classifyNetwork();
  writeNetwork(OutputPhase::BeforeFlow, "pre_run_output_s");
  calculateFlow();
  std::shared_ptr<const ColumnarLevel> leafLevel;
  if (m_config.columnarSearch)
    leafLevel = std::make_shared<const ColumnarLevel>(makeColumnarLeafLevel(m_network, m_config));
  initLeafNetwork(leafLevel);
  if (m_config.columnarSearch)
    m_columnar = std::make_unique<ColumnarRun>(m_search, std::move(leafLevel), m_network, haveInitialPartition(), m_timing);
  warnAboutOptionsNotApplied(m_config, m_network, haveInitialPartition(), m_search.objective().hasParameters());
  // The classification and the flow calculation have settled the settings that it hashes
  m_record.identities.configFingerprint = configFingerprint(m_config);
  writeNetwork(OutputPhase::AfterFlow, "post_flow_output_s");

  m_networkSize = { m_network.numNodes(), m_network.numLinks(), !m_config.isUndirectedClustering() };
  m_numTrialWorkers = planTrialWorkers();
  releaseNetwork();
}

void RunSession::checkNetworkNotEmpty()
{
  if (m_network.numNodes() == 0)
    m_network.postProcessInputData();
  if (m_network.numNodes() == 0)
    throw InfomapError(ExitCode::InputError, "Network is empty");
}

void RunSession::recordIdentities()
{
  m_record.baseSeed = m_baseSeed;
  m_record.haveBaseSeed = true;
  // The command line names its file in the settings. The bindings do not, and the network
  // knows what it was read from.
  m_record.identities.input = !m_config.networkFile.empty()
      ? identityFromRead(m_network.inputIdentity(), m_config.networkFile)
      : m_network.source().identity();
  m_record.identities.metaData = identityFromRead(m_network.metaDataIdentity(), m_config.metaDataFile);
}

HigherOrderInput RunSession::higherOrderInput() const
{
  const bool stateOutput = m_network.haveMemoryInput()
      || m_config.haveMemory()
      || m_network.higherOrderInputMethodCalled();
  return stateOutput ? HigherOrderInput::Yes : HigherOrderInput::No;
}

void RunSession::useDirectedFlow()
{
  // Only multilayer input with intra-layer links sets haveDirectedInput: the inter-layer links
  // break the symmetry, so the intra-layer links are expanded to both directions and run with
  // the directed model. That is the undirected multilayer flow. It replaces undirdir too, which
  // the warning tells. outdirdir and rawdir are not replaced.
  if (m_config.flowModel == FlowModel::undirdir)
    Console::warn(0, "The undirdir flow model has no effect on multilayer input with intra-layer links: the links are expanded to both directions and run with the directed model, which is the flow of the default undirected model.");
  Console::note(1, "Directed input found, changing flow model from '{}' to '{}'.", text::stringify(m_config.flowModel), text::stringify(FlowModel(FlowModel::directed)));
  m_record.replacedFlowModel = m_config.flowModel;
  m_record.isFlowModelReplaced = true;
  m_config.flowModel = FlowModel::directed;
}

void RunSession::classifyNetwork()
{
  auto timer = m_timing.scope("configure_network_s");
  // Read before setStateInput() below, which would otherwise make haveMemory()
  // true and change the predicate's answer mid-function.
  const bool useStateOutput = higherOrderInput() == HigherOrderInput::Yes;
  m_record.givenInputSettings = { m_config.stateInput, m_config.stateOutput, m_config.multilayerInput };
  m_record.areInputSettingsReplaced = true;
  // Before the run changes them after this network, as the next one is read with them
  m_network.setConfig(m_config);

  if (m_network.haveMemoryInput()) {
    Console::detail(1, "found higher-order network input, using the Map Equation for higher-order flows");
    m_config.setStateInput();

    if (m_network.isMultilayerNetwork() && !m_config.isMultilayerNetwork()) {
      m_config.setMultilayerInput();
    }
  } else {
    if (m_config.haveMemory() || m_network.higherOrderInputMethodCalled()) {
      Console::warn(0, "Higher-order network specified but no higher-order input found.");
    }
    Console::detail(1, "ordinary network input, using the Map Equation for first-order flows");
  }

  // Set from the shared predicate rather than inside either branch, so the
  // pre-flight's view of which artifacts a run writes cannot diverge from the
  // run's. The first-order branch turns it on too, for consistency, when
  // higher-order input was asked for but not found.
  if (useStateOutput) {
    m_config.setStateOutput();
  }

  if (m_network.haveDirectedInput() && m_config.isUndirectedFlow())
    useDirectedFlow();

  // Undirected flow walks every state link in both directions. That fits states that say only
  // where the walker is, as in a multilayer network, but not a memory network, where a state also
  // says where the walker came from: walked backwards, the link for the path 0 -> 2 -> 3 leaves
  // the walker at 2 in the state that came from 0. Warn rather than switch to directed, which
  // would make every link one-way and change what the input means. Multilayer input is left out:
  // its states are layers, and *Intra/*Inter input was made directed above.
  if (m_network.haveMemoryInput() && !m_network.isMultilayerNetwork() && m_config.isUndirectedFlow())
    Console::warn(0, "The {} flow model walks every state link in both directions. That suits states that say only where the walker is, but not a memory network, where a state also says where the walker came from and a backward step lands in a state with the wrong memory. Use --directed for a memory network.", text::stringify(m_config.flowModel));
}

void RunSession::calculateFlow()
{
  // The flow calculation reads the weights from the links as they are stored after this, and
  // writes the flow beside them.
  m_network.finalizeLinks();
  // The undirected coding reads a link a b and its opposite link b a as one link. The multilayer
  // expansion lists undirected links in both directions itself, so its links are read as entered.
  m_network.useUndirectedLinkView(m_config.flowModel == FlowModel::undirected && !m_config.isMultilayerNetwork());

  {
    auto timer = m_timing.scope("flow_calculation_s");
    flow::calculateFlow(m_network, m_config);
  }

  // Not only set, as the last network read into the same instance can have been bipartite
  m_config.bipartite = m_network.isBipartite();
}

void RunSession::initLeafNetwork(std::shared_ptr<const ColumnarLevel> leafLevel)
{
  {
    auto timer = m_timing.scope("init_network_s");
    m_search.initNetwork(m_network, std::move(leafLevel));
  }
  if (m_search.numLeafNodes() == 0)
    throw std::domain_error("No nodes to partition");

  m_flowSumsToOne = isFlowNormalized(m_config, m_network);
  m_search.setFlowSumsToOne(m_flowSumsToOne);
  checkFlow(m_search.root().data.flow, m_search.leafNodes(), m_config, m_network);
  if (m_network.numLinks() != 0)
    checkInvariants(m_search, "the flow calculation");
}

void RunSession::writeNetwork(OutputPhase phase, const char* timerName)
{
  auto timer = m_timing.scope(timerName);
  writeNetworkArtifacts(m_network, m_config, phase);
}

void RunSession::releaseNetwork()
{
  // A library may use the network again, and the workers of parallel trials read it
  if (m_config.isCLI && m_numTrialWorkers == 0) {
    m_network.clearLinks();
    m_network.clearNodes();
  }
}

void RunSession::readClusterData()
{
  if (m_config.clusterDataFile.empty())
    return;

  // The output has a column of layer ids only if the run is multilayer, which it is not when
  // the expansion of a multilayer network gives back the network. Read with the same test.
  const bool haveLayerIds = m_network.isMultilayerNetwork() && m_config.isMultilayerNetwork();
  m_clusterData.readClusterData(m_config.clusterDataFile, haveLayerIds ? &m_network.layerNodeToStateId() : nullptr);
}

void RunSession::resolveInitialPartition()
{
  const auto& partition = m_config.clusterDataFile.empty() ? m_initialPartition : m_clusterData.partition();
  m_haveInitialModules = m_config.clusterDataFile.empty() ? !partition.empty() : m_clusterData.format() == ClusterMap::Format::Clu;
  if (!m_haveInitialModules)
    return;
  auto resolved = resolvePartition(m_search, partition, &m_network.layerNodeToStateId());
  warnAboutDuplicateIds(resolved.duplicates, m_config);
  m_initialModules = std::move(resolved.modules);
}

bool RunSession::haveInitialPartition() const
{
  return !m_config.clusterDataFile.empty() || !m_initialPartition.empty() || !m_network.initialPartitionPaths().empty();
}

unsigned int RunSession::planTrialWorkers() const
{
  if (!m_config.parallelTrials)
    return 0;

  if (m_config.numTrials < 2) {
    Console::warn(0, "--parallel-trials requires --num-trials > 1; running trials serially.");
    return 0;
  }

#ifndef _OPENMP
  Console::warn(0, "--parallel-trials requires an OpenMP build; running trials serially.");
  return 0;
#else
  if (m_config.innerParallelization && !m_config.columnarSearch)
    Console::warn(0, "--parallel-trials ignores --inner-parallelization inside trial workers.");
  // Each worker holds its own leaf network, so the memory grows with them. The user sets their
  // number with the number of threads.
  const auto maxThreads = static_cast<unsigned int>(std::max(1, omp_get_max_threads()));
  const auto numWorkers = std::min(m_config.numTrials, maxThreads);
  Console console;
  Log() << "\n"
        << console.dim() << "  Parallel trials: " << numWorkers << " workers from "
        << maxThreads << " OpenMP threads (memory scales with workers; inner parallelization off)"
        << console.reset() << "\n";
  return numWorkers;
#endif
}

// ===================================================
// The trials
// ===================================================

RunResult RunSession::runTrials()
{
  RunResult result;
  m_record.codelengths.clear();

  const ScopedConfigSeed scopedSeed(m_config);

  unsigned int numTrialsSinceImprovement = 0;
  while (result.numTrials() < m_config.numTrials) {
    m_control.askInterruptHandler();
    m_control.throwIfInterrupted();
    const double previousBest = result.bestCodelength;
    runTrial(result);

    const bool improved = result.bestCodelength < previousBest * (1.0 - Config::convergeTolerance);
    numTrialsSinceImprovement = improved ? 0 : numTrialsSinceImprovement + 1;
    if (haveTrialsConverged(result.numTrials(), numTrialsSinceImprovement)) {
      result.stoppedEarly = true;
      break;
    }
  }
  return result;
}

bool RunSession::haveTrialsConverged(unsigned int numTrials, unsigned int numTrialsSinceImprovement) const
{
  return m_config.convergeTrials
      && numTrials >= Config::convergeMinTrials
      && numTrialsSinceImprovement >= Config::convergePatience;
}

unsigned long RunSession::trialSeed(unsigned int trialIndex) const
{
  return m_baseSeed + m_config.trialOffset + trialIndex;
}

void RunSession::seedTrial(PartitionSearch& search, unsigned int trialIndex) const
{
  const auto seed = trialSeed(trialIndex);
  search.getConfig().seedToRandomNumberGenerator = seed;
  search.reseed(static_cast<unsigned int>(seed));
}

void RunSession::runTrial(RunResult& result)
{
  const auto trialIndex = result.numTrials();
  seedTrial(m_search, trialIndex);
  m_search.reset();
  const Date startDate;
  Stopwatch timer(true);

  Console console;
  Log() << "\n"
        << console.cyan() << "Trial " << (trialIndex + 1) << "/" << m_config.numTrials << console.reset()
        << console.dim() << " started " << startDate << console.reset() << "\n";

  initTrialPartition(m_search);
  searchPartition(m_search, m_columnar ? &m_columnar->mainSearch() : nullptr, trialIndex);

  logTrialResult(trialIndex, timer.getElapsedTimeInSec());
  const auto levels = perLevelCodelength(m_search.root());
  const auto numLevels = static_cast<unsigned int>(levels.size());
  result.trials.push_back({ trialSeed(trialIndex), m_search.getHierarchicalCodelength(), m_search.numTopModules(), numLevels, 0, timer.getElapsedTimeInSec() });
  m_record.codelengths.push_back(m_search.getHierarchicalCodelength());

  if (m_config.printAllTrials && m_config.numTrials > 1) {
    auto outputTimer = m_timing.scope("output_s");
    writeResultArtifacts(partitionResult(), m_config.trialOffset + trialIndex + 1);
  }

  const bool isBest = m_search.getHierarchicalCodelength() < result.bestCodelength - 1e-10;
  if (m_columnar) {
    const auto trial = m_columnar->describe(trialIndex, m_search.getHierarchicalCodelength(), numLevels, m_columnar->mainSearch());
    m_columnar->addTrial(trial, isBest, result, [this] {
      m_search.root().sortChildrenOnFlow();
      return leafPaths(m_search);
    });
  }
  if (isBest) {
    std::ostringstream statistics;
    printPerLevelCodelength(levels, statistics);
    result.bestNumLevels = numLevels;
    result.bestStatistics = statistics.str();
    keepBestTrial(trialIndex, result);
  }
}

void RunSession::initTrialPartition(PartitionSearch& search) const
{
  const auto& paths = m_network.initialPartitionPaths();
  const bool isHard = m_config.clusterDataIsHard;

  if (!m_config.clusterDataFile.empty()) {
    if (!paths.empty())
      Console::note(0, "--cluster-data overrides embedded JSON initial-partition paths.");
    search.initPartition(m_clusterData, m_initialModules, isHard);
  } else if (m_haveInitialModules) {
    search.initPartition(m_initialModules, isHard);
  } else if (!paths.empty()) {
    // The path of each node or state in JSON input, read as those of a .tree file
    search.initTreeInput(paths, isHard, "nodes in embedded initial-partition paths");
  }
}

void RunSession::searchPartition(PartitionSearch& search, ColumnarSearch* columnar, unsigned int trialIndex) const
{
  if (columnar != nullptr && !m_config.noInfomap)
    columnar->run(m_columnar->isFlatFirst(trialIndex));
  else if (columnar != nullptr)
    columnar->scoreTree();
  else if (!m_config.noInfomap)
    search.run();
  else
    search.scoreTree();

  if (search.haveHardPartition()) {
    search.restoreHardPartition();
    // The hard modules were leaves while the run scored the tree, so their own codebooks
    // were not in its codelength. Score the tree that is returned.
    search.scoreTree();
  }

  checkNoNegativeModuleFlow(search.root(), search.rateScale());
  checkInvariants(search, "the finished tree");
}

void RunSession::logTrialResult(unsigned int trialIndex, double seconds) const
{
  Console console;
  Log() << "\n"
        << console.green() << "Done" << console.reset()
        << " trial " << (trialIndex + 1) << "/" << m_config.numTrials
        << " in " << seconds << "s"
        << " | codelength " << text::toPrecision(m_search.getHierarchicalCodelength()) << "\n";
}

void RunSession::keepBestTrial(unsigned int trialIndex, RunResult& result)
{
  result.bestCodelength = m_search.getHierarchicalCodelength();
  result.bestTrialIndex = trialIndex;
  m_search.root().sortChildrenOnFlow();
  auto outputTimer = m_timing.scope("output_s");
  if (!m_config.noFinalOutput)
    writeResultArtifacts(partitionResult());
  if (m_config.numTrials > 1)
    result.bestTree = leafPaths(m_search);
}

void RunSession::restoreBestTrial(const RunResult& result)
{
  const bool haveBestTree = !result.bestTreeNeedsRestore && result.bestTrialIndex + 1 == result.numTrials();
  if (result.numTrials() < 2 || haveBestTree || result.searchHasBestTree)
    return;

  // The log told about the output when the best trial ran
  Log::ScopedMute mute;
  {
    auto timer = m_timing.scope("best_restore_s");
    m_search.initTree(result.bestTree);
    orderTreeAsRows(m_search.root(), result.bestTree);
    if (m_columnar) {
      m_columnar->mainSearch().scoreNodes();
      m_search.setHierarchicalCodelength(result.bestCodelength);
    }
  }
  if (!m_config.noFinalOutput) {
    auto outputTimer = m_timing.scope("output_s");
    writeResultArtifacts(partitionResult()); // Again, for the total time in the header
  }
}

} // namespace infomap
