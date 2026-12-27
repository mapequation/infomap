/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "InfomapBase.h"
#include "InfoNode.h"
#include "FlowData.h"
#include "../io/InfomapError.h"
#include "../io/RunReport.h"
#include "../io/RunMetadata.h"
#include "../io/SafeFile.h"
#include "../io/OutputPlan.h"
#include "../io/TrialResults.h"
#include "../utils/FlowCalculator.h"
#include "../utils/MemoryUsage.h"
#include "../utils/Console.h"
#include "../utils/ThreadConfig.h"
#include "../utils/TimingRegistry.h"
#include "../utils/convert.h"
#include "../utils/FaultInjection.h"
#include "../utils/format.h"
#include "../utils/formatters.h"

#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <limits>
#include <unordered_map>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <mutex>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace infomap {

namespace {

  void printPrettyStart(const Config& config, const Date& startDate, unsigned int numInitialModuleIds)
  {
    Console console;
    Log().print("{}Infomap v{}{}\n", console.bold(), INFOMAP_VERSION, console.reset());
    Log().print("{}{} started {}{}\n", console.dim(), console.branch(), startDate, console.reset());
    Log().print("{} Input      {}\n", console.bullet(), config.networkFile);
    Log().print("{} Output     {}\n", console.bullet(), config.noFileOutput ? "disabled" : config.outDirectory);
    if (!config.parsedOptions.empty()) {
      Log().print("{} Options    ", console.bullet());
      for (unsigned int i = 0; i < config.parsedOptions.size(); ++i) {
        if (i > 0)
          Log() << ", ";
        Log() << config.parsedOptions[i];
      }
      Log() << "\n";
    }
    if (numInitialModuleIds > 0) {
      Log().print("{} Initial    {} module ids\n", console.bullet(), numInitialModuleIds);
    }
    Log() << "\n";
  }

  void printPrettyEnd(const Date& endDate, const Stopwatch& elapsedTime)
  {
    Console console;
    Log().print("\n{}Finished {} in {}{}\n", console.dim(), endDate, elapsedTime, console.reset());
  }

  void printPrettyTrialTable(const std::vector<double>& codelengths, const std::vector<unsigned int>& numTopModules)
  {
    Console console;
    // Mark the single global best (the first trial reaching the minimum
    // codelength); other trials sharing that minimum are "tie". The previous
    // running comparison flagged every new minimum — including trial 1 — as
    // "best".
    const double bestCodelength = codelengths.empty() ? 0.0 : *std::min_element(codelengths.begin(), codelengths.end());
    bool markedBest = false;
    Log().print("  {}Trial  Codelength     Top modules  Best{}\n", console.dim(), console.reset());
    for (unsigned int i = 0; i < codelengths.size(); ++i) {
      const bool isMin = std::abs(codelengths[i] - bestCodelength) < 1e-10;
      const bool isBest = isMin && !markedBest;
      const bool isTie = isMin && markedBest;
      if (isBest)
        markedBest = true;
      Log().print("  {:>5}  {:>12}  {:>11}  {}{}{}\n",
                  i + 1,
                  io::toPrecision(codelengths[i]),
                  numTopModules[i],
                  isBest ? console.green() : isTie ? console.yellow()
                                                   : "",
                  isBest ? "best" : isTie ? "tie"
                                          : "",
                  console.reset());
    }
  }

#ifdef _OPENMP
  class ScopedOpenMpMaxActiveLevels {
  public:
    explicit ScopedOpenMpMaxActiveLevels(int value)
        : m_previous(omp_get_max_active_levels())
    {
      omp_set_max_active_levels(value);
    }

    ~ScopedOpenMpMaxActiveLevels()
    {
      omp_set_max_active_levels(m_previous);
    }

  private:
    int m_previous;
  };

  // The run's thread budget goes into the OpenMP nthreads-var ICV so every
  // parallel region inherits it, but that ICV belongs to the process, not to us.
  // An embedding host that limits OpenMP programmatically -- threadpoolctl, a BLAS
  // wrapper, torch -- had its limit replaced by one run and never given back, for
  // the rest of the process. Restore it the same way the neighbouring guard above
  // restores max-active-levels.
  class ScopedOpenMpNumThreads {
  public:
    explicit ScopedOpenMpNumThreads(int value)
        : m_previous(omp_get_max_threads())
    {
      omp_set_num_threads(value);
    }

    ~ScopedOpenMpNumThreads()
    {
      omp_set_num_threads(m_previous);
    }

  private:
    int m_previous;
  };

  // Clamp before the signed cast: the budget is unsigned, and a value above
  // INT_MAX would make omp_set_num_threads see a negative thread count.
  int asOpenMpThreadCount(unsigned int threads)
  {
    return static_cast<int>(std::min(threads, static_cast<unsigned int>(std::numeric_limits<int>::max())));
  }
#endif

  // The serial trial loop moves the config seed to the current trial's seed (see
  // RunSession::seedTrial), but everything downstream of the loop -- the run
  // manifest, the config fingerprint, the shard file's base_seed -- must report
  // the seed the user asked for. Give it back on the way out, including when a
  // trial throws or the run is interrupted.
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

  // restoreBestResult rebuilds the best trial with initTree from rows taken off its
  // flow-sorted tree. initTree's two-level shortcut goes through initPartition, which
  // creates the modules in node id order, so the restored tree came back unsorted and
  // its module ids depended on the trial count. Put it back in the order the
  // trial had. That is the flow order, ties included, which sorting on flow again
  // would not promise. A deeper tree is already rebuilt in row order.
  void orderTreeAsRows(InfoNode& root, const NodePaths& tree)
  {
    std::unordered_map<unsigned int, std::size_t> rowOfState;
    rowOfState.reserve(tree.size());
    for (std::size_t row = 0; row < tree.size(); ++row)
      rowOfState.emplace(tree[row].first, row);
    orderChildrenAsRows(root, rowOfState);
  }

  // Flow-weighted effective number of top modules: the perplexity 2^H of the
  // top modules' flow distribution, as in the Python effective_num_top_modules.
  double effectiveNumTopModules(const InfoNode& root)
  {
    double entropy = 0.0;
    for (const auto& module : root)
      entropy -= infomath::plogp(module.data.flow);
    return std::exp2(entropy);
  }

  // The identity the reader of `path` recorded. The file is opened again only if this
  // network never read it, as when a caller built the network and also named a file.
  InputIdentity identityFromRead(const InputIdentity& read, const std::string& path)
  {
    return read.path == path ? read : inputIdentity(path);
  }

} // namespace

// One run of a main Infomap: the input and the flow, the trials, and the reports.
class InfomapBase::RunSession {
public:
  struct Result {
    std::ostringstream bestSolutionStatistics;
    unsigned int bestNumLevels = 0;
    double bestHierarchicalCodelength = std::numeric_limits<double>::max();
    NodePaths bestTree;
    unsigned int bestTrialIndex = 0;
    unsigned int threadsUsed = 1;
    bool bestTreeNeedsRestore = false;
  };

  RunSession(InfomapBase& infomap, Network& network, TimingRegistry& timing) : m_infomap(infomap), m_network(network), m_timing(timing) {}

  Result run()
  {
    {
      // Resolve the thread budget once for the whole run. RunSession is only
      // constructed for the main Infomap (run(Network&) requires isMainInfomap),
      // so this fires exactly once, before any OpenMP region.
      ThreadSources threadSources = readThreadSourcesFromEnv();
      threadSources.explicitThreads = m_infomap.getConfig().numThreads; // 0 = auto
      m_threadBudget = resolveThreadBudget(threadSources);
      m_cpusetCount = threadSources.cpusetCount;
      if (m_threadBudget.threads > 1)
        noteThreadPoolStarted();
    }
#ifdef _OPENMP
    // Publishing the budget as the process-global max lets every parallel region
    // (recursive partition, parallel trials, inner parallelization) inherit it
    // through its existing omp_get_max_threads() call. Function scope on purpose:
    // the budget has to hold for the whole run, and the guard has to give the ICV
    // back on the way out -- including when a run throws.
    const ScopedOpenMpNumThreads scopedThreadBudget(asOpenMpThreadCount(m_threadBudget.threads));
#endif
    // After validateNetwork(), because the pre-flight needs to know whether the
    // input is higher-order and that is only settled once the network is read and
    // post-processed -- a multilayer file has no state nodes at all until then.
    // Still ahead of every writer, which is what the check exists for.
    validateNetwork();
    preflightOutputTargets(m_infomap.getConfig(), higherOrderInput());
    // Before the first seedTrial, so this is the seed the run was asked for.
    m_infomap.m_baseSeed = m_infomap.getConfig().seedToRandomNumberGenerator;
    m_infomap.m_haveBaseSeed = true;
    // The identity of what this run reads, captured before anything is written
    // so the headers, the JSON tree and the manifest agree. The network
    // path is the CLI's networkFile, or the file the bindings' readInputData
    // last read; an in-memory network has none.
    // The CLI names its file in the config; the bindings hashed theirs when they
    // read it, which is also where a multi-file union was already resolved to
    // "unknown" (InfomapWrapper::readInputData).
    m_infomap.m_inputIdentity = !m_infomap.getConfig().networkFile.empty()
        ? identityFromRead(m_network.inputIdentity(), m_infomap.getConfig().networkFile)
        : m_infomap.m_inputIdentityFromRead;
    m_infomap.m_metaDataIdentity = identityFromRead(m_network.metaDataIdentity(), m_infomap.getConfig().metaDataFile);
    {
      auto timer = m_timing.scope("configure_network_s");
      configureNetworkMode();
    }
    // After configureNetworkMode(), not before it. These artifacts describe the
    // network as read, but the config that names and labels them is only finished
    // by the classification: state output decides whether the Pajek dump is the
    // `_states_as_physical` one, and the flow model decides whether it declares
    // `*Edges` or `*Arcs`. Written earlier, a multilayer run produced a dump named
    // and labelled as a first-order undirected network while the run itself had
    // already expanded the links to directed. Still before any flow is computed,
    // which is what the phase means.
    {
      auto timer = m_timing.scope("pre_run_output_s");
      writeOutputArtifacts(m_infomap, m_network, OutputPhase::BeforeFlow);
    }
    calculateFlowAndInitNetwork();
    // Only now: configureNetworkMode() and the flow calculation settle flowModel
    // and bipartite, both of which the canonical config hashes. Taken earlier,
    // the fingerprint would not hash the config the manifest publishes beside
    // it, and would disagree with the trial-results fingerprint.
    m_infomap.m_configFingerprint = configFingerprint(m_infomap.getConfig());
    {
      auto timer = m_timing.scope("post_flow_output_s");
      writeOutputArtifacts(m_infomap, m_network, OutputPhase::AfterFlow);
    }
    m_reportNetwork.nodes = m_network.numNodes();
    m_reportNetwork.links = m_network.numLinks();
    // The links as the run treats them: undirdir keeps every link directed as given.
    m_reportNetwork.directed = !m_infomap.getConfig().isUndirectedClustering();
    m_runParallelTrials = selectParallelTrialMode();
    m_trialWorkers = m_runParallelTrials ? parallelTrialWorkers() : 1;
    releaseInputNetworkIfCli();
    readClusterData();
    resolveInitialPartition();
    warnOnLayerwiseStartNotApplied();
    m_infomap.m_clusterDataIdentity = m_clusterData.identity();
    logRunPartitionStart();
    Result result;
    {
      auto timer = m_timing.scope("trial_optimize_s");
      result = runTrials();
    }
    // Measured, not m_trialWorkers: a serial-trial run still takes its whole
    // budget into the recursive partition and --inner-parallelization.
    result.threadsUsed = m_infomap.m_largestTeam->load(std::memory_order_relaxed);
    return result;
  }

