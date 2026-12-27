/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "RunSession.h"
#include "FlowChecks.h"
#include "RunWarnings.h"
#include "../core/InfoNode.h"
#include "../flow/FlowCalculator.h"
#include "../io/InfomapError.h"
#include "../io/RunMetadata.h"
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
#include <limits>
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

#ifdef _OPENMP
  // Clamp before the signed cast: the budget is unsigned, and a value above
  // INT_MAX would make omp_set_num_threads see a negative thread count.
  int asOpenMpThreadCount(unsigned int threads)
  {
    return static_cast<int>(std::min(threads, static_cast<unsigned int>(std::numeric_limits<int>::max())));
  }
#endif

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
    std::vector<std::pair<std::size_t, InfoNode*>> children;
    children.reserve(node.childDegree());
    for (InfoNode& child : node.children())
      children.emplace_back(orderChildrenAsRows(child, rowOfState), &child);
    std::stable_sort(children.begin(), children.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    node.releaseChildren();
    for (const auto& child : children)
      node.addChild(child.second);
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

NodePaths leafPaths(InfomapBase& infomap)
{
  NodePaths paths;
  paths.reserve(infomap.numLeafNodes());
  for (auto it(infomap.iterLeafNodes()); !it.isEnd(); ++it)
    paths.emplace_back(it->stateId, it.path());
  return paths;
}

RunResult InfomapBase::RunSession::run()
{
  resolveThreads();
#ifdef _OPENMP
  // Every parallel region of the run takes its number of threads from here. The scope lasts
  // for the whole run and gives the process its own number back.
  const ScopedOpenMpNumThreads scopedThreadBudget(asOpenMpThreadCount(m_threadBudget.threads));
#endif
  checkNetworkNotEmpty();
  // Before anything is written, and when the network is read, which tells if it is higher-order
  preflightOutputTargets(m_config, higherOrderInput());
  recordIdentities();

  // The classification settles which files describe the network and how, so they are written
  // after it, and before the flow.
  classifyNetwork();
  writeOutput(OutputPhase::BeforeFlow, "pre_run_output_s");
  calculateFlow();
  initLeafNetwork();
  warnAboutOptionsNotApplied(m_config, m_network, haveInitialPartition(), m_infomap.objective().hasParameters());
  // The classification and the flow calculation have settled the settings that it hashes
  m_infomap.m_configFingerprint = configFingerprint(m_config);
  writeOutput(OutputPhase::AfterFlow, "post_flow_output_s");

  m_networkSize.nodes = m_network.numNodes();
  m_networkSize.links = m_network.numLinks();
  // The links as the run treats them: undirdir keeps every link directed as given.
  m_networkSize.directed = !m_config.isUndirectedClustering();
  m_runParallelTrials = canRunParallelTrials();
  releaseNetwork();

  readClusterData();
  resolveInitialPartition();
  warnAboutLayerwiseStartNotApplied(m_config, m_infomap.haveVirtualLeafEdges(), haveInitialPartition());
  m_infomap.m_clusterDataIdentity = m_clusterData.identity();

  Console::detail(2, m_config.haveMemory() ? "run Infomap with memory" : "run Infomap");
  logThreads();

  RunResult result;
  {
    auto timer = m_timing.scope("trial_optimize_s");
    result = m_runParallelTrials ? runParallelTrials() : runTrials();
  }
  // Measured: serial trials use several threads too, in the recursive partition
  result.threadsUsed = m_infomap.m_largestTeam->load(std::memory_order_relaxed);
  return result;
}

// ===================================================
// Before the trials
// ===================================================

void InfomapBase::RunSession::resolveThreads()
{
  ThreadSources sources = readThreadSourcesFromEnv();
  sources.explicitThreads = m_config.numThreads; // 0 = auto
  m_threadBudget = resolveThreadBudget(sources);
  m_numCpusInSet = sources.cpusetCount;
  if (m_threadBudget.threads > 1)
    noteThreadPoolStarted();
}

void InfomapBase::RunSession::checkNetworkNotEmpty()
{
  if (m_network.numNodes() == 0)
    m_network.postProcessInputData();
  if (m_network.numNodes() == 0)
    throw InfomapError(ExitCode::InputError, "Network is empty");
}

void InfomapBase::RunSession::recordIdentities()
{
  m_infomap.m_baseSeed = m_baseSeed;
  m_infomap.m_haveBaseSeed = true;
  // The command line names its file in the settings. The bindings do not, and the instance
  // recorded what they read.
  m_infomap.m_inputIdentity = !m_config.networkFile.empty()
      ? identityFromRead(m_network.inputIdentity(), m_config.networkFile)
      : m_infomap.m_inputIdentityFromRead;
  m_infomap.m_metaDataIdentity = identityFromRead(m_network.metaDataIdentity(), m_config.metaDataFile);
}

HigherOrderInput InfomapBase::RunSession::higherOrderInput() const
{
  const bool stateOutput = m_network.haveMemoryInput()
      || m_config.haveMemory()
      || m_network.higherOrderInputMethodCalled();
  return stateOutput ? HigherOrderInput::Yes : HigherOrderInput::No;
}

void InfomapBase::RunSession::classifyNetwork()
{
  auto timer = m_timing.scope("configure_network_s");
  // Read before setStateInput() below, which would otherwise make haveMemory()
  // true and change the predicate's answer mid-function.
  const bool useStateOutput = higherOrderInput() == HigherOrderInput::Yes;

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

  if (m_network.haveDirectedInput() && m_config.isUndirectedFlow()) {
    // Only multilayer input with intra-layer links sets haveDirectedInput: the inter-layer links
    // break the symmetry, so the intra-layer links are expanded to both directions and run with
    // the directed model. That is the undirected multilayer flow. It replaces undirdir too, which
    // the warning tells. outdirdir and rawdir are not replaced.
    if (m_config.flowModel == FlowModel::undirdir)
      Console::warn(0, "The undirdir flow model has no effect on multilayer input with intra-layer links: the links are expanded to both directions and run with the directed model, which is the flow of the default undirected model.");
    Console::note(1, "Directed input found, changing flow model from '{}' to '{}'.", m_config.flowModel, FlowModel(FlowModel::directed));
    m_config.flowModel = FlowModel::directed;
  }

  // Undirected flow walks every state link in both directions. That fits states that say only
  // where the walker is, as in a multilayer network, but not a memory network, where a state also
  // says where the walker came from: walked backwards, the link for the path 0 -> 2 -> 3 leaves
  // the walker at 2 in the state that came from 0. Warn rather than switch to directed, which
  // would make every link one-way and change what the input means. Multilayer input is left out:
  // its states are layers, and *Intra/*Inter input was made directed above.
  if (m_network.haveMemoryInput() && !m_network.isMultilayerNetwork() && m_config.isUndirectedFlow())
    Console::warn(0, "The {} flow model walks every state link in both directions. That suits states that say only where the walker is, but not a memory network, where a state also says where the walker came from and a backward step lands in a state with the wrong memory. Use --directed for a memory network.", m_config.flowModel);
  m_network.setConfig(m_config);
}

void InfomapBase::RunSession::calculateFlow()
{
  // The flow calculation reads the weights from the links as they are stored after this, and
  // writes the flow beside them.
  m_network.finalizeLinks();
  // The undirected coding reads a link a b and its opposite link b a as one link. The multilayer
  // expansion lists undirected links in both directions itself, so its links are read as entered.
  m_network.useUndirectedLinkView(m_config.flowModel == FlowModel::undirected && !m_config.isMultilayerNetwork());

  {
    auto timer = m_timing.scope("flow_calculation_s");
    infomap::calculateFlow(m_network, m_config);
  }

  if (m_network.isBipartite())
    m_config.bipartite = true;
}

void InfomapBase::RunSession::initLeafNetwork()
{
  {
    auto timer = m_timing.scope("init_network_s");
    m_infomap.initNetwork(m_network);
  }
  if (m_infomap.numLeafNodes() == 0)
    throw std::domain_error("No nodes to partition");

  m_infomap.m_flowSumsToOne = isFlowNormalized(m_config, m_network);
  checkFlow(m_infomap.root().data.flow, m_infomap.leafNodes(), m_config, m_network);
  if (m_network.numLinks() != 0)
    m_infomap.checkInvariants(m_infomap.root(), "the flow calculation");
}

void InfomapBase::RunSession::writeOutput(OutputPhase phase, const char* timerName)
{
  auto timer = m_timing.scope(timerName);
  writeOutputArtifacts(m_infomap, m_network, phase);
}

void InfomapBase::RunSession::releaseNetwork()
{
  // A library may use the network again, and the workers of parallel trials read it
  if (m_config.isCLI && !m_runParallelTrials) {
    m_network.clearLinks();
    m_network.clearNodes();
  }
}

void InfomapBase::RunSession::readClusterData()
{
  if (m_config.clusterDataFile.empty())
    return;

  // The output has a column of layer ids only if the run is multilayer, which it is not when
  // the expansion of a multilayer network gives back the network. Read with the same test.
  const bool haveLayerIds = m_network.isMultilayerNetwork() && m_config.isMultilayerNetwork();
  m_clusterData.readClusterData(m_config.clusterDataFile, haveLayerIds ? &m_network.layerNodeToStateId() : nullptr);
}

void InfomapBase::RunSession::resolveInitialPartition()
{
  const auto& partition = m_config.clusterDataFile.empty() ? m_infomap.m_initialPartition : m_clusterData.partition();
  m_haveInitialModules = m_config.clusterDataFile.empty() ? !partition.empty() : m_clusterData.extension() == "clu";
  if (!m_haveInitialModules)
    return;
  auto resolved = m_infomap.resolvePartition(partition, m_network);
  warnAboutDuplicateIds(resolved.duplicates, m_config);
  m_initialModules = std::move(resolved.modules);
}

bool InfomapBase::RunSession::haveInitialPartition() const
{
  return !m_config.clusterDataFile.empty() || !m_infomap.m_initialPartition.empty() || !m_network.initialPartitionPaths().empty();
}

bool InfomapBase::RunSession::canRunParallelTrials() const
{
  if (!m_config.parallelTrials)
    return false;

  if (m_config.numTrials < 2) {
    Console::warn(0, "--parallel-trials requires --num-trials > 1; running trials serially.");
    return false;
  }

#ifndef _OPENMP
  Console::warn(0, "--parallel-trials requires an OpenMP build; running trials serially.");
  return false;
#else
  if (m_config.innerParallelization)
    Console::warn(0, "--parallel-trials ignores --inner-parallelization inside trial workers.");
  Console console;
  Log() << "\n"
        << console.dim() << "  Parallel trials: " << numParallelTrialWorkers() << " workers from "
        << omp_get_max_threads() << " OpenMP threads (memory scales with workers; inner parallelization off)"
        << console.reset() << "\n";
  return true;
#endif
}

unsigned int InfomapBase::RunSession::numParallelTrialWorkers() const
{
#ifdef _OPENMP
  // Each worker holds its own leaf network, so the memory grows with them. The user sets their
  // number with the number of threads.
  const auto maxThreads = static_cast<unsigned int>(std::max(1, omp_get_max_threads()));
  return std::max(1u, std::min(m_config.numTrials, maxThreads));
#else
  return 1;
#endif
}

void InfomapBase::RunSession::logThreads() const
{
#ifdef _OPENMP
  // Prefer the cpuset size (the actual allocation under Linux/SLURM) over
  // omp_get_num_procs(), which ignores affinity; fall back when unknown.
  const unsigned int cpus = m_numCpusInSet > 0 ? m_numCpusInSet : static_cast<unsigned int>(std::max(1, omp_get_num_procs()));
  const char* source = threadSourceName(m_threadBudget.source);
  const char* innerState = m_config.innerParallelization ? "enabled" : "disabled";
  Console console;
  console.section("Threads");
  console.metric("CPUs available", fmt::to_string(cpus));
  console.metric("Thread budget", fmt::format(FMT_STRING("{} ({})"), m_threadBudget.threads, source));
  console.metric("Inner parallelization", innerState);

  // Oversubscription warnings (only meaningful when cpuset is known, i.e. Linux).
  // Warn whenever the *resolved* budget exceeds the cpuset, regardless of source
  // (explicit --num-threads, INFOMAP_NUM_THREADS, SLURM_CPUS_PER_TASK, OMP_NUM_THREADS).
  if (m_numCpusInSet > 0 && m_threadBudget.threads > m_numCpusInSet) {
    Console::warn(0, "Thread budget {} ({}) exceeds the available cpuset of {} CPUs; this may oversubscribe the node.", m_threadBudget.threads, source, m_numCpusInSet);
  }
  if (m_threadBudget.source == ThreadSource::ForkedProcess && m_config.numThreads > 1) {
    Console::warn(0, "--num-threads {} is not used: this process was forked from one that had already run on several threads, and can only run on one.", m_config.numThreads);
  }
  if (m_numCpusInSet > 0) {
    const unsigned int innerThreads = (m_config.innerParallelization && !m_runParallelTrials) ? m_threadBudget.threads : 1;
    const unsigned int numTrialWorkers = m_runParallelTrials ? numParallelTrialWorkers() : 1;
    const unsigned int demand = numTrialWorkers * innerThreads;
    if (demand > m_numCpusInSet) {
      Console::warn(0, "{} trial workers × {} inner threads = {} exceeds the available cpuset of {} CPUs.", numTrialWorkers, innerThreads, demand, m_numCpusInSet);
    }
  }
#endif
}

// ===================================================
// The trials
// ===================================================

RunResult InfomapBase::RunSession::runTrials()
{
  RunResult result;
  m_infomap.m_codelengths.clear();
  m_timing.resetTrials(m_config.numTrials);

  const ScopedConfigSeed scopedSeed(m_config);

  unsigned int numTrialsSinceImprovement = 0;
  while (result.numTrials < m_config.numTrials) {
    m_infomap.pollInterrupt();
    const double previousBest = result.bestCodelength;
    runTrial(result.numTrials, result);
    ++result.numTrials;

    const bool improved = result.bestCodelength < previousBest * (1.0 - Config::convergeTolerance);
    numTrialsSinceImprovement = improved ? 0 : numTrialsSinceImprovement + 1;
    if (haveTrialsConverged(result.numTrials, numTrialsSinceImprovement)) {
      result.stoppedEarly = true;
      break;
    }
  }
  return result;
}

bool InfomapBase::RunSession::haveTrialsConverged(unsigned int numTrials, unsigned int numTrialsSinceImprovement) const
{
  return m_config.convergeTrials
      && numTrials >= Config::convergeMinTrials
      && numTrialsSinceImprovement >= Config::convergePatience;
}

unsigned long InfomapBase::RunSession::trialSeed(unsigned int trialIndex) const
{
  return m_baseSeed + m_config.trialOffset + trialIndex;
}

void InfomapBase::RunSession::seedTrial(InfomapBase& infomap, unsigned int trialIndex) const
{
  const auto seed = trialSeed(trialIndex);
  infomap.getConfig().seedToRandomNumberGenerator = seed;
  infomap.reseed(static_cast<unsigned int>(seed));
}

void InfomapBase::RunSession::runTrial(unsigned int trialIndex, RunResult& result)
{
  seedTrial(m_infomap, trialIndex);
  m_infomap.removeModules();
  // The last trial can leave the terms of the objective for a network of modules
  m_infomap.restoreLeafNetworkTerms();
  const Date startDate;
  Stopwatch timer(true);

  Console console;
  Log() << "\n"
        << console.cyan() << "Trial " << (trialIndex + 1) << "/" << m_config.numTrials << console.reset()
        << console.dim() << " started " << startDate << console.reset() << "\n";

  initTrialPartition(m_infomap);
  searchPartition(m_infomap);

  logTrialResult(trialIndex, timer.getElapsedTimeInSec());
  m_infomap.m_codelengths.push_back(m_infomap.codelength());
  result.numTopModules.push_back(m_infomap.numTopModules());

  std::vector<detail::PerLevelStat> perLevelStats;
  aggregatePerLevelCodelength(m_infomap.root(), perLevelStats);
  m_timing.recordTrial(trialIndex, 0, trialSeed(trialIndex), timer.getElapsedTimeInSec(), m_infomap.codelength(), m_infomap.numTopModules(), static_cast<unsigned int>(perLevelStats.size()));

  if (m_config.printAllTrials && m_config.numTrials > 1) {
    auto outputTimer = m_timing.scope("output_s");
    m_infomap.writeResult(static_cast<int>(m_config.trialOffset + trialIndex + 1));
  }

  if (m_infomap.codelength() < result.bestCodelength - 1e-10) {
    std::ostringstream statistics;
    result.bestNumLevels = printPerLevelCodelength(perLevelStats, statistics);
    result.bestStatistics = statistics.str();
    keepBestTrial(trialIndex, result);
  }
}

void InfomapBase::RunSession::initTrialPartition(InfomapBase& infomap) const
{
  const auto& paths = m_network.initialPartitionPaths();
  const bool isHard = m_config.clusterDataIsHard;

  if (!m_config.clusterDataFile.empty()) {
    if (!paths.empty())
      Console::note(0, "--cluster-data overrides embedded JSON initial-partition paths.");
    infomap.initPartition(m_clusterData, isHard, m_haveInitialModules ? &m_initialModules : nullptr);
  } else if (m_haveInitialModules) {
    infomap.initPartition(m_initialModules, isHard);
  } else if (!paths.empty()) {
    // The path of each node or state in JSON input, read as those of a .tree file
    unsigned int numNodesNotInNetwork = 0;
    const auto tree = infomap.normalizeTreePaths(paths, numNodesNotInNetwork);
    if (numNodesNotInNetwork > 0)
      Console::note(1, "{} nodes in embedded initial-partition paths not found in network.", numNodesNotInNetwork);
    // --two-level keeps only the top-level module, so a ragged tree is fine there.
    if (!m_config.twoLevel)
      InfomapBase::validateClusterDataTreeShape(tree);
    infomap.initTreeInput(tree, isHard);
  }
}

void InfomapBase::RunSession::searchPartition(InfomapBase& infomap) const
{
  if (!m_config.noInfomap)
    infomap.runPartition();
  else
    infomap.m_hierarchicalCodelength = infomap.calcCodelengthOnTree(infomap.root(), true);

  if (infomap.haveHardPartition()) {
    infomap.restoreHardPartition();
    // The hard modules were leaves while the run scored the tree, so their own codebooks
    // were not in its codelength. Score the tree that is returned.
    infomap.m_hierarchicalCodelength = infomap.calcCodelengthOnTree(infomap.root(), true);
  }

  checkNoNegativeModuleFlow(infomap.root(), infomap.rateScale());
  infomap.checkInvariants(infomap.root(), "the finished tree");
}

void InfomapBase::RunSession::logTrialResult(unsigned int trialIndex, double seconds) const
{
  Console console;
  Log() << "\n"
        << console.green() << "Done" << console.reset()
        << " trial " << (trialIndex + 1) << "/" << m_config.numTrials
        << " in " << seconds << "s"
        << " | codelength " << io::toPrecision(m_infomap.codelength()) << "\n";
}

void InfomapBase::RunSession::keepBestTrial(unsigned int trialIndex, RunResult& result)
{
  result.bestCodelength = m_infomap.codelength();
  result.bestTrialIndex = trialIndex;
  m_infomap.root().sortChildrenOnFlow();
  auto outputTimer = m_timing.scope("output_s");
  if (!m_config.noFinalOutput)
    m_infomap.writeResult();
  if (m_config.numTrials > 1)
    result.bestTree = leafPaths(m_infomap);
}

void InfomapBase::RunSession::restoreBestTrial(const RunResult& result)
{
  const bool haveBestTree = !result.bestTreeNeedsRestore && result.bestTrialIndex + 1 == result.numTrials;
  if (result.numTrials < 2 || haveBestTree)
    return;

  // The log told about the output when the best trial ran
  Log::ScopedMute mute;
  {
    auto timer = m_timing.scope("best_restore_s");
    m_infomap.initTree(result.bestTree);
    orderTreeAsRows(m_infomap.root(), result.bestTree);
  }
  if (!m_config.noFinalOutput) {
    auto outputTimer = m_timing.scope("output_s");
    m_infomap.writeResult(); // Again, for the total time in the header
  }
}

} // namespace infomap
