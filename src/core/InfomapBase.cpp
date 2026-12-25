/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "InfomapBase.h"
#include "InfomapConfig.h"
#include "InfoNode.h"
#include "FlowData.h"
#include "ColumnarHierarchy.h"
#include "ColumnarMapEquation.h"
#include "BiasedMapEquation.h"
#include "MemMapEquation.h"
#include "MetaMapEquation.h"
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
#include "RegularizedMultilayerMapEquation.h"
#endif
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
#include "LossyMapEquation.h"
#endif
#include "InfomapOptimizer.h"
#include "../io/InfomapError.h"
#include "../io/RunReport.h"
#include "../io/RunMetadata.h"
#include "../io/SafeFile.h"
#include "../io/OutputPlan.h"
#include "../io/TrialResults.h"
#include "../utils/FileURI.h"
#include "../utils/FlowCalculator.h"
#include "../utils/MemoryUsage.h"
#include "../utils/Console.h"
#include "../utils/ThreadConfig.h"
#include "../utils/TimingRegistry.h"
#include "../utils/convert.h"
#include "../utils/FaultInjection.h"
#include "../utils/format.h"
#include "../utils/formatters.h"

#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <iomanip>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <cstdlib>
#include <algorithm>
#include <numeric>
#include <cmath>
#include <exception>
#include <functional>
#include <mutex>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace infomap {

namespace {
  // The position of each child of a module, by address: an open-addressing hash table that
  // is at most half full.
  class NodeIndexTable {
  public:
    // An enumerator, as an odr-used static constexpr member needs a definition in C++14
    enum : unsigned int { notFound = std::numeric_limits<unsigned int>::max() };

    explicit NodeIndexTable(const InfoNode& parent)
    {
      std::size_t capacity = 4;
      while (capacity < 2 * static_cast<std::size_t>(parent.childDegree())) {
        capacity *= 2;
        --m_shift;
      }
      m_slots.resize(capacity, { nullptr, 0 });
      unsigned int index = 0;
      for (const InfoNode& node : parent) {
        std::size_t slot = firstSlot(&node);
        while (m_slots[slot].node != nullptr)
          slot = (slot + 1) & (m_slots.size() - 1);
        m_slots[slot] = { &node, index++ };
      }
    }

    unsigned int find(const InfoNode* node) const
    {
      for (std::size_t slot = firstSlot(node);; slot = (slot + 1) & (m_slots.size() - 1)) {
        if (m_slots[slot].node == node)
          return m_slots[slot].index;
        if (m_slots[slot].node == nullptr)
          return notFound;
      }
    }

  private:
    struct Slot {
      const InfoNode* node;
      unsigned int index;
    };

    // The top bits of a multiplicative hash; capacity 4 takes the top 2.
    std::size_t firstSlot(const InfoNode* node) const
    {
      return static_cast<std::size_t>((static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(node)) * 0x9E3779B97F4A7C15ull) >> m_shift);
    }