  void printSummary(const Result& result)
  {
    if (!m_infomap.isMainInfomap()) {
      return;
    }

    if (m_trialsRun > 1) {
      restoreBestResult(result);
    }

    auto summaryTimer = m_timing.scope("summary_s");

    Console console;
    console.section(fmt::format(FMT_STRING("Summary after {}{}"), m_trialsRun, m_trialsRun > 1 ? " trials" : " trial"));
    if (m_autoStopped) {
      const unsigned int patience = Config::convergePatience;
      Console::detail(0, "auto: stopped after {} trials (no improvement in last {})", m_trialsRun, patience);
    }
    std::string codelengthRange;
    std::string topModulesRange;
    if (m_trialsRun > 1) {
      double averageCodelength = 0.0;
      double minCodelength = m_infomap.m_codelengths[0];
      double maxCodelength = m_infomap.m_codelengths[0];
      double averageNumTopModules = 0.0;
      auto minNumTopModules = m_infomap.m_numTopModules[0];
      auto maxNumTopModules = m_infomap.m_numTopModules[0];
      printPrettyTrialTable(m_infomap.m_codelengths, m_infomap.m_numTopModules);
      for (unsigned int i = 0; i < m_trialsRun; ++i) {
        averageCodelength += m_infomap.m_codelengths[i];
        minCodelength = std::min(minCodelength, m_infomap.m_codelengths[i]);
        maxCodelength = std::max(maxCodelength, m_infomap.m_codelengths[i]);
        averageNumTopModules += m_infomap.m_numTopModules[i];
        minNumTopModules = std::min(minNumTopModules, m_infomap.m_numTopModules[i]);
        maxNumTopModules = std::max(maxNumTopModules, m_infomap.m_numTopModules[i]);
      }
      averageCodelength /= m_trialsRun;
      averageNumTopModules /= m_trialsRun;
      codelengthRange = fmt::format(FMT_STRING("{} / {} / {}"), io::toPrecision(minCodelength), io::toPrecision(averageCodelength), io::toPrecision(maxCodelength));
      topModulesRange = fmt::format(FMT_STRING("{} / {} / {}"), minNumTopModules, io::toPrecision(averageNumTopModules, 1, true), maxNumTopModules);
      console.metric("Codelength min/avg/max", codelengthRange);
      console.metric("Top modules min/avg/max", topModulesRange);
    }
    console.metric("Nodes", fmt::to_string(m_infomap.numLeafNodes()));
    console.metric("Links", fmt::to_string(m_network.numLinks()));
    console.metric("Average degree", io::toPrecision(m_network.numLinks() * 2.0 / m_infomap.numLeafNodes(), 1, true));
    console.metric("Top modules", fmt::format(FMT_STRING("{} ({} non-trivial, {} effective)"), m_infomap.numTopModules(), m_infomap.numNonTrivialTopModules(), io::toPrecision(effectiveNumTopModules(m_infomap.root()), 1, true)));
    console.metric("Levels", fmt::to_string(result.bestNumLevels));
    console.metric("One-level codelength", io::toPrecision(m_infomap.getReferenceOneLevelCodelength()));
    console.metric("Best codelength", io::toPrecision(result.bestHierarchicalCodelength));
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    if (m_infomap.getConfig().lossy) {
      console.metric("Objective J", io::toPrecision(result.bestHierarchicalCodelength));
      console.metric("Lossy rate", io::toPrecision(m_infomap.getLossyRate()));
      console.metric("Lossy distortion", io::toPrecision(m_infomap.getLossyDistortion()));
      console.metric("Lambda", io::toPrecision(m_infomap.getConfig().lossyLambda));
      const auto noise = m_infomap.noiseTopModules();
      std::string noiseSummary = std::to_string(noise.size()) + " of " + std::to_string(m_infomap.numTopModules());
      if (!noise.empty()) {
        noiseSummary += " (index:";
        for (auto i : noise)
          noiseSummary += " " + std::to_string(i);
        noiseSummary += ")";
      }
      console.metric("Noise modules", noiseSummary);
    }
#endif
    console.metric("Relative savings", fmt::format(FMT_STRING("{}%"), io::toPrecision(m_infomap.getRelativeCodelengthSavings() * 100, 2, true)));
    Log() << "\n";
    Log().print("{}\n", result.bestSolutionStatistics.str());
  }

private:
  Result runTrials()
  {
    Result result;
    m_infomap.m_codelengths.clear();
    m_infomap.m_numTopModules.clear();
    m_timing.resetTrials(m_numTrials);

    if (m_runParallelTrials) {
      return runTrialsInParallel();
    }

    // The serial paths below reseed the config per trial; give the run's base
    // seed back once the loop is done. Constructed before the first seedTrial,
    // so what it captures is the base seed.
    const ScopedConfigSeed scopedSeed(m_infomap.getConfig());

    if (m_convergeTrials) {
      runTrialsUntilConverged(result);
    } else {
      for (unsigned int i = 0; i < m_numTrials; ++i) {
        m_infomap.pollInterrupt();
        runTrial(i, result);
      }
    }

    return result;
  }

  // --converge: m_numTrials is a cap. Run trials sequentially and stop once the
  // best codelength has plateaued — no improvement beyond a relative tolerance
  // for `convergePatience` consecutive trials, after a `convergeMinTrials` floor.
  // The decision depends only on the deterministic per-trial codelengths, so the
  // trial count and result are reproducible for a given input + seed.
  void runTrialsUntilConverged(Result& result)
  {
    unsigned int trialsSinceImprovement = 0;
    unsigned int i = 0;
    for (; i < m_numTrials; ++i) {
      m_infomap.pollInterrupt();
      const double bestBefore = result.bestHierarchicalCodelength;
      runTrial(i, result);

      const bool improved = result.bestHierarchicalCodelength < bestBefore * (1.0 - Config::convergeTolerance);
      trialsSinceImprovement = improved ? 0 : trialsSinceImprovement + 1;

      if (i + 1 >= Config::convergeMinTrials && trialsSinceImprovement >= Config::convergePatience) {
        m_autoStopped = true;
        ++i;
        break;
      }
    }
    m_trialsRun = i;
  }

  Result runTrialsInParallel()
  {
    Result result;
    result.bestTreeNeedsRestore = true;
    const unsigned int numWorkers = parallelTrialWorkers();

    std::vector<double> codelengths(m_numTrials, std::numeric_limits<double>::max());
    std::vector<unsigned int> numTopModules(m_numTrials, 0);
    // The error of the lowest failing trial. No exception may leave the parallel
    // loop, so it is kept here and reported once the workers have joined.
    std::exception_ptr firstError;
    unsigned int firstErrorTrial = 0;
    std::mutex bestResultMutex;
    // result.bestHierarchicalCodelength, readable without the lock so a trial that
    // cannot win skips building its tree. Written under bestResultMutex;
    // +inf until the first trial lands, so that trial always builds.
    std::atomic<double> bestCodelengthSoFar(std::numeric_limits<double>::infinity());
    std::mutex errorMutex;
    std::mutex outputMutex;
    const auto recordError = [&](unsigned int trialIndex) {
      std::lock_guard<std::mutex> lock(errorMutex);
      if (!firstError || trialIndex < firstErrorTrial) {
        firstError = std::current_exception();
        firstErrorTrial = trialIndex;
      }
    };

    const auto makeWorker = [&](int workerIndex) {
      faultinjection::inject(faultinjection::Site::ParallelTrialWorkerSetup);

      auto workerConfig = m_infomap.getConfig();
      // The run's trial count, not the worker's one trial: this field names and
      // labels the worker's --print-all-trials artifacts. outputPlanBasename only
      // appends `_trial_N` when numTrials > 1, so at 1 every worker wrote the
      // aggregate's basename instead -- four trials overwriting one file, and the
      // per-trial artifacts the output pre-flight had already reserved never
      // appearing. It does not make the worker run trials: the worker never enters
      // RunSession::run, and executeTrial is called once per trialIndex from here.
      workerConfig.numTrials = m_numTrials;
      workerConfig.parallelTrials = false;
      workerConfig.innerParallelization = false;
      workerConfig.seedToRandomNumberGenerator = m_baseSeed + static_cast<unsigned int>(workerIndex);

      auto worker = std::make_unique<InfomapBase>(workerConfig);
      // A worker writes its own --print-all-trials artifacts, so it needs the
      // run's captured provenance; built from a Config, it would otherwise
      // publish headers with no input identity at all.
      worker->m_inputIdentity = m_infomap.m_inputIdentity;
      worker->m_clusterDataIdentity = m_infomap.m_clusterDataIdentity;
      worker->m_metaDataIdentity = m_infomap.m_metaDataIdentity;
      worker->m_configFingerprint = m_infomap.m_configFingerprint;
      worker->m_baseSeed = m_infomap.baseSeed();
      worker->m_haveBaseSeed = true;
      // Share the cancel flag so workers observe a cancel; they only read it and
      // unwind, caught by the per-trial handler below.
      worker->inheritRuntimeContext(m_infomap);
      worker->m_flowSumsToOne = m_infomap.m_flowSumsToOne;
      return worker;
    };

#ifdef _OPENMP
    ScopedOpenMpMaxActiveLevels scopedMaxActiveLevels(1);
#pragma omp parallel for schedule(dynamic) num_threads(numWorkers)
#endif
    for (int workerIndex = 0; workerIndex < static_cast<int>(numWorkers); ++workerIndex) {
#ifdef _OPENMP
      m_infomap.recordTeamSize(static_cast<unsigned int>(omp_get_num_threads()));
#endif
      std::unique_ptr<InfomapBase> workerInstance;
      try {
        workerInstance = makeWorker(workerIndex);
      } catch (...) {
        // Charged to the worker's first trial, which never ran.
        recordError(static_cast<unsigned int>(workerIndex));
        continue;
      }
      InfomapBase& worker = *workerInstance;
      bool workerReady = false;

      for (unsigned int trialIndex = static_cast<unsigned int>(workerIndex); trialIndex < m_numTrials; trialIndex += numWorkers) {
        try {
          Log::ScopedMute muteWorkerLogs;
          const auto seed = trialSeed(trialIndex);
          worker.getConfig().seedToRandomNumberGenerator = seed;
          // A worker is its own Infomap, so it does not inherit the main instance's
          // captured base seed -- and its live seed field is this trial's. Without
          // this, a per-trial artifact written by a worker reports base + offset + i
          // as if it were the run's seed.
          worker.m_baseSeed = m_infomap.baseSeed();
          worker.m_haveBaseSeed = true;
          worker.reseed(static_cast<unsigned int>(seed));
          int threadNumber = 0;
#ifdef _OPENMP
          threadNumber = omp_get_thread_num();
#endif
          Stopwatch trialTimer(true);

          NodePaths trialTree;
          unsigned int trialNumLevels = 0;
          std::ostringstream trialStatistics;
          // Build the worker's leaf network once, and reset it between its strided
          // trials the way the serial loop resets between trials (runTrial), instead
          // of regenerating the whole leaf tree for every trial.
          // A failed trial can leave the tree mid-search, so the next one rebuilds.
          if (!workerReady) {
            worker.initNetwork(m_network);
            workerReady = true;
          } else {
            worker.removeModules();
            worker.restoreLeafNetworkTerms();
          }
          initTrialPartition(worker);
          executeTrial(worker);
          worker.root().sortChildrenOnFlow();

          trialNumLevels = printPerLevelCodelength(worker.root(), trialStatistics);
          const auto collectTrialTree = [&]() {
            trialTree.reserve(worker.numLeafNodes());
            for (auto it(worker.iterLeafNodes()); !it.isEnd(); ++it) {
              trialTree.emplace_back(it->stateId, it.path());
            }
          };

          const auto trialCodelength = worker.m_hierarchicalCodelength;
          // The best only moves down, so a stale read is at or above the true best:
          // a trial that is neither better nor tied against it cannot win under the
          // lock either, and skipping its leaf walk loses nothing. Tied counts, to
          // keep isEarlierTie's lower-index rule.
          const auto mayBeBest = trialCodelength < bestCodelengthSoFar.load(std::memory_order_relaxed) + 1e-10;
          if (mayBeBest)
            collectTrialTree();
          const auto trialTopModules = worker.numTopModules();
          const auto trialTime = trialTimer.getElapsedTimeInSec();
          codelengths[trialIndex] = trialCodelength;
          numTopModules[trialIndex] = trialTopModules;
          m_timing.recordTrial(trialIndex, threadNumber, seed, trialTime, trialCodelength, trialTopModules, trialNumLevels);

          if (worker.getConfig().printAllTrials && m_numTrials > 1) {
            std::lock_guard<std::mutex> lock(outputMutex);
            auto outputTimer = m_timing.scope("output_s");
            // Record this worker's one trial before it writes, so the header's
            // "trials N of M" describes the file. The worker never pushes into
            // m_codelengths itself -- that happens on the serial path -- and an
            // artifact that reported 0 trials would be worse than none.
            if (worker.m_codelengths.empty())
              worker.m_codelengths.push_back(trialCodelength);
            worker.writeResult(static_cast<int>(m_infomap.getConfig().trialOffset + trialIndex + 1));
          }

          std::lock_guard<std::mutex> lock(bestResultMutex);
          const auto bestIndexMissing = result.bestTrialIndex >= m_numTrials;
          const auto isBetter = trialCodelength < result.bestHierarchicalCodelength - 1e-10;
          const auto isEarlierTie = std::abs(trialCodelength - result.bestHierarchicalCodelength) < 1e-10 && trialIndex < result.bestTrialIndex;
          if (bestIndexMissing || isBetter || isEarlierTie) {
            // Backstop for the gate: an earlier tie can nudge the best up by under
            // 1e-10, and a chain of them can carry it past a stale read.
            if (!mayBeBest)
              collectTrialTree();
            result.bestSolutionStatistics.clear();
            result.bestSolutionStatistics.str(trialStatistics.str());
            result.bestNumLevels = trialNumLevels;
            result.bestHierarchicalCodelength = trialCodelength;
            result.bestTrialIndex = trialIndex;
            result.bestTree = std::move(trialTree);
            bestCodelengthSoFar.store(trialCodelength, std::memory_order_relaxed);
          }
        } catch (...) {
          workerReady = false;
          recordError(trialIndex);
        }
      }
    }

    // Surface a cancel as InterruptionError, not the generic "Parallel trial
    // failed" the std::exception handler above would otherwise report.
    if (m_infomap.interruptRequested()) {
      throw InterruptionError();
    }

    if (firstError) {
      std::string message;
      try {
        std::rethrow_exception(firstError);
      } catch (const std::exception& e) {
        message = e.what();
      } catch (...) {
        message = "unknown error";
      }
      throw std::runtime_error(fmt::format(FMT_STRING("Parallel trial {}/{} failed: {}"), firstErrorTrial + 1, m_numTrials, message));
    }

    m_infomap.m_codelengths = std::move(codelengths);
    m_infomap.m_numTopModules = std::move(numTopModules);
    return result;
  }

  unsigned int parallelTrialWorkers() const
  {
#ifdef _OPENMP
    // Worker count is driven directly by the OpenMP thread count (OMP_NUM_THREADS),
    // giving HPC users explicit control with no hidden heuristic. Clamp to numTrials
    // so we never spawn idle workers. Peak memory scales with the worker count (each
    // worker holds its own leaf network) — reduce OMP_NUM_THREADS if memory-constrained.
    const unsigned int maxOpenMpThreads = static_cast<unsigned int>(std::max(1, omp_get_max_threads()));
    return std::max(1u, std::min(m_numTrials, maxOpenMpThreads));
#else
    return 1;
#endif
  }

  void restoreBestResult(const Result& result)
  {
    // Compare against the actual executed trial count (m_trialsRun), not the cap
    // (m_numTrials), so --converge does not force a redundant restore + rewrite
    // when the best trial was the last one executed.
    if (m_trialsRun > 1 && (result.bestTreeNeedsRestore || result.bestTrialIndex < m_trialsRun - 1)) {
      // This restore + rewrite only refreshes the output file's elapsed-time
      // header; the user already saw the "Output" line when the best trial ran.
      // Mute it so the redundant "Initial …" (from initTree) and second "Output"
      // line don't leak into the console. The file still writes (via SafeFile,
      // not Log).
      Log::ScopedMute mute;
      // Restore Infomap tree to best solution.
      {
        auto timer = m_timing.scope("best_restore_s");
        m_infomap.initTree(result.bestTree);
        orderTreeAsRows(m_infomap.root(), result.bestTree);
      }
      if (!m_infomap.getConfig().noFinalOutput) {
        auto outputTimer = m_timing.scope("output_s");
        m_infomap.writeResult(); // Overwrite result to get total elapsed time in output file header.
      }
    }
  }

  bool selectParallelTrialMode()
  {
    if (!m_infomap.getConfig().parallelTrials) {
      return false;
    }

    if (m_numTrials < 2) {
      Console::warn(0, "--parallel-trials requires --num-trials > 1; running trials serially.");
      return false;
    }

#ifndef _OPENMP
    Console::warn(0, "--parallel-trials requires an OpenMP build; running trials serially.");
    return false;
#else
    if (m_infomap.getConfig().innerParallelization) {
      Console::warn(0, "--parallel-trials ignores --inner-parallelization inside trial workers.");
    }
    const unsigned int workers = parallelTrialWorkers();
    Console console;
    Log() << "\n"
          << console.dim() << "  Parallel trials: " << workers << " workers from "
          << omp_get_max_threads() << " OpenMP threads (memory scales with workers; inner parallelization off)"
          << console.reset() << "\n";
    return true;
#endif
  }