    unsigned int m_shift = 62;
    std::vector<Slot> m_slots;
  };

  // Depth-prior bias (bits) for a hierarchy-stage accept test: the log-odds of a
  // Bernoulli depth prior, added to the codelength comparison. > 0 below the target
  // depth (toward deeper), < 0 above. Disabled for target 0 or strength <= 0 (a
  // negative would invert it; the public Config field is binding-settable).
  // Derivation: issue #308.
  double prefLevelsBias(unsigned int target, double strength, unsigned int currentDepth)
  {
    if (target == 0 || strength <= 0.0)
      return 0.0;
    constexpr double ln2 = 0.6931471805599453;
    const double delta = static_cast<double>(static_cast<int>(target) - static_cast<int>(currentDepth));
    return strength * (delta + 0.5) / ln2;
  }

  std::string compressionSummary(const std::vector<std::string>& compression)
  {
    if (compression.empty())
      return "0%";

    return io::stringify(compression, ", ");
  }

  // A sub-Infomap runs with the log muted, and one main run can start one per module.
  // Rendering text for its muted lines costs more than searching a small module, so the
  // callers below only build text that a visible line will show.
  bool isLogVisible() { return Log::isVisible(0, std::numeric_limits<int>::max()); }

  std::string logText(double value) { return isLogVisible() ? io::toPrecision(value) : std::string(); }

  std::string logPercent(double value) { return isLogVisible() ? Console::percent(value) : std::string(); }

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

  // A one-level tree path -- `2 0.15 "A" 1` -- names a top-level slot without saying
  // what sits in it, and its two readings are different partitions: "the root's second
  // child IS the leaf A", so A is in no module, or "module 2, with the child index left
  // off". Read it as the module.
  //
  // That is already what the rest of the reader does with the same spelling. A file
  // whose rows are ALL one level deep never reaches this ambiguity -- initTree's
  // `maxDepth == 2` shortcut routes it through initPartition, which gives every
  // top-level id a real module -- and neither does --two-level, which keeps path[0] as
  // the module id. Only a file that mixes a bare row with a deeper one took the other
  // reading, and it took it silently and inconsistently: whether it did depended on
  // which row sorted first, because haveModules() tests the root's first child alone
  // (#1067). The leaf-under-the-root shape it produced is also one the search never
  // builds and one Infomap will not accept a level down, where a parent holding a leaf
  // and a sub-module side by side is rejected outright (#898).
  //
  // Only the DEPTH of the path matters here: initTree builds the module chain from
  // path[0..n-2] and never looks at the last index, so appending 1 says "in module k"
  // and nothing more. Two bare rows sharing a top-level id therefore land in the same
  // module, which is what the file says they do.
  void completeTopLevelLeafPaths(NodePaths& tree)
  {
    for (auto& nodePath : tree) {
      if (nodePath.second.size() == 1)
        nodePath.second.push_back(1);
    }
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

  // restoreBestResult rebuilds the best trial with initTree from rows taken off its
  // flow-sorted tree. initTree's two-level shortcut goes through initPartition, which
  // creates the modules in node id order, so the restored tree came back unsorted and
  // its module ids depended on the trial count (#1202). Put it back in the order the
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

  // Copy the objective-specific module aggregates from a sub-Infomap module onto the
  // main-tree module node made from it. calcCodelength and the deeper recursion read
  // these on module nodes (e.g. MemMapEquation reads parent.physicalNodes); without
  // them, higher-order and feature builds price the module wrongly (#1262).
  void copyModuleAggregates(InfoNode& module, const InfoNode& subModule)
  {
    module.physicalNodes = subModule.physicalNodes;
    module.stateNodes = subModule.stateNodes;
#ifndef SWIG
    // #659 moved these feature-only fields out-of-line into InfoNodeExtras; only
    // allocate extras when the source actually carries them (preserve the shrink).
    if (!subModule.layerTeleFlowData().empty())
      module.ensureExtras().layerTeleFlowData = subModule.layerTeleFlowData();
    if (subModule.hasMetaCollection())
      module.ensureMetaCollection() = subModule.metaCollection();
#endif
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    module.lossyEntropy = subModule.lossyEntropy;
    module.lossyFlowLogFlow = subModule.lossyFlowLogFlow;
#endif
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
    // The deep repair already materialized + wrote the best tree on the main
    // instance (with the columnar core's authoritative codelength); the
    // restore pass would re-initTree and overwrite that codelength with the
    // reconstructed tree's value.
    bool bestTreeMaterialized = false;
    // Best trial whose tree is NOT two-level-shaped, tracked separately from the
    // overall winner. The once-per-run split repair comes in two shapes — the
    // two-level interleave (flat winner) and the hierarchical one — and on some
    // networks the overall winner is flat while the repairable headroom sits in
    // the best DEEP trial, which the winner-only hook could never see. Selected
    // by codelength with an earliest-index tie-break, so it does not depend on
    // trial completion order (identical serial and parallel).
    NodePaths bestDeepTree;
    double bestDeepCodelength = std::numeric_limits<double>::max();
    unsigned int bestDeepTrialIndex = std::numeric_limits<unsigned int>::max();
    // The non-winning trial whose tree the terminal dissolve would bring lowest
    // (#1127): the winner is picked on the rectangular trees, and the dissolve can
    // reorder them. Each trial's reach is priced on its own stack while it exists,
    // so the end of the run dissolves this tree only when it beats the settled
    // winner. Lowest reach, earliest index on a tie: the same trial serial and parallel.
    NodePaths runnerUpTree;
    double runnerUpReach = std::numeric_limits<double>::max();
    unsigned int runnerUpTrialIndex = std::numeric_limits<unsigned int>::max();
    double bestReach = std::numeric_limits<double>::max(); // the current winner's, for when it is overtaken
  };

  // A columnar tree is two-level-shaped when every leaf path is {module, rank}.
  static bool isFlatTree(const NodePaths& tree)
  {
    for (const auto& p : tree)
      if (p.second.size() != 2)
        return false;
    return !tree.empty();
  }

  RunSession(InfomapBase& infomap, Network& network, TimingRegistry& timing) : m_infomap(infomap), m_network(network), m_timing(timing) {}

  Result run()
  {
    {
      // Resolve the thread budget once for the whole run. RunSession is only
      // constructed for the main Infomap (run(Network&) requires isMainInfomap),
      // so this fires exactly once, before any OpenMP region.
      ThreadSources threadSources = readThreadSourcesFromEnv();
      threadSources.explicitThreads = m_infomap.numThreads; // 0 = auto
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
    preflightOutputTargets(m_infomap, higherOrderInput());
    // Before the first seedTrial, so this is the seed the run was asked for.
    m_infomap.m_baseSeed = m_infomap.seedToRandomNumberGenerator;
    m_infomap.m_haveBaseSeed = true;
    // The identity of what this run reads, captured before anything is written
    // so the headers, the JSON tree and the manifest agree (#1026). The network
    // path is the CLI's networkFile, or the file the bindings' readInputData
    // last read; an in-memory network has none.
    // The CLI names its file in the config; the bindings hashed theirs when they
    // read it, which is also where a multi-file union was already resolved to
    // "unknown" (InfomapWrapper::readInputData).
    m_infomap.m_inputIdentity = !m_infomap.networkFile.empty()
        ? identityFromRead(m_network.inputIdentity(), m_infomap.networkFile)
        : m_infomap.m_inputIdentityFromRead;
    m_infomap.m_metaDataIdentity = identityFromRead(m_network.metaDataIdentity(), m_infomap.metaDataFile);
    {
      auto timer = m_timing.scope("configure_network_s");
      configureNetworkMode();
    }
    warnColumnarUnsupportedOptions();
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
    m_reportNetwork.directed = !m_infomap.isUndirectedClustering();
    m_runParallelTrials = selectParallelTrialMode();
    m_trialWorkers = m_runParallelTrials ? parallelTrialWorkers() : 1;
    releaseInputLinksIfCli();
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
    maybeDeepRepairBest(result);
    // Measured, not m_trialWorkers: a serial-trial run still takes its whole
    // budget into the recursive partition and --inner-parallelization (#1145).
    result.threadsUsed = m_infomap.m_largestTeam->load(std::memory_order_relaxed);
    return result;
  }

  // Deep repair of the winning -2 columnar trial (#889): the expensive
  // split-discovery interleave runs once on the best-of-N partition instead
  // of inside every trial. Placed after the whole trial loop so the gate does
  // not depend on trial completion order — deterministic in both serial and
  // parallel-trial modes. Also applies to hierarchical runs whose winning
  // tree is two-level-shaped (a flat-first trial won, see #889): the repair
  // is defined on a flat partition, so a deeper winner is left untouched.
  void maybeDeepRepairBest(Result& result)
  {
    // --no-infomap evaluates the supplied partition; repairing it would return
    // a different (better) partition than the one the user asked to score.
    if (!m_infomap.columnarSearch || m_infomap.haveHardPartition() || m_infomap.noInfomap)
      return;
    // A single-trial run records no bestTree (updateBestResult only does when a later
    // trial might need it restored): the tree in memory is the winner.
    if (result.bestTree.empty()) {
      for (auto it(m_infomap.iterLeafNodes()); !it.isEnd(); ++it)
        result.bestTree.emplace_back(it->stateId, it.path());
      if (result.bestTree.empty())
        return;
    }
    // The passes below run once, after every trial, on the run's best tree: a phase of
    // their own, so they get a section of their own. Without it their messages and the
    // rewritten output landed under the last trial's "Output" lines. The section opens
    // with the first pass that reports a change, or up front at -v and above, where the
    // time the passes took is worth a line even when they change nothing; otherwise a run
    // whose passes have nothing to do (every base-objective -2 run) prints an empty one.
    const Date postProcessingStart;
    Stopwatch postProcessingTimer(true);
    bool postProcessingAnnounced = false;
    auto announcePostProcessing = [&] {
      if (!postProcessingAnnounced)
        logPostProcessingStart(postProcessingStart);
      postProcessingAnnounced = true;
    };
    if (Log(1).isVisible())
      announcePostProcessing();
    // Run-level rescue (#1041): every trial's hierarchical build ended worse than
    // one-level and the per-trial fallback replaced each with a single module, so
    // the run's answer IS the one-level codelength. On the overlapping state
    // networks the fine-blocks up-build grows in the wrong basin (F42) while the
    // two-level search on the same seed lands 12-14% below one-level (om3 / om4
    // `-C -d -N1`: 7.97 / 7.98 against 6.82 / 6.86; every om row `-d --regularized
    // -N1` the same way). Run that search once, on the first trial's seed -- the
    // trial -N1 ran -- and keep it when it beats the collapse; the deep repair and
    // the dissolve below then treat it as any flat winner. After the trial loop,
    // so it costs nothing when any trial escaped (every -N10 run with a flat-first
    // trial) and is identical in serial and parallel-trial modes. A --cluster-data
    // run keeps its own semantics: the input is handed back when nothing beats it.
    bool rescuedFlat = false;
    if (!m_infomap.twoLevel && m_infomap.clusterDataFile.empty() && m_infomap.m_columnarOneLevelCodelength >= 0.0
        && result.bestHierarchicalCodelength >= m_infomap.m_columnarOneLevelCodelength - 1e-10) {
      auto timer = m_timing.scope("flat_rescue_s");
      ColumnarHierarchy opt;
      // The first trial's engine seed, drawn exactly as columnarPartition draws it,
      // so the rescue returns what `-2` would have returned for the same --seed.
      Random rescueRand(trialSeed(0));
      m_infomap.setupColumnarOptimizer(opt, rescueRand.randInt(0, std::numeric_limits<int>::max()));
      // At -N1 the collapsed trial's own pass 1 IS this search's pass 1 (same seed,
      // same leaves); start from it rather than sweep again (#1120). adoptPass1State
      // checks the seed, so any other trial's stack is ignored.
      if (m_infomap.m_columnarTrialStack)
        opt.search().adoptPass1State(m_infomap.m_columnarTrialStack->search());
      const double rescued = opt.optimizeTwoLevelStack();
      // The repair below gates its fresh split discovery on the escalation signal.
      // Raise it from this search whether or not it is kept: when it only ties the
      // collapse, the repair's extraction from the one-module fallback is what
      // `-2 -N1` runs on the same seed, and `-N1` must reach it too (#1122).
      m_infomap.m_columnarRegroupEscalated = m_infomap.m_columnarRegroupEscalated || opt.search().regroupEscalated();
      if (rescued < result.bestHierarchicalCodelength - 1e-10) {
        announcePostProcessing();
        Console().status("Flat rescue", fmt::format(FMT_STRING("every trial collapsed to one module; two-level search {} -> {}"), io::toPrecision(result.bestHierarchicalCodelength), io::toPrecision(rescued)));
        result.bestTree = opt.toNodePaths(m_infomap.m_leafNodes);
        result.bestHierarchicalCodelength = rescued;
        rescuedFlat = true;
      }
    }
    // Tree paths carry one slot per module level plus the trailing leaf-rank
    // slot: a two-level (flat) tree has paths of length 2.
    const bool deepWinner = !m_infomap.twoLevel && !isFlatTree(result.bestTree);
    const double before = result.bestHierarchicalCodelength;
    bool improved = false;
    // Deep repair (gated): a deeper winner is only repairable with the hierarchical
    // split operator (COL_HSPLIT_WINNER); without it the hook stays two-level-only as
    // shipped. The dissolve pass below runs regardless of this gate.
    if (!(deepWinner && !ColumnarHierarchy::hierarchicalWinnerRepairEnabled())) {
      auto timer = m_timing.scope("deep_repair_s");
      const bool freshDiscovery = m_numTrials > 1 || m_infomap.m_columnarRegroupEscalated;
      improved = m_infomap.deepRepairColumnarBest(result.bestTree, result.bestHierarchicalCodelength, freshDiscovery);
      // Best-of-each-shape: when the winner was FLAT, its repair used the
      // two-level interleave, so the hierarchical operator has still not been
      // spent. Offer it the best deep trial — on the memory/state networks that is
      // where the hierarchical headroom is, and the winner-only hook could never
      // reach it. Gated on the run's current best, so it can only improve.
      if (!deepWinner && !result.bestDeepTree.empty()) {
        NodePaths deepTree = result.bestDeepTree;
        double deepL = result.bestDeepCodelength;
        if (m_infomap.deepRepairColumnarBest(deepTree, deepL, freshDiscovery)
            && deepL < result.bestHierarchicalCodelength - 1e-10) {
          result.bestTree = std::move(deepTree);
          result.bestHierarchicalCodelength = deepL;
          result.bestTrialIndex = result.bestDeepTrialIndex;
          improved = true;
        }
      }
      if (improved) {
        announcePostProcessing();
        Console().status("Deep repair", fmt::format(FMT_STRING("codelength {} -> {}"), io::toPrecision(before), io::toPrecision(result.bestHierarchicalCodelength)));
      }
    }
    // Terminal ragged pass, once per run on the settled (deep-repaired) winner: the
    // equal-depth search cannot represent a ragged optimum, so dissolve intermediate
    // modules that no longer pay for their codebook. Every objective; a two-level run
    // has no interior level to remove (#1074).
    bool materializedByDissolve = false;
    auto adoptRunnerUp = [&](double bar) {
      // Not repaired: its dissolve is kept only when it beats `bar`, the winner's codelength.
      double runnerUpL = bar;
      if (!m_infomap.dissolveColumnarBest(result.runnerUpTree, runnerUpL, false))
        return false;
      announcePostProcessing();
      Console().status("Dissolve", fmt::format(FMT_STRING("trial {}: codelength {} -> {}"), result.runnerUpTrialIndex + 1, io::toPrecision(result.bestHierarchicalCodelength), io::toPrecision(runnerUpL)));
      result.bestTree = std::move(result.runnerUpTree);
      result.runnerUpTree.clear();
      result.bestHierarchicalCodelength = runnerUpL;
      result.bestTrialIndex = result.runnerUpTrialIndex;
      improved = true;
      materializedByDissolve = true;
      return true;
    };
    // The dissolve can reorder the trials (#1127): on netsci `-C -N10` the winner's tree
    // dissolves to 4.0489 while another trial's dissolves to 4.0236. Every trial priced
    // its own dissolve, so when nothing above changed the winner and the runner-up
    // reaches lower, dissolve the runner-up instead -- one dissolve either way.
    const double unpriced = std::numeric_limits<double>::lowest();
    if (!improved && !rescuedFlat && !result.runnerUpTree.empty() && result.bestReach > unpriced && result.runnerUpReach > unpriced
        && result.runnerUpReach < result.bestReach - 1e-10) {
      auto timer = m_timing.scope("dissolve_s");
      adoptRunnerUp(result.bestHierarchicalCodelength);
    }
    // A flat (two-level-shaped) winner has no interior level to dissolve -- e.g. the
    // one-level fallback, or a flat-first trial that won and stayed flat through the
    // deep repair -- so do not build and score a stack to find that out.
    if (!materializedByDissolve && !m_infomap.twoLevel && !isFlatTree(result.bestTree)) {
      auto timer = m_timing.scope("dissolve_s");
      // Whether the tree in memory IS result.bestTree: the last serial trial won (every
      // -N1 run) and the deep repair above did not change it. Then the pass works on the
      // trial's own stack and splices the tree in place instead of rebuilding either.
      const bool treeIsMaterialized = !improved && !rescuedFlat && !(m_trialsRun > 1 && (result.bestTreeNeedsRestore || result.bestTrialIndex < m_trialsRun - 1));
      const double beforeDissolve = result.bestHierarchicalCodelength;
      if (m_infomap.dissolveColumnarBest(result.bestTree, result.bestHierarchicalCodelength, treeIsMaterialized)) {
        announcePostProcessing();
        Console().status("Dissolve", fmt::format(FMT_STRING("unprofitable levels: codelength {} -> {}"), io::toPrecision(beforeDissolve), io::toPrecision(result.bestHierarchicalCodelength)));
        improved = true;
        materializedByDissolve = true; // the tree in memory is the dissolved tree, stamped
      }
    }
    // Otherwise the runner-up still gets its turn when the repair moved the winner, or
    // its own reach was not priced.
    if (!result.runnerUpTree.empty() && result.runnerUpTrialIndex != result.bestTrialIndex
        && result.runnerUpReach < result.bestHierarchicalCodelength - 1e-10) {
      auto timer = m_timing.scope("dissolve_s");
      adoptRunnerUp(result.bestHierarchicalCodelength);
    }
    result.runnerUpTree = NodePaths();
    m_infomap.m_columnarTrialStack.reset(); // the winner's stack has served; free it before output
    const bool changed = improved || rescuedFlat;
    if (changed) {
      // Materialize the repaired tree and refresh the per-level statistics the
      // summary prints. initTree recomputes a materialized codelength on the
      // reconstructed tree; the columnar core's value is authoritative (see
      // columnarPartition), so override it the same way. The dissolve leaves the tree
      // materialized and stamped itself.
      if (!materializedByDissolve) {
        Log::ScopedMute mute;
        m_infomap.initTree(result.bestTree);
        // Same re-stamp as restoreBestResult: the per-level table below is rebuilt from
        // this tree, not captured from a trial, so it reads whatever initTree left on the
        // nodes -- nothing, or the base map equation -- unless the columnar engine writes
        // its own charges back first.
        m_infomap.restampColumnarCodelengths();
      }
      m_infomap.m_hierarchicalCodelength = result.bestHierarchicalCodelength;
      result.bestSolutionStatistics.str("");
      result.bestNumLevels = printPerLevelCodelength(m_infomap.root(), result.bestSolutionStatistics);
      // The tree in m_infomap is current; no restore pass needed even when the
      // best trial was not the last executed.
      result.bestTreeNeedsRestore = false;
      result.bestTreeMaterialized = true;
    }
    // "Done" before the output, as a trial prints it. Every change above announced the
    // section, so a rewritten output always lands inside it.
    if (postProcessingAnnounced)
      logPostProcessingDone(postProcessingTimer, result.bestHierarchicalCodelength);
    if (changed && !m_infomap.noFinalOutput) {
      auto outputTimer = m_timing.scope("output_s");
      m_infomap.writeResult();
    }
  }

  void logPostProcessingStart(const Date& startDate)
  {
    if (!m_infomap.isMainInfomap())
      return;
    Console console;
    Log() << "\n"
          << console.cyan() << "Post-processing" << console.reset()
          << console.dim() << " started " << startDate << console.reset() << "\n";
  }

  void logPostProcessingDone(Stopwatch& timer, double codelength)
  {
    if (!m_infomap.isMainInfomap())
      return;
    Console console;
    Log() << "\n"
          << console.green() << "Done" << console.reset()
          << " post-processing in " << timer.getElapsedTimeInSec() << "s"
          << " | codelength " << io::toPrecision(codelength) << "\n";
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
    if (m_infomap.lossy) {
      console.metric("Objective J", io::toPrecision(result.bestHierarchicalCodelength));
      console.metric("Lossy rate", io::toPrecision(m_infomap.getLossyRate()));
      console.metric("Lossy distortion", io::toPrecision(m_infomap.getLossyDistortion()));
      console.metric("Lambda", io::toPrecision(m_infomap.lossyLambda));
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
    const ScopedConfigSeed scopedSeed(m_infomap);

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
    // cannot win skips building its tree (#996). Written under bestResultMutex;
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
      // In the columnar engine the switch selects the search and the threads only its
      // speed, so a worker keeps it, on its one thread: a trial's partition is the
      // same whether the trials run in parallel or one by one.
      workerConfig.innerParallelization = m_infomap.innerParallelization && m_infomap.columnarSearch;
      workerConfig.seedToRandomNumberGenerator = m_baseSeed + static_cast<unsigned int>(workerIndex);

      auto worker = std::make_unique<InfomapBase>(workerConfig);
      // A worker writes its own --print-all-trials artifacts, so it needs the
      // run's captured provenance; built from a Config, it would otherwise
      // publish headers with no input identity at all (#1026).
      worker->m_inputIdentity = m_infomap.m_inputIdentity;
      worker->m_clusterDataIdentity = m_infomap.m_clusterDataIdentity;
      worker->m_metaDataIdentity = m_infomap.m_metaDataIdentity;
      worker->m_configFingerprint = m_infomap.m_configFingerprint;
      worker->m_baseSeed = m_infomap.baseSeed();
      worker->m_haveBaseSeed = true;
      // Share the cancel flag so workers observe a cancel; they only read it and
      // unwind, caught by the per-trial handler below (issue #412).
      worker->inheritRuntimeContext(m_infomap);
      // Borrow the run's columnar leaf SoA. A worker cannot build one -- that happens in
      // the init phase, from a network it does not own and whose links the CLI may already
      // have released -- so without this it silently fell back to rebuilding the columnar
      // structure from the InfoNode leaf tree on every trial, which is both slower and a
      // different input construction from the one the serial path uses (#994). Read-only
      // and outlived by this scope, so it is safe to share across the worker threads.
      worker->borrowColumnarLeafInputFrom(m_infomap);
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
          worker.seedToRandomNumberGenerator = seed;
          // A worker is its own Infomap, so it does not inherit the main instance's
          // captured base seed -- and its live seed field is this trial's. Without
          // this, a per-trial artifact written by a worker reports base + offset + i
          // as if it were the run's seed.
          worker.m_baseSeed = m_infomap.baseSeed();
          worker.m_haveBaseSeed = true;
          worker.reseed(static_cast<unsigned int>(seed));
          worker.m_columnarFlatFirstTrial = ((m_infomap.trialOffset + trialIndex) % 2) == 1;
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
          // of regenerating the whole leaf tree for every trial (#996).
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
          const bool trackRunnerUp = tracksRunnerUp();
          const double trialReach = trackRunnerUp ? trialDissolveReach(worker) : 0.0;
          const bool tracksDeepTrial = m_infomap.columnarSearch && !m_infomap.twoLevel && trialNumLevels >= 3
              && ColumnarHierarchy::hierarchicalWinnerRepairEnabled();
          // The best only moves down, so a stale read is at or above the true best:
          // a trial that is neither better nor tied against it cannot win under the
          // lock either, and skipping its leaf walk loses nothing. Tied counts, to
          // keep isEarlierTie's lower-index rule. The runner-up and the best deep
          // trial can keep a tree the best does not, so either one collects it.
          const auto mayBeBest = trialCodelength < bestCodelengthSoFar.load(std::memory_order_relaxed) + 1e-10;
          const auto collectsEagerly = mayBeBest || trackRunnerUp || tracksDeepTrial;
          if (collectsEagerly)
            collectTrialTree();
          const auto trialTopModules = worker.numTopModules();
          const auto trialTime = trialTimer.getElapsedTimeInSec();
          codelengths[trialIndex] = trialCodelength;
          numTopModules[trialIndex] = trialTopModules;
          m_timing.recordTrial(trialIndex, threadNumber, seed, trialTime, trialCodelength, trialTopModules, trialNumLevels);

          if (worker.printAllTrials && m_numTrials > 1) {
            std::lock_guard<std::mutex> lock(outputMutex);
            auto outputTimer = m_timing.scope("output_s");
            // Record this worker's one trial before it writes, so the header's
            // "trials N of M" describes the file. The worker never pushes into
            // m_codelengths itself -- that happens on the serial path -- and an
            // artifact that reported 0 trials would be worse than none (#906).
            if (worker.m_codelengths.empty())
              worker.m_codelengths.push_back(trialCodelength);
            worker.writeResult(static_cast<int>(m_infomap.trialOffset + trialIndex + 1));
          }

          std::lock_guard<std::mutex> lock(bestResultMutex);
          // Best DEEP trial, same criterion as the serial path: codelength with
          // an earliest-index tie-break, so it is independent of which worker
          // finishes first (see maybeTrackBestDeepTrial).
          if (tracksDeepTrial
              && (trialCodelength < result.bestDeepCodelength - 1e-10
                  || (std::abs(trialCodelength - result.bestDeepCodelength) < 1e-10 && trialIndex < result.bestDeepTrialIndex))) {
            result.bestDeepCodelength = trialCodelength;
            result.bestDeepTrialIndex = trialIndex;
            result.bestDeepTree = trialTree;
          }
          const auto bestIndexMissing = result.bestTrialIndex >= m_numTrials;
          const auto isBetter = trialCodelength < result.bestHierarchicalCodelength - 1e-10;
          const auto isEarlierTie = std::abs(trialCodelength - result.bestHierarchicalCodelength) < 1e-10 && trialIndex < result.bestTrialIndex;
          if (bestIndexMissing || isBetter || isEarlierTie) {
            if (trackRunnerUp && result.bestHierarchicalCodelength < std::numeric_limits<double>::max()
                && claimRunnerUp(result, result.bestTrialIndex, result.bestReach, trialCodelength))
              result.runnerUpTree = std::move(result.bestTree);
            result.bestReach = trialReach;
            // Backstop for the gate: an earlier tie can nudge the best up by under
            // 1e-10, and a chain of them can carry it past a stale read.
            if (!collectsEagerly)
              collectTrialTree();
            result.bestSolutionStatistics.clear();
            result.bestSolutionStatistics.str(trialStatistics.str());
            result.bestNumLevels = trialNumLevels;
            result.bestHierarchicalCodelength = trialCodelength;
            result.bestTrialIndex = trialIndex;
            result.bestTree = std::move(trialTree);
            bestCodelengthSoFar.store(trialCodelength, std::memory_order_relaxed);
          } else if (trackRunnerUp && claimRunnerUp(result, trialIndex, trialReach, result.bestHierarchicalCodelength)) {
            result.runnerUpTree = std::move(trialTree);
          }
        } catch (...) {
          workerReady = false;
          recordError(trialIndex);
        }
      }
    }

    // Surface a cancel as InterruptionError, not the generic "Parallel trial
    // failed" the std::exception handler above would otherwise report (#412).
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
    if (result.bestTreeMaterialized)
      return; // deep repair already restored + wrote the (repaired) best tree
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
        // initTree recomputes m_hierarchicalCodelength via calcCodelengthOnTree, which
        // is the OO objective's codelength on the materialized tree. The columnar core is
        // the source of truth for the search codelength (the same rule the columnar
        // materialization site applies), so restore the value the winning trial actually
        // optimized -- otherwise codelength(), and with it the .tree/.json header, reports
        // a different number than the console did.
        //
        // Guarded on columnarSearch rather than on nonRedundant (#1012). The narrow guard
        // was written when L* was the only objective on which the two engines could
        // disagree; composing the metadata and physical-node codebooks (see
        // addColumnarCorrections) added a second one, and the split showed up as console
        // 2.247219447 against 2.577797959367 in the output files for the same run -- only
        // at -N>=2, since this whole block is guarded by m_trialsRun > 1. Guarding on the
        // engine instead of on one objective removes the class of bug rather than this
        // instance of it. Broadening it is not a no-op, and that is deliberate: the columnar
        // search value and the OO recomputation of the *same* partition agree only to the
        // last few ULPs, since the two engines sum the same terms in different orders. A/B
        // across the benchmark set (base and L*, -C and OO, -N1 and -N10) is identical to all
        // 12 printed digits, but read the -o json codelength at full double precision and
        // nine of the 13 -C -N10 rows move in the last bits. The largest is web-NotreDame
        // 5.5685292930834125 -> 5.568529293083488 (+7.6e-14), then science2001
        // --preferred-number-of-modules 25 (-5.0e-14) and powergrid
        // 4.7410720563526025 -> 4.741072056352614 (+1.2e-14); plain science2001, lazega, jazz,
        // netsci, ninetriangles and the multilayer example move by <= 4.4e-15. The four rows
        // that do not move at all are politicalblogs, malaria and air30k (plain and
        // -d --regularized). All nine round to the same 12 significant digits, so nothing
        // printed changes. The value reported after the restore is now the one the winning
        // trial actually optimized and the one the console printed, which is the property
        // this guard exists to hold. The OO arm is byte-exact on all 13 rows (no
        // columnarSearch), and the -C --non-redundant arms were exact before this change --
        // they already restored the columnar value.
        if (m_infomap.columnarSearch)
          m_infomap.m_hierarchicalCodelength = result.bestHierarchicalCodelength;
        // …and the same for the DECOMPOSITION, which initTree leaves either unwritten
        // (flat shortcut: the previous trial's charges survive, so jazz -C -N10 -o json
        // wrote sum(modules[].codelength) = 0.530794 against a codelength of
        // 6.862755928) or on the base objective (a hierarchical L* winner got base-L
        // per-module values: powergrid -C --non-redundant -N5 --seed 1 summed 5.129307
        // against 4.518248787). Re-score the restored tree on the columnar stack so the
        // rewritten file agrees with the console table, which is captured from the live
        // tree of the winning trial and was right all along.
        m_infomap.restampColumnarCodelengths();
      }
      if (!m_infomap.noFinalOutput) {
        auto outputTimer = m_timing.scope("output_s");
        m_infomap.writeResult(); // Overwrite result to get total elapsed time in output file header.
      }
    }
  }

  bool selectParallelTrialMode()
  {
    if (!m_infomap.parallelTrials) {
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
    if (m_infomap.innerParallelization && !m_infomap.columnarSearch) {
      Console::warn(0, "--parallel-trials ignores --inner-parallelization inside trial workers.");
    }
    const unsigned int workers = parallelTrialWorkers();
    Console console;
    Log() << "\n"
          << console.dim() << "  Parallel trials: " << workers << " workers from "
          << omp_get_max_threads() << " OpenMP threads (memory scales with workers; one thread per trial)"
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
  // artifacts before the classification runs, and a second, drifting copy of this
  // condition is exactly how #1018 let a run overwrite its own input.
  HigherOrderInput higherOrderInput() const
  {
    const bool stateOutput = m_network.haveMemoryInput()
        || m_infomap.haveMemory()
        || m_network.higherOrderInputMethodCalled();
    return stateOutput ? HigherOrderInput::Yes : HigherOrderInput::No;
  }

  // Parse the --cluster-data file once, on the main instance before any trial, and
  // keep the result: every trial applies this parse (initTrialPartition), and the
  // duplicate-id report below reads it too. Parsing from initPartition per trial
  // read the file once per trial, and the report used to re-read it a further time
  // to warn outside the trial loop -- ~7% of a --no-infomap -c scoring run (#1072).
  void readClusterData()
  {
    if (!m_infomap.isMainInfomap() || m_infomap.clusterDataFile.empty()) {
      return;
    }

    // The writers add the layer id column only when the run is multilayer, and a
    // multilayer network whose expansion is the identity runs first-order (no memory
    // input, so configureNetworkMode() never sets it). Read with the same test, or
    // Infomap cannot read its own output back (#1273).
    if (m_network.isMultilayerNetwork() && m_infomap.isMultilayerNetwork()) {
      const auto& map = m_network.layerNodeToStateId();
      m_clusterData.readClusterData(m_infomap.clusterDataFile, false, &map);
    } else {
      m_clusterData.readClusterData(m_infomap.clusterDataFile);
    }
    m_haveClusterData = true;
  }

  // Resolve the run's flat initial partition -- a --cluster-data clu, else the
  // one set in memory -- against the leaf network once, before the trials. The
  // trials, serial or parallel, all start from this one module vector, where each
  // used to rebuild it from a nodeId -> moduleId map.
  void resolveInitialPartition()
  {
    if (!m_infomap.isMainInfomap()) {
      return;
    }
    const PartitionRows* partition = nullptr;
    if (!m_infomap.clusterDataFile.empty()) {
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

    const bool fromFile = !m_infomap.clusterDataFile.empty();
    const auto source = fromFile ? fmt::format(FMT_STRING("'{}'"), m_infomap.clusterDataFile) : std::string("the initial partition");
    const auto idPhrase = duplicates.ids == 1 ? "id appears" : "ids appear";

    if (!duplicates.anyConflicting()) {
      // Every repeat agrees on the module, so nothing was replaced and the reader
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
        : m_infomap.haveMemory()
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
      m_infomap.setStateInput();

      if (m_network.isMultilayerNetwork() && !m_infomap.isMultilayerNetwork()) {
        m_infomap.setMultilayerInput();
      }
    } else {
      if (m_infomap.haveMemory() || m_network.higherOrderInputMethodCalled()) {
        Console::warn(0, "Higher-order network specified but no higher-order input found.");
      }
      Console::detail(1, "ordinary network input, using the Map Equation for first-order flows");
    }

    // Set from the shared predicate rather than inside either branch, so the
    // pre-flight's view of which artifacts a run writes cannot diverge from the
    // run's. The first-order branch turns it on too, for consistency, when
    // higher-order input was asked for but not found.
    if (useStateOutput) {
      m_infomap.setStateOutput();
    }

    if (m_network.haveDirectedInput() && m_infomap.isUndirectedFlow()) {
      // Only multilayer input with intra-layer links sets haveDirectedInput: the inter-layer links
      // break the symmetry, so the intra-layer links are expanded to both directions and run with
      // the directed model. That is the undirected multilayer flow, and undirdir was replaced by it
      // with only the note below to show for it (#1233). outdirdir and rawdir are not replaced.
      if (m_infomap.flowModel == FlowModel::undirdir)
        Console::warn(0, "The undirdir flow model has no effect on multilayer input with intra-layer links: the links are expanded to both directions and run with the directed model, which is the flow of the default undirected model.");
      Console::note(1, "Directed input found, changing flow model from '{}' to '{}'.", m_infomap.flowModel, FlowModel(FlowModel::directed));
      m_infomap.flowModel = FlowModel::directed;
    }

    // Undirected flow walks every state link in both directions. That fits states that say only
    // where the walker is, as in a multilayer network, but not a memory network, where a state also
    // says where the walker came from: walked backwards, the link for the path 0 -> 2 -> 3 leaves
    // the walker at 2 in the state that came from 0. Warn rather than switch to directed, which
    // would make every link one-way and change what the input means. Multilayer input is left out:
    // its states are layers, and *Intra/*Inter input was made directed above (#1384).
    if (m_network.haveMemoryInput() && !m_network.isMultilayerNetwork() && m_infomap.isUndirectedFlow())
      Console::warn(0, "The {} flow model walks every state link in both directions. That suits states that say only where the walker is, but not a memory network, where a state also says where the walker came from and a backward step lands in a state with the wrong memory. Use --directed for a memory network.", m_infomap.flowModel);
    m_network.setConfig(m_infomap);
  }

  // Search-shaping flags with no effect on the columnar engine (#827). Wired:
  // --preferred-number-of-modules (PreferredModulesCorrection) and
  // --prefer-modular-solution (honored by the one-level fallback). Dead:
  // --preferred-number-of-levels(-strength), which biases the OO super-search
  // depth — the columnar enter-flow up-build has no depth-preference dial.
  void warnColumnarUnsupportedOptions()
  {
    if (!m_infomap.columnarSearch)
      return;
    if (m_infomap.preferredNumberOfLevels != 0)
      Console::warn(0, "--preferred-number-of-levels has no effect with --columnar (the columnar up-build has no depth-preference bias); ignoring it.");
  }

  // Whether the run starts from a partition, from any of the sources initTrialPartition applies.
  bool haveInputPartition() const
  {
    return !m_infomap.clusterDataFile.empty() || !m_infomap.m_initialPartition.empty() || !m_network.initialPartitionPaths().empty();
  }

  // The one -C run the columnar stack does not score, which appliesObjectiveParameters cannot
  // see because it depends on the input partition. Without one, a --no-infomap run scores the
  // tree initNetwork left, every leaf directly under the root, and a tree with no modules gives
  // the stack nothing to hold: evaluateColumnarPartition hands it to the object-oriented
  // objective, which then decides --entropy-corrected exactly as on the object-oriented engine.
  // Every partition source does give the tree modules (a depth-1 .tree becomes singletons, a
  // bare top-level leaf gets a synthetic module, nodes a .clu leaves out get modules of their
  // own), so "no input partition" is exactly the case that reaches that fallback.
  //
  // --preferred-number-of-modules is not warned about here: objectOrientedTreeCodelength adds
  // its penalty by hand, on the same top modules as the columnar stack (#1068), so the fallback
  // applies it.
  void warnOnColumnarObjectOrientedScoring()
  {
    if (!m_infomap.columnarSearch || !m_infomap.noInfomap || !m_infomap.entropyBiasCorrection)
      return;
    if (m_infomap.m_optimizer->implementsObjectiveParameters())
      return;
    if (haveInputPartition())
      return;
    Console::warn(0, "--entropy-corrected has no effect on this run: without an input partition, --no-infomap scores the partition with no modules, which the columnar engine leaves to the object-oriented objective, and that objective implements the entropy bias correction for the ordinary map equation only. The run reports the uncorrected codelength.");
  }

  void calculateFlowAndInitNetwork()
  {
    // Build the consumed CSR link storage before flow: FlowCalculator reads CSR
    // weights and writes computed flows directly into the CSR arrays, which
    // initNetwork and the output writers then consume.
    m_network.finalizeLinks();
    // Sum each link a b and its opposite link b a for the undirected coding here, where the flow
    // model is final, and not when the links are added: the bindings choose it per run (#1366). The
    // multilayer expansion lists undirected links in both directions itself, so it reads its
    // links as entered.
    m_network.useUndirectedLinkView(m_infomap.flowModel == FlowModel::undirected && !m_infomap.isMultilayerNetwork());

    {
      auto timer = m_timing.scope("flow_calculation_s");
      calculateFlow(m_network, m_infomap);
    }

    if (m_network.isBipartite()) {
      m_infomap.bipartite = true;
    }

    {
      auto timer = m_timing.scope("init_network_s");
      m_infomap.initNetwork(m_network);
    }

    if (m_infomap.numLeafNodes() == 0)
      throw std::domain_error("No nodes to partition");

    checkFlowPostCondition();
    warnOnObjectiveOptionsNotApplied();
    warnOnColumnarObjectOrientedScoring();

    // Build the columnar leaf SoA straight from the network now, while the links
    // are still present (the CLI releases them before the trials run). Reused
    // across trials as the optimizer's input, bypassing the InfoNode leaf tree.
    if (m_infomap.columnarNativeInputEligible())
      m_infomap.buildColumnarLeafInput(m_network);
  }

  // The start within the layers reads the layers from links that the search makes on demand
  // from their factored form, and it starts from the nodes. A run without either goes on as
  // one without the option, so it says that the option is not applied.
  void warnOnLayerwiseStartNotApplied() const
  {
    if (!m_infomap.multilayerLayerwiseStart || m_infomap.noInfomap)
      return;
    if (m_infomap.columnarSearch) {
      Console::warn(0, "--multilayer-layerwise-start has no effect on this run: the columnar search starts on all links.");
      return;
    }
    if (!m_infomap.haveVirtualLeafEdges()) {
      Console::warn(0, "--multilayer-layerwise-start has no effect on this run: the start within the layers is implemented for multilayer input with intra-layer links only that relax by node strength to all layers, with the directed or undirected flow model. It is not implemented with a relax limit, --multilayer-relax-to-self, --multilayer-relax-by-jsd, --weight-threshold, --inner-parallelization, --variable-markov-time, --lossy or state ids with wide gaps. The search starts on all links.");
      return;
    }
    if (!m_infomap.clusterDataFile.empty() || m_haveInitialModules || !m_network.initialPartitionPaths().empty())
      Console::warn(0, "--multilayer-layerwise-start has no effect on this run: the search starts from the modules it is given, not from the nodes.");
  }

  // Options that are accepted, echoed in the run banner and recorded in the run metadata as
  // active, but that the objective this input selects does not act on. Silence made them read as
  // applied: the reported codelength and partition were simply those of a run without them (#904).
  //
  // Warnings rather than errors, and the objective dispatch is left as it is -- combining these
  // objectives is a separate design question. The run path is the right home for this, for the
  // same reason checkFlowPostCondition lives here: initNetwork is public C++ API that embedders
  // call directly, and it runs again per parallel-trial worker.
  void warnOnObjectiveOptionsNotApplied()
  {
    if (!m_infomap.appliesObjectiveParameters()) {
      // Worded from the objective, not from the input: the condition is which objective
      // initOptimizer selected, and state, multilayer and meta-data input are the common way to
      // select another one but not the only way -- --lossy does it on an ordinary network too, and
      // its own validation does not reject these options. The banner above the warning names the
      // objective in use, so the message does not have to.
      if (m_infomap.entropyBiasCorrection)
        Console::warn(0, "--entropy-corrected has no effect on this run: the entropy bias correction is implemented by the ordinary map equation only, and this run uses a different objective. The run optimizes and reports the uncorrected codelength.");
      if (m_infomap.preferredNumberOfModules != 0)
        Console::warn(0, "--preferred-number-of-modules has no effect on this run: the module-count preference is implemented by the ordinary map equation only, and this run uses a different objective.");
    }

    if (m_infomap.haveMetaData() && (m_infomap.haveMemory() || m_infomap.isMultilayerNetwork())) {
      // initOptimizer tests haveMetaData() before haveMemory(), so meta-data wins the OO objective
      // dispatch and that objective has no physical-node codebook -- the aggregation that makes
      // this a memory network does not enter it at all.
      //
      // The message no longer asserts that the RUN is scored that way, because since #1012 it
      // depends on the engine: the columnar core sums corrections instead of selecting one
      // objective, so it scores both codebooks. Gating the warning on columnarSearch was the
      // obvious alternative and was rejected -- this line is master-resident, columnarSearch is
      // not, and a branch-only symbol here would make the line unmergeable upstream and turn every
      // master sync into a conflict. Wording it from the objective instead is true on both engines
      // and on master, and it follows the rule the sibling warnings above already state: word it
      // from the objective, and let the banner name which one is in use. It stays worth printing
      // under -C, where the composed total is the columnar one but getIndexCodelength() and
      // getMetaCodelength() are still materialized through the meta-data objective.
      //
      // It does NOT point at the per-level Levels table, because the columnar per-level
      // breakdown is unreliable in this build (a pre-existing reporting gap, F38 in the
      // notes). On a two-level result it prints all zeros -- jazz -C, and states.net -C with
      // and without metadata. On a hierarchical meta + higher-order result it prints a total
      // that is the meta-data objective's score of the partition rather than the composed
      // codelength the run reports: air30k -C --meta-data -N1 prints a Levels total of
      // 10.626985 against Best codelength 7.580768, and 10.626985 is exactly what the
      // pre-#1012 binary scores that same partition at (10.626984626737512). The sibling
      // branch columnar-report-paths fixes precisely this -- there the table totals the
      // codelength the run reports on both shapes (jazz -C 6.899368; the same air30k run
      // 8.207547, that branch's own value since it predates the composition) -- and will be
      // stacked underneath before either lands.
      Console::warn(0, "--meta-data on higher-order input asks for two independent codebooks: the metadata categories, and the physical-node codebook of the higher-order map equation. The meta-data objective scores state nodes only, without the physical-node codebook -- under it the higher-order structure shapes the network, not the objective.");
    }

    // Recorded teleportation needs a walk that teleports (recordsTeleportation). --regularized sets
    // the option itself, so that warning covers both where the flow model ignores them.
    const auto model = m_infomap.flowModel;
    if (m_infomap.regularized && !m_infomap.usesRegularizedFlow())
      Console::warn(0, "--regularized has no effect with the {} flow model: the regularized flow is implemented for the directed and undirected models only. The run uses the {} flow and reports the codelength without the prior.", io::stringify(model), io::stringify(model));
    else if (m_infomap.recordedTeleportation && !m_infomap.recordsTeleportation())
      Console::warn(0, "--recorded-teleportation has no effect with the {} flow model: it does not teleport, so there are no teleportation steps to record. The run optimizes and reports the codelength without them.", io::stringify(model));

    warnOnTeleportationOptionsNotApplied();
    warnOnMultilayerOptionsNotApplied();
    warnOnOptionsWithoutTheirCompanion();
  }

  // Only options the caller gave are checked, not fields that hold a default.
  void warnIfGiven(const std::string& option, const std::string& reason) const
  {
    if (m_infomap.isOptionGiven(option))
      Console::warn(0, "--{} has no effect on this run: {}.", option, reason);
  }

  void warnOnTeleportationOptionsNotApplied() const
  {
    const bool regularized = m_infomap.usesRegularizedFlow();
    if (m_infomap.flowModel == FlowModel::directed && !regularized)
      return;

    const std::string reason = regularized
        ? "the prior network of --regularized sets how often and where the walk teleports"
        : fmt::format(FMT_STRING("the {} flow model does not teleport"), io::stringify(m_infomap.flowModel));
    warnIfGiven("teleportation-probability", reason);
    warnIfGiven("to-nodes", reason);
  }

  // The relax rate and limits only shape inter-layer links that are simulated by relaxation. A
  // single layer has none, except that --multilayer-relax-by-jsd changes its links all the same.
  void warnOnMultilayerOptionsNotApplied() const
  {
    const bool severalLayers = m_infomap.isMultilayerNetwork() && m_network.numLayers() > 1;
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
    } else if (m_infomap.regularized) {
      warnIfGiven("multilayer-relax-rate", byPrior);
    }

    if (!simulated)
      warnIfGiven("multilayer-relax-by-jsd", notRelaxed);
    else if (m_infomap.regularized)
      warnIfGiven("multilayer-relax-by-jsd", byPrior);
  }

  // Options that only adjust what another option turns on.
  void warnOnOptionsWithoutTheirCompanion() const
  {
    const auto needs = [this](bool haveCompanion, const std::string& option, const std::string& companion) {
      if (!haveCompanion)
        warnIfGiven(option, fmt::format(FMT_STRING("it needs {}"), companion));
    };
    needs(haveInputPartition(), "assign-to-neighbouring-module", "an initial partition, as from --cluster-data");
    needs(m_infomap.haveMetaData(), "meta-data-rate", "--meta-data");
    needs(m_infomap.haveMetaData(), "meta-data-unweighted", "--meta-data");
    needs(m_infomap.entropyBiasCorrection, "entropy-correction-strength", "--entropy-corrected");
    needs(m_infomap.regularized, "regularization-strength", "--regularized");
    needs(m_infomap.regularized && m_infomap.isMultilayerNetwork(), "intra-regularization-strength", "--regularized and multilayer input");
    needs(m_infomap.regularized && m_infomap.isMultilayerNetwork(), "inter-regularization-strength", "--regularized and multilayer input");
    needs(m_infomap.variableMarkovTime, "variable-markov-damping", "--variable-markov-time");
    needs(m_infomap.variableMarkovTime, "variable-markov-min-scale", "--variable-markov-time");
    needs(m_infomap.preferredNumberOfLevels != 0, "preferred-number-of-levels-strength", "--preferred-number-of-levels");
  }

  // The map equation is defined on a visit-rate distribution, so a non-finite
  // or empty flow distribution leaves every codelength downstream meaningless.
  // Such a run used to complete successfully and report "codelength 0" -- a
  // value lower than any true codelength, so a script comparing flow models
  // would select the broken run as the best model. Reject it instead.
  //
  // Only the run path checks this: initNetwork() is public C++ API that callers
  // legitimately invoke before any flow has been calculated, so the condition
  // does not belong inside it.
  //
  // A total that merely differs from 1.0 stays a warning. That is what
  // --skip-adjust-bipartite-flow asks for by design ("Keep flow on bipartite
  // nodes instead of distributing it to primary nodes"), and other flow models
  // may have their own reasons; the run is still interpretable. It is warned at
  // the default verbosity so it is no longer invisible.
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
    m_infomap.m_flowSumsToOne = !zeroFlowIsExpected && !m_infomap.skipAdjustBipartiteFlow && !(m_network.haveFlowConvergence() && !m_network.flowConverged());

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
    // reported a codelength for it (#1232). Check the walk itself as well. A link-free network
    // is checked too when its nodes have flow and teleportation is recorded: the teleportation
    // steps are then the whole walk, and with recorded teleportation to links they land on no
    // node, so the run reported a codelength above the one-level one (#1253). Without recorded
    // teleportation nothing is coded, and the trivial partition at zero bits stays the answer.
    const bool checkWalk = !zeroFlowIsExpected || (sumNodeFlow > 0 && m_infomap.recordsTeleportation());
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
  // too little for a boundary that exists. The bipartite flow adjustment used to leave uncoded
  // feature nodes at flow 0 with negative enter/exit flow, and the two-level index codelength
  // came out at 1.1e-16 -- no cost at all for entering either of two modules (#957). An error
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
  // partition rather than as a failure (#958).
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

  void releaseInputLinksIfCli()
  {
    // If used as a library, we may want to reuse the network instance, else clear to use less memory
    // TODO: May have to use some meta data for output?
    if (m_infomap.isCLI && !m_runParallelTrials) {
      m_network.clearLinks();
    }
  }

  void logRunPartitionStart()
  {
    if (m_infomap.haveMemory())
      Console::detail(2, "run Infomap with memory");
    else
      Console::detail(2, "run Infomap");
#ifdef _OPENMP
    {
      // Prefer the cpuset size (the actual allocation under Linux/SLURM) over
      // omp_get_num_procs(), which ignores affinity; fall back when unknown.
      const unsigned int cpus = m_cpusetCount > 0 ? m_cpusetCount : static_cast<unsigned int>(std::max(1, omp_get_num_procs()));
      const char* source = threadSourceName(m_threadBudget.source);
      const char* innerState = m_infomap.innerParallelization ? "enabled" : "disabled";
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
      if (m_threadBudget.source == ThreadSource::ForkedProcess && m_infomap.numThreads > 1) {
        Console::warn(0, "--num-threads {} is not used: this process was forked from one that had already run on several threads, and can only run on one.", m_infomap.numThreads);
      }
      if (m_cpusetCount > 0) {
        const unsigned int innerThreads = (m_infomap.innerParallelization && !m_runParallelTrials) ? m_threadBudget.threads : 1;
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
  // `Random::seed(unsigned int)` from reseed and from setNonMainConfig), so the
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
    return m_baseSeed + m_infomap.trialOffset + trialIndex;
  }

  // Reseed for every trial, in every mode.
  //
  // This used to happen only in "sharding mode" (trialOffset > 0 or a
  // --trial-results path given), which made the presence of an output flag
  // decide whether the trials were independently seeded or one continuous RNG
  // stream. Adding --trial-results therefore changed the published partition,
  // and the per-trial seeds reported in --timing-json named seeds that never
  // ran their trial. Both are fixed by seeding unconditionally.
  //
  // Set the config field as well as the engine: the recursive partition builds
  // its sub-Infomaps with setNonMainConfig, which seeds each one from
  // Config::seedToRandomNumberGenerator, so an engine-only reseed would leave
  // the whole recursion on the base seed and make shard trial i differ from the
  // same trial run any other way. runTrials restores the base seed afterwards.
  void seedTrial(unsigned int trialIndex)
  {
    const auto seed = trialSeed(trialIndex);
    m_infomap.seedToRandomNumberGenerator = seed;
    m_infomap.reseed(static_cast<unsigned int>(seed));
  }

  void runTrial(unsigned int trialIndex, Result& result)
  {
    seedTrial(trialIndex);
    m_infomap.m_columnarFlatFirstTrial = ((m_infomap.trialOffset + trialIndex) % 2) == 1;
    m_infomap.removeModules();
    // A previous trial can leave the objective's network-level terms for a module network,
    // as the restore of its super-level tree does (#837). A trial without an initial
    // partition starts from the leaves on them, tracking a codelength off by a constant
    // that the one-level comparison in partition() reads. Restore them here, as init()
    // set them for the first trial (#1284).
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

    if (!infomap.clusterDataFile.empty() && !m_network.initialPartitionPaths().empty())
      Console::note(0, "--cluster-data overrides embedded JSON initial-partition paths.");

    if (!infomap.clusterDataFile.empty()) {
      // The parse readClusterData() did before the trials, and for a clu the
      // modules resolveInitialPartition() made from it; shared read-only by the
      // parallel-trial workers. The fallback only serves a caller that skipped run().
      if (m_haveClusterData)
        infomap.initPartition(m_clusterData, infomap.clusterDataIsHard, m_haveInitialModules ? &m_initialModules : nullptr);
      else
        infomap.initPartition(infomap.clusterDataFile, infomap.clusterDataIsHard, &m_network);
    } else if (m_haveInitialModules)
      infomap.initPartition(m_initialModules, infomap.clusterDataIsHard);
    else if (!m_network.initialPartitionPaths().empty()) {
      // Embedded JSON nodes[].path / states[].path, reusing the .tree channel.
      unsigned int numNodesNotInNetwork = 0;
      const auto normalizedTree = infomap.normalizeTreePaths(m_network.initialPartitionPaths(), numNodesNotInNetwork);
      if (numNodesNotInNetwork > 0)
        Console::note(1, "{} nodes in embedded initial-partition paths not found in network.", numNodesNotInNetwork);
      // --two-level keeps only the top-level module, so a ragged tree is fine there (#1469).
      if (!infomap.twoLevel)
        InfomapBase::validateClusterDataTreeShape(normalizedTree);
      infomap.initTreeInput(normalizedTree, infomap.clusterDataIsHard);
    }
  }

  void executeTrial(InfomapBase& infomap)
  {
    if (!infomap.noInfomap)
      infomap.runPartition();
    else if (infomap.columnarSearch)
      // Input-partition codelength on the columnar structure (base + correction).
      // It also stamps the per-node charges onto the tree, which is what the
      // object-oriented branch below gets as a side effect of calcCodelengthOnTree:
      // without it, -C --no-infomap -c <flat .clu> left every InfoNode::codelength at
      // zero and printed a per-level table of 0.000000 next to a real codelength.
      infomap.m_hierarchicalCodelength = infomap.evaluateColumnarPartition();
    else
      infomap.m_hierarchicalCodelength = infomap.calcCodelengthOnTree(infomap.root(), true);

    if (infomap.haveHardPartition()) {
      infomap.restoreHardPartition();
      // The hard modules were leaves while the run scored the tree, so their own codebooks
      // were not in its codelength. Score the tree that is returned (#1207).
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
    // numLevels, which counts over every branch. This used to walk the first-child chain
    // only, so on a ragged tree the JSON recorded one arbitrary branch's depth and
    // disagreed with the .tree file and the summary it describes (#1036). The parallel
    // path below records printPerLevelCodelength's level count, which is the same depth.
    m_timing.recordTrial(trialIndex, 0, trialSeed(trialIndex), timer.getElapsedTimeInSec(), m_infomap.m_hierarchicalCodelength, m_infomap.numTopModules(), m_infomap.numLevels());

    if (m_infomap.printAllTrials && m_numTrials > 1) {
      auto outputTimer = m_timing.scope("output_s");
      m_infomap.writeResult(static_cast<int>(m_infomap.trialOffset + trialIndex + 1));
    }

    maybeTrackBestDeepTrial(trialIndex, result);

    const bool trackRunnerUp = tracksRunnerUp();
    const double reach = trackRunnerUp ? trialDissolveReach(m_infomap) : 0.0;
    if (m_infomap.m_hierarchicalCodelength < result.bestHierarchicalCodelength - 1e-10) {
      // The overtaken winner is a runner-up candidate now, and its tree is bestTree.
      if (trackRunnerUp && result.bestHierarchicalCodelength < std::numeric_limits<double>::max()
          && claimRunnerUp(result, result.bestTrialIndex, result.bestReach, m_infomap.m_hierarchicalCodelength))
        result.runnerUpTree = std::move(result.bestTree);
      result.bestReach = reach;
      updateBestResult(trialIndex, result);
    } else if (trackRunnerUp && claimRunnerUp(result, trialIndex, reach, result.bestHierarchicalCodelength)) {
      m_infomap.root().sortChildrenOnFlow(); // the paths updateBestResult and the parallel path record
      for (auto it(m_infomap.iterLeafNodes()); !it.isEnd(); ++it)
        result.runnerUpTree.emplace_back(it->stateId, it.path());
    }
  }

  // The runner-up dissolve (#1127) prices every trial of a multi-trial hierarchical
  // run. Not under L*: the pass's gain there is a base-objective estimate, and
  // dissolveColumnarBest re-scores a candidate by materializing it.
  bool tracksRunnerUp() const
  {
    return m_infomap.columnarSearch && !m_infomap.twoLevel && !m_infomap.nonRedundant && m_numTrials > 1
        && !m_infomap.haveHardPartition() && !m_infomap.noInfomap;
  }

  // What the terminal dissolve would bring this trial's tree to, priced on the trial's
  // own stack while it still exists -- the pass's gain alone, no score and no result. A
  // tree the stack does not hold (a kept seed, the one-module fallback) is not priced:
  // lowest(), so it is offered the dissolve rather than ruled out.
  static double trialDissolveReach(InfomapBase& infomap)
  {
    if (!infomap.m_columnarTrialStack || !infomap.m_columnarTrialStackIsTree)
      return std::numeric_limits<double>::lowest();
    return infomap.m_hierarchicalCodelength + infomap.m_columnarTrialStack->dissolveUnprofitableLevels(true);
  }

  // Offer a trial that is not (or no longer) the winner to the runner-up slot. Returns
  // whether its tree must be kept: not when its reach cannot beat bestL, which only
  // falls from here, so the end-of-run gate would skip it anyway.
  static bool claimRunnerUp(Result& result, unsigned int trialIndex, double reach, double bestL)
  {
    if (!(reach < result.runnerUpReach - 1e-10 || (std::abs(reach - result.runnerUpReach) < 1e-10 && trialIndex < result.runnerUpTrialIndex)))
      return false;
    result.runnerUpReach = reach;
    result.runnerUpTrialIndex = trialIndex;
    result.runnerUpTree.clear();
    return reach < bestL - 1e-10;
  }

  // Keep the best DEEP (non-two-level) trial for the once-per-run hierarchical
  // repair. Only materializes a tree when this trial actually takes the slot, so
  // the common case costs one numLevels() check per trial.
  void maybeTrackBestDeepTrial(unsigned int trialIndex, Result& result)
  {
    if (!m_infomap.columnarSearch || m_infomap.twoLevel || m_numTrials <= 1)
      return;
    if (!ColumnarHierarchy::hierarchicalWinnerRepairEnabled())
      return;
    if (m_infomap.numLevels() < 3)
      return; // two-level-shaped: the flat repair path already covers it
    if (m_infomap.m_hierarchicalCodelength >= result.bestDeepCodelength - 1e-10)
      return;
    result.bestDeepCodelength = m_infomap.m_hierarchicalCodelength;
    result.bestDeepTrialIndex = trialIndex;
    result.bestDeepTree.clear();
    for (auto it(m_infomap.iterLeafNodes()); !it.isEnd(); ++it)
      result.bestDeepTree.emplace_back(it->stateId, it.path());
  }

  void updateBestResult(unsigned int trialIndex, Result& result)
  {
    result.bestSolutionStatistics.clear();
    result.bestSolutionStatistics.str("");
    result.bestNumLevels = printPerLevelCodelength(m_infomap.root(), result.bestSolutionStatistics);
    result.bestHierarchicalCodelength = m_infomap.m_hierarchicalCodelength;
    result.bestTrialIndex = trialIndex;
    m_infomap.root().sortChildrenOnFlow();
    auto outputTimer = m_timing.scope("output_s");
    if (!m_infomap.noFinalOutput) {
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
    if (!m_infomap.summaryJsonPath.empty()) {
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
      writeJsonReport(m_infomap.summaryJsonPath, runSummaryReportJson(report), m_infomap.overwriteOutput());
    }

    if (!m_infomap.timingJsonPath.empty()) {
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
      report.includeMemory = m_infomap.memoryReport;
      if (report.includeMemory) {
        report.memory = currentMemoryReport(report.network.nodes, report.network.links);
      }
      writeJsonReport(m_infomap.timingJsonPath, runTimingReportJson(report), m_infomap.overwriteOutput());
    }

    if (!m_infomap.runManifestPath.empty()) {
      RunIdentities identities;
      identities.input = m_infomap.inputIdentity();
      identities.clusterData = m_infomap.clusterDataIdentity();
      identities.metaData = m_infomap.metaDataIdentity();
      identities.configFingerprint = m_infomap.runConfigFingerprint();
      writeJsonReport(m_infomap.runManifestPath, runManifestJson(m_infomap, identities), m_infomap.overwriteOutput());
    }

    if (!m_infomap.trialResultsPath.empty()) {
      TrialResultsFile trialResultsFile;
      // The identity this run captured, not a re-read: a binding run has no
      // networkFile to re-hash and emitted an empty fingerprint, which
      // infomap.merge rejects, and a CLI re-read could disagree with the
      // headers if the file changed during the run (#1026).
      trialResultsFile.networkFingerprint = m_infomap.inputIdentity().hash;
      trialResultsFile.configFingerprint = m_infomap.runConfigFingerprint();
      trialResultsFile.infomapVersion = INFOMAP_VERSION;
      trialResultsFile.baseSeed = m_baseSeed;
      trialResultsFile.trialOffset = m_infomap.trialOffset;
      trialResultsFile.numTrials = m_numTrials;

      // Build per-trial entries from timing records.
      const auto timingTrials = m_timing.trials();
      for (std::size_t s = 0; s < timingTrials.size(); ++s) {
        const auto& rec = timingTrials[s];
        if (!rec.valid) continue;
        TrialResultEntry entry;
        entry.trial = m_infomap.trialOffset + static_cast<unsigned int>(s);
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
      const unsigned int globalBestIndex = m_infomap.trialOffset + result.bestTrialIndex;
      if (m_infomap.printTree && !m_infomap.noFileOutput) {
        // Always use the trial-numbered basename for the shard best tree, regardless of
        // printAllTrials, so the merge step always finds a per-shard-named file.
        const auto treeBasename = m_infomap.outDirectory + m_infomap.outName
            + "_trial_" + std::to_string(globalBestIndex + 1);
        const auto treeAbsPath = outputFilenameForResultKey(treeBasename, "tree");

        const bool alreadyWritten = pathExists(treeAbsPath);
        if (!alreadyWritten || m_infomap.overwriteOutput()) {
          auto outputTimer = m_timing.scope("output_s");
          m_infomap.writeTree(treeAbsPath, false);
        }

        // For higher-order input the physical tree is a projection: the same node id
        // appears under several modules, so it cannot express the partition that was
        // found. Write the state-level companion too, since this file is the only
        // artifact infomap.merge reads and --no-final-output (which the HPC recipe
        // prescribes) means nothing else writes it (#906).
        std::string statesTreeAbsPath;
        if (m_infomap.haveMemory()) {
          statesTreeAbsPath = outputFilenameForResultKey(treeBasename + "_states", "tree");
          if (!pathExists(statesTreeAbsPath) || m_infomap.overwriteOutput()) {
            auto outputTimer = m_timing.scope("output_s");
            m_infomap.writeTree(statesTreeAbsPath, true);
          }
        }

        // Store the tree path relative to the results file's directory, so the
        // merge tool can resolve it from wherever the results file lives.
        std::string resultsDir;
        const auto lastSlash = m_infomap.trialResultsPath.find_last_of("/\\");
        if (lastSlash != std::string::npos) {
          resultsDir = m_infomap.trialResultsPath.substr(0, lastSlash + 1);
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

      writeJsonReport(m_infomap.trialResultsPath, serializeTrialResults(trialResultsFile), m_infomap.overwriteOutput());
    }
  }

private:
  InfomapBase& m_infomap;
  Network& m_network;
  TimingRegistry& m_timing;
  RunReportNetwork m_reportNetwork;
  const unsigned int m_numTrials = m_infomap.numTrials;
  // Captured before the first trial reseeds the config field, so the run keeps a
  // stable notion of "the seed the user asked for".
  const unsigned long m_baseSeed = m_infomap.seedToRandomNumberGenerator;
  const bool m_convergeTrials = m_infomap.convergeTrials;
  unsigned int m_trialsRun = m_infomap.numTrials; // actual count; equals m_numTrials unless --converge stops early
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

std::map<unsigned int, std::vector<unsigned int>> InfomapBase::getMultilevelModules(bool states)
{
  if (haveMemory() && !states) {
    throw std::runtime_error("Cannot get multilevel modules on higher-order network without states.");
  }
  unsigned int maxDepth = maxTreeDepth();
  unsigned int numModuleLevels = maxDepth - 1;
  std::map<unsigned int, std::vector<unsigned int>> modules;
  if (maxDepth < 2) return modules;
  for (unsigned int level = 1; level <= numModuleLevels; ++level) {
    for (auto it(iterLeafNodes(static_cast<int>(level))); !it.isEnd(); ++it) {
      auto& node = *it;
      auto nodeId = states ? node.stateId : node.physicalId;
      modules[nodeId].push_back(it.moduleId());
    }
  }
  return modules;
}

// ===================================================
// IO
// ===================================================

std::string InfomapBase::codelengthText() const
{
  return isLogVisible() ? io::stringify(*this) : std::string();
}

std::ostream& operator<<(std::ostream& out, const InfomapBase& infomap)
{
  return infomap.toString(out);
}

// ===================================================
// Getters
// ===================================================

unsigned int InfomapBase::numLevels() const
{
  return maxTreeDepth();
}

unsigned int InfomapBase::depthOfFirstLeaf() const
{
  unsigned int depth = 0;
  InfoNode* n = m_root.firstChild;
  while (n != nullptr) {
    ++depth;
    n = n->firstChild;
  }
  return depth;
}

unsigned int InfomapBase::maxTreeDepth() const
{
  unsigned int maxDepth = 0;
  for (auto it = root().begin_tree(); !it.isEnd(); ++it) {
    const InfoNode& node = *it;
    if (node.isLeaf()) {
      if (it.depth() > maxDepth) {
        maxDepth = it.depth();
      }
    }
  }
  return maxDepth;
}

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
    setConfig(Config(m_currentParameters, isCLI));
    m_network.setConfig(*this);
  }

  Log::init(verbosity, silent, verboseNumberPrecision);

  printPrettyStart(*this, m_startDate, static_cast<unsigned int>(m_initialPartition.size()));
#ifdef _OPENMP
  {
    // No thread count here: the budget is only resolved when the run starts, and
    // the Threads section reports it. Opening a team to count it printed the
    // OpenMP default instead, and started that many threads before the budget
    // applied (#1145).
    Console console;
    Log().print("{} Runtime    OpenMP {}\n", console.bullet(), _OPENMP);
  }
#endif

  m_network.postProcessInputData();
  if (m_network.numNodes() == 0) {
    m_network.readInputData(networkFile);
  }

  if (!metaDataFile.empty()) {
    initMetaData(metaDataFile);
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
  Log::precision(verboseNumberPrecision);

  // Stamp the owner thread (gates the callback) and clear any leftover cancel so
  // the instance is reusable after an interrupted run (issue #412). The team count
  // starts over for the same reason: it describes this run, not the instance.
  m_ownerThreadId = std::this_thread::get_id();
  m_cancelRequested.store(false, std::memory_order_relaxed);
  m_largestTeamSize.store(1, std::memory_order_relaxed);
  pollInterrupt();

  TimingRegistry timing;
  Stopwatch totalTimer(true);
  RunSession runSession(*this, network, timing);
  auto runResult = runSession.run();

  if (columnarCheck) {
    // Phase-1a correctness gate: reproduce the final tree's hierarchical
    // codelength from the columnar core. A match validates the new structure's
    // ingestion + aggregation + base map-equation math before we build the
    // move loop and interior tuning on it.
    ColumnarMapEquation columnar;
    columnar.buildFromTree(root(), m_leafNodes, isUndirectedClustering());
    const double columnarL = columnar.hierarchicalCodelength();
    const double treeL = getHierarchicalCodelength();
    const double diff = columnarL - treeL;
    const double rel = treeL > 1e-16 ? diff / treeL : 0.0;
    Console().section("Columnar check");
    Console::detail(0, "tree {} vs columnar {}, diff {:.3g} ({:.2g}%), {} modules, {} levels", io::toPrecision(treeL), io::toPrecision(columnarL), diff, rel * 100, columnar.numModules(), columnar.numLevels());
  }

  if (columnarTwoLevel) {
    // Phase 1b/1c: run the columnar optimizer and compare to the OO result.
    // Two-level parity is like-for-like under --two-level; hierarchical parity
    // (two-level + enter-flow super-search) is compared to the full OO run
    // (the residual gap is the recursion contribution, the M2 target).
    Console().section("Columnar optimizer");

    Stopwatch cw2(true);
    ColumnarTwoLevel opt2;
    opt2.buildFromLeaves(m_leafNodes, isUndirectedClustering(), seedToRandomNumberGenerator);
    const double columnar2L = opt2.optimizeTwoLevel();
    cw2.stop();

    Stopwatch cwH(true);
    ColumnarHierarchy optH;
    optH.buildFromLeaves(m_leafNodes, isUndirectedClustering(), seedToRandomNumberGenerator);
    const double columnarHL = optH.optimizeHierarchical(levelAggregationLimit);
    cwH.stop();

    Stopwatch cwF(true);
    ColumnarHierarchy optF;
    optF.buildFromLeaves(m_leafNodes, isUndirectedClustering(), seedToRandomNumberGenerator);
    const double columnarFL = optF.optimizeFlexible();
    cwF.stop();

    Stopwatch cwC(true);
    ColumnarHierarchy optC;
    optC.buildFromLeaves(m_leafNodes, isUndirectedClustering(), seedToRandomNumberGenerator);
    const double columnarCL = optC.optimizeColumnar();
    cwC.stop();

    const double ooL = getHierarchicalCodelength();
    // Report OO depth as shallowest..deepest branch (numLevels walks only the
    // first-child chain, so on a ragged tree it is the shallow branch).
    Console::detail(0, "OO {} (depth {}..{}) · columnar 2-level {} ({} mods, {:.3g}s) · columnar hier {} ({} lvl, {:.3g}s) · columnar flex {} ({} lvl, {:.3g}s), flex gap {:.2g}% · columnar converge {} ({} lvl, {:.3g}s), converge gap {:.2g}%", io::toPrecision(ooL), numLevels(), maxTreeDepth(), io::toPrecision(columnar2L), opt2.numTopModules(), cw2.getElapsedTimeInSec(), io::toPrecision(columnarHL), optH.numHierLevels(), cwH.getElapsedTimeInSec(), io::toPrecision(columnarFL), optF.numHierLevels(), cwF.getElapsedTimeInSec(), ooL > 1e-16 ? (columnarFL - ooL) / ooL * 100 : 0.0, io::toPrecision(columnarCL), optC.numHierLevels(), cwC.getElapsedTimeInSec(), ooL > 1e-16 ? (columnarCL - ooL) / ooL * 100 : 0.0);
  }

  m_elapsedTime.stop();
  m_endDate = Date();
  runSession.printSummary(runResult);
  totalTimer.stop();
  timing.setPhase("total_s", totalTimer.getElapsedTimeInSec());
  runSession.writeRunReports(runResult);
}

// ===================================================
// Run: Init: *
// ===================================================

InfomapBase& InfomapBase::initMetaData(const std::string& metaDataFile)
{
  m_network.readMetaData(metaDataFile);
  return *this;
}

InfomapBase& InfomapBase::initNetwork(Network& network)
{
  if (network.numNodes() == 0)
    throw std::domain_error("No nodes in network");
  // A fresh network init invalidates any previous hard partition restore buffer.
  m_originalLeafNodes.clear();
  if (m_root.firstChild != nullptr || m_root.collapsedFirstChild != nullptr) {
    m_root.deleteChildren();
    m_leafNodes.clear();
  }
  generateSubNetwork(network);

  initOptimizer();

  // Per-instance network properties for entropy bias correction must be set after the
  // optimizer/objective exists and before init() reads them via calcCodelength(). Taken
  // from the network passed in, not from m_network: this instance may be a parallel-trial
  // worker, which is handed the run's network here and never owns one (#989).
  if (entropyBiasCorrection) {
    m_optimizer->setNetworkProperties(network);
    m_entropyBiasTotalDegree = BiasedMapEquation::entropyBiasTotalDegree(network);
  }

  init();
  return *this;
}

InfomapBase& InfomapBase::initNetwork(InfoNode& parent, bool asSuperNetwork)
{
  m_originalLeafNodes.clear();
  generateSubNetwork(parent);

  if (asSuperNetwork)
    transformNodeFlowToEnterFlow(m_root);

  // Before init() prices the one-level codelength with it (#1283).
  m_optimizer->setNumNetworkNodes(numLeafNodes());

  init();
  return *this;
}

InfomapBase& InfomapBase::initPartition(const std::string& clusterDataFile, bool hard, const Network* network)
{
  ClusterMap clusterMap;
  // Same test as readClusterData() in the run path (#1273).
  if (network != nullptr && network->isMultilayerNetwork() && isMultilayerNetwork()) {
    const auto& map = network->layerNodeToStateId();
    clusterMap.readClusterData(clusterDataFile, false, &map);
  } else {
    clusterMap.readClusterData(clusterDataFile);
  }
  return initPartition(clusterMap, hard);
}

InfomapBase& InfomapBase::initPartition(const ClusterMap& clusterMap, bool hard, const std::vector<unsigned int>* resolvedModules)
{
  Console().status("Initial", fmt::format(FMT_STRING("reading {}"), clusterMap.filename()));
  Console::detail(1, "init partition from file '{}'", clusterMap.filename());

  const auto& ext = clusterMap.extension();

  if (ext == "tree" || ext == "ftree") {
    unsigned int numTreeNodesNotInNetwork = 0;
    const auto normalizedTree = normalizeTreePaths(clusterMap.treePaths(), numTreeNodesNotInNetwork);
    if (numTreeNodesNotInNetwork > 0) {
      Console::note(1, "{} physical nodes in tree not found in network.", numTreeNodesNotInNetwork);
    }
    // --two-level keeps only the top-level module, so a ragged tree is fine there (#1469).
    if (!twoLevel)
      validateClusterDataTreeShape(normalizedTree);
    initTreeInput(normalizedTree, hard);
  } else if (ext == "clu") {
    // Repeated ids in this file are reported once per run by
    // RunSession::reportDuplicateIds, not here: this runs per trial, and per
    // trial it printed the warning ten times on -N10 and not at all under
    // --parallel-trials, where the worker's initTrialPartition is wrapped in
    // Log::ScopedMute.
    if (resolvedModules != nullptr)
      initPartition(*resolvedModules, hard);
    else
      initPartition(clusterMap.partition(), hard);
  }

  // An initial partition read from a .tree file is exactly the ragged case, so this has
  // to count over every branch -- it used to print the first-child branch's depth (#1036).
  const unsigned int initialDepth = numLevels();
  Console().status("Initial", fmt::format(FMT_STRING("generated {} levels, codelength {}"), initialDepth, io::toPrecision(m_hierarchicalCodelength)));
  Console::detail(1, "generated {} levels, codelength {:g} + {:g} = {}", initialDepth, getIndexCodelength(), m_hierarchicalCodelength - getIndexCodelength(), io::toPrecision(m_hierarchicalCodelength));

  return *this;
}

NodePaths InfomapBase::normalizeTreePaths(const TreePaths& tree, unsigned int& numNodesNotInNetwork) const
{
  numNodesNotInNetwork = 0;
  NodePaths normalized;
  normalized.reserve(tree.size());

  // Fast path: every row is a state-level leaf — pass through.
  bool allState = std::all_of(tree.begin(), tree.end(), [](const auto& tp) { return tp.idType == TreeLeafIdType::state; });
  if (allState) {
    for (const auto& tp : tree)
      normalized.emplace_back(tp.nodeId, tp.path);
    completeTopLevelLeafPaths(normalized);
    return normalized;
  }

  // Build physical -> [state ids] index across the active leaf set.
  std::map<unsigned int, std::vector<unsigned int>> physicalToStateIds;
  for (const auto* leafNode : m_leafNodes) {
    physicalToStateIds[leafNode->physicalId].push_back(leafNode->stateId);
  }

  // Count how many tree rows reference each physical id; a physical id may
  // appear multiple times (one row per state) on higher-order outputs.
  std::map<unsigned int, unsigned int> physicalRowCount;
  for (const auto& tp : tree) {
    if (tp.idType == TreeLeafIdType::physical)
      ++physicalRowCount[tp.nodeId];
  }

  std::map<unsigned int, unsigned int> physicalRowsConsumed;
  std::map<unsigned int, unsigned int> physicalStatesConsumed;
  // Physical nodes whose states are spread over more than one module. A physical .tree
  // has one row per (module, physical node) and no state ids, so which state went to
  // which module simply is not in the file -- the pairing below is ascending state id
  // against file order, which is a guess (#908).
  unsigned int numSplitPhysicalNodes = 0;

  for (const auto& tp : tree) {
    if (tp.idType == TreeLeafIdType::state) {
      normalized.emplace_back(tp.nodeId, tp.path);
      continue;
    }

    const auto it = physicalToStateIds.find(tp.nodeId);
    if (it == physicalToStateIds.end()) {
      ++numNodesNotInNetwork;
      continue;
    }

    auto& rowsConsumed = physicalRowsConsumed[tp.nodeId];
    auto& statesConsumed = physicalStatesConsumed[tp.nodeId];
    const auto totalRows = physicalRowCount[tp.nodeId];
    const auto remainingRows = totalRows - rowsConsumed;
    const auto remainingStates = it->second.size() - statesConsumed;

    if (remainingStates == 0) {
      ++numNodesNotInNetwork;
      ++rowsConsumed;
      continue;
    }

    if (rowsConsumed == 0 && totalRows > 1 && it->second.size() > 1)
      ++numSplitPhysicalNodes;

    // If this is the last row for this physical id, claim every remaining state.
    // Otherwise consume one state per row, preserving 1:1 alignment when the
    // original output wrote one row per state.
    const auto statesToAssign = (remainingRows <= 1) ? remainingStates : 1u;
    for (unsigned int i = 0; i < statesToAssign; ++i) {
      normalized.emplace_back(it->second[statesConsumed + i], tp.path);
    }
    statesConsumed += statesToAssign;
    ++rowsConsumed;
  }

  if (numSplitPhysicalNodes > 0) {
    Console::warn(0,
                  "{} {} states split across modules in this tree. A physical "
                  "tree cannot express which state belongs to which module, so the states were paired "
                  "with the rows in ascending state-id order and the partition read back is likely not "
                  "the one that was written. Use the states tree (_states.tree) for an exact round trip.",
                  numSplitPhysicalNodes,
                  numSplitPhysicalNodes == 1 ? "physical node has its" : "physical nodes have their");
  }

  completeTopLevelLeafPaths(normalized);
  return normalized;
}

// Refuse cluster data that gives a module both a leaf and a sub-module as children.
//
// Called where a tree is *parsed from input*, not from initTree itself. initTree also
// materializes trees the engine generated -- the best-result restore, the deep-repair
// reseed, and on the columnar engine every trial's own partition -- which cannot mix
// depths by construction. Running the check there cost O(leaves x depth) std::map
// insertions per call to reject a condition that can never hold: ~1.6M insertions per
// trial on a 325k-node network. Validating where input enters keeps initTree a pure
// materialization step, and keeps ExitCode::InputError on a path that is actually
// handling input (#990).
void InfomapBase::validateClusterDataTreeShape(const NodePaths& tree)
{
  // Refuse a module that would get both a leaf and a sub-module as children. The
  // search never produces that shape -- checked across 205k leaves at depths 2 to 8 --
  // and the code downstream assumes it cannot happen: the per-level aggregation used to
  // dereference the leaf's null firstChild, the Newick writer emits an empty taxon for
  // the leaf, and the objective gives the same partition two different codelengths
  // depending on the order the rows appear in the file. Supporting the shape means
  // deciding what the map equation is for a module that codes a leaf and a sub-module
  // side by side, which is a modelling question rather than a fix, so the input is
  // named and rejected instead of silently reinterpreted (#898). Callers skip the check
  // under --two-level, where initTree keeps only the top-level module of each path
  // and drops the sub-module structure anyway (#1469).
  std::map<Path, bool> prefixHasLeafChild;
  std::map<Path, bool> prefixHasModuleChild;
  for (const auto& nodePath : tree) {
    const auto& path = nodePath.second;
    if (path.size() < 2)
      continue;
    Path prefix;
    for (size_t i = 0; i + 1 < path.size(); ++i) {
      prefix.push_back(path[i]);
      if (i + 2 == path.size())
        prefixHasLeafChild[prefix] = true;
      else
        prefixHasModuleChild[prefix] = true;
    }
  }
  for (const auto& it : prefixHasLeafChild) {
    if (prefixHasModuleChild.count(it.first) == 0)
      continue;
    std::string modulePath;
    for (const auto level : it.first) {
      if (!modulePath.empty())
        modulePath += ':';
      modulePath += io::stringify(level);
    }
    throw InfomapError(ExitCode::InputError,
                       fmt::format(FMT_STRING("Cluster data mixes depths under module {}: it has both a leaf node and a "
                                              "sub-module as children. Infomap's own output never has that shape, and the "
                                              "codelength of such a module is not defined, so the tree cannot be used as an "
                                              "initial partition. Give every node under module {} the same depth, or pass "
                                              "--two-level to keep only the top-level assignment."),
                                   modulePath,
                                   modulePath));
  }
}

// A hard partition keeps each of its modules whole, which a tree only defines for
// one level of modules. A deeper tree is refused rather than read as one of its
// levels. A one-level tree is the partition a .clu file gives, and is applied the
// same way; initTree has no hard partition and ran it as a soft one (#1244).
InfomapBase& InfomapBase::initTreeInput(const NodePaths& tree, bool hard)
{
  if (!hard)
    return initTree(tree);
  PartitionRows topModules;
  topModules.nodeIds.reserve(tree.size());
  topModules.moduleIds.reserve(tree.size());
  for (const auto& nodePath : tree) {
    const auto& path = nodePath.second;
    if (path.empty())
      continue;
    if (path.size() > 2)
      throw InfomapError(ExitCode::InputError,
                         fmt::format(FMT_STRING("A hard partition from a tree must be one level deep, but node {} is "
                                                "in a sub-module. Give only the top-level modules, as a .clu file does."),
                                     nodePath.first));
    topModules.nodeIds.push_back(nodePath.first);
    topModules.moduleIds.push_back(path[0]);
  }
  return initPartition(topModules, true);
}

InfomapBase& InfomapBase::initTree(const NodePaths& tree)
{
  Log(4) << "Init tree... ";
  // Re-materializing the tree invalidates the columnar decomposition of the previous
  // one, index term included: whatever writes the new tree's charges sets it again
  // (columnarPartition and restampColumnarCodelengths both stamp right after calling
  // here). Without this, initPartition's own "generated {} levels, codelength {:g} +
  // {:g} = {}" line -- which reads getIndexCodelength() -- printed the PREVIOUS trial's
  // columnar index term under -vv --non-redundant -c <file> --num-trials > 1, against
  // this trial's freshly computed total.
  m_columnarIndexCodelength = -1.0;
  int maxDepth = 2;
  // If only two-level partition, we can directly use initPartition
  for (const auto& nodePath : tree) {
    if (nodePath.second.size() > 2) {
      maxDepth = std::max(maxDepth, static_cast<int>(nodePath.second.size()));
    }
  }
  // A deeper tree under --two-level takes the same route, keeping each leaf's top-level
  // module and dropping the sub-module structure below it. That is the collapse the
  // hierarchical path performs with removeSubModules, and doing it here means the
  // objective is initialised by the branch that works: building the full tree and then
  // running a two-level search over it left the search with the deeper tree's
  // index/module codelengths, which it reported as 0 -- or, with the tuning loop
  // enabled, aborted on "fineTune() called but numLevels != 2" (#898).
  if (maxDepth == 2 || twoLevel) {
    PartitionRows topModules;
    topModules.nodeIds.reserve(tree.size());
    topModules.moduleIds.reserve(tree.size());
    for (const auto& nodePath : tree) {
      topModules.nodeIds.push_back(nodePath.first);
      topModules.moduleIds.push_back(nodePath.second[0]); // First level module
    }
    initPartition(topModules, false);
    // Score the tree for the side effect only. initPartition updates the objective's
    // aggregate bookkeeping but writes no InfoNode::codelength, so without this the
    // shortcut leaves every module holding whatever it held before -- 0 on a fresh
    // instance, or a stale value from an earlier, deeper trial on a reused one. The
    // deep branch below already ends in this same call, and the fields it writes are
    // read by the per-level table and by "codelength" per module in the JSON output.
    // restoreBestResult re-materializes a best-of-N winner through here and rewrites
    // the output file, so a flat winner used to land zeros in the rewritten JSON.
    // The return value is deliberately dropped: initPartition has just set
    // m_hierarchicalCodelength from getCodelength(), which is what restoreBestResult
    // reports, and for the biased objective the sum over nodes need not agree with the
    // search bookkeeping to the last digit. Side effect only means no reported number
    // moves -- verified bit-identical over the benchmark set.
    //
    // It does cost one extra pass on --no-infomap with cluster data, where executeTrial
    // scores the tree again: web-NotreDame with a flat 325k-leaf tree goes 1.45-1.46s ->
    // 1.47-1.49s, +1.4%, while the same run with a deep tree is unchanged because the
    // branch below has always ended in this call. Every other caller either runs a search
    // that dwarfs the pass or scores once, and the alternative -- threading an "already
    // scored" flag from here into the trial loop -- buys back one pass on a path that
    // runs no search, at the price of a stateful contract between the two.
    calcCodelengthOnTree(root(), true);
    return *this;
  }

  // Tear down the existing partition. Detach the leaves first so that the
  // module destruction below does not also destroy them, then collect every
  // released leaf for re-attachment.
  std::map<unsigned int, unsigned int> nodeIdToIndex;
  unsigned int leafIndex = 0;
  for (auto* leafNode : m_leafNodes) {
    if (leafNode->parent != nullptr)
      leafNode->parent->releaseChildren();
    leafNode->parent = nullptr;
    leafNode->next = nullptr;
    leafNode->previous = nullptr;
    nodeIdToIndex[leafNode->stateId] = leafIndex;
    ++leafIndex;
  }
  m_root.deleteChildren();

  // Build the module tree by walking each path top-down and creating only
  // missing prefixes — this guarantees that two leaves sharing a path prefix
  // share the same ancestor modules, which is what determines codelength.
  std::map<Path, InfoNode*> moduleByPathPrefix;

  auto numNodesFound = 0;
  auto numNodesNotInNetwork = 0;
  for (const auto& nodePath : tree) {
    const auto& path = nodePath.second;
    if (path.empty())
      continue;

    ++numNodesFound;
    InfoNode* leafNode = nullptr;
    const auto nodeIdIt = nodeIdToIndex.find(nodePath.first);
    if (nodeIdIt == nodeIdToIndex.end()) {
      ++numNodesNotInNetwork;
      continue;
    }
    leafNode = m_leafNodes[nodeIdIt->second];

    InfoNode* parent = &m_root;
    Path prefix;
    for (size_t i = 0; i + 1 < path.size(); ++i) {
      prefix.push_back(path[i]);
      auto inserted = moduleByPathPrefix.emplace(prefix, nullptr);
      if (inserted.second) {
        auto* module = &allocNode();
        parent->addChild(module);
        inserted.first->second = module;
      }
      parent = inserted.first->second;
    }

    parent->addChild(leafNode);
    if (static_cast<int>(path.size()) > maxDepth)
      maxDepth = static_cast<int>(path.size());
  }

  if (numNodesNotInNetwork > 0) {
    Console::note(1, "{}/{} nodes in tree not found in network.", numNodesNotInNetwork, numNodesFound);
  }

  auto numNodesAddedToNeighbouringModules = 0;
  auto numNodesWithoutClusterInfo = 0;

  // Set orphaned nodes to their own or neighbouring module
  EdgeScratch orphanEdgeScratch;
  for (auto& leafNode : m_leafNodes) {
    if (leafNode->parent != nullptr) {
      continue;
    }

    ++numNodesWithoutClusterInfo;
    if (assignToNeighbouringModule) {
      // Take first neighbour that has a module assigned
      for (auto& edge : outEdges(*leafNode, orphanEdgeScratch)) {
        if (edge.neighbour->parent != nullptr) {
          edge.neighbour->parent->addChild(leafNode);
          ++numNodesAddedToNeighbouringModules;
          break;
        }
      }
      // Check incoming links if still orphan
      if (leafNode->parent == nullptr) {
        for (auto& edge : inEdges(*leafNode, orphanEdgeScratch)) {
          if (edge.neighbour->parent != nullptr) {
            edge.neighbour->parent->addChild(leafNode);
            ++numNodesAddedToNeighbouringModules;
            break;
          }
        }
      }
      // Set to own module if no neighbour module available
      if (leafNode->parent == nullptr) {
        auto* module = &allocNode();
        root().addChild(module);
        module->addChild(leafNode);
      }
    } else {
      // Set to own module if no neighbour module available
      auto* module = &allocNode();
      root().addChild(module);
      module->addChild(leafNode);
    }
  }
  if (numNodesWithoutClusterInfo > 0) {
    if (assignToNeighbouringModule) {
      Console::note(1, "{} nodes not found in tree, {} are put into neighbouring modules and {} into separate modules.", numNodesWithoutClusterInfo, numNodesAddedToNeighbouringModules, numNodesWithoutClusterInfo - numNodesAddedToNeighbouringModules);
    } else {
      Console::note(1, "{} nodes not found in tree are put into separate modules.", numNodesWithoutClusterInfo);
    }
  }

  aggregateFlowValuesFromLeafToRoot();
  initTree();
  initNetwork();
  m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();
  // Init partition to calculate indexCodelength and moduleCodelength
  if (haveModules())
    setActiveNetworkFromChildrenOfRoot();
  else
    setActiveNetworkFromLeafs();
  initPartition();

  m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
  Console().status("Initial", fmt::format(FMT_STRING("codelength {:g}, {} levels, {} top modules"), m_hierarchicalCodelength, maxDepth, numTopModules()));
  Log(1) << std::setprecision(6);
  return *this;
}

/**
 * clusterIds is a map from nodeId -> clusterId
 */
InfomapBase& InfomapBase::setInitialPartitionRows(const std::vector<unsigned int>& layerIds,
                                                  const std::vector<unsigned int>& nodeIds,
                                                  const std::vector<unsigned int>& moduleIds)
{
  if (nodeIds.size() != moduleIds.size())
    throw std::invalid_argument("setInitialPartition: node/module arrays must have equal length");
  m_initialPartition.layerIds = layerIds;
  m_initialPartition.nodeIds = nodeIds;
  m_initialPartition.moduleIds = moduleIds;
  return *this;
}

InfomapBase& InfomapBase::initPartition(const PartitionRows& partition, bool hard)
{
  return initPartition(resolvePartition(partition, m_network).modules, hard);
}

InfomapBase::ResolvedPartition InfomapBase::resolvePartition(const PartitionRows& partition, const Network& network) const
{
  const unsigned int numNodes = numLeafNodes();

  // Leaf index by state id, hashed: one O(1) lookup per row and per link below.
  std::unordered_map<unsigned int, unsigned int> leafIndex;
  leafIndex.reserve(numNodes);
  for (unsigned int i = 0; i < numNodes; ++i)
    leafIndex.emplace(m_leafNodes[i]->stateId, i);

  // Each leaf's module id from its last row, and how many rows reached it.
  std::vector<unsigned int> moduleIdOfLeaf(numNodes, 0);
  std::vector<unsigned int> rowsOfLeaf(numNodes, 0);
  // Rows that changed a leaf's module, allocated on the first repeat: a
  // well-formed partition has one row per node and never needs it.
  std::vector<unsigned int> conflictingRowsOfLeaf;
  unsigned int numClusterNodeIdsNotInNetwork = 0;

  const auto* layerNodeToStateId = partition.hasLayers() ? &network.layerNodeToStateId() : nullptr;

  for (std::size_t row = 0; row < partition.size(); ++row) {
    auto stateId = partition.nodeIds[row];
    if (layerNodeToStateId != nullptr) {
      const auto layerId = partition.layerIds[row];
      const auto nodeId = partition.nodeIds[row];
      const auto notInNetwork = [&]() {
        return std::out_of_range("Initial partition references a multilayer node not in the network: (layer " + std::to_string(layerId) + ", node " + std::to_string(nodeId) + ")");
      };
      const auto layerIt = layerNodeToStateId->find(layerId);
      if (layerIt == layerNodeToStateId->end())
        throw notInNetwork();
      const auto nodeIt = layerIt->second.find(nodeId);
      if (nodeIt == layerIt->second.end())
        throw notInNetwork();
      stateId = nodeIt->second;
    }
    const auto leafIt = leafIndex.find(stateId);
    if (leafIt == leafIndex.end()) {
      ++numClusterNodeIdsNotInNetwork;
      continue;
    }
    const auto leaf = leafIt->second;
    const auto moduleId = partition.moduleIds[row];
    if (rowsOfLeaf[leaf] != 0 && moduleIdOfLeaf[leaf] != moduleId) {
      if (conflictingRowsOfLeaf.empty())
        conflictingRowsOfLeaf.assign(numNodes, 0);
      ++conflictingRowsOfLeaf[leaf];
    }
    moduleIdOfLeaf[leaf] = moduleId; // the last row wins
    ++rowsOfLeaf[leaf];
  }

  if (numClusterNodeIdsNotInNetwork > 0) {
    Console::note(1, "{} node ids in cluster file not found in network.", numClusterNodeIdsNotInNetwork);
  }

  ResolvedPartition resolved;

  // Repeats, over the rows that reached a leaf. The example id is there to
  // illustrate the problem, so a conflicting id always beats one that merely
  // repeats a row verbatim; within a tier the id with the most rows wins, and
  // then the smallest id.
  auto& duplicates = resolved.duplicates;
  bool exampleIsConflicting = false;
  for (unsigned int leaf = 0; leaf < numNodes; ++leaf) {
    const auto rows = rowsOfLeaf[leaf];
    if (rows < 2)
      continue;
    const auto conflicting = conflictingRowsOfLeaf.empty() ? 0u : conflictingRowsOfLeaf[leaf];
    const auto nodeId = m_leafNodes[leaf]->stateId;
    duplicates.rows += rows - 1;
    ++duplicates.ids;
    const bool isConflicting = conflicting > 0;
    if (isConflicting) {
      duplicates.conflictingRows += conflicting;
      ++duplicates.conflictingIds;
    }
    const bool betterTier = isConflicting && !exampleIsConflicting;
    const bool sameTier = isConflicting == exampleIsConflicting;
    const bool moreRows = sameTier && rows > duplicates.maxRowsForOneId;
    const bool smallerIdOnTie = sameTier && rows == duplicates.maxRowsForOneId && nodeId < duplicates.exampleId;
    if (betterTier || moreRows || smallerIdOnTie) {
      duplicates.maxRowsForOneId = rows;
      duplicates.exampleId = nodeId;
      exampleIsConflicting = isConflicting;
    }
  }

  // Number the modules by ascending module id, counting only the ids that got a
  // node, so ids the network does not have leave no empty module behind.
  std::vector<unsigned int> usedModuleIds;
  usedModuleIds.reserve(numNodes);
  for (unsigned int leaf = 0; leaf < numNodes; ++leaf) {
    if (rowsOfLeaf[leaf] != 0)
      usedModuleIds.push_back(moduleIdOfLeaf[leaf]);
  }
  std::sort(usedModuleIds.begin(), usedModuleIds.end());
  usedModuleIds.erase(std::unique(usedModuleIds.begin(), usedModuleIds.end()), usedModuleIds.end());

  auto& modules = resolved.modules;
  modules.assign(numNodes, 0);
  unsigned int numNodesWithoutClusterInfo = 0;
  for (unsigned int leaf = 0; leaf < numNodes; ++leaf) {
    if (rowsOfLeaf[leaf] == 0) {
      ++numNodesWithoutClusterInfo;
      continue;
    }
    modules[leaf] = static_cast<unsigned int>(std::lower_bound(usedModuleIds.begin(), usedModuleIds.end(), moduleIdOfLeaf[leaf]) - usedModuleIds.begin());
  }

  if (numNodesWithoutClusterInfo == 0) {
    return resolved;
  }

  auto moduleIndex = static_cast<unsigned int>(usedModuleIds.size());
  // Reused as the placed flag: a leaf a row reached, or one placed below.
  auto& placed = rowsOfLeaf;

  if (assignToNeighbouringModule) {
    Console::note(1, "{} nodes not found in cluster file are put into neighbouring modules if possible.", numNodesWithoutClusterInfo);
    EdgeScratch edgeScratch;
    for (unsigned int i = 0; i < numNodes; ++i) {
      if (placed[i] != 0)
        continue;
      // Check out edges greedily for connected modules
      auto& node = *m_leafNodes[i];
      for (auto& e : outEdges(node, edgeScratch)) {
        const auto targetNodeIndex = leafIndex.find(e.neighbour->stateId)->second;
        if (placed[targetNodeIndex] != 0) {
          placed[i] = 1;
          modules[i] = modules[targetNodeIndex];
          break;
        }
      }
      if (placed[i] == 0) {
        // Check in edges greedily for connected modules
        for (auto& e : inEdges(node, edgeScratch)) {
          const auto sourceNodeIndex = leafIndex.find(e.neighbour->stateId)->second;
          if (placed[sourceNodeIndex] != 0) {
            placed[i] = 1;
            modules[i] = modules[sourceNodeIndex];
            break;
          }
        }
      }
      if (placed[i] == 0) {
        // No connected node with a module index, fall back to create new module
        placed[i] = 1;
        modules[i] = moduleIndex;
        ++moduleIndex;
      }
    }
  } else {
    Console::note(1, "{} nodes not found in cluster file are put into separate modules.", numNodesWithoutClusterInfo);
    // Put non-selected nodes in its own module
    for (unsigned int i = 0; i < numNodes; ++i) {
      if (placed[i] == 0) {
        modules[i] = moduleIndex;
        ++moduleIndex;
      }
    }
  }

  return resolved;
}

InfomapBase& InfomapBase::initPartition(std::vector<std::vector<unsigned int>>& clusters, bool hard)
{
  Log(3).print("\n -> Init {} partition... ", hard ? "hard" : "soft") << std::flush;
  unsigned int numNodes = numLeafNodes();
  // Get module indices from the merge structure
  std::vector<unsigned int> modules(numNodes);
  std::vector<unsigned int> selectedNodes(numNodes, 0);
  unsigned int moduleIndex = 0;

  for (auto& cluster : clusters) {
    if (cluster.empty())
      continue;
    for (auto id : cluster) {
      ++selectedNodes[id];
      modules[id] = moduleIndex;
    }
    ++moduleIndex;
  }

  // Put non-selected nodes in its own module
  unsigned int numNodesWithoutClusterInfo = 0;
  for (unsigned int i = 0; i < numNodes; ++i) {
    if (selectedNodes[i] == 0) {
      modules[i] = moduleIndex;
      ++moduleIndex;
      ++numNodesWithoutClusterInfo;
    }
  }
  if (numNodesWithoutClusterInfo > 0)
    Console::note(1, "{} nodes not found in cluster file are put into separate modules.", numNodesWithoutClusterInfo);

  return initPartition(modules, hard);
}

InfomapBase& InfomapBase::initPartition(const std::vector<unsigned int>& modules, bool hard)
{
  removeModules();
  setActiveNetworkFromLeafs();
  // Re-init the objective for the leaf network before scoring a leaf partition on it.
  // The objective's network-level terms (the base map equation's nodeFlow_log_nodeFlow,
  // and each derived objective's equivalent) describe whichever network was active when
  // they were last initialised -- root's children, not necessarily the leaves. Both the
  // multi-level branch of initTree and the fast super-level search leave them initialised
  // for a *module* network, and nothing restored them here, so re-initialising a two-level
  // partition on a reused instance scored the leaves against the module network's terms.
  // That is #831: on politicalblogs a preceding multi-level trial left the term at the
  // two top modules' -1.0 instead of the leaves' -7.6, and the recomputed codelength came
  // out one whole one-level codelength too low -- negative, and written to the .tree file
  // while the console reported the correct value.
  // removeModules() above has just made the leaves root's children again, which is what
  // initNetwork() reads. Skip it when the terms already describe the leaf network: the
  // walk is over every leaf through the sibling chain, and paying it per trial costs
  // web-NotreDame --two-level --columnar ~2.5% for nothing.
  restoreLeafNetworkTerms();
  initPartition(); // TODO: confusing same name, should be able to init default without arguments here too
  moveActiveNodesToPredefinedModules(modules);
  consolidateModules(false);

  if (hard) {
    // Save the original network
    m_originalLeafNodes.swap(m_leafNodes);

    // Use the pre-partitioned network as the new leaf network
    unsigned int numNodesInNewNetwork = numTopModules();
    m_leafNodes.resize(numNodesInNewNetwork);
    unsigned int nodeIndex = 0;
    unsigned int numLinksInNewNetwork = 0;
    for (InfoNode& node : m_root) {
      m_leafNodes[nodeIndex] = &node;
      // Give the hard module a node id of its own, so that a tree saved by node id over this
      // network (the super-level tree in hierarchicalPartition) can be rebuilt with initTree.
      node.stateId = nodeIndex;
      // Collapse children
      node.collapseChildren();
      numLinksInNewNetwork += node.outDegree();
      ++nodeIndex;
    }

    Console::detail(1, "hard-partitioned the network to {} nodes and {} links with codelength {}", numNodesInNewNetwork, numLinksInNewNetwork, io::stringify(*this));
  } else {
    Console().status("Initial", fmt::format(FMT_STRING("codelength {}, {} top modules"), io::stringify(*this), numTopModules()));
  }
  m_hierarchicalCodelength = getCodelength();

  return *this;
}

void InfomapBase::generateSubNetwork(Network& network)
{
  unsigned int numNodes = network.numNodes();
  auto& metaData = network.metaData();
  numMetaDataDimensions = network.numMetaDataColumns();

  Console::detail(1, "build internal network with {} nodes and {} links", numNodes, network.numLinks());
  if (!metaData.empty()) {
    Console::detail(1, "with {} meta-data records in {} dimensions", metaData.size(), numMetaDataDimensions);
  }

  // With the links in factored form, the leaf nodes get their edges from it when asked
  // instead of storing one for every link it stands for. What rescales single edges or
  // reads the stored ones from several threads keeps the stored edges.
  m_virtualLeafEdges = nullptr;
  m_ownVirtualLeafEdges.reset();
  bool useVirtualLeafEdges = network.haveImplicitLinks() && !variableMarkovTime && !innerParallelization && VirtualLeafEdges::supports(network);
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // The lossy map equation reads the stored edges of the leaf nodes
  if (lossy)
    useVirtualLeafEdges = false;
#endif
  // The columnar comparisons build their leaf network from the stored edges too. The
  // columnar search itself reads the network (buildColumnarLeafInput).
  if (columnarCheck || columnarTwoLevel)
    useVirtualLeafEdges = false;

  m_leafNodes.reserve(numNodes);
  m_nodePool.reserve(numNodes);
  double sumNodeFlow = 0.0;
  double sumTeleFlow = 0.0;

  // Every per-layer teleport term the objective adds is a teleport flow times a teleport
  // weight, or a difference of two such flows, so a network where nothing teleports
  // contributes nothing at all. Skipping the data there costs one scan and saves an
  // InfoNodeExtras per leaf node plus a per-module map lookup on every move. It is all
  // or nothing: a node that does not teleport still pays the flow its module teleports
  // away, so its own zero is not enough to leave it out.
  bool haveLayerTeleportFlow = false;
  if (isRegularizedMultilayerFlow()) {
    for (auto& nodeIt : network.nodes()) {
      if (nodeIt.second.intraLayerTeleFlow > 0) {
        haveLayerTeleportFlow = true;
        break;
      }
    }
  }

  for (auto& nodeIt : network.nodes()) {
    auto& networkNode = nodeIt.second;
    auto* node = &allocNode(networkNode.flow, networkNode.id, networkNode.physicalId, networkNode.layerId);
    node->data.teleportWeight = networkNode.teleportWeight;
    node->data.teleportFlow = networkNode.teleFlow;
    node->data.exitFlow = networkNode.exitFlow;
    node->data.enterFlow = networkNode.enterFlow;
    // Only regularized-multilayer flow consumes layerTeleFlowData; populating it
    // unconditionally would allocate an InfoNodeExtras for every node and defeat
    // the out-of-line shrink (extras must stay null in the common case).
    if (haveLayerTeleportFlow)
      node->ensureExtras().layerTeleFlowData.emplace_back(networkNode.layerId, networkNode.intraLayerTeleFlow, networkNode.intraLayerTeleWeight);
    // Log(1) << "Node " << node->stateId << " (" << node->layerId << "," << node->physicalId << ") data: " << node->data << ", tele-flow: " << networkNode.teleFlow << ", intra-tele: " << networkNode.intraLayerTeleFlow << "\n";
    if (haveMetaData()) {
      auto meta = metaData.find(networkNode.id);
      if (meta != metaData.end()) {
        node->ensureExtras().metaData = meta->second;
      } else {
        node->ensureExtras().metaData = std::vector<int>(numMetaDataDimensions, -1);
      }
    }
    sumNodeFlow += networkNode.flow;
    sumTeleFlow += networkNode.teleFlow;
    m_root.addChild(node);
    m_leafNodes.push_back(node);
  }
  m_root.data.flow = sumNodeFlow;
  m_root.data.teleportFlow = sumTeleFlow;
  if (std::abs(sumNodeFlow - 1.0) > 1e-10)
    Console::warn(1, "Total flow on nodes differs from 1.0 by {:g}.", sumNodeFlow - 1.0);

  // Self-links are left out of the optimization: they don't change enter/exit flow on modular level
  std::vector<unsigned int> outDegree(numNodes, 0);
  std::vector<unsigned int> inDegree(numNodes, 0);
  std::vector<double> entropies(numNodes, 0);
  {
    std::vector<double> sumWeight(numNodes, 0);
    network.forEachLink([&](unsigned int sourceIndex, unsigned int targetIndex, double weight, double&) {
      if (sourceIndex == targetIndex)
        return;
      ++outDegree[sourceIndex];
      ++inDegree[targetIndex];
      const double weightEntropy = infomath::plogp(weight);
      entropies[sourceIndex] -= weightEntropy;
      sumWeight[sourceIndex] += weight;
      if (isUndirectedFlow()) {
        entropies[targetIndex] -= weightEntropy;
        sumWeight[targetIndex] += weight;
      }
    });
    for (unsigned int i = 0; i < numNodes; ++i)
      entropies[i] = sumWeight[i] > 1e-9 ? (entropies[i] + infomath::plogp(sumWeight[i])) / sumWeight[i] : 0;
  }

  double maxEntropy = 0.0;
  double maxFlow = 0.0;
  double entropyRate = 0.0;
  for (unsigned int i = 0; i < numNodes; ++i) {
    InfoNode& node = *m_leafNodes[i];
    if (!useVirtualLeafEdges)
      node.reserveEdges(outDegree[i], inDegree[i]);
    maxEntropy = std::max(maxEntropy, entropies[i]);
    entropyRate += node.data.flow * entropies[i];
    maxFlow = std::max(maxFlow, node.data.flow);
  }

  m_entropyRate = entropyRate;
  m_maxEntropy = maxEntropy;
  m_maxFlow = maxFlow;

  if (useVirtualLeafEdges) {
    Console::detail(1, "reading the links between state nodes from their factored form");
    m_ownVirtualLeafEdges = std::make_unique<VirtualLeafEdges>(network.sharedImplicitLinks(), m_leafNodes, markovTime);
    m_virtualLeafEdges = m_ownVirtualLeafEdges.get();
    return;
  }

  // Global and variable Markov time are in the coded link flow already (FlowCalculator)
  network.forEachCodedLink([&](unsigned int sourceIndex, unsigned int targetIndex, double, double flow) {
    if (sourceIndex != targetIndex)
      m_leafNodes[sourceIndex]->addOutEdge(*m_leafNodes[targetIndex], flow);
  });
}

void InfomapBase::generateSubNetwork(InfoNode& parent)
{
  // Store parent module
  m_root.owner = &parent;
  m_root.data = parent.data;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  m_root.lossyEntropy = parent.lossyEntropy;
  m_root.lossyFlowLogFlow = parent.lossyFlowLogFlow;
#endif

  unsigned int numNodes = parent.childDegree();
  m_leafNodes.resize(numNodes);
  // Reserve the pool to the exact clone count. The ramp slack is small, but the
  // recursive phase keeps many sub-Infomaps alive at once and the summed slack
  // dominates the pool RSS overhead on higher-order networks; an exact first
  // chunk removes it. Module nodes allocated later still ramp from
  // kInitialChunk, which stays tight for the tiny refined modules.
  m_nodePool.reserve(numNodes);

  // Decide whether a link stays inside the module from the module's own node
  // list, never from the neighbour's parent pointer. In the recursive partition,
  // the task that owns a neighbouring module reparents its nodes while this one
  // runs, so reading the neighbour's parent would be a data race.
  const NodeIndexTable ownNodes(parent);

  // The index of each out-link's target in this module, in iteration order, so each
  // link is looked up once.
  std::vector<unsigned int> targetIndices;
  std::vector<unsigned int> outDegree(numNodes, 0);
  std::vector<unsigned int> inDegree(numNodes, 0);
  unsigned int childIndex = 0;
  EdgeScratch edgeScratch;
  for (InfoNode& node : parent) {
    for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
      const unsigned int targetIndex = ownNodes.find(edge.neighbour);
      targetIndices.push_back(targetIndex);
      if (targetIndex != NodeIndexTable::notFound) {
        ++outDegree[childIndex];
        ++inDegree[targetIndex];
      }
    }
    ++childIndex;
  }

  Console::detail(1, "generate sub network with {} nodes", numNodes);

  childIndex = 0;
  for (InfoNode& node : parent) {
    auto* clonedNode = &allocNode(node);
    clonedNode->initClean();
    clonedNode->reserveEdges(outDegree[childIndex], inDegree[childIndex]);
    m_root.addChild(clonedNode);
    node.index = childIndex;
    m_leafNodes[childIndex] = clonedNode;
    ++childIndex;
  }

  // Clone the links inside the module
  auto targetIndex = targetIndices.cbegin();
  childIndex = 0;
  for (InfoNode& node : parent) {
    for (const InfoEdge& edge : outEdges(node, edgeScratch)) {
      if (*targetIndex != NodeIndexTable::notFound)
        m_leafNodes[childIndex]->addOutEdge(*m_leafNodes[*targetIndex], edge.flow);
      ++targetIndex;
    }
    ++childIndex;
  }
}

void InfomapBase::init()
{
  Log(3) << "InfomapBase::init()...\n";

  // Enter/exit flow now comes entirely from FlowCalculator, stored on the network and
  // copied onto the leaf nodes in generateSubNetwork -- so initEnterExitFlow() (which
  // recomputed it here from the InfoNode edges) is retired. FlowCalculator is the
  // single source of truth for all flow, including Markov-time / variable-Markov-time
  // scaling and recorded-teleportation enter/exit.

  initNetwork();

  // The one-module partition's codelength, not the bare root's. They differ by any
  // partition-level term the objective charges, and the collapse below installs this
  // value verbatim on a tree that does have one module -- so a reference without the
  // term made `Relative savings` compare two different objectives, and made a
  // collapsed run report a number its own tree does not evaluate to (#1020). No
  // effect unless such a term is configured: with --preferred-number-of-modules
  // unset the cost is identically zero.
  m_oneLevelCodelength = calcCodelength(m_root) + calcTreeCodelengthCost(1);
  // Its columnar counterpart depends on the same thing this one does -- the leaf
  // network and the active objective -- so it is invalidated here and computed at
  // most once per run, not once per trial (see columnarPartition). The columnar
  // index term goes with it: an instance re-run with a different objective must not
  // answer getIndexCodelength() from the previous run's stack.
  m_columnarOneLevelCodelength = -1.0;
  m_columnarIndexCodelength = -1.0;
  // Same reasoning for the seed's own codelength (#824): it prices the initial partition
  // on this network under this objective, and an instance re-run with either changed
  // must not compare against the previous run's value.
  m_columnarSeedCodelength = -1.0;
  Console::detail(1, "one-level codelength: {}", logText(m_oneLevelCodelength));
}

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
std::vector<unsigned int> InfomapBase::noiseTopModules() const
{
  std::vector<unsigned int> noise;
  if (!lossy)
    return noise;
  // A module is noise iff its naming overhead exceeds the priced dynamics it covers:
  // l_i = plogp(P_i) - sum_alpha plogp(p_alpha) > lambda * H_i. The per-module leaf
  // sums (P_i, F_i, H_i) are carried on the module node by consolidateModules.
  unsigned int index = 1;
  for (const InfoNode& module : m_root) {
    const double loss = infomath::plogp(module.data.flow) - module.lossyFlowLogFlow;
    if (loss > lossyLambda * module.lossyEntropy + 1e-12)
      noise.push_back(index);
    ++index;
  }
  return noise;
}
#endif

// ===================================================
// Run: *
// ===================================================

void InfomapBase::setupColumnarOptimizer(ColumnarHierarchy& opt, unsigned long seed)
{
  opt.search().setRun({ [this] { pollInterrupt(); }, innerParallelization, [this](unsigned int threads) { recordTeamSize(threads); } });
  if (m_columnarNativeInput && !haveHardPartition()) {
    // Native leaf SoA built once from the network (see buildColumnarLeafInput),
    // bypassing the InfoNode leaf tree as the optimizer's input. Lent to the
    // optimizer, not copied: this is the leaf CSR, 24 B per link, and it is
    // immutable for the whole run. It outlives every trial's optimizer (owned by
    // this InfomapBase, or by the main instance for a parallel-trial worker), which
    // is what buildFromBorrowedLevel requires.
    const ColumnarLevel& leaf = columnarLeafInput();
    // The flow model, teleport totals included (buildFromLeaves derives it
    // itself; the level builders need it passed so the module teleport terms use
    // the whole-network totals, not zero).
    opt.buildFromBorrowedLevel(leaf, ColumnarBoundaryFlow::forLeaves(leaf, isUndirectedClustering(), recordsTeleportation()), seed, 0.0);
  } else {
    opt.buildFromLeaves(m_leafNodes, isUndirectedClustering(), seed, recordsTeleportation());
  }
  opt.search().setRecordedTeleportation(recordsTeleportation());
  opt.setNonRedundant(nonRedundant);
  opt.setNonRedundantExact(nonRedundantExact);
  // The columnar interior refinement stops at a diminishing-returns knee; its
  // default (5e-3, set in ColumnarHierarchy) drops the low-value tail sweeps
  // (measured: on web-scale directed nets the last sweep cost ~18% of the trial
  // for +0.06% codelength; shallow nets run a single sweep and are unaffected).
  // The shared OO --tune-iteration-relative-threshold default (1e-5) is too fine
  // to trigger it, so honor that flag for the columnar engine only when the user
  // set it — explicitly on the command line (parsedOptions, so an explicit value
  // equal to the OO default also counts), or to a non-default value through the
  // library API (which bypasses the CLI parser).
  static const double kOoRelTuneDefault = Config().minimumRelativeTuneIterationImprovement;
  const bool relTuneSetExplicitly = std::any_of(parsedOptions.begin(), parsedOptions.end(), [](const ParsedOption& o) {
    return o.longName == "tune-iteration-relative-threshold";
  });
  if (relTuneSetExplicitly || minimumRelativeTuneIterationImprovement != kOoRelTuneDefault)
    opt.setMinRelativeTuneImprovement(minimumRelativeTuneIterationImprovement);
  addColumnarCorrections(opt);
}

bool InfomapBase::deepRepairColumnarBest(NodePaths& tree, double& codelength, bool freshDiscovery)
{
  // Deep repair of the winning -2 columnar trial (#889): seed a two-level
  // stack from the best tree and run the expensive split-discovery
  // interleave ONCE, keeping the result only when it lowers the codelength.
  // Exploration stays cheap per trial; the discovery cost is paid once per
  // run and amortizes with -N. Runs after the trial loop with a seed derived
  // from the configured seed, so results are deterministic and identical in
  // serial and parallel-trial modes.
  // A deep (multi-level) winner is repaired by the hierarchical split operator
  // (COL_HSPLIT_WINNER); a flat winner by the two-level interleave as before.
  bool deepWinner = false;
  for (const auto& nodePath : tree)
    if (nodePath.second.size() != 2) {
      deepWinner = true;
      break;
    }

  ColumnarHierarchy opt;
  // Golden-ratio offset: a repair seed decoupled from every per-trial seed.
  setupColumnarOptimizer(opt, seedToRandomNumberGenerator + 0x9e3779b9UL);
  // Base objective: the two-level split operator is a no-op, and the
  // hierarchical one is measurably not worth its scaffolding — on the base
  // networks the whole once-per-run pass buys −0.0005% (web-NotreDame) and
  // −0.0008% (science2001) while re-building a 325k-node optimizer, seeding a
  // 6-level stack and re-materializing the tree (+7.0% and +0.3% CPU). The
  // repairable hierarchical headroom lives on the memory/state objectives.
  if (!opt.search().hasAttributeCorrections())
    return false;
  // Single-trial runs pay the expensive fresh split discovery only when the
  // trial's own regroup detector escalated (the pathology signal): on a
  // healthy network the fresh sub-clusters are where the -N1 repair's whole
  // cost lives (malaria -C -N1: 0.36 -> 0.96 s) while the cheap sources are
  // what it would have used anyway. -N >= 2 always runs in full, as before.
  opt.setFreshDiscovery(freshDiscovery);

  // Per-leaf module paths from the best tree (paths are coarsest-first with a
  // trailing leaf-rank slot; a -2 tree has exactly one module level).
  std::unordered_map<unsigned int, std::size_t> leafOfState;
  leafOfState.reserve(m_leafNodes.size());
  for (std::size_t i = 0; i < m_leafNodes.size(); ++i)
    leafOfState.emplace(m_leafNodes[i]->stateId, i);
  std::vector<std::vector<int>> paths(m_leafNodes.size());
  for (const auto& nodePath : tree) {
    auto it = leafOfState.find(nodePath.first);
    if (it == leafOfState.end() || nodePath.second.size() < 2)
      return false; // tree does not match the leaf network: leave it alone
    if (deepWinner) {
      // Every module level, coarsest-first, dropping the leaf-rank slot.
      std::vector<int> p;
      p.reserve(nodePath.second.size() - 1);
      for (std::size_t j = 0; j + 1 < nodePath.second.size(); ++j)
        p.push_back(static_cast<int>(nodePath.second[j]));
      paths[it->second] = std::move(p);
    } else {
      paths[it->second] = { static_cast<int>(nodePath.second.front()) };
    }
  }
  for (const auto& p : paths)
    if (p.empty())
      return false; // leaf missing from the tree

  if (!opt.seedHierarchyFromLeafPaths(paths))
    return false;
  const double repairedL = deepWinner ? opt.deepRepairHierarchicalStack() : opt.deepRepairTwoLevelStack();
  if (repairedL >= codelength - 1e-10)
    return false;
  tree = opt.toNodePaths(m_leafNodes);
  codelength = repairedL;
  return true;
}

bool InfomapBase::dissolveColumnarBest(NodePaths& tree, double& codelength, bool treeIsMaterialized)
{
  // Once-per-run terminal pass, after any deep repair: dissolve the intermediate
  // modules of the settled winner whose index codebook no longer pays for itself, and
  // keep the ragged result only when it lowers the codelength on the active objective.
  // Deliberately NOT per trial: a ragged winner cannot be fed back to the per-run deep
  // repair (seedHierarchyFromLeafPaths is strict-depth), so running this before it
  // would forfeit the memory/state objectives' repair gain (#1074).
  //
  // The stack to dissolve is the winning trial's own whenever it is still around and
  // still IS the tree in memory -- the last serial trial won and nothing changed it
  // since, which is every single-trial run -- so the common case builds nothing: no
  // optimizer, no seed, no leaf-CSR aggregation. Otherwise (the best trial was not the
  // last, a parallel-trial run, or the deep repair changed the winner) seed one from
  // `tree`, which the search and the deep repair keep rectangular.
  std::unique_ptr<ColumnarHierarchy> seeded;
  ColumnarHierarchy* stack = nullptr;
  if (treeIsMaterialized && m_columnarTrialStack && m_columnarTrialStackIsTree) {
    stack = m_columnarTrialStack.get();
  } else {
    seeded = std::make_unique<ColumnarHierarchy>();
    setupColumnarOptimizer(*seeded, seedToRandomNumberGenerator + 0x9e3779b9UL);

    std::unordered_map<unsigned int, std::size_t> leafOfState;
    leafOfState.reserve(m_leafNodes.size());
    for (std::size_t i = 0; i < m_leafNodes.size(); ++i)
      leafOfState.emplace(m_leafNodes[i]->stateId, i);
    std::vector<std::vector<int>> paths(m_leafNodes.size());
    for (const auto& nodePath : tree) {
      auto it = leafOfState.find(nodePath.first);
      if (it == leafOfState.end() || nodePath.second.size() < 2)
        return false; // tree does not match the leaf network: leave it alone
      // Every module level, coarsest-first, dropping the trailing leaf-rank slot.
      std::vector<int> p;
      p.reserve(nodePath.second.size() - 1);
      for (std::size_t j = 0; j + 1 < nodePath.second.size(); ++j)
        p.push_back(static_cast<int>(nodePath.second[j]));
      paths[it->second] = std::move(p);
    }
    for (const auto& p : paths)
      if (p.empty())
        return false;
    if (!seeded->seedHierarchyFromLeafPaths(paths))
      return false; // a ragged winner would land here; the deep-repair path keeps it rectangular
    stack = seeded.get();
  }

  const double dissolvedL = stack->dissolveUnprofitableLevels();
  if (!stack->hasDissolvedResult())
    return false;

  if (!nonRedundant) {
    // The pass prices the base module-of-modules terms plus the entropy bias's
    // free-parameter count, which is every term a dissolve can move under every
    // objective but L* (the other corrections are functions of the leaf modules,
    // which it never touches; see ColumnarCorrection::dissolveGainPerInternalNode).
    // So its own accounting IS the ragged tree's codelength -- the round-trip test in
    // test_partition.cpp re-scores the written tree and gets the same number -- and
    // the decision needs neither a materialization nor a second stack build. A
    // rejected proposal costs the pass alone and never touches the tree.
    if (dissolvedL >= codelength - 1e-10) {
      stack->clearDissolvedPaths();
      return false;
    }
    // Apply it to the materialized tree in place -- lift each dissolved module's
    // children into its parent, the same splice the OO pass makes (#1075) -- and
    // stamp the kept nodes from the pass's own terms. No rebuild of the InfoNode tree
    // and no second stack build to re-score it: on web-NotreDame -d -N1 those two were
    // ~70% of the pass (initTree 0.28 s, the re-score 0.15 s of a 0.6 s pass). A tree
    // that is not in memory (the best trial was not the last, or the deep repair
    // changed it) is materialized first, once, as the restore would have.
    if (!treeIsMaterialized) {
      Log::ScopedMute mute;
      initTree(tree);
    }
    NodePaths raggedPaths = stack->toNodePaths(m_leafNodes);
    if (!spliceDissolvedModules(*stack)) {
      // Defensive; nothing in-tree reaches it: the materialized tree did not map onto
      // the stack. Materialize the proposal instead and stamp it by re-scoring.
      Log::ScopedMute mute;
      initTree(raggedPaths);
      restampColumnarCodelengths();
    }
    stack->clearDissolvedPaths();
    tree = std::move(raggedPaths);
    codelength = dissolvedL;
    m_hierarchicalCodelength = dissolvedL;
    return true;
  }

  // L*: the proposal is base-estimated (L*'s module-of-modules term is the
  // non-redundant index codebook, which the pass does not price), so score the ragged
  // tree on the TRUE objective (evaluateColumnarPartition pads and prices every
  // objective, and stamps the per-node decomposition) and keep it only if it is
  // actually lower. Scoring materializes the proposal into the tree, so the reject
  // path restores the winner and the reporting codelengths the caller would otherwise
  // leave corrupted.
  const double savedHierarchicalCodelength = m_hierarchicalCodelength;
  auto raggedPaths = stack->toNodePaths(m_leafNodes);
  stack->clearDissolvedPaths();
  initTree(raggedPaths);
  const double raggedL = evaluateColumnarPartition();
  if (raggedL < codelength - 1e-10) {
    tree = std::move(raggedPaths); // materialized and stamped by the scoring above
    codelength = raggedL;
    m_hierarchicalCodelength = raggedL;
    return true;
  }
  // Revert the scoring materialization back to the kept winner, and re-stamp its own
  // per-node charges (restampColumnarCodelengths re-scores the rectangular tree on the
  // active objective) so the per-level table matches the reported codelength -- initTree
  // alone leaves base charges on the nodes, which under L* disagree with the headline.
  initTree(tree);
  restampColumnarCodelengths();
  m_hierarchicalCodelength = savedHierarchicalCodelength;
  return false;
}

bool InfomapBase::spliceDissolvedModules(const ColumnarHierarchy& stack)
{
  // The tree in memory is the rectangular winner the stack holds, so every leaf's
  // ancestor chain is its module chain in the stack and the two can be walked side by
  // side to name each stack module's InfoNode. Pointer identity, not module ids:
  // initTree is free to renumber. Validated in full before anything moves.
  const int top = stack.stack().topLevel();
  if (top < 2 || m_leafNodes.empty() || stack.dissolveNumNodes() == 0)
    return false;
  std::vector<InfoNode*> nodeOf(static_cast<std::size_t>(stack.dissolveNumNodes()), nullptr);
  for (std::size_t i = 0; i < m_leafNodes.size(); ++i) {
    InfoNode* node = m_leafNodes[i]->parent;
    int module = stack.stack().leafModule(static_cast<int>(i));
    for (int k = 1; k <= top; ++k) {
      if (node == nullptr || node->isRoot())
        return false; // the tree is shallower than the stack here
      InfoNode*& slot = nodeOf[static_cast<std::size_t>(stack.dissolveNodeId(k, module))];
      if (slot != nullptr && slot != node)
        return false; // two leaves disagree on a module's node
      slot = node;
      node = node->parent;
      if (k < top)
        module = stack.stack().parent(k, module);
    }
    if (node == nullptr || !node->isRoot())
      return false; // the tree is deeper than the stack here
  }
  for (int id : stack.dissolvedOrder())
    if (nodeOf[static_cast<std::size_t>(id)] == nullptr)
      return false;

  // Replay the dissolves in the pass's order: each lifts a module's children into its
  // then-current parent, which is where the pass had them too.
  for (int id : stack.dissolvedOrder()) {
    InfoNode*& node = nodeOf[static_cast<std::size_t>(id)];
    node->liftChildrenIntoParent();
    node->destroyLifted();
    node = nullptr;
  }
  // Stamp the kept nodes: their codelength on the dissolved tree, every correction's
  // share included, so the per-level table and the file agree with the headline.
  const std::vector<double>& terms = stack.dissolvedNodeTerms();
  for (std::size_t id = 1; id < terms.size(); ++id)
    if (nodeOf[id] != nullptr && !std::isnan(terms[id]))
      nodeOf[id]->codelength = terms[id];
  m_root.codelength = terms[0];
  // getIndexCodelength() otherwise falls back to the object-oriented optimizer's
  // value, which initTree's calcCodelengthOnTree wrote for the RECTANGULAR tree and
  // nothing has recomputed since (the whole point of splicing is not to). The root's
  // term on the dissolved tree is the index codelength, corrections' root share
  // included, as evaluateColumnarPartition's rootTerm would be.
  m_columnarIndexCodelength = terms[0];
  m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();
  return true;
}

void InfomapBase::columnarPartition()
{
  Console::detail(1, "columnar partition (--columnar)");

  // Optimize on the columnar SoA core: fine building blocks -> enter-flow
  // up-build -> up/down convergence sweep, best of a few up-merge settings.
  // --tune-iteration-limit caps the tuning sweeps (0 = until convergence).
  // Draw the engine seed from m_rand, which runTrial reseeds per trial, so
  // multiple trials (-N) explore different move orders instead of repeating.
  const unsigned long trialSeed = m_rand.randInt(0, std::numeric_limits<int>::max());
  // Owned by the instance, not the frame: kept past the trial so the terminal dissolve
  // pass can work on the winner's own stack (see dissolveColumnarBest). The previous
  // trial's is released here, so at most one is alive at a time.
  m_columnarTrialStack = std::make_shared<ColumnarHierarchy>();
  m_columnarTrialStackIsTree = false;
  ColumnarHierarchy& opt = *m_columnarTrialStack;
  setupColumnarOptimizer(opt, trialSeed);

  // Soft --cluster-data warm start (#824). Before this, the search always started
  // from the leaf network and never looked at the initial partition, so `-C -c`
  // returned a result that could be far WORSE than its own input, with nothing but
  // the echoed option line to show the seed had been read at all (the Jelena state
  // network, -2d: the seed evaluates 6.930934993, the from-scratch search returns
  // 7.810478411, and the two runs were bit-identical).
  //
  // Continue from the seed instead -- the same semantics as the object-oriented
  // engine, which warm-starts from the initial partition and does not also run a
  // from-scratch search. optimizeFromSeed gates every step on the true stack
  // codelength, so its result is never worse than the SEEDED STACK; the guard after the
  // search is what extends that to the input partition itself, which a squared-up
  // ragged tree is not.
  //
  // Read off the tree here, BEFORE the search: initTree below replaces the initial
  // partition with the result.
  std::vector<std::vector<int>> seedPaths;
  bool seeded = false;
  bool seedWasSquared = false;
  double seedOwnL = std::numeric_limits<double>::max();
  if (columnarSeedPathsFromTree(seedPaths, seedWasSquared)) {
    seeded = opt.seedHierarchyFromLeafPaths(seedPaths);
    if (!seeded)
      // Defensive: columnarSeedPathsFromTree rectangularizes, and the path count is
      // the leaf count by construction, so nothing in-tree reaches this. Say so
      // rather than discarding the seed silently, which is the bug being fixed.
      Console::note(0, "--cluster-data partition does not fit the columnar stack; searching from the leaf network instead.");
  }
  if (seeded) {
    // What the search has to beat: the INPUT partition's own codelength. Without this
    // the run can still hand back something worse than what the user supplied, which is
    // the impact #824 reports. Where squaring left the partition intact the seeded
    // stack already holds it, so its codelength is free; where squaring coarse-grained
    // or padded the tree, the stack no longer prices the input and the tree has to be
    // scored on its own (once per run -- every trial re-materializes the same input).
    if (!seedWasSquared)
      seedOwnL = opt.hierarchicalCodelengthFromStack();
    else {
      if (m_columnarSeedCodelength < 0.0)
        m_columnarSeedCodelength = evaluateColumnarPartition();
      seedOwnL = m_columnarSeedCodelength;
    }
  }

  // Strategy alternation (#889): even-numbered trials of the hierarchical
  // searches run flat-first — the two-level optimum as the bottom, hierarchy
  // grown around it — so best-of-N picks per network between the fine-blocks
  // up-build and the flat-seeded build. Meaningless for -2 (it IS the flat
  // search); the first trial keeps hierarchical-first, so -N1 is unchanged.
  // Also meaningless for a seeded trial, which does not build a bottom at all --
  // the seed IS the bottom.
  //
  // So -N1 never searches the flat basin, and that is a property of -N1, not a
  // defect (#1121): on the overlapping state family its lone trial refines a
  // wrong-basin build 1-14% above `-2 -N1` (om5 `-d -N1` 7.81 against 6.87), and
  // -N2 is where the flat-first trial supplies the flat answer. Giving the lone
  // trial the flat-first probe fixes that family but costs the healthy memory
  // networks 25-34% at -N1 for nothing; the only signal that separates the two
  // regimes is the probe's own regroup detector, and no cheaper stand-in on the
  // trial's partitions does (F59).
  const bool flatFirst = m_columnarFlatFirstTrial && !twoLevel && !seeded;
  if (flatFirst) {
    Console::detail(2, "columnar: flat-first trial (two-level optimum as the bottom)");
    opt.setFlatFirstBottom(true);
  }
  // Abandon a hierarchical build that starts worse than one module (#1041, F56),
  // exactly where the one-level fallback below applies -- the same predicate, so a
  // biased objective (preferred number of modules, prefer-modular) keeps refining --
  // and only when the run has a flat-first sibling trial to fall back on
  // (numTrials > 1: trial 2 is flat-first). The single trial of a -N1 run has no
  // sibling, and abandoning it would force the run-level rescue's two-level answer
  // even where refining the build wins (malaria -C -N1: refined 7.4920 against 7.5259
  // flat) or a hierarchy on top of it would (air30k); measured in the F56 addendum.
  const bool fallbackApplies = !twoLevel && !seeded && !preferModularSolution && preferredNumberOfModules == 0;
  opt.setAbandonDoomedBuild(fallbackApplies && numTrials > 1);
  // The lone trial instead refines a doomed build's interior first and gives up
  // only if that leaves it above one-level (F57): malaria / air30k recover there.
  opt.setAbandonUnrecoveredBuild(fallbackApplies && numTrials == 1);
  // The run-level rescue repeats this trial's two-level search on its seed when the
  // trial collapses; keep its pass 1 so the rescue does not sweep the leaves again
  // (#1120). One trial only: the rescue draws trial 0's seed.
  opt.search().setKeepPass1State(fallbackApplies && numTrials == 1);

  // With -2 (--two-level): the two-level search only, no hierarchy build.
  // With -F (--fast-hierarchical-solution, reused here as the columnar fast
  // switch): the lighter "flexible" search (up-build + one bottom re-partition
  // within grandparents), skipping the full interior-layer refinement. Without
  // either, the default converge search (screen up-build strategies, then refine
  // the winner to the diminishing-returns knee).
  // The trial's one status line: live while the search runs, then frozen into its
  // result -- the counterpart of the object-oriented engine's "Two-level" line.
  auto progress = Console().progress("Columnar");
  progress.update("working…");
  double columnarL = seeded
      ? opt.optimizeFromSeed(twoLevel, tuneIterationLimit)
      : twoLevel
      ? opt.optimizeTwoLevelStack()
      : fastHierarchicalSolution > 0
      ? opt.optimizeFlexible(1, tuneIterationLimit)
      : opt.optimizeColumnar(1, tuneIterationLimit);
  // Nothing the seeded search produced beats the input partition: hand the input back
  // unchanged rather than a worse partition. It is already the tree in memory (the
  // search works on the columnar stack and only initTree below replaces the tree), so
  // "keeping" it means not materializing the search's result -- and that also keeps a
  // ragged input tree exactly as given, which the stack could not have represented.
  // Re-scoring it stamps this trial's InfoNode charges the same way a materialized
  // result gets them.
  m_columnarRegroupEscalated = opt.search().regroupEscalated();

  const bool keepSeed = seeded && columnarL >= seedOwnL - 1e-10;
  if (keepSeed) {
    Console::detail(1, "columnar: the search did not improve the --cluster-data partition ({} vs {}); keeping the input partition", io::toPrecision(columnarL), io::toPrecision(seedOwnL));
    columnarL = evaluateColumnarPartition();
  } else if (seeded)
    Console::detail(1, "columnar: continued from the --cluster-data partition ({}) to codelength {}", io::toPrecision(seedOwnL), io::toPrecision(columnarL));

  // Materialize the result into the InfoNode tree for output. initTree also sets
  // m_hierarchicalCodelength by recomputing on the reconstructed tree — but the
  // columnar core is the source of truth for the search (and is slated to replace
  // the OO tree for I/O). The OO re-materialization of some partitions (notably a
  // two-level result reconstructed after a prior trial in the same instance) can
  // disagree with the true columnar codelength — even go negative — so trust the
  // core's value for reporting and trial selection; keep the reconstruction only
  // for the output tree structure.
  double materializedL = columnarL;
  if (!keepSeed) {
    auto paths = opt.toNodePaths(m_leafNodes);
    // initTree clears m_columnarIndexCodelength on the way in (the previous trial's tree
    // is gone), and the stamping below sets this trial's -- so no reporting path can read
    // a value belonging to a tree that no longer exists.
    {
      // Muted: initTree announces the tree it builds as the "Initial" partition, which
      // is what it is for --cluster-data input but not here, where the tree is this
      // search's result and is announced as such below.
      Log::ScopedMute mute;
      initTree(paths);
    }
    materializedL = m_hierarchicalCodelength;
    m_columnarTrialStackIsTree = true; // the stack IS this tree, until the fallback below says otherwise
  }
  // The columnar core is the source of truth for the search codelength; the OO tree
  // re-materialization (calcCodelengthOnTree, via initTree) can disagree — and on this
  // branch it is the BASE map equation, so for L* it reports the wrong objective
  // entirely. columnarL is the exact codelength the core optimized (L* when
  // --non-redundant), so use it for reporting and trial selection.
  m_hierarchicalCodelength = columnarL;
  m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();

  // …and the same for the DECOMPOSITION. The per-level table and -o json
  // modules[].codelength read InfoNode::codelength, which only calcCodelengthOnTree
  // writes, so they showed the base map equation of the materialized tree next to an
  // L* headline (netsci -C --non-redundant -N10: table Total 4.103756 against Best
  // 3.892209764) — and nothing at all, 0.000000 throughout, whenever initTree took
  // its flat shortcut, which never scores the tree (jazz -C). Stamp the core's own
  // per-node charges instead, so one objective produces both numbers.
  if (!keepSeed) {
    columnar::StackBreakdown breakdown;
    opt.codelengthBreakdownFromStack(breakdown);
    double padCharge = 0.0;
    if (stampColumnarCodelengths(opt, breakdown, {}, padCharge))
      m_columnarIndexCodelength = nonRedundant ? breakdown.rootTerm : -1.0;
    else
      Console::detail(2, "columnar: stack and materialized tree disagree on depth; per-level table left as initTree scored it");
  }

  progress.finish(fmt::format(FMT_STRING("codelength {}, {} top modules, {} levels"), io::toPrecision(columnarL), numTopModules(), maxTreeDepth()));
  // The object-oriented objective's rescore of the materialized tree, which the run does
  // not use (see above). Shown only where it differs at printed precision.
  if (io::toPrecision(materializedL) != io::toPrecision(columnarL))
    Console::detail(1, "columnar: the output tree rescores to {} on the object-oriented objective", io::toPrecision(materializedL));

  // One-level fallback (#827): the columnar search can, like the OO optimizer,
  // return a modular partition whose codelength is worse than the all-in-one-
  // module (one-level) codelength — e.g. on near-random networks. The OO path
  // guards against this (see hierarchicalPartition), collapsing to a single
  // module; the columnar path had no such guard. Mirror it exactly: same
  // predicate (skip when the user asked to prefer a modular or a specific-count
  // solution, and — as OO — for the regularized links-only prior), same
  // collapse.
  //
  // The comparison value is the CORE's one-module codelength, not
  // getOneLevelCodelength(). The latter is calcCodelength on a tree with ZERO
  // modules, while the collapse below installs ONE, and under --entropy-corrected
  // those differ by exactly multiplier/(2*totalDegree) (ninetriangles 4.918622452 vs
  // 4.925032709) — so the run reported, and the module carried, a price for a
  // partition it did not produce. It is also the only way to price the collapse
  // under an objective the object-oriented side does not implement at all (L*).
  // For the base map equation with no corrections the two are identical, which is
  // why this had gone unnoticed. The object-oriented path at the analogous site
  // still uses the zero-module value; that is a master-side question, not one to
  // settle here.
  const bool regularizedPriorOnly = regularized && network().numLinks() == 0;
  if (!preferModularSolution && preferredNumberOfModules == 0) {
    // Cached for the run: it
    // reads the leaf network and the corrections, neither of which changes between
    // trials. Per trial it cost malaria -N10 a measurable +1.3%; once per run it is
    // not measurable anywhere.
    if (m_columnarOneLevelCodelength < 0.0)
      m_columnarOneLevelCodelength = opt.oneLevelCodelength();
    const double oneModuleL = m_columnarOneLevelCodelength;
    // Modules of single nodes often tie with one module up to rounding, so they only lose
    // to it past a margin. They can lose by more: they score 0 on the meta-data term.
    const double tieMargin = haveNonTrivialModules() || regularizedPriorOnly ? 0.0 : minimumCodelengthImprovement;
    if (columnarL > oneModuleL + tieMargin) {
      Console().status("Fallback", fmt::format(FMT_STRING("one module: the one-level codelength {} is shorter"), io::toPrecision(oneModuleL)));

      auto& module = root().replaceChildrenWithOneNode();
      // replaceChildrenWithOneNode wraps the root's children under one node and then
      // removes exactly ONE level below it -- all the OO fallback ever needs, because its
      // tree is two-level at this point. The columnar result is multi-level, so that left
      // the search's sub-hierarchy under the single module: om4 -d -N1 wrote "partitioned
      // into 4 levels with 1 top modules" under a header carrying the one-level codelength.
      // The one-level solution is one module holding every leaf directly, so lift until
      // the module's children are the leaves.
      while (module.firstChild != nullptr && !module.firstChild->isLeaf())
        module.replaceChildrenWithGrandChildren();
      module.data = m_root.data;
      module.physicalNodes = m_root.physicalNodes;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
      module.lossyEntropy = m_root.lossyEntropy;
      module.lossyFlowLogFlow = m_root.lossyFlowLogFlow;
#endif
      module.index = 0;
      for (auto& node : module)
        node.index = 0;
      // The single module carries the whole codelength and the root carries none:
      // with one module there is no index codebook to pay for (the root's own charge
      // is plogp(enter) - plogp(enter) == 0 under the base objective, and the top
      // module's leave-one-out exit codebook has Z == 0 under L*).
      module.codelength = oneModuleL;
      m_hierarchicalCodelength = oneModuleL;
      m_root.codelength = 0.0;
      m_columnarIndexCodelength = 0.0;
      // The meta-data term is the one term a columnar run still reports from the objective.
      if (haveMetaData())
        moveObjectiveToOneModule();
      m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();
      m_columnarTrialStackIsTree = false; // the stack still holds the search result, not this
    }
  }
}

bool InfomapBase::columnarNativeInputEligible() const
{
  // Native leaf input reads the network's stored node enter/exit + coded link flow, both
  // of which FlowCalculator now computes for every flow model -- including global and
  // variable Markov time, which it scales into the coded link flow (and the enter/exit
  // derived from it) before the network is handed off. No flow model is excluded.
  return columnarSearch;
}

void InfomapBase::buildColumnarLeafInput(Network& network)
{
  const unsigned int numNodes = network.numNodes();
  ColumnarLevel& leaf = m_columnarLeafInput;
  leaf.n = static_cast<int>(numNodes);
  leaf.flow.assign(numNodes, 0.0);
  leaf.enter.assign(numNodes, 0.0);
  leaf.exit.assign(numNodes, 0.0);
  leaf.teleFlow.assign(numNodes, 0.0);
  leaf.teleWeight.assign(numNodes, 0.0);

  // Per-node fields in nodes() order, which equals the consumed-CSR index order
  // that forEachLink reports (the same invariant generateSubNetwork relies on).
  unsigned int i = 0;
  for (const auto& nodeIt : network.nodes()) {
    const auto& n = nodeIt.second;
    leaf.flow[i] = n.flow;
    leaf.enter[i] = n.enterFlow; // total boundary rates, teleport included
    leaf.exit[i] = n.exitFlow;
    leaf.teleFlow[i] = n.teleFlow;
    leaf.teleWeight[i] = n.teleportWeight;
    ++i;
  }
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  // Regularized multilayer flow teleports within the walker's layer: one
  // per-layer teleport entry per leaf (compact layer ids), on the same condition
  // as the leaf tree's layerTeleFlowData in initNetwork -- all or nothing.
  leaf.layerStart.clear();
  leaf.layerId.clear();
  leaf.layerTeleFlow.clear();
  leaf.layerTeleWeight.clear();
  bool haveLayerTeleportFlow = false;
  if (isRegularizedMultilayerFlow())
    for (const auto& nodeIt : network.nodes())
      haveLayerTeleportFlow = haveLayerTeleportFlow || nodeIt.second.intraLayerTeleFlow > 0;
  if (haveLayerTeleportFlow) {
    std::map<unsigned int, int> compactLayer;
    for (const auto& nodeIt : network.nodes())
      compactLayer.emplace(nodeIt.second.layerId, 0);
    int numLayers = 0;
    for (auto& kv : compactLayer)
      kv.second = numLayers++;
    leaf.layerStart.resize(numNodes + 1);
    leaf.layerId.resize(numNodes);
    leaf.layerTeleFlow.resize(numNodes);
    leaf.layerTeleWeight.resize(numNodes);
    i = 0;
    for (const auto& nodeIt : network.nodes()) {
      const auto& n = nodeIt.second;
      leaf.layerStart[i] = static_cast<int>(i);
      leaf.layerId[i] = compactLayer[n.layerId];
      leaf.layerTeleFlow[i] = n.intraLayerTeleFlow;
      leaf.layerTeleWeight[i] = n.intraLayerTeleWeight;
      ++i;
    }
    leaf.layerStart[numNodes] = static_cast<int>(numNodes);
  }
#endif

  // Out + in CSR, self-links excluded as in generateSubNetwork.
  leaf.outStart.assign(numNodes + 1, 0);
  network.forEachLink([&](unsigned int s, unsigned int t, double, double&) {
    if (s != t)
      ++leaf.outStart[s + 1];
  });
  for (unsigned int k = 0; k < numNodes; ++k)
    leaf.outStart[k + 1] += leaf.outStart[k];
  leaf.outTarget.assign(leaf.outStart[numNodes], 0);
  leaf.outFlow.assign(leaf.outStart[numNodes], 0.0);
  std::vector<int> outPos(leaf.outStart.begin(), leaf.outStart.end() - 1);
  network.forEachCodedLink([&](unsigned int s, unsigned int t, double, double f) {
    if (s == t)
      return;
    leaf.outTarget[outPos[s]] = static_cast<int>(t);
    leaf.outFlow[outPos[s]] = f;
    ++outPos[s];
  });
  leaf.fillIncomingLinks();
  m_columnarNativeInput = true;
  Console::detail(1, "columnar native leaf input built from network ({} nodes)", numNodes);
}

void InfomapBase::borrowColumnarLeafInputFrom(const InfomapBase& owner)
{
  if (!owner.m_columnarNativeInput)
    return; // owner has none (ineligible input): leave this instance on the leaf-tree path
  m_columnarLeafInputBorrowed = &owner.m_columnarLeafInput;
  m_columnarNativeInput = true;
}

void InfomapBase::addColumnarCorrections(ColumnarHierarchy& opt) const
{
  // Composable objective corrections (default none => base map equation).
  // Biased entropy-bias: same total-degree divisor as BiasedMapEquation.
  if (entropyBiasCorrection)
    opt.search().addCorrection(std::make_unique<BiasedEntropyCorrection>(entropyBiasCorrectionMultiplier, m_entropyBiasTotalDegree));
  // Preferred number of modules (#827): |K - K_pref| move-loop bias, the
  // columnar analogue of BiasedMapEquation. Objective-agnostic (composes with
  // any of the objectives below). Attached to the top-level optimizer only; its
  // sliceForLeaves is a no-op, so sub-network refines optimize without it —
  // matching OO, which does not propagate preferredNumberOfModules downward.
  if (preferredNumberOfModules != 0)
    opt.search().addCorrection(std::make_unique<PreferredModulesCorrection>(preferredNumberOfModules));
  // Metadata: one category per leaf (first dimension), flow-weighted by default
  // (unweighted uses a uniform 1/numNodes, matching MetaMapEquation).
  if (haveMetaData()) {
    const bool weightByFlow = !unweightedMetaData;
    const double unweightedFlow = m_leafNodes.empty() ? 1.0 : 1.0 / static_cast<double>(m_leafNodes.size());
    std::vector<int> leafCategory(m_leafNodes.size(), 0);
    std::vector<double> leafWeight(m_leafNodes.size(), 0.0);
    for (std::size_t i = 0; i < m_leafNodes.size(); ++i) {
      const auto& md = m_leafNodes[i]->metaData();
      leafCategory[i] = md.empty() ? 0 : md[0];
      leafWeight[i] = weightByFlow ? m_leafNodes[i]->data.flow : unweightedFlow;
    }
    opt.search().addCorrection(std::make_unique<MetaCorrection>(std::move(leafCategory), std::move(leafWeight), metaDataRate));
  }
  // Memory (state / higher-order): physical-node leaf-module codebook. The
  // regularized-multilayer teleport prior is not a correction: it is the flow
  // model's per-layer recorded teleportation, in the boundary rates themselves
  // (ColumnarBoundaryFlow, layered kind; #828).
  //
  // Attached independently of the metadata correction above, not as its `else`
  // branch (#1012). They are independent codebooks over the same leaves, and the
  // distinction that makes them safe to sum is the one Config.cpp's
  // --non-redundant comment already spells out: MetaCorrection ADDS a term
  // carrying its own rate (metaDataRate, charged per unit of node-visit flow),
  // while MemCorrection SUBSTITUTES the physical-node sum plogp for the
  // state-node one INSIDE the module codebook term. Neither reads the other's
  // quantity, so composing them cannot double-count: on the co-located state
  // reproducer in #1012 the composed 2.247219446970401 is the memory-only
  // 1.331703102498692 plus the meta term 0.915516344471709 with a residual of
  // exactly zero in double, and the aggregation saving comes back in full
  // (-0.330578512396694 with metadata, bit-identical to the same delta without
  // it, which was 0 before this change).
  //
  // The `else` was copied from the OO dispatch in initOptimizer, where the
  // exclusivity is a type-level constraint and not a policy: MetaMapEquation and
  // MemMapEquation are sibling `final` classes with different DeltaFlowDataTypes,
  // so InfomapOptimizer<Objective> can hold exactly one. Corrections are summed
  // rather than inherited, so the columnar core has no such constraint and the
  // copy simply dropped the physical-node codebook -- --meta-data on
  // state/multilayer input scored the plain state-level map equation plus the
  // meta term. This is the one input class where -C deliberately disagrees with
  // the default engine; a composed OO objective is a separate feature.
  if (haveMemory()) {
    std::vector<int> leafPhysical(m_leafNodes.size(), 0);
    std::vector<double> leafFlow(m_leafNodes.size(), 0.0);
    for (std::size_t i = 0; i < m_leafNodes.size(); ++i) {
      leafPhysical[i] = static_cast<int>(m_leafNodes[i]->physicalId);
      leafFlow[i] = m_leafNodes[i]->data.flow;
    }
    opt.search().addCorrection(std::make_unique<MemCorrection>(std::move(leafPhysical), std::move(leafFlow)));
  }
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // Lossy (rate-distortion): additive noise-module correction. Being additive it
  // composes with the others (unlike the OO single-inheritance objective). Reads
  // the per-leaf Markov entropy share the OO Lossy init already computed from
  // edge weights (native computation is part of the later input migration).
  if (lossy) {
    std::vector<double> lossyLeafFlow(m_leafNodes.size(), 0.0);
    std::vector<double> lossyLeafEntropy(m_leafNodes.size(), 0.0);
    for (std::size_t i = 0; i < m_leafNodes.size(); ++i) {
      lossyLeafFlow[i] = m_leafNodes[i]->data.flow;
      lossyLeafEntropy[i] = m_leafNodes[i]->lossyEntropy;
    }
    opt.search().addCorrection(std::make_unique<LossyCorrection>(std::move(lossyLeafFlow), std::move(lossyLeafEntropy), lossyLambda));
  }
#endif
}

bool InfomapBase::appliesObjectiveParameters() const
{
  // The columnar engine does not select one objective the way initOptimizer does: it sums
  // corrections, and addColumnarCorrections above attaches the entropy bias and the
  // module-count preference whenever they are set, next to whatever else the input adds
  // (meta-data, memory, lossy). So under -C both apply on every input, including the
  // state, multilayer and meta-data input whose object-oriented objective implements
  // neither. m_optimizer is still that object-oriented objective under -C, and asking it
  // printed "has no effect" on runs whose codelength the options visibly changed:
  // states.net -C went from 2.011405238 to 2.169200009 under --entropy-corrected.
  //
  // Two -C outputs still come from m_optimizer and so still miss these terms on such
  // input: the one-level reference codelength, and evaluateColumnarPartition's fallback
  // for a tree with no modules at all (which adds the module-count penalty itself, but
  // not the entropy term). The fallback is the one that decides a run's codelength --
  // --no-infomap without an input partition -- and the run path warns about it on its own
  // (warnOnColumnarObjectOrientedScoring), because it is one option and one input shape,
  // not the engine. The search, and every partition it returns or scores on the stack,
  // applies both options.
  if (columnarSearch)
    return true;
  return m_optimizer->implementsObjectiveParameters();
}

std::vector<std::vector<int>> InfomapBase::leafModulePathsFromTree() const
{
  // For each leaf, walk parents up to (not including) the root, collecting the
  // enclosing modules finest-first, then reverse to coarsest-first. Distinct
  // module nodes get distinct ids (by pointer identity) so seedHierarchyFromLeafPaths
  // can hash path prefixes into per-level module ids.
  std::vector<std::vector<int>> paths(m_leafNodes.size());
  std::unordered_map<const InfoNode*, int> moduleId;
  moduleId.reserve(m_leafNodes.size());
  for (std::size_t i = 0; i < m_leafNodes.size(); ++i) {
    std::vector<int> chain; // finest-first
    for (const InfoNode* m = m_leafNodes[i]->parent; m != nullptr && m != &m_root; m = m->parent) {
      auto res = moduleId.emplace(m, static_cast<int>(moduleId.size()));
      chain.push_back(res.first->second);
    }
    std::reverse(chain.begin(), chain.end()); // coarsest-first (top .. finest)
    paths[i] = std::move(chain);
  }
  return paths;
}

std::vector<int> InfomapBase::padLeafPathsToUniformDepth(std::vector<std::vector<int>>& paths)
{
  std::vector<int> padDepth(paths.size(), 0);

  // A top-level leaf can get an EMPTY path: leafModulePathsFromTree walks parents up
  // to but not including the root, so a leaf the root owns directly has no module in
  // its chain. initTree normalizes such a leaf into a module of its own in exactly one
  // place -- its `maxDepth == 2 || twoLevel` shortcut, which routes through
  // initPartition and gives every top-level id a real module. The empty path therefore
  // needs a file that ALSO carries a path deeper than 2 (so the shortcut does not
  // fire) and no --two-level; a file whose every path is one level deep takes the
  // shortcut, arrives here rectangular, and never had an empty path to rescue.
  //
  // Cluster input no longer produces that mix: normalizeTreePaths completes a bare
  // top-level row (`2 0.15 "A" 1`) to `2:1` (#1067), so node A arrives in a real module
  // of one node, a ragged but non-empty path. (Infomap's own writer never emitted the bare
  // row; it writes `2:1`.) Before that completion, bailing here reported the base L for an
  // L* run: twotriangles_flow.net with `1:1:1 .. 1:2:3` plus that bare row gave
  // 2.714170945 with and without --non-redundant, against a true L* of 2.187131226. The
  // rescue stays for a tree built some other way; the padding below is what every ragged
  // tree still needs.
  //
  // An empty path has no finest id to repeat, but it does not need one: a top-level
  // leaf IS a module of one node -- writing the same partition as `2:1 "A"` gives an
  // explicit module and the same L* -- so give it a synthetic module id of its own,
  // past every real id (leafModulePathsFromTree hands those out densely from 0) and
  // past every other synthetic one, so no two such leaves merge and none joins a real
  // module. That module is REAL for pricing (it is the module the leaf constitutes; it
  // just has no InfoNode, so stampColumnarCodelengths charges it to the root, whose
  // codelength is what the per-level table already attributes to the root's direct leaf
  // children). Only the copies the repeat below stacks ABOVE it are phantom, exactly as
  // for a short non-empty path.
  int nextSyntheticId = 0;
  for (const auto& path : paths)
    for (const int id : path)
      nextSyntheticId = std::max(nextSyntheticId, id + 1);
  for (auto& path : paths)
    if (path.empty())
      path.push_back(nextSyntheticId++);

  std::size_t maxDepth = 0;
  for (const auto& path : paths)
    maxDepth = std::max(maxDepth, path.size());
  if (maxDepth == 0)
    return padDepth; // no leaves at all; the caller falls back

  // Repeat each short path's own FINEST id: paths are coarsest-first and
  // seedHierarchyFromLeafPaths maps stack level j to prefix length depth-j+1, so
  // an appended duplicate becomes a single-child module ABOVE the leaf module,
  // between it and its real parent. That level costs exactly 0 under L* (the
  // parent's enter codebook is e*(plogp(e)-plogp(e))/e == 0 and the child's exit
  // term has numerator plogp(x)-0-plogp(x) == 0) and costs
  // plogp(x+e)-plogp(e)-plogp(x) under the base map equation (ninetriangles rect
  // 3.38583082 -> 3.97958082 with one such level above every leaf module, against L*
  // bit-identical at 3.078067323).
  //
  // That base cost is why this helper was once used only under --non-redundant. It no
  // longer needs to be: the charge is a per-module breakdown entry and the caller takes
  // it back off the total (padCharge), so padding now serves every objective. See
  // evaluateColumnarPartition for why the subtraction is exact and for the one tree
  // shape that would break it.
  for (std::size_t i = 0; i < paths.size(); ++i) {
    padDepth[i] = static_cast<int>(maxDepth - paths[i].size());
    // Copy the id out first: resize's fill value must not alias an element of the
    // vector being resized, which reallocating would leave dangling.
    const int finest = paths[i].back();
    paths[i].resize(maxDepth, finest);
  }
  return padDepth;
}

bool InfomapBase::columnarSeedPathsFromTree(std::vector<std::vector<int>>& paths, bool& squared) const
{
  paths.clear();
  squared = false;
  // A hard --cluster-data partition is already collapsed into the leaf network the
  // search optimizes (see setupColumnarOptimizer), so there is nothing to seed.
  if (m_leafNodes.empty() || haveHardPartition())
    return false;

  paths = leafModulePathsFromTree();
  // Nothing to seed from only when NO leaf has a module. Read off the paths rather than from
  // haveModules(), which tests m_root.firstChild alone and so answers false for a tree whose
  // first row happens to be a bare top-level leaf -- which would make the warm start depend on
  // the order of the rows in the cluster file.
  if (std::none_of(paths.begin(), paths.end(), [](const std::vector<int>& p) { return !p.empty(); })) {
    paths.clear();
    return false;
  }

  // A top-level leaf gets an EMPTY path (leafModulePathsFromTree stops below the
  // root), but it IS a module of one node, so give it a synthetic id past every real
  // one -- densely handed out from 0 -- and past every other synthetic one, so no two
  // such leaves merge and none joins a real module. Same construction as
  // padLeafPathsToUniformDepth, which needs it for the same reason.
  int nextSyntheticId = 0;
  for (const auto& path : paths)
    for (const int id : path)
      nextSyntheticId = std::max(nextSyntheticId, id + 1);
  //
  // Counted as squaring even though the partition is unchanged by it (a top-level leaf
  // IS the module it gets): whether the stack then prices the tree the same way depends
  // on where the root's direct leaf children are charged, and paying one tree score per
  // run is cheaper than being wrong about that.
  for (auto& path : paths)
    if (path.empty()) {
      path.push_back(nextSyntheticId++);
      squared = true;
    }

  // The strict-level stack holds one module level per leaf, so a ragged tree has to be
  // squared up. Truncate to the MODE depth: a deeper path loses its finest levels,
  // which is a clean coarse-graining of that subtree, and a shallower one repeats its
  // own finest id, a single-child pass-through above its leaf module.
  //
  // Measured against the two alternatives -- padding every short path up to the
  // deepest, and dropping to the finest level alone -- on the ragged trees in the
  // benchmark set, each network seeded with its own object-oriented tree
  // (`-C --seed 123 -N1 -c <tree>`):
  //
  //   tree seed (depths)     mode (this)      pad to max     finest only
  //   powergrid (4-7)         4.74974076     4.752217852    4.751400221   <- mode wins
  //   science2001 (2-4)      7.831943521     7.835336866    7.832740037   <- mode wins
  //   air30k (2-4)           5.393962436     5.393962436    5.393962436
  //   netsci (2-5)           4.043438853     4.043438853    4.043438853
  //   web-NotreDame (3-12)   5.566025331     5.566025331    5.566025331
  //
  // Mode wins the two it can win and ties the three the guard below decides (there the
  // search does not beat the tree, so the tree comes back unchanged whatever the
  // squaring did), and it is the cheapest of the three -- web-NotreDame 4.4s against
  // 11.2s for padding and 5.8s for the finest level, both of which hand the up-build a
  // far finer bottom to work from.
  //
  // Ties go to the shallower depth (the map below iterates ascending): padding is the
  // lossy direction under the base map equation, which charges
  // plogp(x+e)-plogp(e)-plogp(x) per node for a pass-through level.
  std::map<std::size_t, std::size_t> leavesAtDepth;
  for (const auto& path : paths)
    ++leavesAtDepth[path.size()];
  std::size_t depth = 0;
  std::size_t mostLeaves = 0;
  for (const auto& it : leavesAtDepth)
    if (it.second > mostLeaves) {
      mostLeaves = it.second;
      depth = it.first;
    }
  if (depth == 0)
    return false; // no leaves at all
  if (leavesAtDepth.size() > 1)
    squared = true;

  for (auto& path : paths) {
    // Copy the id out first: resize's fill value must not alias an element of the
    // vector being resized, which reallocating would leave dangling.
    const int finest = path.back();
    path.resize(depth, finest);
  }
  return true;
}

double InfomapBase::objectOrientedTreeCodelength()
{
  // calcCodelengthOnTree dispatches through m_optimizer, so it reproduces every
  // correction that HAS an object-oriented counterpart (checked to agree with the
  // columnar engine on a rectangular tree for base, -d, -d --recorded-teleportation,
  // --markov-time, --variable-markov-time, --entropy-corrected, --meta-data and
  // --regularized). It also writes InfoNode::codelength on every module, so both the
  // total and the decomposition come from this one objective.
  const double L = calcCodelengthOnTree(root(), true);
  if (preferredNumberOfModules == 0)
    return L;
  // --preferred-number-of-modules: both engines count K as the TOP modules
  // (calcTreeCodelengthCost is handed the root's child degree, and
  // PreferredModulesCorrection::hierarchicalCorrection charges the stack's top
  // level, #1068). But only the biased map equation carries the term (#1021): the
  // memory, meta-data and lossy objectives return 0 from calcTreeCodelengthCost,
  // while the columnar stack composes the bias with every objective. Swap the
  // object-oriented term for the columnar one, so the tree this fallback scores is
  // priced as the stack would price it. It has no per-module home, so it goes on
  // the root -- the convention PreferredModulesCorrection uses when it does have a
  // stack to charge.
  const unsigned int numTopModules = m_root.childDegree();
  const double penalty = PreferredModulesCorrection::costOf(static_cast<int>(numTopModules), preferredNumberOfModules);
  m_root.codelength += penalty;
  return L - calcTreeCodelengthCost(numTopModules) + penalty;
}

double InfomapBase::evaluateColumnarPartition()
{
  m_columnarIndexCodelength = -1.0;
  ColumnarHierarchy opt;
  // Through setupColumnarOptimizer, not a bare buildFromLeaves: it BORROWS the leaf
  // CSR the run already built where that is eligible, instead of walking the InfoNode
  // leaf tree again. Scoring does not care which, but restampColumnarCodelengths calls
  // this once per run on the restore path, where rebuilding a 325k-node/1.5M-link leaf
  // level is the whole difference. Measured on the restore PHASE itself (--timing-json
  // best_restore_s, web-NotreDame -d -C -N10 --seed 123, 5 interleaved reps per arm,
  // min/median): 0.299/0.304 s without this re-score, 0.498/0.511 s with it and the
  // borrow, 0.582/0.592 s with it and a bare buildFromLeaves. So the re-score costs
  // ~0.20 s and the borrow takes ~0.084 s off that -- about 30% of it, not half.
  // Against the quietest whole run in that session (18.25 s CPU) the re-score is
  // ~+1.1% with the borrow and ~+1.6% without. The phase timer is quoted rather than a
  // whole-run A/B because a whole-run A/B on a loaded machine cannot see a 1% effect:
  // 7 interleaved reps in the same session put the three arms' minima at 19.69 / 19.93
  // / 19.78 s with the medians in a different order again.
  setupColumnarOptimizer(opt, seedToRandomNumberGenerator);
  auto paths = leafModulePathsFromTree();
  // A ragged tree does not fit the strict-level stack, and the object-oriented fallback
  // below cannot price the non-redundant code at all (no OO non-redundant objective
  // exists; the whole implementation is in Columnar*), so it silently reported base L
  // for --non-redundant runs -- ninetriangles ragged 3.458078031 for both objectives,
  // against the true non-redundant value. Under --non-redundant the tree can be made
  // rectangular for free instead; see padLeafPathsToUniformDepth.
  // Rectangularize whenever the tree HAS a module structure. The padding used to be
  // gated on --non-redundant, on the argument that a pass-through level is free there
  // and costs real bits under the base map equation -- true, but beside the point: the
  // stamping below already takes the phantom levels' charge back off the total in full
  // generality (padCharge), so the base objective is priced exactly too, and the ragged
  // tree no longer has to be handed to the object-oriented scorer.
  //
  // Why the subtraction is exact, for every objective: a phantom p inserted between a
  // module x and its real parent P is an exact copy of x's flow / enter / exit / teleport
  // aggregates (ColumnarBoundaryFlow::aggregate over a singleton assignment), and every per-module term in
  // the scorer reads only that module's own exit and its children's enter -- never a
  // depth, a level count or a grandparent. So P's term is unchanged (its child p
  // contributes the same enter x did), x's term is unchanged, and p's whole cost is its
  // own breakdown entry: for the base objective plogp(a+b)-plogp(a)-plogp(b), which is
  // exactly 2a on undirected input. Because the duplicate is APPENDED and paths are
  // coarsest-first, x keeps the level-1 leaf-codebook role; prepending it would re-price x
  // as a module-of-modules and the cancellation would fail.
  //
  // PRECONDITION, enforced elsewhere: no module has both a leaf child and a sub-module
  // child. Under that shape the padding is not a pass-through insertion -- P's direct leaf
  // children would be grouped into a genuinely new module and the stamping would mark the
  // REAL module P as phantom and subtract its term. validateClusterDataTreeShape rejects
  // such input (#898) and the search never builds it, which is what makes this safe.
  //
  // A tree with NO modules at all is a different matter and is excluded here: every leaf
  // path is empty, so padding would hand each leaf a synthetic module of its own and score
  // a SINGLETON partition instead of the module-less one asked about. That is not this
  // function's question to answer, so it drops through to the fallback below.
  //
  // The test is "does SOME leaf have a module", read off the paths, and deliberately not
  // haveModules(): that predicate looks at m_root.firstChild alone, so it answers false for a
  // tree whose first child happens to be a bare top-level leaf even though the rest of the
  // tree is fully modular. Gating on it made the result depend on the ORDER of the rows in
  // the cluster file -- moving the bare leaf to the top of
  // twotriangles_top_level_leaf.tree took L* from 2.187131226 to 3.02401125, the base L,
  // because the fallback below reports an objective the object-oriented side cannot express.
  const bool haveAnyModule = std::any_of(paths.begin(), paths.end(), [](const std::vector<int>& p) { return !p.empty(); });
  const std::vector<int> padDepth = haveAnyModule ? padLeafPathsToUniformDepth(paths) : std::vector<int>();
  if (!opt.seedHierarchyFromLeafPaths(paths)) {
    // Only one shape reaches this now: a tree with no module structure at all, whose leaf
    // paths are all empty and which the padding above deliberately leaves alone. There is
    // no partition for the stack to hold, so the module-less codelength is what the
    // object-oriented scorer is still asked for. Every ragged tree that DOES carry a
    // partition is now scored on the columnar stack.
    Console::detail(1, "columnar eval: no module structure to score on the stack, using object-oriented codelength");
    return objectOrientedTreeCodelength();
  }
  columnar::StackBreakdown breakdown;
  const double L = opt.codelengthBreakdownFromStack(breakdown);
  double padCharge = 0.0;
  if (!stampColumnarCodelengths(opt, breakdown, padDepth, padCharge)) {
    // The helper has already put the whole tree back on the object-oriented
    // objective, so report that objective's total as well. Returning the columnar L
    // here would pair a total that still carries the phantom levels' charge with
    // base-L per-node values -- two objectives in the one branch that exists to keep
    // them together. Defensive: nothing in-tree reaches it.
    Console::detail(1, "columnar eval: stack and materialized tree disagree on depth; using object-oriented codelength");
    return objectOrientedTreeCodelength();
  }
  if (nonRedundant)
    m_columnarIndexCodelength = breakdown.rootTerm;
  return L - padCharge;
}

void InfomapBase::restampColumnarCodelengths()
{
  if (!columnarSearch || m_leafNodes.empty())
    return;
  // The return value is deliberately dropped: the reported codelength is the winning
  // trial's, computed by the search on its own stack. This only refreshes the
  // decomposition (and, under L*, the index term) so the file agrees with it.
  evaluateColumnarPartition();
}

bool InfomapBase::stampColumnarCodelengths(const ColumnarHierarchy& opt,
                                           const columnar::StackBreakdown& breakdown,
                                           const std::vector<int>& padDepth,
                                           double& padCharge)
{
  padCharge = 0.0;
  const int topLevel = opt.stack().topLevel();
  if (topLevel < 1 || m_leafNodes.empty())
    return false;

  // Walk each leaf's ancestor chain in the tree next to its module chain in the
  // stack. Pointer identity, not the module ids in toNodePaths: initTree is free
  // to renumber, and the same walk then serves a tree materialized from a cluster
  // file, where no columnar id ever existed.
  //
  // The two chains have the same length unless the paths were padded, in which
  // case the leaf's finest module owns the padDepth phantom levels below its real
  // one. Those have no InfoNode: under L* the scorer charges them exactly 0 (that
  // is the theorem the padding rests on), so the only thing that can land on them
  // is a correction that counts nodes -- --entropy-corrected charges each one
  // multiplier/(2*totalDegree). Collect that as padCharge for the caller to take
  // off the reported total, which is the analytic discount
  // padNodes*multiplier/(2*totalDegree) without this code naming a correction.
  //
  // One stack module has no InfoNode and is NOT phantom: the synthetic bottom module
  // padLeafPathsToUniformDepth gives a top-level leaf, whose parent is the root. It is
  // the module that leaf constitutes, so its charge belongs in the reported total --
  // put it on the root, which is the node aggregatePerLevelCodelength already charges
  // for the root's direct leaf children, so the per-level table still totals the
  // codelength.
  const bool anyPad = std::any_of(padDepth.begin(), padDepth.end(), [](int d) { return d > 0; });
  double rootLeafCharge = 0.0;
  std::vector<int> chain;
  std::vector<InfoNode*> ancestors;
  std::vector<std::vector<char>> isPad(anyPad ? static_cast<std::size_t>(topLevel) + 1 : 0);
  for (int k = 1; anyPad && k <= topLevel; ++k)
    isPad[static_cast<std::size_t>(k)].assign(breakdown.moduleTerm[static_cast<std::size_t>(k)].size(), 0);

  for (std::size_t i = 0; i < m_leafNodes.size(); ++i) {
    chain.clear();
    for (int m = opt.stack().leafModule(static_cast<int>(i)), k = 1;; ++k) {
      chain.push_back(m);
      if (k == topLevel)
        break;
      m = opt.stack().parent(k, m);
    }
    ancestors.clear();
    for (InfoNode* p = m_leafNodes[i]->parent; p != nullptr && p != &m_root; p = p->parent)
      ancestors.push_back(p);
    const int pad = padDepth.empty() ? 0 : padDepth[i];
    // A top-level leaf has no ancestor below the root, so its stack chain is one
    // module longer than its tree chain: the synthetic bottom module. (Only the
    // padding produces such a leaf here -- a stack seeded from toNodePaths always
    // gives every leaf a module, and an unpadded empty path makes
    // seedHierarchyFromLeafPaths fail before this.)
    const bool syntheticBottom = ancestors.empty();
    if (static_cast<int>(ancestors.size()) + (syntheticBottom ? 1 : 0) + pad != topLevel) {
      // Defensive only -- initTree materializes exactly the stack it was handed, and
      // a seeded stack has exactly the tree's depth. Earlier leaves may already carry
      // stack charges, so put the whole tree back on one objective (the base one, the
      // only one calcCodelengthOnTree can express) rather than leaving it half and half.
      calcCodelengthOnTree(root(), true);
      return false;
    }
    // The padded copies sit ABOVE the leaf's finest module: stack level 1 is the
    // module whose children are the leaves -- real, or the synthetic one a top-level
    // leaf constitutes -- and levels 2..pad+1 are the single-child pass-throughs
    // between it and its real parent.
    for (int k = 1; anyPad && k <= pad; ++k)
      isPad[static_cast<std::size_t>(k + 1)][static_cast<std::size_t>(chain[static_cast<std::size_t>(k)])] = 1;
    if (syntheticBottom)
      rootLeafCharge += breakdown.moduleTerm[1][static_cast<std::size_t>(chain[0])];
    for (std::size_t a = 0; a < ancestors.size(); ++a) {
      const std::size_t level = a == 0 ? 1 : a + static_cast<std::size_t>(pad) + 1;
      ancestors[a]->codelength = breakdown.moduleTerm[level][static_cast<std::size_t>(chain[level - 1])];
    }
  }

  for (int k = 1; anyPad && k <= topLevel; ++k)
    for (std::size_t m = 0; m < isPad[static_cast<std::size_t>(k)].size(); ++m)
      if (isPad[static_cast<std::size_t>(k)][m] != 0)
        padCharge += breakdown.moduleTerm[static_cast<std::size_t>(k)][m];

  // The synthetic module a bare top-level leaf was given is where the two objectives
  // genuinely disagree about what the FILE MEANS, so it is charged per objective rather
  // than uniformly.
  //
  // Under L* the three spellings of that partition -- bare `2 "A"`, explicit `2:1 "A"`,
  // and `2:1:1 "A"` -- are one partition and must score alike, which is what keeping this
  // charge in the total achieves (it is not zero: dropping it moves the bare spelling from
  // 2.187131226 to 2.037131226 on twotriangles_flow, breaking the equality the L* tests
  // pin). Under the base map equation a bare top-level leaf is addressed in the ROOT's own
  // codebook and gets no module codebook of its own -- bare 2.714170945 against explicit
  // 3.014170945, pinned with the note that base "must not move" -- so there the synthetic
  // module's charge is one the tree does not contain, and it comes off.
  //
  // Both readings predate this function being able to score a ragged tree natively; the
  // inconsistency between them is a modelling question, not something to settle here. What
  // matters is that neither value moves now that the object-oriented scorer is out of the
  // path.
  if (!nonRedundant)
    padCharge += rootLeafCharge;
  m_root.codelength = breakdown.rootTerm + (nonRedundant ? rootLeafCharge : 0.0);
  return true;
}

namespace {
  // The path to each leaf node in the order of the tree. The leaves of a module follow each
  // other and differ only in the last step, so the path is kept once per module.
  class LeafPaths {
  public:
    bool empty() const noexcept { return m_nodeIds.empty(); }

    void reserve(unsigned int numLeafs) { m_nodeIds.reserve(numLeafs); }

    void add(const InfoNode& leaf, const Path& path)
    {
      if (m_modules.empty() || m_lastParent != leaf.parent)
        m_modules.push_back({ path, static_cast<unsigned int>(m_nodeIds.size()) });
      m_lastParent = leaf.parent;
      m_nodeIds.push_back(leaf.stateId);
    }

    NodePaths toNodePaths() const
    {
      NodePaths paths;
      paths.reserve(m_nodeIds.size());
      for (std::size_t i = 0; i < m_modules.size(); ++i) {
        Path path = m_modules[i].pathToFirstLeaf;
        const auto end = i + 1 < m_modules.size() ? m_modules[i + 1].firstLeaf : m_nodeIds.size();
        for (std::size_t leaf = m_modules[i].firstLeaf; leaf < end; ++leaf) {
          paths.emplace_back(m_nodeIds[leaf], path);
          ++path.back();
        }
      }
      return paths;
    }

  private:
    struct Module {
      Path pathToFirstLeaf;
      unsigned int firstLeaf;
    };
    std::vector<unsigned int> m_nodeIds;
    std::vector<Module> m_modules;
    const InfoNode* m_lastParent = nullptr;
  };
} // namespace

void InfomapBase::hierarchicalPartition()
{
  Console::detail(1, "hierarchical partition");

  if (hierFromBlocks) {
    // Phase-1a (corrected) measurement: depart from the two-level-greedy path
    // early. Instead of aggregating all the way to the coarse two-level optimum
    // and then rebuilding downward, stop at fine building blocks and grow the
    // hierarchy UPWARD with the enter-flow super-search — the correct
    // hierarchical operator. No fine/coarse two-level tuning, no recursive
    // rebuild. This isolates how far "depart early + correct up-operator" gets
    // on its own, before any hierarchical tuning is added.
    Console().section("Optimization (hierarchical-from-blocks experiment)");
    m_tuneIterationIndex = 0;
    // Building blocks: stop aggregation early (finest by default). Reuse
    // --level-aggregation-limit as the block-granularity knob; 0 (its default,
    // meaning "unlimited") would reproduce the coarse two-level optimum, so map
    // it to 1 pass = the finest modules.
    const unsigned int blockAggregationLimit = levelAggregationLimit == 0 ? 1 : levelAggregationLimit;
    findTopModulesRepeatedly(blockAggregationLimit);
    Console::detail(1, "blocks: {} building blocks, two-level codelength {}", numTopModules(), io::toPrecision(getCodelength()));

    // Grow up with the enter-flow super-search (sets m_hierarchicalCodelength).
    findHierarchicalSuperModules();

    for (auto clusterIt = m_root.begin_tree(); !clusterIt.isEnd(); ++clusterIt)
      clusterIt->index = clusterIt.moduleIndex();
    Console::detail(1, "hier-from-blocks: {} levels, codelength {}", maxTreeDepth(), io::toPrecision(m_hierarchicalCodelength));
    return;
  }

  const auto depth = maxTreeDepth();
  if (depth > 2) {
    Console::detail(1, "continuing from a tree with {} levels", depth);

    if (fastHierarchicalSolution == 0) {
      Console::detail(1, "removing sub modules");
      removeSubModules(true);
      m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
    }

    else if (fastHierarchicalSolution == 1) {
      Log::ScopedSilentRestore restoreSilent(isMainInfomap() && !Log::isThreadMuted());

      double codelengthBefore = 0.0;
      double codelengthAfter = 0.0;

      // Fine-tune only modules whose children are all leaf modules. Testing the first
      // child is not enough on a ragged tree: a module with a leaf module first and a
      // deeper module or a lone leaf next would size its buffers by the wrong leaf
      // count and write past them (#1216).
      const auto isModuleOfLeafModules = [](const InfoNode& module) {
        if (module.isLeaf())
          return false;
        for (const InfoNode& child : module) {
          if (!child.isLeafModule())
            return false;
        }
        return true;
      };

      for (InfoNode& module : m_root.infomapTree()) {
        if (isModuleOfLeafModules(module)) {
          codelengthBefore += module.codelength;
          auto numLeafs = 0;
          for (auto& leafModule : module) {
            numLeafs += leafModule.childDegree();
          }

          std::vector<unsigned int> modules(numLeafs);
          std::vector<InfoNode*> leafs(numLeafs);

          auto i = 0;
          for (auto it = module.begin_tree(); !it.isEnd(); ++it) {
            if (it->isLeaf()) {
              modules[i] = it.moduleIndex();
              leafs[i] = it.current();
              ++i;
            }
          }

          module.replaceChildrenWithGrandChildren();

          auto& subInfomap = getSubInfomap(module).initNetwork(module);

          subInfomap.initPartition(modules);

          // Run two-level partition + find hierarchically super modules (skip recursion).
          // Free the sub-Infomap on interrupt before unwinding (issue #412).
          try {
            subInfomap.setOnlySuperModules(true).run();
          } catch (const InterruptionError&) {
            module.disposeInfomap();
            throw;
          }

          // Group the leaves by their module in the sub-Infomap. The leaf's index is not
          // that module: it can keep the id of an earlier aggregation level, so leaves in
          // one module carried different ids, and each id got a copy of the whole module's
          // flow (#1347).
          std::vector<const InfoNode*> subLeafModules(numLeafs);
          i = 0;
          for (auto& subLeafPtr : subInfomap.leafNodes()) {
            subLeafModules[i] = subLeafPtr->parent;
            ++i;
          }

          // Create new sub modules
          module.releaseChildren();

          // One sub module is the module itself: wrapping the leaves in it left a module
          // with a single child, a codebook with one codeword that the recursion below
          // never questions, and that the dissolve pass cannot remove under
          // --preferred-number-of-modules (#1356). Keep the leaves as the module's children.
          const bool oneSubModule = std::all_of(subLeafModules.begin(), subLeafModules.end(), [&](const InfoNode* subModule) { return subModule == subLeafModules[0]; });
          if (oneSubModule) {
            for (InfoNode* leaf : leafs)
              module.addChild(leaf);
          }

          std::unordered_map<const InfoNode*, InfoNode*> subModules;
          for (auto j = 0; j < numLeafs && !oneSubModule; ++j) {
            InfoNode* leaf = leafs[j];
            const InfoNode& subModule = *subLeafModules[j];
            auto inserted = subModules.emplace(&subModule, nullptr);
            if (inserted.second) {
              InfoNode& newModule = allocNode(subModule.data);
              copyModuleAggregates(newModule, subModule);
              newModule.index = static_cast<unsigned int>(subModules.size() - 1);
              module.addChild(&newModule);
              inserted.first->second = &newModule;
            }
            inserted.first->second->addChild(leaf);
          }
          module.disposeInfomap();
          module.codelength = calcCodelength(module);
          codelengthAfter += module.codelength;
        }
      }

      restoreSilent.restore();

      const double diffCodelength = codelengthBefore - codelengthAfter;
      Console::detail(1, "fine-tune bottom modules: improvement {:g}% {} codelength {}", (codelengthBefore < 1e-16 ? 0.0 : diffCodelength / codelengthBefore * 100), Console::arrow(), logText(codelengthAfter));

      // The recursion below starts from m_hierarchicalCodelength and the leaf modules'
      // codelength terms. Both still describe the seed tree, and the new sub modules have
      // no term at all, so re-score the fine-tuned tree.
      m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
    }

    recursivePartition();
    dissolveUnprofitableModules();
    // -F keeps the seed's upper levels, and only modules of leaf modules were fine-tuned
    // above, so a seeded sub-tree may code worse than its module flat (#1356). After the
    // dissolve pass, which can do better by lifting one level than by removing them all,
    // and once more after it, for the levels a flattened module no longer pays for.
    if (fastHierarchicalSolution == 1 && flattenUnprofitableModules() > 0)
      dissolveUnprofitableModules();
    return;
  }

  partition();

  if (numTopModules() == 1 || numTopModules() == numLeafNodes()) {
    Console::detail(1, "trivial partition, skipping hierarchical search");
    return;
  }

  if (numTopModules() > preferredNumberOfModules) {
    findHierarchicalSuperModules();
  }

  if (onlySuperModules) {
    removeSubModules(true);
    m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
    return;
  }

  if (fastHierarchicalSolution >= 2) {
    // FIXME Calculate individual module codelengths and store on the modules?
    return;
  }

  // The recursive search below starts over from the super modules and can end above the
  // super-level tree it threw away (#837). Keep that tree and its codelength to fall back on.
  LeafPaths superLevelTree;
  double superLevelCodelength = 0.0;
  if (fastHierarchicalSolution == 0) {
    superLevelCodelength = m_hierarchicalCodelength;
    superLevelTree.reserve(numLeafNodes());
    for (auto it(iterLeafNodes()); !it.isEnd(); ++it)
      superLevelTree.add(*it, it.path());
    removeSubModules(true);
    m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
  }

  // The recursion searches a copy of one module at a time, and the largest can hold nearly
  // the whole network. The buffers of the search above are not used beside it.
  m_optimizer->releaseSearchBuffers();

  recursivePartition();
  dissolveUnprofitableModules();

  if (!superLevelTree.empty() && m_hierarchicalCodelength > superLevelCodelength + minimumCodelengthImprovement) {
    Console::detail(1, "recursive: codelength {} above the super-level tree's {}, restoring it", logText(m_hierarchicalCodelength), logText(superLevelCodelength));
    initTree(superLevelTree.toNodePaths());
  }
}

void InfomapBase::moveObjectiveToOneModule()
{
  setActiveNetworkFromLeafs();
  initPartition();
  std::vector<unsigned int> oneModule(numLeafNodes(), 0);
  moveActiveNodesToPredefinedModules(oneModule);
}

void InfomapBase::partition()
{
  std::vector<std::string> prettyCompression;
  Console().section("Optimization");
  auto progress = Console().progress("Two-level");
  progress.update("working…");
  double initialCodelength = m_oneLevelCodelength;
  double oldCodelength = initialCodelength;

  m_tuneIterationIndex = 0;
  // A single node is never moved, so findTopModulesRepeatedly never initialises the
  // objective's terms for it, and the run reported 0 instead of the codelength of the
  // tree it returns, including the term for the number of modules (#1293).
  // It also never reaches consolidateModules, so the node stayed a child of the root
  // while every node of a larger network ends in a module of its own, which is also
  // how its tree reads back (#1316). Consolidating gives it that module.
  if (numTopModules() == 1 && !haveModules()) {
    setActiveNetworkFromLeafs();
    initPartition();
    consolidateModules(false);
  }
  if (multilayerLayerwiseStart && m_ownVirtualLeafEdges != nullptr && !haveModules())
    findTopModulesWithinLayers();
  findTopModulesRepeatedly(levelAggregationLimit);

  double newCodelength = getCodelength();
  double compression = oldCodelength < 1e-16 ? 0.0 : (oldCodelength - newCodelength) / oldCodelength;
  prettyCompression.push_back(logPercent(compression * 100));
  oldCodelength = newCodelength;
  if (isLogVisible())
    progress.update(fmt::format(FMT_STRING("working… codelength {} · {} modules"), logText(getCodelength()), numTopModules()));

  bool doFineTune = true;
  bool coarseTuned = false;
  while (numTopModules() > 1 && (m_tuneIterationIndex + 1) != tuneIterationLimit) {
    ++m_tuneIterationIndex;
    if (doFineTune) {
      Log(3) << "\n";
      unsigned int numEffectiveLoops = fineTune();
      if (numEffectiveLoops > 0) {
        Console::detail(1, 3, "fine-tune: done in {} effective loops {} codelength {}, {} modules", numEffectiveLoops, Console::arrow(), codelengthText(), numTopModules());
        // Continue to merge fine-tuned modules
        findTopModulesRepeatedly(levelAggregationLimit);
      } else {
        Console::detail(1, 3, "fine-tune: no improvement");
      }
    } else {
      coarseTuned = true;
      if (!noCoarseTune) {
        Log(3) << "\n";
        unsigned int numEffectiveLoops = coarseTune();
        if (numEffectiveLoops > 0) {
          Console::detail(1, 3, "coarse-tune: done in {} effective loops {} codelength {}, {} modules", numEffectiveLoops, Console::arrow(), codelengthText(), numTopModules());
          // Continue to merge fine-tuned modules
          findTopModulesRepeatedly(levelAggregationLimit);
        } else {
          Console::detail(1, 3, "coarse-tune: no improvement");
        }
      }
    }
    newCodelength = getCodelength();
    compression = oldCodelength < 1e-16 ? 0.0 : (oldCodelength - newCodelength) / oldCodelength;
    bool isImprovement = newCodelength <= oldCodelength - minimumCodelengthImprovement && newCodelength < oldCodelength - initialCodelength * minimumRelativeTuneIterationImprovement;
    if (!isImprovement) {
      // Make sure coarse-tuning have been tried
      if (coarseTuned)
        break;
    } else {
      oldCodelength = newCodelength;
    }
    prettyCompression.push_back(logPercent(compression * 100));
    if (isLogVisible())
      progress.update(fmt::format(FMT_STRING("working… codelength {} · {} modules"), logText(getCodelength()), numTopModules()));
    doFineTune = !doFineTune;
  }

  std::string nonTrivialSummary;
  if (m_numNonTrivialTopModules != numTopModules())
    nonTrivialSummary = fmt::format(FMT_STRING(" ({} non-trivial)"), m_numNonTrivialTopModules);
  if (isLogVisible())
    progress.finish(fmt::format(FMT_STRING("{} {} codelength {}, {} modules{}"), compressionSummary(prettyCompression), Console::arrow(), logText(getCodelength()), numTopModules(), nonTrivialSummary));
#if INFOMAP_CHECK_INVARIANTS
  checkPartitionCodelength();
#endif
  const bool regularizedPriorOnly = usesRegularizedFlow() && network().numLinks() == 0;
  double oneModuleCodelength = getOneLevelCodelength();
  // Modules of single nodes score 0 on the meta-data term, so a meta-data run can end
  // with only those, above the one-level codelength (#1320). On the map term they often
  // tie with one module up to rounding, so only a margin beyond that counts.
  const bool metaSingletonsAboveOneModule = isMainInfomap() && haveMetaData() && getCodelength() > oneModuleCodelength + minimumCodelengthImprovement;
  if (!preferModularSolution && preferredNumberOfModules == 0 && (haveNonTrivialModules() || regularizedPriorOnly || metaSingletonsAboveOneModule) && getCodelength() > oneModuleCodelength) {
    Console::detail(1, "worse codelength than one-level, putting all nodes in one module");

    // Create new single module between modules and root
    auto& module = root().replaceChildrenWithOneNode();
    // TODO: Extract copying from root and resetting index to a method, also copy metadata?
    module.data = m_root.data;
    module.physicalNodes = m_root.physicalNodes;
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    module.lossyEntropy = m_root.lossyEntropy;
    module.lossyFlowLogFlow = m_root.lossyFlowLogFlow;
#endif
    module.index = 0;
    for (auto& node : module) {
      node.index = 0;
    }
    module.codelength = oneModuleCodelength;
    m_hierarchicalCodelength = oneModuleCodelength;
    // calcCodelengthOnTree(root(), true);
    m_root.codelength = 0.0;
    m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();

    // Callers of a sub-search read only its tree and codelengths.
    if (isMainInfomap())
      moveObjectiveToOneModule();

  } else {
    // Set consolidated cluster index on nodes and modules
    for (auto clusterIt = m_root.begin_tree(); !clusterIt.isEnd(); ++clusterIt) {
      clusterIt->index = clusterIt.moduleIndex();
    }

    // Calculate individual module codelengths and store on the modules
    calcCodelengthOnTree(root(), false);
    m_root.codelength = getIndexCodelength();
    m_hierarchicalCodelength = getCodelength();
  }

  checkInvariants(m_root, "the two-level partition");
}

void InfomapBase::restoreHardPartition()
{
  // Collect all leaf nodes in a separate sequence to be able to iterate independent of tree structure
  std::vector<InfoNode*> leafNodes(numLeafNodes());
  unsigned int leafIndex = 0;
  for (InfoNode& node : m_root.infomapTree()) {
    if (node.isLeaf()) {
      leafNodes[leafIndex] = &node;
      ++leafIndex;
    }
  }
  // Expand all children
  unsigned int numExpandedChildren = 0;
  unsigned int numExpandedNodes = 0;
  for (InfoNode* node : leafNodes) {
    ++numExpandedNodes;
    numExpandedChildren += node->expandChildren();
    // A hard module directly under the root, as every one is under --no-infomap, stays a
    // module. Replaced by its nodes there, the partition it was part of would be lost.
    if (!node->parent->isRoot())
      node->replaceWithChildren();
  }

  // Swap back original leaf nodes
  m_originalLeafNodes.swap(m_leafNodes);

  Console::detail(1, "expanded {} hard modules to {} original nodes", numExpandedNodes, numExpandedChildren);
}

// ===================================================
// Run: Init: *
// ===================================================

// Aggregate node and enter/exit flow to all tree nodes
void InfomapBase::aggregateFlowValuesFromLeafToRoot()
{
  for (auto& node : root().infomapTree()) {
    if (!node.isLeaf()) {
      node.data = {};
    }
  }

  // Aggregate flow from leaf nodes to root node
  unsigned int numLevels = 0;
  for (auto it = root().begin_post_depth_first(); !it.isEnd(); ++it) {
    auto& node = *it;
    if (!node.isRoot()) {
      node.parent->data.flow += node.data.flow;
      node.parent->data.teleportFlow += node.data.teleportFlow;
      node.parent->data.teleportWeight += node.data.teleportWeight;
    }
    // Don't aggregate enter and exit flow
    if (!node.isLeaf()) {
      node.index = it.depth(); // Use index to store the depth on modules
      node.data.enterFlow = 0.0;
      node.data.exitFlow = 0.0;
    } else
      numLevels = std::max(numLevels, it.depth());
  }

  if (std::abs(root().data.flow - 1.0) > 1e-10) {
    Console::warn(1, "Aggregated flow is not exactly 1.0, but {:.10g}.", root().data.flow);
  }

  // Aggregate enter and exit flow between modules
  EdgeScratch edgeScratch;
  for (auto& leafNode : m_leafNodes) {
    auto& leafNodeSource = *leafNode;
    for (const InfoEdge& edge : outEdges(leafNodeSource, edgeScratch)) {
      auto* leafNodeTarget = edge.neighbour;
      double linkFlow = edge.flow;
      double halfFlow = linkFlow / 2;

      InfoNode* node1 = leafNodeSource.parent;
      InfoNode* node2 = leafNodeTarget->parent;

      if (node1 == node2)
        continue;

      // First aggregate link flow until equal depth
      while (node1->index > node2->index) {
        if (isUndirectedClustering()) {
          node1->data.exitFlow += halfFlow;
          node1->data.enterFlow += halfFlow;
        } else {
          node1->data.exitFlow += linkFlow;
        }
        node1 = node1->parent;
      }
      while (node2->index > node1->index) {
        if (isUndirectedClustering()) {
          node2->data.enterFlow += halfFlow;
          node2->data.exitFlow += halfFlow;
        } else {
          node2->data.enterFlow += linkFlow;
        }
        node2 = node2->parent;
      }

      // Then aggregate link flow until equal parent
      while (node1 != node2) {
        if (isUndirectedClustering()) {
          node1->data.exitFlow += halfFlow;
          node1->data.enterFlow += halfFlow;
          node2->data.enterFlow += halfFlow;
          node2->data.exitFlow += halfFlow;
        } else {
          node1->data.exitFlow += linkFlow;
          node2->data.enterFlow += linkFlow;
        }
        node1 = node1->parent;
        node2 = node2->parent;
      }
    }
  }
  if (recordsTeleportation()) {
    Console::detail(1, "aggregating enter/exit flow for recorded teleportation, sum teleFlow {:g}", m_root.data.teleportFlow);

    for (auto& node : m_root.infomapTree()) {
      if (!node.isLeaf()) {
        // Don't code self-teleportation

        node.data.enterFlow += (m_root.data.teleportFlow - node.data.teleportFlow) * node.data.teleportWeight;
        node.data.exitFlow += node.data.teleportFlow * (1.0 - node.data.teleportWeight);
      }
    }
  }
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
  // Regularized multilayer flow teleports within each layer, and the leaf nodes carry that
  // teleportation per layer, not in teleportFlow. A module M sends T_{M,l} (W_l - W_{M,l}) out
  // of layer l and receives (T_l - T_{M,l}) W_{M,l} there, as the optimizer prices it. Without
  // these terms, a tree deeper than two levels read back below the codelength the search
  // reported for it (#1022). The module keeps its per-layer sums, as consolidateModules leaves
  // them, for an optimizer that continues from this tree.
  std::unordered_map<InfoNode*, std::map<unsigned int, LayerTeleFlowData>> moduleLayerTeleFlow;
  std::map<unsigned int, LayerTeleFlowData> layerTeleFlow;
  for (const auto* leafNode : m_leafNodes) {
    for (const auto& layerData : leafNode->layerTeleFlowData()) {
      layerTeleFlow[layerData.layerId] += layerData;
      for (auto* module = leafNode->parent; module != nullptr && !module->isRoot(); module = module->parent) {
        auto& moduleLayerData = moduleLayerTeleFlow[module][layerData.layerId];
        moduleLayerData.layerId = layerData.layerId;
        moduleLayerData += layerData;
      }
    }
  }
  for (auto& moduleIt : moduleLayerTeleFlow) {
    auto& module = *moduleIt.first;
    auto& moduleLayerTele = module.ensureExtras().layerTeleFlowData;
    moduleLayerTele.clear();
    for (const auto& layerIt : moduleIt.second) {
      const auto& moduleLayerData = layerIt.second;
      const auto& layerData = layerTeleFlow[layerIt.first];
      module.data.exitFlow += moduleLayerData.teleportFlow * (layerData.teleportWeight - moduleLayerData.teleportWeight);
      module.data.enterFlow += (layerData.teleportFlow - moduleLayerData.teleportFlow) * moduleLayerData.teleportWeight;
      moduleLayerTele.push_back(moduleLayerData);
    }
  }
#endif
}

#if INFOMAP_CHECK_INVARIANTS
// An oracle for debug, sanitizer and fuzz builds (#1171). Each check holds for any correct
// flow and tree, whatever the objective:
// - the walker is somewhere, so the leaf flow sums to 1 in the main instance -- unless the flow
//   step says otherwise and warns: a link-free network has no flow, and neither an unconverged
//   power iteration nor --skip-adjust-bipartite-flow is normalised (m_flowSumsToOne);
// - flow, enter flow and exit flow are finite rates, so none is NaN, infinite or negative;
// - a module's flow is the flow of its children;
// - a step that leaves a child of a module either enters a sibling or leaves the module, and a
//   step that enters a child comes from a sibling or from outside, so the children's exit flow
//   less the module's exit equals their enter flow less the module's enter;
// - with undirected flow and nothing recorded but links, every node is entered as often as it
//   is exited.
// The balance is not checked at the root of a sub-instance, whose enter and exit flow belong
// to the module it partitions.
void InfomapBase::checkInvariants(const InfoNode& root, const char* phase) const
{
  // Far above the rounding of a sum of flows, far below any real error. Flow is at most 1, but
  // enter and exit flow scale with the Markov time and are built by adding and subtracting rates
  // of that size, so their tolerance scales with it and with the rates compared.
  constexpr double tolerance = 1e-9;
  const double rateScale = this->rateScale();
  const auto rateTolerance = [rateScale](double a, double b) { return tolerance * std::max({ rateScale, std::abs(a), std::abs(b) }); };
  const bool undirectedBalance = isUndirectedClustering() && !recordsTeleportation();

  const auto fail = [this, phase](const std::string& what) {
    throw InfomapError(ExitCode::InternalError,
                       fmt::format(FMT_STRING("Flow invariant violated after {}{}: {}. This is a bug in Infomap."),
                                   phase,
                                   isMainInfomap() ? "" : " in a sub-partition",
                                   what));
  };

  double sumLeafFlow = 0.0;
  const std::function<void(const InfoNode&, unsigned int)> check = [&](const InfoNode& node, unsigned int depth) {
    const auto& data = node.data;
    if (!std::isfinite(data.flow) || !std::isfinite(data.enterFlow) || !std::isfinite(data.exitFlow))
      fail(fmt::format(FMT_STRING("non-finite flow on a node at depth {}: flow {:g}, enter flow {:g}, exit flow {:g}"), depth, data.flow, data.enterFlow, data.exitFlow));
    // Worded like the run's own negative-flow guards, which only look at the finished tree, so a
    // run they would refuse fails with the same message whichever check sees it first.
    const char* negative = data.flow < -tolerance ? "flow" : data.enterFlow < -tolerance * rateScale ? "enter flow"
        : data.exitFlow < -tolerance * rateScale                                                     ? "exit flow"
                                                                                                     : nullptr;
    if (negative != nullptr) {
      const auto where = node.isLeaf() ? fmt::format(FMT_STRING("node {}"), node.stateId) : fmt::format(FMT_STRING("a module at depth {} with {} children"), depth, node.childDegree());
      fail(fmt::format(FMT_STRING("Negative {} on {}: flow {:g}, enter flow {:g}, exit flow {:g}"), negative, where, data.flow, data.enterFlow, data.exitFlow));
    }
    if (undirectedBalance && std::abs(data.enterFlow - data.exitFlow) > rateTolerance(data.enterFlow, data.exitFlow))
      fail(fmt::format(FMT_STRING("undirected flow enters a node at depth {} at rate {:.12g} but exits it at {:.12g}"), depth, data.enterFlow, data.exitFlow));
    if (node.isLeaf()) {
      sumLeafFlow += data.flow;
      return;
    }
    double sumFlow = 0.0;
    double sumEnter = 0.0;
    double sumExit = 0.0;
    for (const InfoNode& child : node) {
      check(child, depth + 1);
      sumFlow += child.data.flow;
      sumEnter += child.data.enterFlow;
      sumExit += child.data.exitFlow;
    }
    if (std::abs(data.flow - sumFlow) > tolerance)
      fail(fmt::format(FMT_STRING("a module at depth {} has flow {:.12g} but its {} children sum to {:.12g}"), depth, data.flow, node.childDegree(), sumFlow));
    if (depth > 0 || isMainInfomap()) {
      const double imbalance = (sumExit - data.exitFlow) - (sumEnter - data.enterFlow);
      if (std::abs(imbalance) > rateTolerance(sumExit + data.enterFlow, sumEnter + data.exitFlow))
        fail(fmt::format(FMT_STRING("enter and exit flow do not balance at a module at depth {} with {} children: "
                                    "children exit {:.12g} and enter {:.12g}, module exit {:.12g} and enter {:.12g}"),
                         depth,
                         node.childDegree(),
                         sumExit,
                         sumEnter,
                         data.exitFlow,
                         data.enterFlow));
    }
  };
  check(root, 0);

  if (isMainInfomap() && m_flowSumsToOne && std::abs(sumLeafFlow - 1.0) > tolerance)
    fail(fmt::format(FMT_STRING("the leaf flow sums to {:.12g}, not 1"), sumLeafFlow));
}

void InfomapBase::checkCodelength(double tracked, double priced, const char* phase) const
{
  // Like checkMoveDelta: the tracked value is a difference of running plogp sums, whose
  // rounding scales with the codelength and, through the enter and exit flow, with the Markov time.
  constexpr double tolerance = 1e-9;
  const double scale = std::max({ 1.0, std::abs(tracked), std::abs(priced), rateScale() });
  if (std::abs(tracked - priced) > tolerance * scale)
    throw InfomapError(ExitCode::InternalError,
                       fmt::format(FMT_STRING("Codelength invariant violated after {}{}: the search has {:.12g} bits, "
                                              "the tree it ended on {:.12g}. This is a bug in Infomap."),
                                   phase,
                                   isMainInfomap() ? "" : " in a sub-partition",
                                   tracked,
                                   priced));
}

// The objective tracks the codelength through running sums of its terms, and the search
// compares that value: against the one-level codelength here, and, in a sub-partition,
// through the sub-Infomap's codelength against the module's own term in recursivePartition.
// Every reported codelength is instead priced again node by node on the tree, so a fault in
// the running terms steers those decisions without showing in any result (#1279). Hence the
// two must agree on the two-level tree the search ended on. The root's term is the index
// codebook. In a sub-partition it has the module's exit codeword, as the module's own term
// does in the parent tree, so the two price that codeword alike.
void InfomapBase::checkPartitionCodelength() const
{
  // A hard partition searches the hard modules as leaves, so its codelength leaves out
  // their own codebooks, which the tree under the root still has (#1207).
  if (haveHardPartition())
    return;
  // Known gaps, each skipped until its fix:
  // - a sub-search of a memory network has no exit codeword in its index codebook (#1282);
  // - an entropy-corrected sub- or super-search charges the parameters of the whole network (#1283);
  // - a trial after a restored tree starts from the module network's terms (#1284).
  if (!isMainInfomap() && (haveMemory() || entropyBiasCorrection))
    return;
  if (isMainInfomap() && !m_objectiveTermsAreForLeafNetwork)
    return;
  double priced = calcCodelength(m_root) + calcTreeCodelengthCost(numTopModules());
  for (const InfoNode& module : m_root)
    priced += calcCodelength(module);
  checkCodelength(getCodelength(), priced, "the two-level partition");
}

void InfomapBase::failMoveDelta(const char* where, double predictedDelta, double actualDelta) const
{
  throw InfomapError(ExitCode::InternalError,
                     fmt::format(FMT_STRING("Move invariant violated in {}{}: the move was chosen on a codelength change of {:.12g} "
                                            "but changed the codelength by {:.12g}. This is a bug in Infomap."),
                                 where,
                                 isMainInfomap() ? "" : " in a sub-partition",
                                 predictedDelta,
                                 actualDelta));
}
#endif

double InfomapBase::calcCodelengthOnTree(InfoNode& root, bool includeRoot) const
{
  double totalCodelength = 0.0;
  // Calculate enter/exit flow (assuming 0 by default)
  for (auto& node : root.infomapTree()) {
    if (node.isLeaf() || (!includeRoot && node.isRoot()))
      continue;
    node.codelength = calcCodelength(node);
    totalCodelength += node.codelength;
  }
  // Added to the total only, never written into a node's codelength: the term
  // belongs to the partition, and the two callers that pass includeRoot=false do
  // so for the per-node side effect and discard this return value (#1021).
  return totalCodelength + calcTreeCodelengthCost(root.childDegree());
}

// ===================================================
// Run: Partition: *
// ===================================================

void InfomapBase::setActiveNetworkFromChildrenOfRoot()
{
  m_moduleNodes.resize(m_root.childDegree());
  unsigned int i = 0;
  for (auto& node : m_root)
    m_moduleNodes[i++] = &node;
  m_activeNetwork = &m_moduleNodes;
}

void InfomapBase::findTopModulesRepeatedly(unsigned int maxLevels)
{
  std::vector<std::string> passList; // "<nodes>*<loops>" per aggregation pass, for the -v trace
  Log(3).print("\nIteration {}:\n", m_tuneIterationIndex + 1);
  // Modules from a cluster file or an initial partition take the place of the modules that
  // the first pass over the leaf nodes would have built, so moving them is a merge level: no
  // first-loop rule, and the merge levels' pass limit. Only singleton start modules are leaves.
  const bool startsFromGivenModules = m_tuneIterationIndex == 0 && isMainInfomap() && haveModules() && numTopModules() < numLeafNodes();
  m_aggregationLevel = startsFromGivenModules ? 1 : 0;
  unsigned int numLevelsConsolidated = depthOfFirstLeaf() - 1;
  bool isFirstPass = true;
  if (maxLevels == 0)
    maxLevels = std::numeric_limits<unsigned int>::max();

  std::string initialCodelength;

  // Reapply core algorithm on modular network, replacing modules with super modules
  while (numTopModules() > 1 && numLevelsConsolidated != maxLevels) {
    if (haveModules())
      setActiveNetworkFromChildrenOfRoot();
    else
      setActiveNetworkFromLeafs();
    initPartition();
    if (isFirstPass) {
      initialCodelength = codelengthText();
      isFirstPass = false;
    }

    const auto numActiveBeforeMove = activeNetwork().size();
    Log(3).print("Level {} (codelength: {}): Moving {} nodes... ", numLevelsConsolidated + 1, codelengthText(), activeNetwork().size()) << std::flush;
    // Core loop, merging modules
    unsigned int numOptimizationLoops = optimizeActiveNetwork();

    if (isLogVisible())
      passList.push_back(fmt::format(FMT_STRING("{}*{}"), numActiveBeforeMove, numOptimizationLoops));
    Log(3).print("done! -> codelength {} in {} modules.\n", codelengthText(), numActiveModules());

    // If no improvement, revert codelength terms to the last consolidated state. A pass that
    // merges nothing leaves the partition as it was, but rescoring it can shave a few ULPs off
    // the codelength, which would count as an improvement and buy another identical pass.
    // Metadata rescoring can drift down indefinitely (#1134), so such a pass always ends here.
    const bool mergedNothing = numActiveModules() == numActiveBeforeMove;
    // A merge level that puts every module of the main search in one module would end the
    // search: the tune iterations only run on two or more modules. On networks with a few
    // large groups and heavy mixing, one module is shorter than the modules this level
    // starts from but longer than the groups, which tuning those modules can reach. So the
    // main search keeps the modules, unless they are all single nodes, and tunes on. The
    // end of partition() still returns one module if that is shorter.
    const bool collapsedToOneModule = isMainInfomap() && numActiveModules() == 1 && numTopModules() < numLeafNodes();
    if (haveModules() && restoreConsolidatedOptimizationPointIfNoImprovement(mergedNothing || collapsedToOneModule)) {
      Log(3).print("-> Restored to codelength {} in {} modules.\n", codelengthText(), numTopModules());
      break;
    }

    // Consolidate modules
    bool replaceExistingModules = haveModules();
    consolidateModules(replaceExistingModules);
    checkInvariants(m_root, "consolidating modules");
    ++numLevelsConsolidated;
    ++m_aggregationLevel;
  }
  m_aggregationLevel = 0;

  m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();

  Console::detail(1, 2, "iter {}: codelength {} {} {}, {} modules ({} non-trivial); passes ({}*loops): {}", m_tuneIterationIndex + 1, initialCodelength, Console::arrow(), codelengthText(), numTopModules(), m_numNonTrivialTopModules, m_isCoarseTune ? "modules" : "nodes", io::stringify(passList, ", "));
}

// The first part of a search with --multilayer-layerwise-start: find modules as
// findTopModulesRepeatedly() does, but let a node join the modules of its own layer only.
//
// A state node has links to its own layer, which are its intra-layer links, and by
// relaxation to the other layers of its physical node. While every module lies within one
// layer, all flow between a node and a module of its layer is on the intra-layer links, so
// they price a move exactly: every other link leaves the node's module before the move and
// after it, and that flow is in the node's enter and exit flow already. A sweep then reads
// the intra-layer links instead of that many links times the number of layers.
//
// The modules found have the edges of their layers only. They are built again from the
// leaf nodes with all edges, for the search to go on from them across the layers.
void InfomapBase::findTopModulesWithinLayers()
{
  struct WithinLayers {
    explicit WithinLayers(bool& flag) : m_flag(flag) { m_flag = true; }
    ~WithinLayers() { m_flag = false; }
    WithinLayers(const WithinLayers&) = delete;
    WithinLayers& operator=(const WithinLayers&) = delete;
    bool& m_flag;
  };
  {
    WithinLayers withinLayers(m_searchesWithinLayers);
    findTopModulesRepeatedly(levelAggregationLimit);
  }
  Console::detail(1, 2, "within the layers: codelength {}, {} modules", io::stringify(*this), numTopModules());

#if INFOMAP_CHECK_INVARIANTS
  const double codelengthWithinLayers = getCodelength();
#endif
  moveLeafNodesToTopModules();
#if INFOMAP_CHECK_INVARIANTS
  // The same modules, now priced on all edges
  checkCodelength(codelengthWithinLayers, getCodelength(), "the search within the layers");
#endif
  root().replaceChildrenWithGrandChildren();
  consolidateModules(false);
  checkInvariants(m_root, "the search within the layers");
}

void InfomapBase::moveLeafNodesToTopModules()
{
  setActiveNetworkFromLeafs();
  initPartition();

  // Make sure module nodes have correct index //TODO: Assume always correct here?
  unsigned int moduleIndex = 0;
  for (auto& module : m_root) {
    module.index = moduleIndex++;
  }

  // Put leaf modules in existing modules
  std::vector<unsigned int> modules(numLeafNodes());
  for (unsigned int i = 0; i < numLeafNodes(); ++i) {
    modules[i] = m_leafNodes[i]->parent->index;
  }
  moveActiveNodesToPredefinedModules(modules);
}

unsigned int InfomapBase::fineTune()
{
  if (depthOfFirstLeaf() != 2)
    throw std::logic_error("InfomapBase::fineTune() called but the tree is not two-level");

  moveLeafNodesToTopModules();

  Log(3).print(" -> moved to codelength {} in {} existing modules. Try tuning...\n", codelengthText(), numActiveModules());

  // Continue to optimize from there to tune leaf nodes
  unsigned int numEffectiveLoops = optimizeActiveNetwork();
  if (numEffectiveLoops == 0) {
    restoreConsolidatedOptimizationPointIfNoImprovement();
    Log(4) << "Fine-tune didn't improve solution, restoring last.\n";
  } else {
    // Delete existing modules and consolidate fine-tuned modules
    root().replaceChildrenWithGrandChildren();
    consolidateModules(false);
    checkInvariants(m_root, "fine-tuning");
    Log(4).print("Fine-tune done in {} effective loops to codelength {} in {} modules.\n", numEffectiveLoops, codelengthText(), numTopModules());
  }

  return numEffectiveLoops;
}

unsigned int InfomapBase::findSubModules(InfoNode& module)
{
  InfomapBase& subInfomap = getSubInfomap(module)
                                .setTwoLevel(true)
                                .setTuneIterationLimit(1);
  // Free the sub-Infomap on interrupt before unwinding.
  try {
    subInfomap.initNetwork(module).run();
  } catch (const InterruptionError&) {
    module.disposeInfomap();
    throw;
  }

  auto child = module.begin_child();
  for (auto* leaf : subInfomap.leafNodes()) {
    child->index = leaf->index;
    ++child;
  }
  const unsigned int numSubModules = subInfomap.numTopModules();
  module.disposeInfomap();
  return numSubModules;
}

unsigned int InfomapBase::coarseTune()
{
  if (depthOfFirstLeaf() != 2)
    throw std::logic_error("InfomapBase::coarseTune() called but the tree is not two-level");

  Log(4) << "Coarse-tune...\nPartition each module in sub-modules for coarse tune...\n";

  Log::ScopedMute muteNestedMainRun(isMainInfomap());

  // Search each module on its own, the largest first, shared between threads. A sub-Infomap
  // seeds itself from the config, so what it finds does not depend on the order.
  std::vector<InfoNode*> modules;
  modules.reserve(numTopModules());
  for (auto& module : m_root)
    modules.push_back(&module);
  std::vector<unsigned int> numSubModules(modules.size(), 1);
  std::vector<unsigned int> searchOrder;
  for (unsigned int i = 0; i < modules.size(); ++i) {
    // Don't search for sub-modules in too small modules
    if (modules[i]->childDegree() < 2) {
      for (auto& child : *modules[i])
        child.index = 0;
    } else {
      searchOrder.push_back(i);
    }
  }
  std::sort(searchOrder.begin(), searchOrder.end(), [&modules](unsigned int a, unsigned int b) {
    const auto degreeA = modules[a]->childDegree();
    const auto degreeB = modules[b]->childDegree();
    return degreeA > degreeB || (degreeA == degreeB && a < b);
  });

  std::vector<std::exception_ptr> errors(modules.size());
  const bool isMain = isMainInfomap();
  const int numSearches = static_cast<int>(searchOrder.size());
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic, 1) if (isMain && !omp_in_parallel())
#endif
  for (int i = 0; i < numSearches; ++i) {
    // No exception may leave the parallel region: the first is rethrown after it.
    const auto moduleIndex = searchOrder[i];
    try {
      if (interruptRequested())
        continue;
#ifdef _OPENMP
      recordTeamSize(static_cast<unsigned int>(omp_get_num_threads()));
#endif
      Log::ScopedMute muteWorker(isMain);
      numSubModules[moduleIndex] = findSubModules(*modules[moduleIndex]);
    } catch (...) {
      errors[moduleIndex] = std::current_exception();
    }
  }
  checkCancelled();
  for (const auto& error : errors) {
    if (error)
      std::rethrow_exception(error);
  }

  // Number the sub-modules over all modules
  unsigned int moduleIndexOffset = 0;
  for (unsigned int i = 0; i < modules.size(); ++i) {
    for (auto& child : *modules[i])
      child.index += moduleIndexOffset;
    moduleIndexOffset += numSubModules[i];
  }

  Log(4).print("Move leaf nodes to {} sub-modules... \n", moduleIndexOffset);
  // Put leaf modules in the calculated sub-modules
  std::vector<unsigned int> subModules(numLeafNodes());
  for (unsigned int i = 0; i < numLeafNodes(); ++i) {
    subModules[i] = m_leafNodes[i]->index;
  }

  setActiveNetworkFromLeafs();
  initPartition();
  moveActiveNodesToPredefinedModules(subModules);

  Log(4).print("Moved to {} modules...\n", numActiveModules());

  // Replace existing modules but store that structure on the sub-modules
  consolidateModules(true);

  Log(4).print("Consolidated {} sub-modules to codelength {}\n", numTopModules(), codelengthText());

  Log(4) << "Move sub-modules to former modular structure... \n";
  // Put sub-modules in the former modular structure
  std::vector<unsigned int> formerModules(numTopModules());
  unsigned int iModule = 0;
  for (auto& subModule : m_root) {
    formerModules[iModule++] = subModule.index;
  }

  setActiveNetworkFromChildrenOfRoot();
  initPartition();
  // Move sub-modules to former modular structure
  moveActiveNodesToPredefinedModules(formerModules);

  Log(4).print("Tune sub-modules from codelength {} in {} modules... \n", codelengthText(), numActiveModules());
  // Continue to optimize from there to tune sub-modules
  unsigned int numEffectiveLoops = optimizeActiveNetwork();
  Log(4).print("Tuned sub-modules in {} effective loops to codelength {} in {} modules.\n", numEffectiveLoops, codelengthText(), numActiveModules());
  consolidateModules(true);
  checkInvariants(m_root, "coarse-tuning");
  Log(4).print("Consolidated tuned sub-modules to codelength {} in {} modules.\n", codelengthText(), numTopModules());
  return numEffectiveLoops;
}

unsigned int InfomapBase::calculateNumNonTrivialTopModules() const
{
  if (root().childDegree() == 1)
    return 0;
  unsigned int numNonTrivialTopModules = 0;
  for (auto& module : m_root) {
    if (module.childDegree() > 1)
      ++numNonTrivialTopModules;
  }
  return numNonTrivialTopModules;
}

unsigned int InfomapBase::calculateMaxDepth() const
{
  unsigned int maxDepth = 0;
  for (auto it(m_root.begin_tree()); !it.isEnd(); ++it) {
    if (it->isLeaf()) {
      maxDepth = std::max(maxDepth, it.depth());
    }
  }
  return maxDepth;
}

unsigned int InfomapBase::findHierarchicalSuperModules(unsigned int superLevelLimit)
{
  if (superLevelLimit == 0)
    return 0;

  unsigned int numLevelsCreated = 0;
  double oldIndexLength = getIndexCodelength();
  double hierarchicalCodelength = getCodelength();
  double workingHierarchicalCodelength = hierarchicalCodelength;

  const unsigned int prefBaseDepth = depthOfFirstLeaf(); // #308: depth before super levels are added

  if (!haveModules())
    throw std::logic_error("Trying to find hierarchical super modules without any modules");

  std::vector<std::string> prettyCompression;
  auto progress = Console().progress("Super-level");
  progress.update("working…");

  // Add index codebooks as long as the code gets shorter
  do {
    Console::detail(1, "super iter {}: searching {} modules", numLevelsCreated + 1, numTopModules());
    const bool shouldMuteNestedMainRun = isMainInfomap() && !Log::isThreadMuted();
    // Unmutes again if superInfomap.run() throws InterruptionError (#1134).
    Log::ScopedSilentRestore restoreSilent(shouldMuteNestedMainRun);
    if (shouldMuteNestedMainRun)
      Log::setSilent(true);
    InfoNode tmp(m_root.data); // Temporary owner for the super Infomap instance
    auto& superInfomap = getSuperInfomap(tmp)
                             .setTwoLevel(true);
    superInfomap.initNetwork(m_root, true); //.initSuperNetwork();
    // No interrupt catch needed: local `tmp` owns the super-Infomap, so
    // ~InfoNode frees it if run() throws InterruptionError (#412).
    superInfomap.run();
    restoreSilent.restore();
    double superCodelength = superInfomap.getCodelength();
    double superIndexCodelength = superInfomap.getIndexCodelength();

    unsigned int numSuperModules = superInfomap.numTopModules();
    bool trivialSolution = numSuperModules == 1 || numSuperModules == numTopModules();

    if (trivialSolution) {
      Console::detail(1, "super: no non-trivial super modules found");
      break;
    }

    // #308: bias the super-level accept test by the depth it would create.
    const double superPrefBias = twoLevel
        ? 0.0
        : prefLevelsBias(preferredNumberOfLevels, preferredNumberOfLevelsStrength, prefBaseDepth + numLevelsCreated + 1);
    bool improvedCodelength = superCodelength < oldIndexLength - minimumCodelengthImprovement + superPrefBias;
    if (!improvedCodelength) {
      Console::detail(1, "super: index codebook not improved over one-level");
      break;
    }

    workingHierarchicalCodelength += superCodelength - oldIndexLength;

    const double superCompression = hierarchicalCodelength < 1e-16 ? 0.0 : (hierarchicalCodelength - workingHierarchicalCodelength) / hierarchicalCodelength * 100;
    prettyCompression.push_back(logPercent(superCompression));
    if (isLogVisible())
      progress.update(fmt::format(FMT_STRING("working… codelength {} · {} top modules"), logText(workingHierarchicalCodelength), numSuperModules));
    Console::detail(1, "super iter {}: found {} super modules, codelength {:g} + {:g} + {:g} = {:g}", numLevelsCreated + 1, numSuperModules, superIndexCodelength, superCodelength - superIndexCodelength, workingHierarchicalCodelength - superCodelength, workingHierarchicalCodelength);

    // Merge current top modules to two-level solution found in the super Infomap instance.
    std::vector<unsigned int> modules(numTopModules());
    unsigned int iModule = 0;
    for (InfoNode* n : superInfomap.leafNodes()) {
      modules[iModule++] = n->index;
    }

    setActiveNetworkFromChildrenOfRoot();
    initPartition();
    // Move top modules to super modules
    moveActiveNodesToPredefinedModules(modules);

    // Consolidate the dynamic modules without replacing any existing ones.
    consolidateModules(false);

    // The arrow has to land on an index codelength, since that is what the sentence
    // says and what oldIndexLength is updated to just below. It used to print
    // io::stringify(*this): a correctly computed but different quantity -- the whole
    // objective over the module network after the flat initPartition above -- so the
    // line compared an index codelength against a full one and reported a value
    // larger than the codelength the very next line announces (#837).
    Console::detail(1, "super: consolidated {} modules, index codelength {:g} {} {:g}", numTopModules(), oldIndexLength, Console::arrow(), superIndexCodelength);

    hierarchicalCodelength = workingHierarchicalCodelength;
    oldIndexLength = superIndexCodelength;

    ++numLevelsCreated;

    m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();

  } while (m_numNonTrivialTopModules > 1 && numLevelsCreated != superLevelLimit);

  // Restore the temporary transformation of flow to enter flow on super modules
  resetFlowOnModules();

  if (isLogVisible())
    progress.finish(fmt::format(FMT_STRING("{} {} codelength {}, {} top modules"), compressionSummary(prettyCompression), Console::arrow(), logText(hierarchicalCodelength), numTopModules()));
  Console::detail(1, "super-level: added {} levels, codelength {}", numLevelsCreated, logText(hierarchicalCodelength));

  // Calculate and store hierarchical codelengths
  m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
  checkInvariants(m_root, "the super-module search");

  return numLevelsCreated;
}

unsigned int InfomapBase::findHierarchicalSuperModulesFast(unsigned int superLevelLimit)
{
  if (superLevelLimit == 0)
    return 0;

  unsigned int numLevelsCreated = 0;
  double oldIndexLength = getIndexCodelength();
  double hierarchicalCodelength = getCodelength();
  double workingHierarchicalCodelength = hierarchicalCodelength;

  Log(1) << "\nFind hierarchical super modules iteratively...\n";
  Log(1) << "Fast super-level compression: " << std::setprecision(2) << std::flush;

  // Add index codebooks as long as the code gets shorter
  do {
    Log(1).print("Iteration {}, finding super modules fast to {}{}... \n", numLevelsCreated + 1, numTopModules(), haveModules() ? " modules" : " nodes");

    if (haveModules()) {
      setActiveNetworkFromChildrenOfRoot();
      transformNodeFlowToEnterFlow(m_root);
      initSuperNetwork();
    } else {
      setActiveNetworkFromLeafs();
    }

    initPartition();

    unsigned int numEffectiveLoops = optimizeActiveNetwork();

    double codelength = getCodelength();
    double indexCodelength = getIndexCodelength();
    unsigned int numSuperModules = numActiveModules();
    bool trivialSolution = numSuperModules == 1 || numSuperModules == activeNetwork().size();

    bool acceptSolution = !trivialSolution && codelength < oldIndexLength - minimumCodelengthImprovement;
    // Force at least one modular level!
    bool acceptByForce = !acceptSolution && !haveModules();
    if (acceptByForce)
      acceptSolution = true;

    workingHierarchicalCodelength += codelength - oldIndexLength;

    Log(1) << hideIf(!acceptSolution) << (hierarchicalCodelength < 1e-16 ? 0.0 : (hierarchicalCodelength - workingHierarchicalCodelength) / hierarchicalCodelength * 100) << "% " << std::flush;
    Console::note(1, "Found {} super modules in {} effective loops with hierarchical codelength {:g} + {:g} = {:g}{}", numActiveModules(), numEffectiveLoops, indexCodelength, workingHierarchicalCodelength - indexCodelength, workingHierarchicalCodelength, acceptSolution ? "" : ", discarding the solution.");
    Log(1) << std::flush;
    Log(1).print("{:g} -> {}\n", oldIndexLength, codelengthText());

    if (!acceptSolution) {
      restoreConsolidatedOptimizationPointIfNoImprovement(true);
      break;
    }

    // Consolidate the dynamic modules without replacing any existing ones.
    consolidateModules(false);

    hierarchicalCodelength = workingHierarchicalCodelength;
    oldIndexLength = indexCodelength;

    ++numLevelsCreated;

    m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();

  } while (m_numNonTrivialTopModules > 1 && numLevelsCreated != superLevelLimit);

  // Restore the temporary transformation of flow to enter flow on super modules
  resetFlowOnModules();

  Log(1).print("to codelength {} in {} top modules.\n", logText(hierarchicalCodelength), numTopModules());
  Log(1).print("Finding super modules done! Added {} levels with hierarchical codelength {} in {} top modules.\n", numLevelsCreated, logText(hierarchicalCodelength), numTopModules());

  // Calculate and store hierarchical codelengths
  m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
  checkInvariants(m_root, "the super-module search");

  return numLevelsCreated;
}

void InfomapBase::transformNodeFlowToEnterFlow(InfoNode& parent)
{
  double sumFlow = 0.0;
  for (auto& module : m_root) {
    module.data.flow = module.data.enterFlow;
    sumFlow += module.data.flow;
  }
  parent.data.flow = sumFlow;
}

void InfomapBase::resetFlowOnModules()
{
  // Reset flow on all modules
  for (auto& module : m_root.infomapTree()) {
    if (!module.isLeaf())
      module.data.flow = 0.0;
  }
  // Aggregate flow from leaf nodes up in the tree
  for (InfoNode* n : m_leafNodes) {
    double leafNodeFlow = n->data.flow;
    InfoNode* module = n->parent;
    do {
      module->data.flow += leafNodeFlow;
      module = module->parent;
    } while (module != nullptr);
  }
}

unsigned int InfomapBase::removeModules()
{
  // Flatten until every child of root is a leaf. This used to loop on numLevels(),
  // which then followed the firstChild chain only (what depthOfFirstLeaf does now), so
  // it under-counted a ragged multilevel tree and stopped early, leaving deeper module
  // subtrees behind. Loop on "any non-leaf child" instead so ragged trees (e.g. from
  // materialize-and-free) flatten completely. For the uniform trees produced elsewhere
  // this does the same number of passes as before.
  auto rootHasModuleChild = [this]() {
    for (auto& child : m_root)
      if (!child.isLeaf())
        return true;
    return false;
  };

  unsigned int numLevelsDeleted = 0;
  while (rootHasModuleChild()) {
    m_root.replaceChildrenWithGrandChildren();
    ++numLevelsDeleted;
  }
  if (numLevelsDeleted > 0) {
    Console::detail(2, "removed {} levels of modules", numLevelsDeleted);
  }
  return numLevelsDeleted;
}

unsigned int InfomapBase::removeSubModules(bool recalculateCodelengthOnTree)
{
  // Loop on "any top module still has a module child" for the reason removeModules
  // gives above: the old numLevels() followed the firstChild chain only, so on a ragged
  // tree it reported the leftmost branch's depth and this loop stopped while deeper
  // branches were still nested. What came out was neither the two-level tree the caller
  // asked for nor a codelength of it -- calcCodelengthOnTree below then scored a tree
  // that still had sub-modules in it (#898).
  auto anyModuleHasModuleChild = [this]() {
    for (auto& module : m_root)
      for (auto& child : module)
        if (!child.isLeaf())
          return true;
    return false;
  };

  unsigned int numLevelsDeleted = 0;
  while (anyModuleHasModuleChild()) {
    for (InfoNode& module : m_root)
      module.replaceChildrenWithGrandChildren();
    ++numLevelsDeleted;
  }
  if (numLevelsDeleted > 0) {
    Console::detail(2, "removed {} levels of sub-modules", numLevelsDeleted);
    if (recalculateCodelengthOnTree)
      calcCodelengthOnTree(root(), false);
  }
  return numLevelsDeleted;
}

// Sub-modules with fewer children than this are partitioned inline by the
// task that found them instead of as their own task, keeping the task count
// proportional to the work that can actually run in parallel.
constexpr unsigned int minChildDegreeForPartitionTask = 16;

namespace detail {
  // Per-module result of the recursive partitioning task graph. Children are
  // sized once before their tasks are spawned, so each task writes only its
  // own record through a stable address.
  struct PartitionTaskRecord {
    double indexCodelength = 0.0;
    double moduleCodelength = 0.0;
    double leafCodelength = 0.0;
    double queueFlow = 0.0; // flow of the sub-queue spawned from this module
    std::vector<PartitionTaskRecord> children;
    // An error from this module's task. It must not escape the OpenMP task, so it is
    // kept here and rethrown once the task graph has joined.
    std::exception_ptr error;
  };

  inline void rethrowFirstError(const std::vector<PartitionTaskRecord>& records)
  {
    for (const auto& record : records) {
      if (record.error)
        std::rethrow_exception(record.error);
      rethrowFirstError(record.children);
    }
  }
} // namespace detail

unsigned int InfomapBase::recursivePartition()
{
  double indexCodelength = getIndexCodelength();
  double hierarchicalCodelength = m_hierarchicalCodelength;

  std::vector<std::string> prettyCompression;
  auto progress = Console().progress("Recursive");
  progress.update("working…");

  PartitionQueue partitionQueue;
  std::string queueSource;
  if (fastHierarchicalSolution > 0) {
    queueLeafModules(partitionQueue);
    // partitionQueue.level, not a depth recomputed here (#1036): queueLeafModules already
    // recorded the depth of the deepest queued module. The old `numLevels() - 2` walked the
    // first-child chain, and its - 2 named the level above the modules it describes.
    queueSource = fmt::format(FMT_STRING("{} sub modules on level {}"), partitionQueue.size(), partitionQueue.level);
  } else {
    queueTopModules(partitionQueue);
    queueSource = fmt::format(FMT_STRING("{} top modules"), partitionQueue.size());
    double moduleCodelength = 0.0;
    for (auto& module : m_root)
      moduleCodelength += module.codelength;
    // The tree-level term, as calcCodelengthOnTree adds it: no node holds it, and
    // without it a tree with K != K_pref top modules was reported |K - K_pref| short.
    hierarchicalCodelength = indexCodelength + moduleCodelength + calcTreeCodelengthCost(numTopModules());
  }
  Console::detail(1, "recursive: from {}, codelength {:g} + {:g} = {}", queueSource, indexCodelength, hierarchicalCodelength - indexCodelength, logText(hierarchicalCodelength));

  double sumConsolidatedCodelength = hierarchicalCodelength - partitionQueue.moduleCodelength;

  const bool shouldMuteNestedMainRun = isMainInfomap() && !Log::isThreadMuted();
  bool isSilent = false;
  if (shouldMuteNestedMainRun) {
    isSilent = Log::isSilent();
  }

  // Run the whole recursion as a task graph: every module is one task that
  // spawns tasks for its accepted sub-modules, so threads flow from finished
  // branches into deeper levels instead of waiting at per-level barriers.
  // Each sub-Infomap re-seeds from the config seed, so per-module results are
  // independent of execution order. Per-module statistics are recorded and
  // aggregated afterwards in the same order as the former level-synchronous
  // queue, reproducing its codelengths and log output exactly.
  const unsigned int startLevel = partitionQueue.level;
  std::vector<detail::PartitionTaskRecord> rootRecords(partitionQueue.size());

  if (shouldMuteNestedMainRun)
    Log::setSilent(true);

  {
    // Spawn the largest modules first so the dominant subtrees start immediately
    std::vector<PartitionQueue::size_t> spawnOrder(partitionQueue.size());
    std::iota(spawnOrder.begin(), spawnOrder.end(), PartitionQueue::size_t { 0 });
    std::sort(spawnOrder.begin(), spawnOrder.end(), [&partitionQueue](PartitionQueue::size_t a, PartitionQueue::size_t b) {
      return partitionQueue[a]->data.flow > partitionQueue[b]->data.flow;
    });

#ifdef _OPENMP
#pragma omp parallel
#pragma omp single
#endif
    {
#ifdef _OPENMP
      recordTeamSize(static_cast<unsigned int>(omp_get_num_threads()));
#endif
      for (auto moduleIndex : spawnOrder) {
        // Stop spawning once cancelled; never throw inside the task region (#412).
        if (interruptRequested())
          break;
        InfoNode* module = partitionQueue[moduleIndex];
        detail::PartitionTaskRecord* record = &rootRecords[moduleIndex];
#ifdef _OPENMP
#pragma omp task firstprivate(module, record)
#endif
        partitionModuleRecursively(*module, startLevel, *record);
      }
#ifdef _OPENMP
#pragma omp taskwait
#endif
    }
  }

  if (shouldMuteNestedMainRun)
    Log::setSilent(isSilent);

  // Tasks have joined: throwing here is safe (outside any OpenMP block) and
  // aborts the recursion if a sub-run failed or a cancel was requested while tasks ran (#412).
  detail::rethrowFirstError(rootRecords);
  checkCancelled();

  // Aggregate the recorded statistics level by level, visiting the records in
  // the same order as the former level-synchronous queue concatenated them, so
  // all floating-point sums and printed values match it exactly.
  std::vector<const detail::PartitionTaskRecord*> levelRecords;
  levelRecords.reserve(rootRecords.size());
  for (auto& record : rootRecords)
    levelRecords.push_back(&record);

  unsigned int level = startLevel;
  double queueFlow = partitionQueue.flow;
  while (!levelRecords.empty()) {
    const auto levelNum = level;
    const auto levelFlowPct = queueFlow * 100;
    const auto levelModules = levelRecords.size();

    double sumIndexCodelength = 0.0;
    double sumModuleCodelengths = 0.0;
    double sumLeafCodelength = 0.0;
    std::vector<const detail::PartitionTaskRecord*> nextLevelRecords;
    double nextQueueFlow = 0.0;
    for (const auto* record : levelRecords) {
      sumIndexCodelength += record->indexCodelength;
      sumModuleCodelengths += record->moduleCodelength;
      sumLeafCodelength += record->leafCodelength;
      if (!record->children.empty()) {
        nextQueueFlow += record->queueFlow;
        for (const auto& child : record->children)
          nextLevelRecords.push_back(&child);
      }
    }

    double leftToImprove = sumModuleCodelengths;
    sumConsolidatedCodelength += sumIndexCodelength + sumLeafCodelength;
    double limitCodelength = sumConsolidatedCodelength + leftToImprove;

    const double recursiveCompression = hierarchicalCodelength < 1e-16 ? 0.0 : (hierarchicalCodelength - limitCodelength) / hierarchicalCodelength * 100;
    prettyCompression.push_back(logPercent(recursiveCompression));
    if (isLogVisible())
      progress.update(fmt::format(FMT_STRING("working… {} levels · codelength {}"), levelNum, logText(limitCodelength)));
    Console::detail(1, "level {}: {} modules ({:g}% flow) {} codelength {:.6g} + {:.6g} (+{:.6g} to improve) = {} bits", levelNum, levelModules, levelFlowPct, Console::arrow(), sumIndexCodelength, sumLeafCodelength, leftToImprove, logText(limitCodelength));

    hierarchicalCodelength = limitCodelength;

    levelRecords = std::move(nextLevelRecords);
    queueFlow = nextQueueFlow;
    ++level;
  }

  // Store resulting hierarchical codelength
  m_hierarchicalCodelength = hierarchicalCodelength;
  checkInvariants(m_root, "the recursive search");

  if (isLogVisible())
    progress.finish(fmt::format(FMT_STRING("{} {} {} levels, codelength {}"), compressionSummary(prettyCompression), Console::arrow(), level, logText(hierarchicalCodelength)));

  return level;
}

// Every level in the tree was accepted by one of two tests, and neither asks whether
// a module still earns its codebook once its children exist. findHierarchicalSuperModules
// accepts a super level as a whole -- its super modules stand or fall together -- and
// partitionModuleRecursively accepts a module's sub-partition against that module
// flat, which is sound but leaves the level it sits in unexamined. Nothing compares
// p -> m -> {c} with p -> {c, siblings}. On ninetriangles the super level saves 0.13 bits
// and is rightly kept, while dissolving any one of its three identical super modules
// saves 0.014 bits -- and only one may go, since after the first the other two stop
// paying (#1074). Hence best-first: the gains interact along sibling and ancestor
// chains, and creation order banks a sixth of the gain on science2001.
//
// Runs after the recursion has joined rather than inside its tasks: dissolving m does
// not change what the recursion finds below it, the task graph relies on per-module
// independence, and the depth-1 candidates come from the super-level build anyway.
unsigned int InfomapBase::dissolveUnprofitableModules()
{
  // Both biases charge tree-level costs -- |K - K_pref| on the number of top modules,
  // the depth bias per level created -- that a local gain cannot see. A depth
  // preference with zero strength is a no-op everywhere else and has to be one here.
  const bool depthBiasActive = preferredNumberOfLevels > 0 && preferredNumberOfLevelsStrength > 0.0;
  if (preferredNumberOfModules > 0 || depthBiasActive)
    return 0;

  // Lifting a module's children into its parent must not put leaves beside modules
  // there, so only a module of modules qualifies -- unless it is the parent's only
  // child, in which case the parent simply becomes a leaf module.
  auto isCandidate = [](const InfoNode& m) {
    return !m.isRoot() && !m.isLeaf() && (!m.firstChild->isLeaf() || m.parent->childDegree() == 1);
  };

  // The parent's term with m's children in m's place, priced by the objective on the
  // spliced tree so composed objectives are exact; m's own term disappears.
  auto dissolveGain = [this](InfoNode& m) {
    InfoNode& parent = *m.parent;
    const double before = parent.codelength + m.codelength;
    m.liftChildrenIntoParent();
    const double after = calcCodelength(parent);
    m.restoreLiftedChildren();
    return before - after;
  };

  // Pricing the parent reads all its children, which for the modules under a root with
  // very many of them is quadratic. Most of them do not pay to dissolve, and that shows
  // from the module's own children: the index codebook of the parent changes only by the
  // use of its codewords, whichever the objective is. The entropy correction, left out
  // here, adds to the cost of the codewords lifted. So this is never below the gain, save
  // for rounding.
  std::unordered_map<const InfoNode*, double> codewordUse;
  auto calcCodewordUse = [](const InfoNode& parent) {
    double use = parent.data.exitFlow;
    for (const auto& child : parent)
      use += child.data.enterFlow;
    return use;
  };
  auto upperBoundOfGain = [&](const InfoNode& m) {
    const InfoNode& parent = *m.parent;
    auto known = codewordUse.find(&parent);
    if (known == codewordUse.end())
      known = codewordUse.emplace(&parent, calcCodewordUse(parent)).first;
    const double useBefore = known->second;
    double useAfter = useBefore - m.data.enterFlow;
    double sumEnterLogEnter = 0.0;
    for (const auto& child : m) {
      useAfter += child.data.enterFlow;
      sumEnterLogEnter += infomath::plogp(child.data.enterFlow);
    }
    const double parentDelta = infomath::plogp(useAfter) - infomath::plogp(useBefore) + infomath::plogp(m.data.enterFlow) - sumEnterLogEnter;
    return m.codelength - parentDelta;
  };
  constexpr double roundingMargin = 1e-9;

  struct Candidate {
    double gain;
    unsigned int order; // ties go to the earlier offer, so the result is deterministic
    unsigned int version;
    InfoNode* node;
    bool operator<(const Candidate& other) const noexcept
    {
      return gain < other.gain || (gain == other.gain && order > other.order);
    }
  };
  std::priority_queue<Candidate> queue;
  // A node's live entry is the one carrying its current version; older entries are
  // skipped when popped. Erased once the node is destroyed, and nothing allocates an
  // InfoNode during the pass, so a dead pointer can never denote a live node.
  std::unordered_map<InfoNode*, unsigned int> versions;
  unsigned int nextOrder = 0;
  auto offer = [&](InfoNode& m) {
    const unsigned int version = ++versions[&m];
    if (!isCandidate(m))
      return;
    if (!m.firstChild->isLeaf() && upperBoundOfGain(m) < minimumCodelengthImprovement - roundingMargin) {
#if INFOMAP_CHECK_INVARIANTS
      const double skippedGain = dissolveGain(m);
      if (skippedGain > minimumCodelengthImprovement)
        throw std::logic_error("InfomapBase::dissolveUnprofitableModules(): the bound leaves out a module that pays to dissolve");
#endif
      return;
    }
    const double gain = dissolveGain(m);
    if (gain > minimumCodelengthImprovement)
      queue.push({ gain, nextOrder++, version, &m });
  };

  // Every module term current, root included: the gains read node.codelength.
  const double codelengthBefore = calcCodelengthOnTree(root(), true);
  std::vector<InfoNode*> modules;
  for (auto& node : m_root.infomapTree()) {
    if (!node.isLeaf() && !node.isRoot())
      modules.push_back(&node);
  }
  // Collected first: offer() splices the chain the tree iterator is walking.
  for (InfoNode* module : modules)
    offer(*module);

  unsigned int numDissolved = 0;
  while (!queue.empty()) {
    const Candidate top = queue.top();
    queue.pop();
    auto live = versions.find(top.node);
    if (live == versions.end() || live->second != top.version)
      continue;
    InfoNode& parent = *top.node->parent;
    top.node->liftChildrenIntoParent();
    top.node->destroyLifted();
    versions.erase(live);
    codewordUse.erase(top.node);
    codewordUse[&parent] = calcCodewordUse(parent);
    parent.codelength = calcCodelength(parent);
    ++numDissolved;

    // The parent's gain reads its new child set; its children's gains read its new term.
    offer(parent);
    std::vector<InfoNode*> children;
    for (auto& child : parent) {
      if (!child.isLeaf())
        children.push_back(&child);
    }
    for (InfoNode* child : children)
      offer(*child);
  }

  if (numDissolved > 0) {
    m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
    // A dissolved top module lifts its children to the top level (#1361).
    m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();
    Console::detail(1, "prune: dissolved {} modules, codelength {} {} {}", numDissolved, logText(codelengthBefore), Console::arrow(), logText(m_hierarchicalCodelength));
  }
  return numDissolved;
}

// The accept test of partitionModuleRecursively, run on a finished tree: does a
// module's sub-tree code better than the module as one leaf module? Flattening a
// module keeps its flow, enter and exit flow, so only its own term and the terms
// below it change, and the number of top modules stays, so --preferred-number-of-
// modules prices both trees alike. The dissolve pass cannot do this: it lifts one
// module of modules at a time, never a module of leaf modules into its parent.
unsigned int InfomapBase::flattenUnprofitableModules()
{
  // The depth bias keeps levels on purpose without pricing them in the codelength.
  const bool depthBiasActive = preferredNumberOfLevels > 0 && preferredNumberOfLevelsStrength > 0.0;
  if (depthBiasActive)
    return 0;

  // Every module term current: the sub-tree sums read node.codelength.
  const double codelengthBefore = calcCodelengthOnTree(root(), true);

  // Reverse pre-order puts every module after its descendants, so a module is judged
  // on its flattened children, and flattening it only destroys modules already visited.
  std::vector<InfoNode*> modules;
  for (auto& node : m_root.infomapTree()) {
    if (!node.isLeaf() && !node.isRoot())
      modules.push_back(&node);
  }

  unsigned int numFlattened = 0;
  std::vector<InfoNode*> below;
  for (auto moduleIt = modules.rbegin(); moduleIt != modules.rend(); ++moduleIt) {
    InfoNode& module = **moduleIt;
    if (module.isLeafModule())
      continue;

    double subTreeCodelength = 0.0;
    below.clear();
    for (auto& node : module.infomapTree()) {
      if (node.isLeaf())
        continue;
      subTreeCodelength += node.codelength;
      if (&node != &module)
        below.push_back(&node);
    }

    // Lift the deepest first and restore in the opposite order: each lift and its
    // restore then see the same chain.
    for (auto it = below.rbegin(); it != below.rend(); ++it)
      (*it)->liftChildrenIntoParent();
    const double flatCodelength = calcCodelength(module);

    if (flatCodelength < subTreeCodelength - minimumCodelengthImprovement) {
      for (InfoNode* node : below)
        node->destroyLifted();
      module.codelength = flatCodelength;
      ++numFlattened;
    } else {
      for (InfoNode* node : below)
        node->restoreLiftedChildren();
    }
  }

  if (numFlattened > 0) {
    m_hierarchicalCodelength = calcCodelengthOnTree(root(), true);
    m_numNonTrivialTopModules = calculateNumNonTrivialTopModules();
    Console::detail(1, "prune: flattened {} modules, codelength {} {} {}", numFlattened, logText(codelengthBefore), Console::arrow(), logText(m_hierarchicalCodelength));
  }
  return numFlattened;
}

void InfomapBase::queueTopModules(PartitionQueue& partitionQueue)
{
  // Add modules to partition queue
  unsigned int numNonTrivialModules = 0;
  partitionQueue.resize(numTopModules());
  double sumFlow = 0.0;
  double sumNonTrivialFlow = 0.0;
  double sumModuleCodelength = 0.0;
  unsigned int moduleIndex = 0;
  for (auto& module : m_root) {
    partitionQueue[moduleIndex] = &module;
    sumFlow += module.data.flow;
    sumModuleCodelength += module.codelength;
    if (module.childDegree() > 1) {
      ++numNonTrivialModules;
      sumNonTrivialFlow += module.data.flow;
    }
    ++moduleIndex;
  }
  partitionQueue.flow = sumFlow;
  partitionQueue.numNonTrivialModules = numNonTrivialModules;
  partitionQueue.nonTrivialFlow = sumNonTrivialFlow;
  partitionQueue.indexCodelength = getIndexCodelength();
  partitionQueue.moduleCodelength = sumModuleCodelength;
  partitionQueue.level = 1;
}

void InfomapBase::queueLeafModules(PartitionQueue& partitionQueue)
{
  unsigned int numLeafModules = 0;
  for (auto& node : m_root.infomapTree()) {
    if (node.isLeafModule())
      ++numLeafModules;
  }

  // Add modules to partition queue
  partitionQueue.resize(numLeafModules);
  unsigned int numNonTrivialModules = 0;
  double sumFlow = 0.0;
  double sumNonTrivialFlow = 0.0;
  double sumModuleCodelength = 0.0;
  unsigned int moduleIndex = 0;
  unsigned int maxDepth = 0;
  for (auto it = m_root.begin_tree(); !it.isEnd(); ++it) {
    if (it->isLeafModule()) {
      auto& module = *it;
      partitionQueue[moduleIndex] = it.current();
      sumFlow += module.data.flow;
      sumModuleCodelength += module.codelength;
      if (module.childDegree() > 1) {
        ++numNonTrivialModules;
        sumNonTrivialFlow += module.data.flow;
      }
      maxDepth = std::max(maxDepth, it.depth());
      ++moduleIndex;
    }
  }
  partitionQueue.flow = sumFlow;
  partitionQueue.numNonTrivialModules = numNonTrivialModules;
  partitionQueue.nonTrivialFlow = sumNonTrivialFlow;
  partitionQueue.indexCodelength = getIndexCodelength();
  partitionQueue.moduleCodelength = sumModuleCodelength;
  partitionQueue.level = maxDepth;
}

void InfomapBase::partitionModuleRecursively(InfoNode& module, unsigned int level, detail::PartitionTaskRecord& record) const noexcept
{
  // Runs as an OpenMP task, which no exception may leave: keep it on the record,
  // recursivePartition rethrows it once the task graph has joined.
  try {
    partitionModule(module, level, record);
  } catch (...) {
    record.error = std::current_exception();
  }
}

void InfomapBase::partitionModule(InfoNode& module, unsigned int level, detail::PartitionTaskRecord& record) const
{
  module.codelength = calcCodelength(module);
  // Delete former sub-structure if exists
  if (module.disposeInfomap())
    module.codelength = calcCodelength(module);

  // Inside an OpenMP task: bail without throwing; recursivePartition throws once
  // after the region (#412).
  if (interruptRequested()) {
    record.leafCodelength = module.codelength;
    return;
  }

  // If only trivial substructure is to be found, no need to create infomap instance to find sub-module structures.
  if (module.childDegree() <= 2) {
    module.codelength = calcCodelength(module);
    record.leafCodelength = module.codelength;
    return;
  }

  double oldModuleCodelength = module.codelength;

  faultinjection::inject(faultinjection::Site::RecursiveSubNetwork);
  auto& subInfomap = getSubInfomap(module)
                         .initNetwork(module);
  // Run two-level partition + find hierarchically super modules (skip recursion).
  // Contain an interrupt from the sub-run so it can't escape the enclosing
  // OpenMP task; free the sub-Infomap and bail (the flag stays set) (#412).
  try {
    subInfomap.setOnlySuperModules(true).run();
  } catch (const InterruptionError&) {
    module.disposeInfomap();
    module.codelength = oldModuleCodelength;
    record.leafCodelength = module.codelength;
    return;
  } catch (const std::exception&) {
    module.disposeInfomap();
    module.codelength = oldModuleCodelength;
    record.leafCodelength = module.codelength;
    record.error = std::current_exception();
    return;
  }

  double subCodelength = subInfomap.getHierarchicalCodelength();
  double subIndexCodelength = subInfomap.root().codelength;
  double subModuleCodelength = subCodelength - subIndexCodelength;
  InfoNode& subRoot = *module.getInfomapRoot();
  unsigned int numSubModules = subRoot.childDegree();
  bool trivialSubPartition = numSubModules == 1 || numSubModules == module.childDegree();
  // #308: bias the refinement accept test by the local recursion depth (level + 1).
  const double subPrefBias = twoLevel
      ? 0.0
      : prefLevelsBias(preferredNumberOfLevels, preferredNumberOfLevelsStrength, level + 1);
  bool improvedCodelength = subCodelength < oldModuleCodelength - minimumCodelengthImprovement + subPrefBias;

  if (trivialSubPartition || !improvedCodelength) {
    Console::detail(1, "disposing unaccepted sub Infomap instance");
    module.disposeInfomap();
    module.codelength = oldModuleCodelength;
    record.leafCodelength = module.codelength;
    return;
  }

  // Improvement
  PartitionQueue subQueue;
  subInfomap.queueTopModules(subQueue);
  record.moduleCodelength = subModuleCodelength;
  record.queueFlow = subQueue.flow;

  const auto numSubModulesQueued = subQueue.size();
  // Sized once before spawning so child records have stable addresses
  record.children.resize(numSubModulesQueued);

  // Materialize this sub-partition into real children of `module`, then dispose
  // the sub-Infomap so its working set (cloned active network + pools + maps) is
  // freed immediately instead of being held live until the whole recursion ends.
  // Top-down: `module`'s children are original main-tree leaves, so the new
  // sub-module nodes reparent originals (never clones-of-clones). NOTE: this does
  // NOT guarantee byte-identical output — recursing on original leaves sees a
  // different edge order than the lazy clone path, so the order-sensitive greedy
  // optimizer can settle on a different (quality-equivalent) optimum on deep
  // networks; output is byte-identical only where recursion stays shallow.
  // New module nodes are heap-allocated (NOT the instance pool): the
  // task graph runs this function concurrently and ObjectPool is per-instance,
  // not thread-safe; malloc is. They are few, and InfoNode teardown deletes
  // non-pool nodes via `delete`. Until they are attached they are owned here, and
  // everything that can throw runs before `module` lets go of its leaves, so a
  // failure leaves the tree as it was and frees what was built (#1252).
  std::vector<InfoNode*> materializedSubModules(numSubModulesQueued, nullptr);
  {
    std::vector<std::unique_ptr<InfoNode>> ownedSubModules;
    ownedSubModules.reserve(numSubModulesQueued);
    std::unordered_map<const InfoNode*, InfoNode*> cloneToMaterialized;
    cloneToMaterialized.reserve(numSubModulesQueued);
    for (unsigned int k = 0; k < numSubModulesQueued; ++k) {
      const InfoNode* cloneSubModule = subQueue[k];
      ownedSubModules.push_back(std::make_unique<InfoNode>(cloneSubModule->data));
      InfoNode* newSubModule = ownedSubModules.back().get();
      newSubModule->codelength = cloneSubModule->codelength;
      // So the materialized node is equivalent to the lazy sub-Infomap module node.
      copyModuleAggregates(*newSubModule, *cloneSubModule);
      cloneToMaterialized[cloneSubModule] = newSubModule;
      materializedSubModules[k] = newSubModule;
    }

    std::vector<InfoNode*> originalLeaves;
    originalLeaves.reserve(module.childDegree());
    for (auto& child : module)
      originalLeaves.push_back(&child);

    // The sub-Infomap clones `module`'s leaves 1:1 in the same order, so clone
    // leaf i corresponds to original leaf i. Assert that invariant explicitly:
    // an indexed loop with a size check fails fast with a clear error if future
    // subnetwork-generation changes ever break it, instead of walking the clone
    // iterator past end() (UB / SIGSEGV).
    const auto& cloneLeaves = subInfomap.leafNodes();
    if (cloneLeaves.size() != originalLeaves.size())
      throw std::logic_error("InfomapBase::partitionModuleRecursively(): sub-Infomap leaf count does not match the module's original leaves");
    std::vector<InfoNode*> leafParents(originalLeaves.size());
    for (std::size_t i = 0; i < originalLeaves.size(); ++i)
      leafParents[i] = cloneToMaterialized.at(cloneLeaves[i]->parent);

    faultinjection::inject(faultinjection::Site::RecursiveMaterialize);

    // Nothing below throws until the sub-Infomap is disposed.
    module.releaseChildren();
    for (std::size_t i = 0; i < originalLeaves.size(); ++i)
      leafParents[i]->addChild(originalLeaves[i]);
    for (auto& newSubModule : ownedSubModules)
      module.addChild(newSubModule.release());

    // module now plays the role the sub-Infomap root did under getInfomapRoot(),
    // but priced where it sits: the sub-Infomap root has no exit codeword, module
    // does, and the entropy correction charges a free parameter for it (#1176).
    module.disposeInfomap();
    module.codelength = calcCodelength(module);
  }
#if INFOMAP_CHECK_INVARIANTS
  // The sub-partition was kept on subCodelength, so the subtree now in its place must price
  // to it (#1279). Only the sub-module terms compare like with like. The index term moved from
  // the sub-Infomap root to module, which prices the same codewords except under the entropy
  // correction: the root has no exit codeword and module does (#1176). The rest of the
  // sub-Infomap's codelength is compared whole, so a tree-level term the parent tree does not
  // charge, such as a module-count preference leaking into the sub-search (#1292), fails here.
  // oldModuleCodelength is calcCodelength(module) by construction above.
  {
    double pricedSubModuleCodelength = 0.0;
    for (const InfoNode* subModule : materializedSubModules)
      pricedSubModuleCodelength += calcCodelength(*subModule);
    checkCodelength(subModuleCodelength, pricedSubModuleCodelength, "keeping a sub-partition");
  }
#endif
  record.indexCodelength = module.codelength;

  // Spawn the largest sub-modules first so the dominant subtrees start immediately.
  // Children recurse into the materialized real nodes (disjoint subtrees, no shared
  // sub-Infomap), so the task graph is unchanged and no taskwait is needed.
  std::vector<PartitionQueue::size_t> spawnOrder(numSubModulesQueued);
  std::iota(spawnOrder.begin(), spawnOrder.end(), PartitionQueue::size_t { 0 });
  std::sort(spawnOrder.begin(), spawnOrder.end(), [&materializedSubModules](PartitionQueue::size_t a, PartitionQueue::size_t b) {
    return materializedSubModules[a]->data.flow > materializedSubModules[b]->data.flow;
  });

  for (auto subModuleIndex : spawnOrder) {
    // Stop spawning once cancelled (in-flight children bail at their own check).
    if (interruptRequested())
      break;
    InfoNode* subModule = materializedSubModules[subModuleIndex];
    detail::PartitionTaskRecord* childRecord = &record.children[subModuleIndex];
    // Small subtrees run inline: spawning them as tasks costs more in task
    // scheduling and idle-thread stealing than their work is worth.
    // NOLINTNEXTLINE(bugprone-branch-clone) -- the branches differ by the task pragma
    if (subModule->childDegree() < minChildDegreeForPartitionTask) {
      partitionModuleRecursively(*subModule, level + 1, *childRecord);
    } else {
#ifdef _OPENMP
#pragma omp task firstprivate(subModule, childRecord)
#endif
      partitionModuleRecursively(*subModule, level + 1, *childRecord);
    }
  }
  // No taskwait needed: child tasks only write their own records, which outlive
  // them, and all tasks complete before the spawning parallel region ends.
}

// ===================================================
// Write output
// ===================================================

void InfomapBase::writeResult(int trial)
{
  writeOutputArtifacts(*this, m_network, OutputPhase::AfterPartition, trial);
}

unsigned int printPerLevelCodelength(const InfoNode& parent, std::ostream& out)
{
  std::vector<detail::PerLevelStat> perLevelStats;
  aggregatePerLevelCodelength(parent, perLevelStats);

  unsigned int numLevels = perLevelStats.size();

  std::vector<std::vector<std::string>> rows;
  rows.reserve(numLevels + 1);
  unsigned int sumNumModules = 0;
  unsigned int sumNumLeafNodes = 0;
  double sumAverageChildDegree = 0.0;
  double sumIndexLengths = 0.0;
  double sumLeafLengths = 0.0;
  double sumCodelengths = 0.0;
  for (unsigned int i = 0; i < numLevels; ++i) {
    double averageChildDegree = perLevelStats[i].numNodes();
    if (i > 0 && perLevelStats[i - 1].numModules > 0) {
      averageChildDegree = perLevelStats[i].numNodes() * 1.0 / perLevelStats[i - 1].numModules;
    }
    sumNumModules += perLevelStats[i].numModules;
    sumNumLeafNodes += perLevelStats[i].numLeafNodes;
    sumAverageChildDegree += averageChildDegree * perLevelStats[i].numNodes();
    sumIndexLengths += perLevelStats[i].indexLength;
    sumLeafLengths += perLevelStats[i].leafLength;
    sumCodelengths += perLevelStats[i].codelength();
    rows.push_back({
        fmt::to_string(i + 1),
        fmt::to_string(perLevelStats[i].numModules),
        fmt::to_string(perLevelStats[i].numLeafNodes),
        io::toPrecision(averageChildDegree, 2, true),
        Console::fixed(perLevelStats[i].indexLength),
        Console::fixed(perLevelStats[i].leafLength),
        Console::fixed(perLevelStats[i].codelength()),
    });
  }
  const unsigned int sumNumNodes = sumNumModules + sumNumLeafNodes;
  rows.push_back({
      "Total",
      fmt::to_string(sumNumModules),
      fmt::to_string(sumNumLeafNodes),
      sumNumNodes > 0 ? io::toPrecision(sumAverageChildDegree / sumNumNodes, 2, true) : "0",
      Console::fixed(sumIndexLengths),
      Console::fixed(sumLeafLengths),
      Console::fixed(sumCodelengths),
  });
  out << "\nLevels\n";
  out << "  Level  Modules  Leaves  Avg children  Module bits  Leaf bits  Total bits\n";
  for (const auto& row : rows) {
    out << "  " << std::setw(5) << row[0]
        << "  " << std::setw(7) << row[1]
        << "  " << std::setw(6) << row[2]
        << "  " << std::setw(12) << row[3]
        << "  " << std::setw(11) << row[4]
        << "  " << std::setw(9) << row[5]
        << "  " << std::setw(10) << row[6] << "\n";
  }
  return numLevels;
}

void aggregatePerLevelCodelength(const InfoNode& parent, std::vector<detail::PerLevelStat>& perLevelStat, unsigned int level)
{
  if (perLevelStat.size() < level + 1)
    perLevelStat.resize(level + 1);

  // Classify each child on its own rather than reading the first one and assuming the
  // rest match. A module with both kinds of child made this crash or lie depending on
  // which came first (#898): a leaf after a sub-module was recursed into, dereferencing
  // its null firstChild, while a leaf *before* one returned early and dropped every
  // remaining sub-module subtree from the report.
  unsigned int numLeafChildren = 0;
  unsigned int numModuleChildren = 0;
  for (const auto& child : parent) {
    if (child.isLeaf())
      ++numLeafChildren;
    else
      ++numModuleChildren;
  }

  if (numLeafChildren > 0) {
    perLevelStat[level].numLeafNodes += numLeafChildren;
    // The codelength of coding these leaves belongs to this level. Charged once even
    // when sub-modules sit alongside them, since it is the parent's own codelength.
    perLevelStat[level].leafLength += parent.codelength;
  }

  if (numModuleChildren == 0)
    return;

  perLevelStat[level].numModules += numModuleChildren;
  if (numLeafChildren == 0)
    perLevelStat[level].indexLength += parent.codelength;

  for (auto& module : parent) {
    if (module.isLeaf())
      continue;
    if (module.getInfomapRoot() != nullptr)
      aggregatePerLevelCodelength(*module.getInfomapRoot(), perLevelStat, level + 1);
    else
      aggregatePerLevelCodelength(module, perLevelStat, level + 1);
  }
}

void InfomapBase::initOptimizer(bool forceNoMemory)
{
  // The value-member root is never pool-freed (isRoot() guards every free path),
  // but it can allocate (e.g. the middle node in replaceChildrenWithOneNode), so
  // it needs this instance's pool. Idempotent: initOptimizer may run twice.
  m_root.m_pool = &m_nodePool;

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  // Config::adaptDefaults validates the constraints decidable from the flags alone
  // (teleportation, regularization, Markov time, --meta-data, an explicitly directed
  // flow model). Every input-derived constraint is validated here, because the input
  // type is not known at parse time: for memory and multilayer input this is the sole
  // check rather than a second line of defence, and it is also what catches meta-data
  // dimensions read from the file (#1004). initOptimizer() is the objective dispatch
  // point, so an embedder calling initNetwork directly is caught here too.
  //
  // The flow-model clause is narrower than it reads, and a directed edge list is not
  // what reaches it: *Arcs under an undirected flow model is parsed as undirected and
  // the model stays undirected. After parsing, flowModel is written by
  // configureNetworkMode() and by the two config setters setDirected()/setFlowModel().
  // configureNetworkMode() writes it only when the network was marked as directed input,
  // which happens solely in multilayer expansion; that normally throws on the clause
  // above instead, because expansion assigns state ids that differ from the physical
  // ids, and gets past it only when the expanded map is identity, leaving
  // haveMemoryInput() false so that neither setStateInput() nor setMultilayerInput()
  // runs (fixture intra_identity_states.net). The setters reach this guard because
  // adaptDefaults() runs while a Config is built from flags and never again: on a
  // constructed instance nothing re-validates, so setDirected(true) and
  // setFlowModel(directed) land here rather than at parse time. So does an embedder
  // assigning flowModel on a Config directly, which leaves flowModelIsSet false and is
  // invisible to adaptDefaults even in the Config-then-adaptDefaults order. All four
  // routes are pinned in test_lossy.cpp.
  if (lossy) {
    if (haveMetaData() || haveMemory() || isMultilayerNetwork())
      throw std::runtime_error("--lossy does not support memory, multilayer or meta-data input");
    // undirdir has an undirected steady state but a directed coding, which the lossy
    // objective does not price, and the flag check rejects it too (#1354).
    if (!isUndirectedClustering())
      throw std::runtime_error("--lossy requires undirected flow");
  }
#endif
  if (haveMetaData()) {
    m_optimizer = std::make_unique<InfomapOptimizer<MetaMapEquation>>();
  } else if (haveMemory() && !forceNoMemory) {
#if INFOMAP_FEATURE_REGULARIZED_MULTILAYER
    if (isRegularizedMultilayerFlow()) {
      m_optimizer = std::make_unique<InfomapOptimizer<RegularizedMultilayerMapEquation>>();
    } else {
      m_optimizer = std::make_unique<InfomapOptimizer<MemMapEquation>>();
    }
#else
    m_optimizer = std::make_unique<InfomapOptimizer<MemMapEquation>>();
#endif
  } else {
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
    if (lossy) {
      m_optimizer = std::make_unique<InfomapOptimizer<LossyMapEquation>>();
    } else {
      m_optimizer = std::make_unique<InfomapOptimizer<BiasedMapEquation>>();
    }
#else
    m_optimizer = std::make_unique<InfomapOptimizer<BiasedMapEquation>>();
#endif
  }
  m_optimizer->init(this);
}

} // namespace infomap