  void validateNetwork()
  {
    if (m_network.numNodes() == 0) {
      m_network.postProcessInputData();
      if (m_network.numNodes() == 0) {
        throw InfomapError(ExitCode::InputError, "Network is empty");
      }
    }
  }

  // Whether configureNetworkMode() will turn state output on, answerable as soon
  // as the network is read. The output pre-flight has to plan the `_states`
  // artifacts before the classification runs. With a second copy of this condition
  // that drifts from it, a run could overwrite its own input.
  HigherOrderInput higherOrderInput() const
  {
    const bool stateOutput = m_network.haveMemoryInput()
        || m_infomap.getConfig().haveMemory()
        || m_network.higherOrderInputMethodCalled();
    return stateOutput ? HigherOrderInput::Yes : HigherOrderInput::No;
  }

  // Parse the --cluster-data file once, on the main instance before any trial, and
  // keep the result: every trial applies this parse (initTrialPartition), and the
  // duplicate-id report below reads it too. Reading the file is ~7% of a
  // --no-infomap -c scoring run.
  void readClusterData()
  {
    if (!m_infomap.isMainInfomap() || m_infomap.getConfig().clusterDataFile.empty()) {
      return;
    }

    // The writers add the layer id column only when the run is multilayer, and a
    // multilayer network whose expansion is the identity runs first-order (no memory
    // input, so configureNetworkMode() never sets it). Read with the same test, or
    // Infomap cannot read its own output back.
    if (m_network.isMultilayerNetwork() && m_infomap.getConfig().isMultilayerNetwork()) {
      const auto& map = m_network.layerNodeToStateId();
      m_clusterData.readClusterData(m_infomap.getConfig().clusterDataFile, &map);
    } else {
      m_clusterData.readClusterData(m_infomap.getConfig().clusterDataFile);
    }
    m_haveClusterData = true;
  }

  // Resolve the run's flat initial partition -- a --cluster-data clu, else the
  // one set in memory -- against the leaf network once, before the trials. The
  // trials, serial or parallel, all start from this one module vector.
  void resolveInitialPartition()
  {
    if (!m_infomap.isMainInfomap()) {
      return;
    }
    const PartitionRows* partition = nullptr;
    if (!m_infomap.getConfig().clusterDataFile.empty()) {
      if (m_haveClusterData && m_clusterData.extension() == "clu")
        partition = &m_clusterData.partition();
    } else if (!m_infomap.m_initialPartition.empty()) {
      partition = &m_infomap.m_initialPartition;
    }
    if (partition == nullptr) {
      return;
    }
    auto resolved = m_infomap.resolvePartition(*partition, m_network);
    reportDuplicateIds(resolved.duplicates);
    m_initialModules = std::move(resolved.modules);
    m_haveInitialModules = true;
  }

  // Report node ids the initial partition gives more than once, once per run and
  // on the main instance, where nothing is muted. Doing this per trial printed the
  // warning ten times on a serial -N10, and none at all under --parallel-trials,
  // because every worker's initTrialPartition is wrapped in Log::ScopedMute.
  void reportDuplicateIds(const DuplicateClusterIds& duplicates)
  {
    if (!duplicates.any()) {
      return;
    }

    const bool fromFile = !m_infomap.getConfig().clusterDataFile.empty();
    const auto source = fromFile ? fmt::format(FMT_STRING("'{}'"), m_infomap.getConfig().clusterDataFile) : std::string("the initial partition");
    const auto idPhrase = duplicates.ids == 1 ? "id appears" : "ids appear";

    if (!duplicates.anyConflicting()) {
      // Every repeat agrees on the module, so no row replaces another and the reader
      // ends up with exactly the partition the file describes. Still worth saying:
      // a clu file is meant to have one row per node.
      Console::warn(0,
                    "{} node {} more than once in {}, {} repeated {} in all, but every repeat gives the same module. "
                    "The partition is unaffected.",
                    duplicates.ids,
                    idPhrase,
                    source,
                    duplicates.rows,
                    duplicates.rows == 1 ? "row" : "rows");
      return;
    }

    // haveMemory() describes the network, not the file, so the higher-order advice
    // says what repeats by construction without asserting that this is that file:
    // a malformed state clu reaches this branch too.
    const auto* advice = !fromFile
        ? "An initial partition has one module per node, so the last row wins and the earlier assignments are discarded. "
          "The codelength below is for the partition that survived, not for the one given."
        : m_infomap.getConfig().haveMemory()
        ? "On a higher-order network the physical clu repeats ids by construction -- it has one row per "
          "(physical node, module) pair, and overlapping modules are not a partition. If that is this file, use "
          "the state clu (_states.clu) instead; if this already is the state clu, the repeats are in the file."
        : "A clu file has one row per node, so the last row read wins and the earlier assignments are discarded. "
          "The codelength below is for the partition that survived, not for the one in the file.";

    // The leading counts are the totals, or a file that mixes a verbatim repeat with
    // a conflicting one undercounts what the sentence claims to summarize. The
    // conflicting rows are then named as the subset they are.
    Console::warn(0,
                  "{} node {} more than once in {}: {} repeated {}, {} of which changed an id's module, and node {} alone has {} rows. {}",
                  duplicates.ids,
                  duplicates.ids == 1 ? "id appears" : "ids appear",
                  source,
                  duplicates.rows,
                  duplicates.rows == 1 ? "row" : "rows",
                  duplicates.conflictingRows,
                  duplicates.exampleId,
                  duplicates.maxRowsForOneId,
                  advice);
  }

  void configureNetworkMode()
  {
    // Read before setStateInput() below, which would otherwise make haveMemory()
    // true and change the predicate's answer mid-function.
    const bool useStateOutput = higherOrderInput() == HigherOrderInput::Yes;

    if (m_network.haveMemoryInput()) {
      Console::detail(1, "found higher-order network input, using the Map Equation for higher-order flows");
      m_infomap.getConfig().setStateInput();

      if (m_network.isMultilayerNetwork() && !m_infomap.getConfig().isMultilayerNetwork()) {
        m_infomap.getConfig().setMultilayerInput();
      }
    } else {
      if (m_infomap.getConfig().haveMemory() || m_network.higherOrderInputMethodCalled()) {
        Console::warn(0, "Higher-order network specified but no higher-order input found.");
      }
      Console::detail(1, "ordinary network input, using the Map Equation for first-order flows");
    }

    // Set from the shared predicate rather than inside either branch, so the
    // pre-flight's view of which artifacts a run writes cannot diverge from the
    // run's. The first-order branch turns it on too, for consistency, when
    // higher-order input was asked for but not found.
    if (useStateOutput) {
      m_infomap.getConfig().setStateOutput();
    }

    if (m_network.haveDirectedInput() && m_infomap.getConfig().isUndirectedFlow()) {
      // Only multilayer input with intra-layer links sets haveDirectedInput: the inter-layer links
      // break the symmetry, so the intra-layer links are expanded to both directions and run with
      // the directed model. That is the undirected multilayer flow. It replaces undirdir too, which
      // the warning tells. outdirdir and rawdir are not replaced.
      if (m_infomap.getConfig().flowModel == FlowModel::undirdir)
        Console::warn(0, "The undirdir flow model has no effect on multilayer input with intra-layer links: the links are expanded to both directions and run with the directed model, which is the flow of the default undirected model.");
      Console::note(1, "Directed input found, changing flow model from '{}' to '{}'.", m_infomap.getConfig().flowModel, FlowModel(FlowModel::directed));
      m_infomap.getConfig().flowModel = FlowModel::directed;
    }

    // Undirected flow walks every state link in both directions. That fits states that say only
    // where the walker is, as in a multilayer network, but not a memory network, where a state also
    // says where the walker came from: walked backwards, the link for the path 0 -> 2 -> 3 leaves
    // the walker at 2 in the state that came from 0. Warn rather than switch to directed, which
    // would make every link one-way and change what the input means. Multilayer input is left out:
    // its states are layers, and *Intra/*Inter input was made directed above.
    if (m_network.haveMemoryInput() && !m_network.isMultilayerNetwork() && m_infomap.getConfig().isUndirectedFlow())
      Console::warn(0, "The {} flow model walks every state link in both directions. That suits states that say only where the walker is, but not a memory network, where a state also says where the walker came from and a backward step lands in a state with the wrong memory. Use --directed for a memory network.", m_infomap.getConfig().flowModel);
    m_network.setConfig(m_infomap.getConfig());
  }

  void calculateFlowAndInitNetwork()
  {
    // Build the consumed CSR link storage before flow: FlowCalculator reads CSR
    // weights and writes computed flows directly into the CSR arrays, which
    // initNetwork and the output writers then consume.
    m_network.finalizeLinks();
    // Sum each link a b and its opposite link b a for the undirected coding here, where the flow
    // model is final, and not when the links are added: the bindings choose it per run. The
    // multilayer expansion lists undirected links in both directions itself, so it reads its
    // links as entered.
    m_network.useUndirectedLinkView(m_infomap.getConfig().flowModel == FlowModel::undirected && !m_infomap.getConfig().isMultilayerNetwork());

    {
      auto timer = m_timing.scope("flow_calculation_s");
      calculateFlow(m_network, m_infomap.getConfig());
    }

    if (m_network.isBipartite()) {
      m_infomap.getConfig().bipartite = true;
    }

    {
      auto timer = m_timing.scope("init_network_s");
      m_infomap.initNetwork(m_network);
    }

    if (m_infomap.numLeafNodes() == 0)
      throw std::domain_error("No nodes to partition");

    checkFlowPostCondition();
    warnOnObjectiveOptionsNotApplied();
  }

  // The start within the layers reads the layers from links that the search makes on demand
  // from their factored form, and it starts from the nodes. A run without either goes on as
  // one without the option, so it says that the option is not applied.
  void warnOnLayerwiseStartNotApplied() const
  {
    if (!m_infomap.getConfig().multilayerLayerwiseStart || m_infomap.getConfig().noInfomap)
      return;
    if (!m_infomap.haveVirtualLeafEdges()) {
      Console::warn(0, "--multilayer-layerwise-start has no effect on this run: the start within the layers is implemented for multilayer input with intra-layer links only that relax by node strength to all layers, with the directed or undirected flow model. It is not implemented with a relax limit, --multilayer-relax-to-self, --multilayer-relax-by-jsd, --weight-threshold, --inner-parallelization, --variable-markov-time, --lossy or state ids with wide gaps. The search starts on all links.");
      return;
    }
    if (!m_infomap.getConfig().clusterDataFile.empty() || m_haveInitialModules || !m_network.initialPartitionPaths().empty())
      Console::warn(0, "--multilayer-layerwise-start has no effect on this run: the search starts from the modules it is given, not from the nodes.");
  }

  // Options that are accepted, echoed in the run banner and recorded in the run metadata as
  // active, but that the objective this input selects does not act on. Silence made them read as
  // applied: the reported codelength and partition were simply those of a run without them.
  //
  // Warnings rather than errors, and the objective dispatch is left as it is -- combining these
  // objectives is a separate design question. The run path is the right home for this, for the
  // same reason checkFlowPostCondition lives here: initNetwork is public C++ API that embedders
  // call directly, and it runs again per parallel-trial worker.
  void warnOnObjectiveOptionsNotApplied()
  {
    if (!m_infomap.objective().hasParameters()) {
      // Worded from the objective, not from the input: the condition is which objective
      // initOptimizer selected, and state, multilayer and meta-data input are the common way to
      // select another one but not the only way -- --lossy does it on an ordinary network too, and
      // its own validation does not reject these options. The banner above the warning names the
      // objective in use, so the message does not have to.
      if (m_infomap.getConfig().entropyBiasCorrection)
        Console::warn(0, "--entropy-corrected has no effect on this run: the entropy bias correction is implemented by the ordinary map equation only, and this run uses a different objective. The run optimizes and reports the uncorrected codelength.");
      if (m_infomap.getConfig().preferredNumberOfModules != 0)
        Console::warn(0, "--preferred-number-of-modules has no effect on this run: the module-count preference is implemented by the ordinary map equation only, and this run uses a different objective.");
    }

    if (m_infomap.getConfig().haveMetaData() && (m_infomap.getConfig().haveMemory() || m_infomap.getConfig().isMultilayerNetwork())) {
      // initOptimizer tests haveMetaData() before haveMemory(), so meta-data wins and the run is
      // scored by a first-order objective with no physical-node codebook -- the aggregation that
      // makes this a memory network does not enter the objective at all.
      Console::warn(0, "--meta-data takes precedence over higher-order input: the run optimizes the meta-data objective over state nodes, without the physical-node codebook of the higher-order map equation. The higher-order structure affects the network, not the objective.");
    }

    // Recorded teleportation needs a walk that teleports (recordsTeleportation). --regularized sets
    // the option itself, so that warning covers both where the flow model ignores them.
    const auto model = m_infomap.getConfig().flowModel;
    if (m_infomap.getConfig().regularized && !m_infomap.getConfig().usesRegularizedFlow())
      Console::warn(0, "--regularized has no effect with the {} flow model: the regularized flow is implemented for the directed and undirected models only. The run uses the {} flow and reports the codelength without the prior.", io::stringify(model), io::stringify(model));
    else if (m_infomap.getConfig().recordedTeleportation && !m_infomap.getConfig().recordsTeleportation())
      Console::warn(0, "--recorded-teleportation has no effect with the {} flow model: it does not teleport, so there are no teleportation steps to record. The run optimizes and reports the codelength without them.", io::stringify(model));

    warnOnTeleportationOptionsNotApplied();
    warnOnMultilayerOptionsNotApplied();
    warnOnOptionsWithoutTheirCompanion();
  }

  // Only options the caller gave are checked, not fields that hold a default.
  void warnIfGiven(const std::string& option, const std::string& reason) const
  {
    if (m_infomap.getConfig().isOptionGiven(option))
      Console::warn(0, "--{} has no effect on this run: {}.", option, reason);
  }

  void warnOnTeleportationOptionsNotApplied() const
  {
    const bool regularized = m_infomap.getConfig().usesRegularizedFlow();
    if (m_infomap.getConfig().flowModel == FlowModel::directed && !regularized)
      return;

    const std::string reason = regularized
        ? "the prior network of --regularized sets how often and where the walk teleports"
        : fmt::format(FMT_STRING("the {} flow model does not teleport"), io::stringify(m_infomap.getConfig().flowModel));
    warnIfGiven("teleportation-probability", reason);
    warnIfGiven("to-nodes", reason);
  }

  // The relax rate and limits only shape inter-layer links that are simulated by relaxation. A
  // single layer has none, except that --multilayer-relax-by-jsd changes its links all the same.
  void warnOnMultilayerOptionsNotApplied() const
  {
    const bool severalLayers = m_infomap.getConfig().isMultilayerNetwork() && m_network.numLayers() > 1;
    const bool simulated = m_network.haveSimulatedInterLayerLinks();
    const std::string notRelaxed = severalLayers
        ? "the input gives the links between layers, so none are made by relaxation"
        : "the network does not have several layers";
    const std::string byPrior = "the prior network of --regularized sets the links between layers";

    if (!severalLayers)
      warnIfGiven("multilayer-relax-to-self", notRelaxed);

    if (!severalLayers || !simulated) {
      for (const char* option : { "multilayer-relax-rate", "multilayer-relax-limit", "multilayer-relax-limit-up", "multilayer-relax-limit-down" })
        warnIfGiven(option, notRelaxed);
    } else if (m_infomap.getConfig().regularized) {
      warnIfGiven("multilayer-relax-rate", byPrior);
    }

    if (!simulated)
      warnIfGiven("multilayer-relax-by-jsd", notRelaxed);
    else if (m_infomap.getConfig().regularized)
      warnIfGiven("multilayer-relax-by-jsd", byPrior);
  }

  // Options that only adjust what another option turns on.
  void warnOnOptionsWithoutTheirCompanion() const
  {
    const auto needs = [this](bool haveCompanion, const std::string& option, const std::string& companion) {
      if (!haveCompanion)
        warnIfGiven(option, fmt::format(FMT_STRING("it needs {}"), companion));
    };
    needs(!m_infomap.getConfig().clusterDataFile.empty() || !m_infomap.m_initialPartition.empty() || !m_network.initialPartitionPaths().empty(), "assign-to-neighbouring-module", "an initial partition, as from --cluster-data");
    needs(m_infomap.getConfig().haveMetaData(), "meta-data-rate", "--meta-data");
    needs(m_infomap.getConfig().haveMetaData(), "meta-data-unweighted", "--meta-data");
    needs(m_infomap.getConfig().entropyBiasCorrection, "entropy-correction-strength", "--entropy-corrected");
    needs(m_infomap.getConfig().regularized, "regularization-strength", "--regularized");
    needs(m_infomap.getConfig().regularized && m_infomap.getConfig().isMultilayerNetwork(), "intra-regularization-strength", "--regularized and multilayer input");
    needs(m_infomap.getConfig().regularized && m_infomap.getConfig().isMultilayerNetwork(), "inter-regularization-strength", "--regularized and multilayer input");
    needs(m_infomap.getConfig().variableMarkovTime, "variable-markov-damping", "--variable-markov-time");
    needs(m_infomap.getConfig().variableMarkovTime, "variable-markov-min-scale", "--variable-markov-time");
    needs(m_infomap.getConfig().preferredNumberOfLevels != 0, "preferred-number-of-levels-strength", "--preferred-number-of-levels");
  }

  // The map equation is defined on a visit-rate distribution, so a non-finite
  // or empty flow distribution leaves every codelength downstream meaningless.
  // Reject such a run: it would report "codelength 0", lower than any true
  // codelength, and a script comparing flow models would select it as the best.
  //
  // Only the run path checks this: initNetwork() is public C++ API that callers
  // legitimately invoke before any flow has been calculated, so the condition
  // does not belong inside it.
  //
  // A total that merely differs from 1.0 stays a warning. That is what
  // --skip-adjust-bipartite-flow asks for by design ("Keep flow on bipartite
  // nodes instead of distributing it to primary nodes"), and other flow models
  // may have their own reasons; the run is still interpretable. It is warned at
  // the default verbosity so that it is seen.
  void checkFlowPostCondition() const
  {
    const double sumNodeFlow = m_infomap.root().data.flow;

    // A link-free network has no flow to distribute and no structure to find;
    // the trivial partition at zero bits is its correct answer, so an empty
    // total is only degenerate when there were links to carry flow.
    const bool zeroFlowIsExpected = m_network.numLinks() == 0;

    // Normalised unless the flow step says otherwise: a link-free network has no flow, and an
    // unconverged power iteration and --skip-adjust-bipartite-flow are not normalised. Decided
    // on every run, before the link-free return, so a reused instance never keeps a stale value,
    // and from the network actually run. The parallel-trial workers, whose own network member
    // stays empty, are handed the same value.
    m_infomap.m_flowSumsToOne = !zeroFlowIsExpected && !m_infomap.getConfig().skipAdjustBipartiteFlow && !(m_network.haveFlowConvergence() && !m_network.flowConverged());

    if (!std::isfinite(sumNodeFlow) || (sumNodeFlow <= 0 && !zeroFlowIsExpected))
      throw InfomapError(ExitCode::InputError,
                         fmt::format(FMT_STRING("Degenerate flow: total flow on nodes is {:g} for a network with {} links, so no "
                                                "codelength is defined. This happens when the flow model cannot distribute flow "
                                                "over the network -- for example a directed flow model with recorded teleportation "
                                                "on a bipartite network whose links all point from the primary side to the feature side."),
                                     sumNodeFlow,
                                     m_network.numLinks()));

    // The node flow can come from somewhere else than the walk: --use-node-weights-as-flow
    // replaces it with the node weights after the flow model has run. The case above then
    // passed with a walk that takes no link steps and teleports into no node, and the run
    // reported a codelength for it. Check the walk itself as well. A link-free network
    // is checked too when its nodes have flow and teleportation is recorded: the teleportation
    // steps are then the whole walk, and with recorded teleportation to links they land on no
    // node, so the run reported a codelength above the one-level one. Without recorded
    // teleportation nothing is coded, and the trivial partition at zero bits stays the answer.
    const bool checkWalk = !zeroFlowIsExpected || (sumNodeFlow > 0 && m_infomap.getConfig().recordsTeleportation());
    if (checkWalk) {
      const double sumLinkFlow = m_network.sumLinkFlow();
      double sumTeleportWeight = 0.0;
      for (const auto& nodeIt : m_network.nodes())
        sumTeleportWeight += nodeIt.second.teleportWeight;
      if (sumLinkFlow <= 0 && sumTeleportWeight <= 0)
        throw InfomapError(ExitCode::InputError,
                           fmt::format(FMT_STRING("Degenerate flow: no link carries flow (the network has {} links) and no "
                                                  "node is reached by teleportation, so the walk takes no steps and no "
                                                  "codelength is defined. Node weights used as flow set the visit rates but "
                                                  "not the steps between nodes. This happens when the flow model cannot "
                                                  "distribute flow over the network -- for example a directed flow model "
                                                  "with recorded teleportation on a bipartite network whose links all point "
                                                  "from the primary side to the feature side, or on a network without links."),
                                       m_network.numLinks()));
    }

    if (zeroFlowIsExpected)
      return;

    checkNoNegativeFlow();

    if (std::abs(sumNodeFlow - 1.0) > 1e-10)
      Console::warn(0, "Total flow on nodes is {:g}, not 1. The reported codelength is scaled accordingly.", sumNodeFlow);

    m_infomap.checkInvariants(m_infomap.root(), "the flow calculation");
  }

  // A visit rate and a boundary-crossing rate are probabilities, so a negative one leaves every
  // codelength downstream meaningless -- and it does not announce itself: plogp of a negative
  // flow is not a number, but where the negative terms cancel the map equation quietly charges
  // too little for a boundary that exists. An uncoded feature node at flow 0 with negative enter/exit
  // flow, for example, can bring the two-level index codelength to about zero, as if entering
  // either of two modules had no cost. An error
  // rather than a warning: there is no reading of the map equation under which this is a result.
  // Not an exact zero bound: the flow models accumulate, so a value a few epsilons below zero is
  // rounding, not a broken distribution. Enter and exit flow are compared against `rateScale`
  // times the bound, see InfomapBase::rateScale().
  static constexpr double negativeFlowTolerance = -1e-10;

  static const char* negativeFlowQuantity(const FlowData& data, double rateScale) noexcept
  {
    if (data.flow < negativeFlowTolerance)
      return "flow";
    if (data.enterFlow < negativeFlowTolerance * rateScale)
      return "enter flow";
    if (data.exitFlow < negativeFlowTolerance * rateScale)
      return "exit flow";
    return nullptr;
  }

  void checkNoNegativeFlow() const
  {
    for (const auto* leafNode : m_infomap.leafNodes()) {
      const auto& data = leafNode->data;
      // Unscaled: a leaf's enter and exit flow are only added up from non-negative terms -- link
      // flow (scaled by the Markov time in initEnterExitFlow()) and teleportation -- so nothing of
      // size t cancels, unlike in a module's, which subtracts the flow internal to it. Under
      // regularized multilayer flow they are the flow calculator's, which does not apply the
      // Markov time.
      const char* quantity = negativeFlowQuantity(data, 1.0);
      if (quantity == nullptr)
        continue;

      throw InfomapError(ExitCode::InternalError,
                         fmt::format(FMT_STRING("Negative {} on node {}: flow {:g}, enter flow {:g}, exit flow {:g}. "
                                                "These are probabilities, so no codelength is defined. This is a bug in the "
                                                "flow calculation for this combination of input and flow model, not something "
                                                "the input can be wrong about."),
                                     quantity,
                                     leafNode->stateId,
                                     data.flow,
                                     data.enterFlow,
                                     data.exitFlow));
    }
  }

  // The same invariant one level up. A module's enter/exit flow is not the sum of its leaves': the
  // optimizer maintains it incrementally and removes the teleportation internal to the module, and
  // that removal can over-subtract even when every leaf is sound. On a bipartite network under
  // --regularized this left modules at enter/exit -0.00121 and the resulting per-module codelength
  // negative, which showed up only as a small disagreement between two evaluations of the same
  // partition rather than as a failure.
  //
  // Checked once per trial on the finished tree rather than after every consolidation: a walk over
  // the modules costs nothing next to the search, and a codelength is only reported from here on.
  //
  // Takes the tree to walk rather than reading m_infomap: under --parallel-trials the trial runs on
  // a worker instance, and checking the main instance's tree would check an unpartitioned one.
  //
  // Running after restoreHardPartition() rather than before is deliberate, and does not check a
  // different tree than the codelength was computed from. A collapsed hard-partition super-node has
  // its child chain swapped out, so firstChild is null and it is a leaf while collapsed -- skipped
  // here either way -- and the restore only splices the original leaves into its place. Measured on
  // a hard partition of ninetriangles.net: same four modules at the same depths with bit-identical
  // flow, enter and exit flow before and after; only childDegree() changes (1 super-node child to 9
  // real ones), and reporting the real count in the message is the more useful of the two.
  void checkNoNegativeModuleFlow(InfoNode& root) const
  {
    for (auto it = root.begin_post_depth_first(); !it.isEnd(); ++it) {
      const auto& node = *it;
      if (node.isLeaf())
        continue;

      const char* quantity = negativeFlowQuantity(node.data, m_infomap.rateScale());
      if (quantity == nullptr)
        continue;

      throw InfomapError(ExitCode::InternalError,
                         fmt::format(FMT_STRING("Negative {} on a module at depth {} with {} children: flow {:g}, "
                                                "enter flow {:g}, exit flow {:g}. These are probabilities, so no codelength "
                                                "is defined. Every leaf node's flow is sound here, so this is a bug in how "
                                                "module flow is accumulated for this combination of input and flow model."),
                                     quantity,
                                     it.depth(),
                                     node.childDegree(),
                                     node.data.flow,
                                     node.data.enterFlow,
                                     node.data.exitFlow));
    }
  }

  void releaseInputNetworkIfCli()
  {
    // If used as a library, we may want to reuse the network instance, else clear to use less memory.
    // The leaf nodes hold the flow by now, and the output reads the names from the network.
    if (m_infomap.getConfig().isCLI && !m_runParallelTrials) {
      m_network.clearLinks();
      m_network.clearNodes();
    }
  }

  void logRunPartitionStart()
  {
    if (m_infomap.getConfig().haveMemory())
      Console::detail(2, "run Infomap with memory");
    else
      Console::detail(2, "run Infomap");
#ifdef _OPENMP
    {
      // Prefer the cpuset size (the actual allocation under Linux/SLURM) over
      // omp_get_num_procs(), which ignores affinity; fall back when unknown.
      const unsigned int cpus = m_cpusetCount > 0 ? m_cpusetCount : static_cast<unsigned int>(std::max(1, omp_get_num_procs()));
      const char* source = threadSourceName(m_threadBudget.source);
      const char* innerState = m_infomap.getConfig().innerParallelization ? "enabled" : "disabled";
      Console console;
      console.section("Threads");
      console.metric("CPUs available", fmt::to_string(cpus));
      console.metric("Thread budget", fmt::format(FMT_STRING("{} ({})"), m_threadBudget.threads, source));
      console.metric("Inner parallelization", innerState);

      // Oversubscription warnings (only meaningful when cpuset is known, i.e. Linux).
      // Warn whenever the *resolved* budget exceeds the cpuset, regardless of source
      // (explicit --num-threads, INFOMAP_NUM_THREADS, SLURM_CPUS_PER_TASK, OMP_NUM_THREADS).
      if (m_cpusetCount > 0 && m_threadBudget.threads > m_cpusetCount) {
        Console::warn(0, "Thread budget {} ({}) exceeds the available cpuset of {} CPUs; this may oversubscribe the node.", m_threadBudget.threads, source, m_cpusetCount);
      }
      if (m_threadBudget.source == ThreadSource::ForkedProcess && m_infomap.getConfig().numThreads > 1) {
        Console::warn(0, "--num-threads {} is not used: this process was forked from one that had already run on several threads, and can only run on one.", m_infomap.getConfig().numThreads);
      }
      if (m_cpusetCount > 0) {
        const unsigned int innerThreads = (m_infomap.getConfig().innerParallelization && !m_runParallelTrials) ? m_threadBudget.threads : 1;
        const unsigned int demand = m_trialWorkers * innerThreads;
        if (demand > m_cpusetCount) {
          Console::warn(0, "{} trial workers × {} inner threads = {} exceeds the available cpuset of {} CPUs.", m_trialWorkers, innerThreads, demand, m_cpusetCount);
        }
      }
    }
#endif
  }

  // The seed of the trial at global index `trialOffset + trialIndex`. Every mode
  // derives it the same way, so "the trial with seed s" names one run whether it
  // was produced serially, by --parallel-trials, or by a shard at an offset.
  //
  // Kept at the config field's own width. Every route into the engine takes
  // unsigned int (`BasicRandom(unsigned int)` on construction,
  // `Random::seed(unsigned int)` from reseed and from a sub-Infomap), so the
  // RNG only ever sees the low 32 bits of the seed.
  //
  // Whether that discards anything depends on the platform:
  // Config::seedToRandomNumberGenerator is `unsigned long`, which is 64-bit on
  // LP64 (Linux, macOS) and 32-bit on LLP64 (Windows). On Windows the field is
  // exactly the engine's width and no seed can outrun it. On LP64 the narrowing
  // is real but uniform, which is what keeps the reported seed usable: a
  // standalone run given the value recorded here narrows to the same engine seed
  // and reproduces the trial, and the recursion reading the config field cannot
  // land on a different stream than the engine. The one visible consequence
  // there is aliasing -- seeds congruent mod 2^32 name the same run -- which
  // follows from the width mismatch, not from anything about per-trial seeding.
  unsigned long trialSeed(unsigned int trialIndex) const
  {
    return m_baseSeed + m_infomap.getConfig().trialOffset + trialIndex;
  }

  // Reseed for every trial, in every mode.
  //
  // An output flag such as --trial-results must not decide whether the trials are
  // independently seeded or one continuous RNG stream: it would change the partition,
  // and --timing-json would name seeds that never ran their trial.
  //
  // Set the config field as well as the engine: the recursive partition builds
  // its sub-Infomaps with makeSubInfomap, which seeds each one from
  // Config::seedToRandomNumberGenerator, so an engine-only reseed would leave
  // the whole recursion on the base seed and make shard trial i differ from the
  // same trial run any other way. runTrials restores the base seed afterwards.
  void seedTrial(unsigned int trialIndex)
  {
    const auto seed = trialSeed(trialIndex);
    m_infomap.getConfig().seedToRandomNumberGenerator = seed;
    m_infomap.reseed(static_cast<unsigned int>(seed));
  }

  void runTrial(unsigned int trialIndex, Result& result)
  {
    seedTrial(trialIndex);
    m_infomap.removeModules();
    // A previous trial can leave the objective's network-level terms for a module network,
    // as the restore of its super-level tree does. A trial without an initial
    // partition starts from the leaves on them, tracking a codelength off by a constant
    // that the one-level comparison in partition() reads. Restore them here, as init()
    // set them for the first trial.
    m_infomap.restoreLeafNetworkTerms();
    auto startDate = Date();
    Stopwatch timer(true);

    logTrialStart(trialIndex, startDate);
    initTrialPartition(m_infomap);
    executeTrial(m_infomap);
    finishTrial(trialIndex, timer, result);
  }

  void logTrialStart(unsigned int trialIndex, const Date& startDate)
  {
    if (!m_infomap.isMainInfomap()) {
      return;
    }

    Console console;
    Log() << "\n"
          << console.cyan() << "Trial " << (trialIndex + 1) << "/" << m_numTrials << console.reset()
          << console.dim() << " started " << startDate << console.reset() << "\n";
  }

  void initTrialPartition(InfomapBase& infomap)
  {
    if (!infomap.isMainInfomap()) {
      return;
    }

    if (!infomap.getConfig().clusterDataFile.empty() && !m_network.initialPartitionPaths().empty())
      Console::note(0, "--cluster-data overrides embedded JSON initial-partition paths.");

    if (!infomap.getConfig().clusterDataFile.empty()) {
      // The parse readClusterData() did before the trials, and for a clu the
      // modules resolveInitialPartition() made from it; shared read-only by the
      // parallel-trial workers. The fallback only serves a caller that skipped run().
      if (m_haveClusterData)
        infomap.initPartition(m_clusterData, infomap.getConfig().clusterDataIsHard, m_haveInitialModules ? &m_initialModules : nullptr);
      else
        infomap.initPartition(infomap.getConfig().clusterDataFile, infomap.getConfig().clusterDataIsHard, &m_network);
    } else if (m_haveInitialModules)
      infomap.initPartition(m_initialModules, infomap.getConfig().clusterDataIsHard);
    else if (!m_network.initialPartitionPaths().empty()) {
      // Embedded JSON nodes[].path / states[].path, reusing the .tree channel.
      unsigned int numNodesNotInNetwork = 0;
      const auto normalizedTree = infomap.normalizeTreePaths(m_network.initialPartitionPaths(), numNodesNotInNetwork);
      if (numNodesNotInNetwork > 0)
        Console::note(1, "{} nodes in embedded initial-partition paths not found in network.", numNodesNotInNetwork);
      // --two-level keeps only the top-level module, so a ragged tree is fine there.
      if (!infomap.getConfig().twoLevel)
        InfomapBase::validateClusterDataTreeShape(normalizedTree);
      infomap.initTreeInput(normalizedTree, infomap.getConfig().clusterDataIsHard);
    }
  }

  void executeTrial(InfomapBase& infomap)
  {
    if (!infomap.getConfig().noInfomap)
      infomap.runPartition();
    else
      infomap.m_hierarchicalCodelength = infomap.calcCodelengthOnTree(infomap.root(), true);

    if (infomap.haveHardPartition()) {
      infomap.restoreHardPartition();
      // The hard modules were leaves while the run scored the tree, so their own codebooks
      // were not in its codelength. Score the tree that is returned.
      infomap.m_hierarchicalCodelength = infomap.calcCodelengthOnTree(infomap.root(), true);
    }

    checkNoNegativeModuleFlow(infomap.root());
    infomap.checkInvariants(infomap.root(), "the finished tree");
  }

  void finishTrial(unsigned int trialIndex, Stopwatch& timer, Result& result)
  {
    if (!m_infomap.isMainInfomap()) {
      return;
    }

    Console console;
    Log() << "\n"
          << console.green() << "Done" << console.reset()
          << " trial " << (trialIndex + 1) << "/" << m_numTrials
          << " in " << timer.getElapsedTimeInSec() << "s"
          << " | codelength " << io::toPrecision(m_infomap.m_hierarchicalCodelength) << "\n";
    m_infomap.m_codelengths.push_back(m_infomap.m_hierarchicalCodelength);
    m_infomap.m_numTopModules.push_back(m_infomap.numTopModules());
    // From trialSeed, not from the live config field: seedTrial has already moved
    // that field to this trial's seed, so recomputing from it would double-count
    // the global index.
    // One reading of the tree gives the number of levels here and the statistics that
    // updateBestResult prints. The levels are counted over every branch, as numLevels does,
    // so the JSON agrees with the .tree file on a ragged tree too.
    std::vector<detail::PerLevelStat> perLevelStats;
    aggregatePerLevelCodelength(m_infomap.root(), perLevelStats);
    m_timing.recordTrial(trialIndex, 0, trialSeed(trialIndex), timer.getElapsedTimeInSec(), m_infomap.m_hierarchicalCodelength, m_infomap.numTopModules(), static_cast<unsigned int>(perLevelStats.size()));

    if (m_infomap.getConfig().printAllTrials && m_numTrials > 1) {
      auto outputTimer = m_timing.scope("output_s");
      m_infomap.writeResult(static_cast<int>(m_infomap.getConfig().trialOffset + trialIndex + 1));
    }

    if (m_infomap.m_hierarchicalCodelength < result.bestHierarchicalCodelength - 1e-10) {
      updateBestResult(trialIndex, perLevelStats, result);
    }
  }

  void updateBestResult(unsigned int trialIndex, const std::vector<detail::PerLevelStat>& perLevelStats, Result& result)
  {
    result.bestSolutionStatistics.clear();
    result.bestSolutionStatistics.str("");
    result.bestNumLevels = printPerLevelCodelength(perLevelStats, result.bestSolutionStatistics);
    result.bestHierarchicalCodelength = m_infomap.m_hierarchicalCodelength;
    result.bestTrialIndex = trialIndex;
    m_infomap.root().sortChildrenOnFlow();
    auto outputTimer = m_timing.scope("output_s");
    if (!m_infomap.getConfig().noFinalOutput) {
      m_infomap.writeResult();
    }
    if (m_numTrials > 1) {
      result.bestTree.clear();
      result.bestTree.reserve(m_infomap.numLeafNodes());
      for (auto it(m_infomap.iterLeafNodes()); !it.isEnd(); ++it) {
        result.bestTree.emplace_back(it->stateId, it.path());
      }
    }
  }

public:
  void writeRunReports(const Result& result)
  {
    if (!m_infomap.getConfig().summaryJsonPath.empty()) {
      RunSummaryReport report;
      report.version = INFOMAP_VERSION;
      report.codelength = result.bestHierarchicalCodelength;
      report.topModules = m_infomap.numTopModules();
      report.levels = result.bestNumLevels;
      report.trials = m_trialsRun;
      report.bestTrial = result.bestTrialIndex + 1;
      report.autoStopped = m_autoStopped;
      report.haveFlowConvergence = m_infomap.m_network.haveFlowConvergence();
      report.flowConverged = m_infomap.m_network.flowConverged();
      report.flowIterations = m_infomap.m_network.flowIterations();
      report.flowError = m_infomap.m_network.flowError();
      report.flowRate = m_infomap.m_network.flowRate();
      report.flowAccelerated = m_infomap.m_network.flowAccelerated();
      report.trialCodelengths = m_infomap.m_codelengths;
      report.trialTopModules = m_infomap.m_numTopModules;
      writeJsonReport(m_infomap.getConfig().summaryJsonPath, runSummaryReportJson(report), m_infomap.getConfig().overwriteOutput());
    }

    if (!m_infomap.getConfig().timingJsonPath.empty()) {
      RunTimingReport report;
      report.version = INFOMAP_VERSION;
#ifdef _OPENMP
      report.openmp = true;
      report.threadsRequested = m_threadBudget.threads;
      report.threadSource = threadSourceName(m_threadBudget.source);
#else
      report.openmp = false;
      report.threadsRequested = 1;
      report.threadSource = "serial";
#endif
      report.threadsUsed = result.threadsUsed;
      report.network = m_reportNetwork;
      report.timing = m_timing.phases();
      report.trials = m_timing.trials();
      report.includeMemory = m_infomap.getConfig().memoryReport;
      if (report.includeMemory) {
        report.memory = currentMemoryReport(report.network.nodes, report.network.links);
      }
      writeJsonReport(m_infomap.getConfig().timingJsonPath, runTimingReportJson(report), m_infomap.getConfig().overwriteOutput());
    }

    if (!m_infomap.getConfig().runManifestPath.empty()) {
      RunIdentities identities;
      identities.input = m_infomap.inputIdentity();
      identities.clusterData = m_infomap.clusterDataIdentity();
      identities.metaData = m_infomap.metaDataIdentity();
      identities.configFingerprint = m_infomap.runConfigFingerprint();
      writeJsonReport(m_infomap.getConfig().runManifestPath, runManifestJson(m_infomap.getConfig(), identities), m_infomap.getConfig().overwriteOutput());
    }

    if (!m_infomap.getConfig().trialResultsPath.empty()) {
      TrialResultsFile trialResultsFile;
      // The identity this run captured, not a re-read: a binding run has no
      // networkFile to re-hash and emitted an empty fingerprint, which
      // infomap.merge rejects, and a CLI re-read could disagree with the
      // headers if the file changed during the run.
      trialResultsFile.networkFingerprint = m_infomap.inputIdentity().hash;
      trialResultsFile.configFingerprint = m_infomap.runConfigFingerprint();
      trialResultsFile.infomapVersion = INFOMAP_VERSION;
      trialResultsFile.baseSeed = m_baseSeed;
      trialResultsFile.trialOffset = m_infomap.getConfig().trialOffset;
      trialResultsFile.numTrials = m_numTrials;

      // Build per-trial entries from timing records.
      const auto timingTrials = m_timing.trials();
      for (std::size_t s = 0; s < timingTrials.size(); ++s) {
        const auto& rec = timingTrials[s];
        if (!rec.valid) continue;
        TrialResultEntry entry;
        entry.trial = m_infomap.getConfig().trialOffset + static_cast<unsigned int>(s);
        entry.seed = rec.seed;
        entry.codelength = rec.codelength;
        entry.numTopModules = rec.topModules;
        entry.numLevels = rec.numLevels;
        entry.thread = rec.thread;
        entry.timeSec = rec.timeSec;
        trialResultsFile.trials.push_back(entry);
      }

      // Determine best tree file.
      // After printSummary / restoreBestResult, m_infomap holds the best tree in memory.
      // We write the best tree with an explicit per-trial-numbered filename (always, not
      // conditional on printAllTrials) so the merge step has a stable reference.
      // If printAllTrials already wrote it and --no-overwrite is set, skip the write to
      // avoid a collision on the already-existing file.
      const unsigned int globalBestIndex = m_infomap.getConfig().trialOffset + result.bestTrialIndex;
      if (m_infomap.getConfig().printTree && !m_infomap.getConfig().noFileOutput) {
        // Always use the trial-numbered basename for the shard best tree, regardless of
        // printAllTrials, so the merge step always finds a per-shard-named file.
        const auto treeBasename = m_infomap.getConfig().outDirectory + m_infomap.getConfig().outName
            + "_trial_" + std::to_string(globalBestIndex + 1);
        const auto treeAbsPath = outputFilenameForResultKey(treeBasename, "tree");

        const bool alreadyWritten = pathExists(treeAbsPath);
        if (!alreadyWritten || m_infomap.getConfig().overwriteOutput()) {
          auto outputTimer = m_timing.scope("output_s");
          m_infomap.writeTree(treeAbsPath, false);
        }

        // For higher-order input the physical tree is a projection: the same node id
        // appears under several modules, so it cannot express the partition that was
        // found. Write the state-level companion too, since this file is the only
        // artifact infomap.merge reads and --no-final-output (which the HPC recipe
        // prescribes) means nothing else writes it.
        std::string statesTreeAbsPath;
        if (m_infomap.getConfig().haveMemory()) {
          statesTreeAbsPath = outputFilenameForResultKey(treeBasename + "_states", "tree");
          if (!pathExists(statesTreeAbsPath) || m_infomap.getConfig().overwriteOutput()) {
            auto outputTimer = m_timing.scope("output_s");
            m_infomap.writeTree(statesTreeAbsPath, true);
          }
        }

        // Store the tree path relative to the results file's directory, so the
        // merge tool can resolve it from wherever the results file lives.
        std::string resultsDir;
        const auto lastSlash = m_infomap.getConfig().trialResultsPath.find_last_of("/\\");
        if (lastSlash != std::string::npos) {
          resultsDir = m_infomap.getConfig().trialResultsPath.substr(0, lastSlash + 1);
        }
        const auto relativeToResults = [&resultsDir](const std::string& path) {
          if (!resultsDir.empty() && path.substr(0, resultsDir.size()) == resultsDir) {
            // File lives under the results directory — store the relative remainder.
            return path.substr(resultsDir.size());
          }
          // Results file is in the CWD (resultsDir empty) or an unrelated directory: the
          // path as written (relative to the CWD) is correct. Stripping to a basename
          // here would drop the output-directory prefix.
          return path;
        };
        trialResultsFile.bestTreeFile = relativeToResults(treeAbsPath);
        if (!statesTreeAbsPath.empty())
          trialResultsFile.bestStatesTreeFile = relativeToResults(statesTreeAbsPath);
      }

      writeJsonReport(m_infomap.getConfig().trialResultsPath, serializeTrialResults(trialResultsFile), m_infomap.getConfig().overwriteOutput());
    }
  }

private:
  InfomapBase& m_infomap;
  Network& m_network;
  TimingRegistry& m_timing;
  RunReportNetwork m_reportNetwork;
  const unsigned int m_numTrials = m_infomap.getConfig().numTrials;
  // Captured before the first trial reseeds the config field, so the run keeps a
  // stable notion of "the seed the user asked for".
  const unsigned long m_baseSeed = m_infomap.getConfig().seedToRandomNumberGenerator;
  const bool m_convergeTrials = m_infomap.getConfig().convergeTrials;
  unsigned int m_trialsRun = m_infomap.getConfig().numTrials; // actual count; equals m_numTrials unless --converge stops early
  bool m_autoStopped = false;
  bool m_runParallelTrials = false;
  unsigned int m_trialWorkers = 1;
  ThreadBudget m_threadBudget;
  unsigned int m_cpusetCount = 0;
  // --cluster-data, parsed once by readClusterData() and applied in every trial.
  ClusterMap m_clusterData;
  bool m_haveClusterData = false;
  // The initial partition as a module index per leaf node, resolved once by
  // resolveInitialPartition() and applied in every trial.
  std::vector<unsigned int> m_initialModules;
  bool m_haveInitialModules = false;
};

// ===================================================
// Run
// ===================================================

void InfomapBase::run(const std::string& parameters)
{
  if (!isMainInfomap()) {
    runPartition();
    return;
  }

  m_elapsedTime = Stopwatch(true);
  m_startDate = Date();

  std::string currentParameters = fmt::format(FMT_STRING("{}{}{}"), m_initialParameters, parameters.empty() ? "" : " ", parameters);
  if (currentParameters != m_currentParameters) {
    m_currentParameters = currentParameters;
    setConfig(Config(m_currentParameters, m_config.isCLI));
    m_network.setConfig(m_config);
  }

  Log::init(m_config.verbosity, m_config.silent, m_config.verboseNumberPrecision);

  printPrettyStart(m_config, m_startDate, static_cast<unsigned int>(m_initialPartition.size()));
#ifdef _OPENMP
  {
    // No thread count here: the budget is only resolved when the run starts, and
    // the Threads section reports it. Opening a team to count it printed the
    // OpenMP default instead, and started that many threads before the budget
    // applied.
    Console console;
    Log().print("{} Runtime    OpenMP {}\n", console.bullet(), _OPENMP);
  }
#endif

  m_network.postProcessInputData();
  if (m_network.numNodes() == 0) {
    m_network.readInputData(m_config.networkFile);
  }

  if (!m_config.metaDataFile.empty()) {
    initMetaData(m_config.metaDataFile);
  }

  run(m_network);

  printPrettyEnd(m_endDate, m_elapsedTime);
}

void InfomapBase::run(Network& network)
{
  if (!isMainInfomap())
    throw std::logic_error("Can't run a non-main Infomap with an input network");

  // Set here rather than in the constructor, which also builds the sub-Infomaps
  // inside the parallel regions.
  Log::precision(m_config.verboseNumberPrecision);

  // Stamp the owner thread (gates the callback) and clear any leftover cancel so
  // the instance is reusable after an interrupted run. The team count
  // starts over for the same reason: it describes this run, not the instance.
  m_ownerThreadId = std::this_thread::get_id();
  m_cancelRequested.store(false, std::memory_order_relaxed);
  m_largestTeamSize.store(1, std::memory_order_relaxed);
  pollInterrupt();

  TimingRegistry timing;
  Stopwatch totalTimer(true);
  RunSession runSession(*this, network, timing);
  auto runResult = runSession.run();
  m_elapsedTime.stop();
  m_endDate = Date();
  runSession.printSummary(runResult);
  totalTimer.stop();
  timing.setPhase("total_s", totalTimer.getElapsedTimeInSec());
  runSession.writeRunReports(runResult);
}

} // namespace infomap
