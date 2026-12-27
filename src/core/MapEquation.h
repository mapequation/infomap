/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MAPEQUATION_H_
#define MAPEQUATION_H_

#include "../utils/infomath.h"
#include "../utils/convert.h"
#include "../io/Config.h"
#include "../utils/Log.h"
#include "../utils/VectorMap.h"
#include "InfoNode.h"
#include "FlowData.h"
#include <type_traits>
#include <vector>
#include <map>
#include <ostream>
#include <algorithm>
#include <limits>

namespace infomap {

class InfoNode;

// One module entry of a physical node's flat module map, kept sorted by
// module id. The sort order is load-bearing: iteration order determines
// floating-point summation order in the codelength terms.
struct ModuleMemNodes {
  ModuleMemNodes(unsigned int module, unsigned int numMemNodes, double sumFlow)
      : module(module), numMemNodes(numMemNodes), sumFlow(sumFlow), flowLogFlow(infomath::plogp(sumFlow)) {}

  void addFlow(double flow)
  {
    sumFlow += flow;
    flowLogFlow = infomath::plogp(sumFlow);
  }

  unsigned int module;
  unsigned int numMemNodes; // use counter to check for zero to avoid round-off errors in sumFlow
  double sumFlow;
  double flowLogFlow; // plogp(sumFlow), read once for every visit to a state node of this physical node
};

// The terms of the map equation that belong to one module: plogp of its enter flow, of its
// exit flow, and of its exit flow plus flow. Without a direction the enter and exit flow are
// the same number, which the comparison below turns into one logarithm less.
struct ModuleTerms {
  double enterLogEnter = 0.0;
  double exitLogExit = 0.0;
  double flowLogFlow = 0.0;

  ModuleTerms() = default;
  ModuleTerms(double enterFlow, double exitFlow, double exitPlusFlow)
      : enterLogEnter(infomath::plogp(enterFlow)),
        exitLogExit(exitFlow == enterFlow ? enterLogEnter : infomath::plogp(exitFlow)),
        flowLogFlow(infomath::plogp(exitPlusFlow)) {}
};

// The flow of a module in the search, with its terms kept beside it: the search reads them
// for every candidate module of every node it visits but changes them only when a node moves.
struct ModuleFlowData : FlowData {
  ModuleTerms terms;

  ModuleFlowData() = default;
  explicit ModuleFlowData(const FlowData& data) : FlowData(data) { updateTerms(); }

  void updateTerms() { terms = ModuleTerms(enterFlow, exitFlow, exitFlow + flow); }
};

// The old module's share of a move delta. For a fixed node visit the old module and the
// node's own flow are the same for every candidate module, so hoistOldSide() computes
// this once per node and getDeltaCodelengthOnMovingNodeHoisted() reads it per candidate.
struct OldSideTerms {
  double deltaEnterExitOld; // oldModuleDelta.deltaEnter + deltaExit (with teleportation folded in)
  double curEnter, curExit, curFlow; // current.data, cached to keep the hoisted delta self-contained
  // The change in the old module's terms when the node leaves it
  double deltaEnterLogEnter, deltaExitLogExit, deltaFlowLogFlow;
  // For an objective with more terms: what they are for the old module without the node, and
  // the least that they add to the change of the codelength, whichever module the node moves to
  double ownTerm = 0.0;
  double leastOwnDelta = 0.0;
};

/**
 * Base implementation of the map equation, shared by the concrete objectives
 * (BiasedMapEquation, MemMapEquation, MetaMapEquation, RegularizedMultilayerMapEquation).
 *
 * Dispatch is static, not dynamic: each objective is used as the concrete
 * `Objective` type parameter of InfomapOptimizer<Objective> and stored by value,
 * so no call here goes through a base pointer/reference. Subclasses inherit
 * privately and re-expose or redefine members by name; the methods below are
 * therefore deliberately non-virtual (a redefinition in a subclass hides the
 * base version). Internal cross-calls are qualified with `ME::` so they always
 * bind to this base implementation regardless of the most-derived type.
 */

inline std::vector<ModuleMemNodes>::iterator findModuleMemNodes(std::vector<ModuleMemNodes>& moduleToMemNodes, unsigned int module)
{
  return std::lower_bound(moduleToMemNodes.begin(), moduleToMemNodes.end(), module, [](const ModuleMemNodes& memNodes, unsigned int target) { return memNodes.module < target; });
}

template <typename FlowDataType = ModuleFlowData, typename DeltaFlowDataType = DeltaFlow>
class MapEquation {
  using ME = MapEquation<FlowDataType, DeltaFlowDataType>;

public:
  MapEquation() = default;

  MapEquation(const MapEquation& other) = default;

  MapEquation& operator=(const MapEquation& other) = default;

  MapEquation(MapEquation&& other) noexcept = default;

  MapEquation& operator=(MapEquation&& other) noexcept = default;

  ~MapEquation() = default;

  // ===================================================
  // Getters
  // ===================================================

  double getIndexCodelength() const { return indexCodelength; }

  double getModuleCodelength() const { return moduleCodelength; }

  double getCodelength() const { return codelength; }

  // ===================================================
  // IO
  // ===================================================

  std::ostream& print(std::ostream& out) const
  {
    return out << indexCodelength << " + " << moduleCodelength << " = " << io::toPrecision(codelength);
  }

  // ===================================================
  // Init
  // ===================================================

  void init(const Config& config)
  {
    Log(3) << "MapEquation::init()...\n";
    recordedTeleportation = config.recordedTeleportation;
  }

  // Whether moves count teleportation, which a search for super modules leaves out
  bool countsTeleportation() const { return recordedTeleportation; }

  void initNetwork(InfoNode& root)
  {
    Log(3) << "MapEquation::initNetwork()...\n";

    nodeFlow_log_nodeFlow = 0.0;
    for (InfoNode& node : root) {
      nodeFlow_log_nodeFlow += infomath::plogp(node.data.flow);
    }
    ME::initSubNetwork(root);
  }

  void initSuperNetwork(InfoNode& root)
  {
    Log(3) << "MapEquation::initSuperNetwork()...\n";

    nodeFlow_log_nodeFlow = 0.0;
    for (InfoNode& node : root) {
      nodeFlow_log_nodeFlow += infomath::plogp(node.data.enterFlow);
    }
  }

  void initSubNetwork(InfoNode& root)
  {
    exitNetworkFlow = root.data.exitFlow;
    exitNetworkFlow_log_exitNetworkFlow = infomath::plogp(exitNetworkFlow);
  }

  void initPartition(std::vector<InfoNode*>& nodes, std::vector<FlowDataType>& moduleFlowData) { ME::calculateCodelength(nodes, moduleFlowData); }

  // Whether the objective can start from modules that hold more than one node each, with
  // initPartition(nodes, moduleFlowData, numModules). An objective that keeps more per module
  // has to set that up too, or leave it to moving the nodes there one at a time.
  using StartsFromModules = std::false_type;

  // ===================================================
  // Codelength
  // ===================================================

  // A codelength term owned by the partition as a whole rather than by any one
  // node's codebook, added once by calcCodelengthOnTree instead of being carried
  // by the per-node sum. Zero here: only the biased objective has one, and a
  // single global scalar has no per-node share to hand back from calcCodelength
  // (#1021).
  double calcTreeCodelengthCost(unsigned int /*numTopModules*/) const { return 0.0; }

  double calcCodelength(const InfoNode& parent) const
  {
    return parent.isLeafModule() ? ME::calcCodelengthOnModuleOfLeafNodes(parent) : ME::calcCodelengthOnModuleOfModules(parent);
  }

  // Ask for the memory that addMemoryContributions() reads for a node, in three steps, as each
  // one needs the last
  void prefetchMemoryContributions(const InfoNode& /*node*/, unsigned int /*step*/) const {}

  void addMemoryContributions(InfoNode& /*current*/, DeltaFlowDataType& /*oldModuleDelta*/, DeltaFlowDataType& /*newModuleDelta*/) {}

  void addMemoryContributions(InfoNode& /*current*/, DeltaFlowDataType& /*oldModuleDelta*/, VectorMap<DeltaFlowDataType>& /*moduleDeltaFlow*/) {}

  void addTeleportationFlow(InfoNode& current, const std::vector<FlowDataType>& moduleFlowData, DeltaFlowDataType& oldModuleDelta, DeltaFlowDataType& newModuleDelta);

  void addTeleportationFlow(InfoNode& current, const std::vector<FlowDataType>& moduleFlowData, VectorMap<DeltaFlowDataType>& moduleDeltaFlow);

  double getDeltaCodelengthOnMovingNode(InfoNode& current,
                                        DeltaFlowDataType& oldModuleDelta,
                                        DeltaFlowDataType& newModuleDelta,
                                        std::vector<FlowDataType>& moduleFlowData,
                                        std::vector<unsigned int>& /*moduleMembers*/);

  // Precompute the old-module (per-node-constant) plogp terms of the move delta.
  // Called once per node visit by the optimize move loop; the result feeds every
  // candidate through getDeltaCodelengthOnMovingNodeHoisted().
  OldSideTerms hoistOldSide(InfoNode& current,
                            DeltaFlowDataType& oldModuleDelta,
                            std::vector<FlowDataType>& moduleFlowData);

  double getDeltaCodelengthOnMovingNodeHoisted(InfoNode& current,
                                               DeltaFlowDataType& oldModuleDelta,
                                               const OldSideTerms& oldSide,
                                               DeltaFlowDataType& newModuleDelta,
                                               std::vector<FlowDataType>& moduleFlowData,
                                               std::vector<unsigned int>& /*moduleMembers*/);

  // Whether lowerBoundOfDeltaCodelength() holds. An objective with more terms than these has to
  // bound them too, or say no.
  bool boundsDeltaCodelength() const { return true; }

  // At most getDeltaCodelengthOnMovingNodeHoisted(), save for rounding, without a logarithm
  double lowerBoundOfDeltaCodelength(const DeltaFlowDataType& oldModuleDelta, const OldSideTerms& oldSide, const DeltaFlowDataType& newModuleDelta, const std::vector<FlowDataType>& moduleFlowData, std::vector<unsigned int>& moduleMembers) const;

  // lowerBoundOfDeltaCodelength() of the moves to deltas[order[k]], for k < count. The one of
  // the old module has no meaning. Writes in pairs, so bounds needs room for one more if count
  // is odd.
  void lowerBoundsOfDeltaCodelength(const DeltaFlowDataType& oldModuleDelta, const OldSideTerms& oldSide, const DeltaFlowDataType* deltas, const unsigned int* order, unsigned int count, const std::vector<FlowDataType>& moduleFlowData, std::vector<unsigned int>& moduleMembers, double* bounds) const;

  // ===================================================
  // Consolidation
  // ===================================================

  void updateCodelengthOnMovingNode(InfoNode& current,
                                    DeltaFlowDataType& oldModuleDelta,
                                    DeltaFlowDataType& newModuleDelta,
                                    std::vector<FlowDataType>& moduleFlowData,
                                    std::vector<unsigned int>& /*moduleMembers*/);

  // ===================================================
  // Debug
  // ===================================================

  void printDebug() const
  {
    Log().print("(enterFlow_log_enterFlow: {:g}, enter_log_enter: {:g}, exitNetworkFlow_log_exitNetworkFlow: {:g}) ",
                enterFlow_log_enterFlow,
                enter_log_enter,
                exitNetworkFlow_log_exitNetworkFlow);
  }

protected:
  // ===================================================
  // Protected member functions
  // ===================================================

  double calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const;

  double calcCodelengthOnModuleOfModules(const InfoNode& parent) const;

  void calculateCodelength(std::vector<InfoNode*>& nodes, std::vector<FlowDataType>& moduleFlowData)
  {
    ME::calculateCodelengthTerms(nodes, moduleFlowData);
    ME::calculateCodelengthFromCodelengthTerms();
  }

  void calculateCodelengthTerms(std::vector<InfoNode*>& nodes, std::vector<FlowDataType>& moduleFlowData);

  // The terms for modules that hold more than one node each
  void calculateCodelengthTerms(const std::vector<FlowDataType>& moduleFlowData)
  {
    enter_log_enter = 0.0;
    flow_log_flow = 0.0;
    exit_log_exit = 0.0;
    enterFlow = exitNetworkFlow;
    for (const auto& module : moduleFlowData) {
      flow_log_flow += module.terms.flowLogFlow;
      enter_log_enter += module.terms.enterLogEnter;
      exit_log_exit += module.terms.exitLogExit;
      enterFlow += module.enterFlow;
    }
    enterFlow_log_enterFlow = infomath::plogp(enterFlow);
  }

  void calculateCodelengthFromCodelengthTerms()
  {
    indexCodelength = clampedIndexCodelength(enterFlow_log_enterFlow - enter_log_enter - exitNetworkFlow_log_exitNetworkFlow);
    moduleCodelength = -exit_log_exit + flow_log_flow - nodeFlow_log_nodeFlow;
    codelength = indexCodelength + moduleCodelength;
  }

  // The index codelength is an entropy, sum_i q_i log(q / q_i), so it is never
  // negative. When no flow crosses the modules, the running enter-flow sum keeps
  // a rounding residue (~1e-17) that every module's own enter flow has shed, and
  // plogp of it reads as about -1.5e-15 bits (#1416).
  static double clampedIndexCodelength(double value) { return std::max(0.0, value); }

public:
  // ===================================================
  // Public member variables
  // ===================================================

  double codelength = 0.0;
  double indexCodelength = 0.0;
  double moduleCodelength = 0.0;

protected:
  // ===================================================
  // Protected member variables
  // ===================================================

  // The one option the terms depend on. An optimizer holds two objectives and copies one to
  // the other at each merge level, so a whole Config here is copied far more than it is read.
  bool recordedTeleportation = false;

  double nodeFlow_log_nodeFlow = 0.0; // constant while the leaf network is the same
  double flow_log_flow = 0.0; // node.(flow + exitFlow)
  double exit_log_exit = 0.0;
  double enter_log_enter = 0.0;
  double enterFlow = 0.0;
  double enterFlow_log_enterFlow = 0.0;

  // For hierarchical
  double exitNetworkFlow = 0.0;
  double exitNetworkFlow_log_exitNetworkFlow = 0.0;
};

/**
 * Add teleportation flow for predefined move
 */
template <typename FlowDataType, typename DeltaFlowDataType>
void MapEquation<FlowDataType, DeltaFlowDataType>::addTeleportationFlow(InfoNode& current, const std::vector<FlowDataType>& moduleFlowData, DeltaFlowDataType& oldModuleDelta, DeltaFlowDataType& newModuleDelta)
{
  if (!recordedTeleportation)
    return;

  auto& oldModuleFlowData = moduleFlowData[oldModuleDelta.module];
  double deltaEnterOld = (oldModuleFlowData.teleportFlow - current.data.teleportFlow) * current.data.teleportWeight;
  double deltaExitOld = current.data.teleportFlow * (oldModuleFlowData.teleportWeight - current.data.teleportWeight);
  oldModuleDelta.deltaEnter += deltaEnterOld;
  oldModuleDelta.deltaExit += deltaExitOld;

  auto& newModuleFlowData = moduleFlowData[newModuleDelta.module];
  double deltaEnterNew = current.data.teleportFlow * newModuleFlowData.teleportWeight;
  double deltaExitNew = newModuleFlowData.teleportFlow * current.data.teleportWeight;
  newModuleDelta.deltaEnter += deltaEnterNew;
  newModuleDelta.deltaExit += deltaExitNew;
}

template <typename FlowDataType, typename DeltaFlowDataType>
void MapEquation<FlowDataType, DeltaFlowDataType>::addTeleportationFlow(InfoNode& current, const std::vector<FlowDataType>& moduleFlowData, VectorMap<DeltaFlowDataType>& moduleDeltaFlow)
{
  if (!recordedTeleportation)
    return;

  auto* moduleDeltaEnterExit = moduleDeltaFlow.values();

  for (unsigned int j = 0; j < moduleDeltaFlow.size(); ++j) {
    auto& deltaEnterExit = moduleDeltaEnterExit[j];
    auto moduleIndex = deltaEnterExit.module;

    if (moduleIndex == current.index) {
      auto& oldModuleFlowData = moduleFlowData[moduleIndex];
      double deltaEnterOld = (oldModuleFlowData.teleportFlow - current.data.teleportFlow) * current.data.teleportWeight;
      double deltaExitOld = current.data.teleportFlow * (oldModuleFlowData.teleportWeight - current.data.teleportWeight);
      moduleDeltaFlow.add(moduleIndex, DeltaFlowDataType(moduleIndex, deltaExitOld, deltaEnterOld));
    } else {
      auto& newModuleFlowData = moduleFlowData[moduleIndex];
      double deltaEnterNew = newModuleFlowData.teleportFlow * current.data.teleportWeight;
      double deltaExitNew = current.data.teleportFlow * newModuleFlowData.teleportWeight;
      moduleDeltaFlow.add(moduleIndex, DeltaFlowDataType(moduleIndex, deltaExitNew, deltaEnterNew));
    }
  }
}

template <typename FlowDataType, typename DeltaFlowDataType>
INFOMAP_HOT double MapEquation<FlowDataType, DeltaFlowDataType>::getDeltaCodelengthOnMovingNode(InfoNode& current, DeltaFlowDataType& oldModuleDelta, DeltaFlowDataType& newModuleDelta, std::vector<FlowDataType>& moduleFlowData, std::vector<unsigned int>& moduleMembers)
{
  const OldSideTerms oldSide = ME::hoistOldSide(current, oldModuleDelta, moduleFlowData);
  return ME::getDeltaCodelengthOnMovingNodeHoisted(current, oldModuleDelta, oldSide, newModuleDelta, moduleFlowData, moduleMembers);
}

template <typename FlowDataType, typename DeltaFlowDataType>
INFOMAP_HOT OldSideTerms MapEquation<FlowDataType, DeltaFlowDataType>::hoistOldSide(InfoNode& current, DeltaFlowDataType& oldModuleDelta, std::vector<FlowDataType>& moduleFlowData)
{
  const double deltaEnterExitOldModule = oldModuleDelta.deltaEnter + oldModuleDelta.deltaExit;
  const FlowDataType& oldModule = moduleFlowData[oldModuleDelta.module];
  const FlowData& node = current.data;

  // The old module without the node
  const ModuleTerms after(oldModule.enterFlow - node.enterFlow + deltaEnterExitOldModule,
                          oldModule.exitFlow - node.exitFlow + deltaEnterExitOldModule,
                          oldModule.exitFlow + oldModule.flow - node.exitFlow - node.flow + deltaEnterExitOldModule);

  return OldSideTerms { deltaEnterExitOldModule, node.enterFlow, node.exitFlow, node.flow, after.enterLogEnter - oldModule.terms.enterLogEnter, after.exitLogExit - oldModule.terms.exitLogExit, after.flowLogFlow - oldModule.terms.flowLogFlow, 0.0, 0.0 };
}

template <typename FlowDataType, typename DeltaFlowDataType>
INFOMAP_HOT double MapEquation<FlowDataType, DeltaFlowDataType>::getDeltaCodelengthOnMovingNodeHoisted(InfoNode& /*current*/, DeltaFlowDataType& /*oldModuleDelta*/, const OldSideTerms& oldSide, DeltaFlowDataType& newModuleDelta, std::vector<FlowDataType>& moduleFlowData, std::vector<unsigned int>&)
{
  const double deltaEnterExitNewModule = newModuleDelta.deltaEnter + newModuleDelta.deltaExit;
  const FlowDataType& newModule = moduleFlowData[newModuleDelta.module];

  // The total enter flow after the move, and the new module with the node
  const double enterFlowAfter = enterFlow + oldSide.deltaEnterExitOld - deltaEnterExitNewModule;
  const double newEnter = newModule.enterFlow + oldSide.curEnter - deltaEnterExitNewModule;
  const double newExit = newModule.exitFlow + oldSide.curExit - deltaEnterExitNewModule;
  const double newExitPlusFlow = newModule.exitFlow + newModule.flow + oldSide.curExit + oldSide.curFlow - deltaEnterExitNewModule;
#if defined(INFOMAP_AVX2_LOG) || defined(INFOMAP_NEON_LOG)
  const double args[4] = { enterFlowAfter, newEnter, newExit, newExitPlusFlow };
  double pl[4];
  infomath::plogp_batch(args, pl, 4);
  const double enterFlowAfter_log_enterFlowAfter = pl[0];
  ModuleTerms after;
  after.enterLogEnter = pl[1];
  after.exitLogExit = pl[2];
  after.flowLogFlow = pl[3];
#else
  const double enterFlowAfter_log_enterFlowAfter = infomath::plogp(enterFlowAfter);
  const ModuleTerms after(newEnter, newExit, newExitPlusFlow);
#endif

  const double deltaEnter = enterFlowAfter_log_enterFlowAfter - enterFlow_log_enterFlow;
  const double deltaEnterLogEnter = oldSide.deltaEnterLogEnter + (after.enterLogEnter - newModule.terms.enterLogEnter);
  const double deltaExitLogExit = oldSide.deltaExitLogExit + (after.exitLogExit - newModule.terms.exitLogExit);
  const double deltaFlowLogFlow = oldSide.deltaFlowLogFlow + (after.flowLogFlow - newModule.terms.flowLogFlow);

  return deltaEnter - deltaEnterLogEnter - deltaExitLogExit + deltaFlowLogFlow;
}

template <typename FlowDataType, typename DeltaFlowDataType>
INFOMAP_HOT inline double MapEquation<FlowDataType, DeltaFlowDataType>::lowerBoundOfDeltaCodelength(const DeltaFlowDataType& /*oldModuleDelta*/, const OldSideTerms& oldSide, const DeltaFlowDataType& newModuleDelta, const std::vector<FlowDataType>& moduleFlowData, std::vector<unsigned int>& /*moduleMembers*/) const
{
  const double deltaEnterExitNewModule = newModuleDelta.deltaEnter + newModuleDelta.deltaExit;
  const FlowDataType& newModule = moduleFlowData[newModuleDelta.module];
  // The bounds divide by the flows, and do not hold for a flow that a move takes below zero, as
  // rounding can if the flow is about zero. Such a module, or an empty one, is priced exactly.
  constexpr double smallestFlow = 1e-12;
  if (!(newModule.enterFlow > smallestFlow && newModule.exitFlow > smallestFlow && enterFlow > smallestFlow))
    return -std::numeric_limits<double>::infinity();

  const double enterGrowth = oldSide.curEnter - deltaEnterExitNewModule;
  const double exitGrowth = oldSide.curExit - deltaEnterExitNewModule;
  const double deltaEnter = infomath::plogpGrowthLowerBound(enterFlow, enterFlow_log_enterFlow, oldSide.deltaEnterExitOld - deltaEnterExitNewModule);
  const double deltaEnterLogEnter = infomath::plogpGrowthUpperBound(newModule.enterFlow, newModule.terms.enterLogEnter, enterGrowth);
  const double deltaExitLogExit = newModule.enterFlow == newModule.exitFlow && enterGrowth == exitGrowth
      ? deltaEnterLogEnter
      : infomath::plogpGrowthUpperBound(newModule.exitFlow, newModule.terms.exitLogExit, exitGrowth);
  const double deltaFlowLogFlow = infomath::plogpGrowthLowerBound(newModule.exitFlow + newModule.flow, newModule.terms.flowLogFlow, exitGrowth + oldSide.curFlow);

  return deltaEnter - (oldSide.deltaEnterLogEnter + deltaEnterLogEnter) - (oldSide.deltaExitLogExit + deltaExitLogExit) + (oldSide.deltaFlowLogFlow + deltaFlowLogFlow) + oldSide.leastOwnDelta;
}

template <typename FlowDataType, typename DeltaFlowDataType>
INFOMAP_HOT inline void MapEquation<FlowDataType, DeltaFlowDataType>::lowerBoundsOfDeltaCodelength(const DeltaFlowDataType& /*oldModuleDelta*/, const OldSideTerms& oldSide, const DeltaFlowDataType* deltas, const unsigned int* order, unsigned int count, const std::vector<FlowDataType>& moduleFlowData, std::vector<unsigned int>& /*moduleMembers*/, double* bounds) const
{
  using Pair = infomath::DoublePair;
  constexpr double infinity = std::numeric_limits<double>::infinity();
  // As in lowerBoundOfDeltaCodelength()
  constexpr double smallestFlow = 1e-12;
  if (!(enterFlow > smallestFlow)) {
    std::fill_n(bounds, count, -infinity);
    return;
  }

  // Read once, as for all the compiler knows a write to bounds changes the originals
  const Pair totalEnter { enterFlow, enterFlow };
  const Pair totalEnterLogEnter { enterFlow_log_enterFlow, enterFlow_log_enterFlow };
  const Pair curEnter { oldSide.curEnter, oldSide.curEnter };
  const Pair curExit { oldSide.curExit, oldSide.curExit };
  const Pair curFlow { oldSide.curFlow, oldSide.curFlow };
  const Pair deltaEnterExitOld { oldSide.deltaEnterExitOld, oldSide.deltaEnterExitOld };
  const double oldTerm = oldSide.deltaFlowLogFlow - oldSide.deltaEnterLogEnter - oldSide.deltaExitLogExit + oldSide.leastOwnDelta;
  const Pair oldTerms { oldTerm, oldTerm };

  for (unsigned int k = 0; k < count; k += 2) {
    // The last of an odd number is paired with itself
    const DeltaFlowDataType& move1 = deltas[order[k]];
    const DeltaFlowDataType& move2 = deltas[order[k + 1 < count ? k + 1 : k]];
    const FlowDataType& module1 = moduleFlowData[move1.module];
    const FlowDataType& module2 = moduleFlowData[move2.module];

    const Pair delta = Pair { move1.deltaEnter, move2.deltaEnter } + Pair { move1.deltaExit, move2.deltaExit };
    const Pair enter { module1.enterFlow, module2.enterFlow };
    const Pair exit { module1.exitFlow, module2.exitFlow };
    const Pair flow { module1.flow, module2.flow };
    const Pair enterLogEnter { module1.terms.enterLogEnter, module2.terms.enterLogEnter };
    const Pair exitLogExit { module1.terms.exitLogExit, module2.terms.exitLogExit };
    const Pair flowLogFlow { module1.terms.flowLogFlow, module2.terms.flowLogFlow };
    const Pair exitGrowth = curExit - delta;
    const Pair bound = infomath::plogpGrowthLowerBound<Pair>(totalEnter, totalEnterLogEnter, deltaEnterExitOld - delta)
        - infomath::plogpGrowthUpperBound<Pair>(enter, enterLogEnter, curEnter - delta)
        - infomath::plogpGrowthUpperBound<Pair>(exit, exitLogExit, exitGrowth)
        + infomath::plogpGrowthLowerBound<Pair>(exit + flow, flowLogFlow, exitGrowth + curFlow)
        + oldTerms;
    bounds[k] = module1.enterFlow > smallestFlow && module1.exitFlow > smallestFlow ? bound[0] : -infinity;
    bounds[k + 1] = module2.enterFlow > smallestFlow && module2.exitFlow > smallestFlow ? bound[1] : -infinity;
  }
}

template <typename FlowDataType, typename DeltaFlowDataType>
void MapEquation<FlowDataType, DeltaFlowDataType>::updateCodelengthOnMovingNode(InfoNode& current, DeltaFlowDataType& oldModuleDelta, DeltaFlowDataType& newModuleDelta, std::vector<FlowDataType>& moduleFlowData, std::vector<unsigned int>&)
{
  using infomath::plogp;
  const double deltaEnterExitOldModule = oldModuleDelta.deltaEnter + oldModuleDelta.deltaExit;
  const double deltaEnterExitNewModule = newModuleDelta.deltaEnter + newModuleDelta.deltaExit;
  FlowDataType& oldModule = moduleFlowData[oldModuleDelta.module];
  FlowDataType& newModule = moduleFlowData[newModuleDelta.module];

  enterFlow -= oldModule.enterFlow + newModule.enterFlow;
  enter_log_enter -= oldModule.terms.enterLogEnter + newModule.terms.enterLogEnter;
  exit_log_exit -= oldModule.terms.exitLogExit + newModule.terms.exitLogExit;
  flow_log_flow -= oldModule.terms.flowLogFlow + newModule.terms.flowLogFlow;

  oldModule -= current.data;
  newModule += current.data;

  oldModule.enterFlow += deltaEnterExitOldModule;
  oldModule.exitFlow += deltaEnterExitOldModule;
  newModule.enterFlow -= deltaEnterExitNewModule;
  newModule.exitFlow -= deltaEnterExitNewModule;
  oldModule.updateTerms();
  newModule.updateTerms();

  enterFlow += oldModule.enterFlow + newModule.enterFlow;
  enter_log_enter += oldModule.terms.enterLogEnter + newModule.terms.enterLogEnter;
  exit_log_exit += oldModule.terms.exitLogExit + newModule.terms.exitLogExit;
  flow_log_flow += oldModule.terms.flowLogFlow + newModule.terms.flowLogFlow;

  enterFlow_log_enterFlow = plogp(enterFlow);

  indexCodelength = clampedIndexCodelength(enterFlow_log_enterFlow - enter_log_enter - exitNetworkFlow_log_exitNetworkFlow);
  moduleCodelength = -exit_log_exit + flow_log_flow - nodeFlow_log_nodeFlow;
  codelength = indexCodelength + moduleCodelength;
}

template <typename FlowDataType, typename DeltaFlowDataType>
double MapEquation<FlowDataType, DeltaFlowDataType>::calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const
{
  double parentFlow = parent.data.flow;
  double parentExit = parent.data.exitFlow;
  double totalParentFlow = parentFlow + parentExit;
  if (totalParentFlow < 1e-16)
    return 0.0;

  double indexLength = 0.0;
  for (const auto& node : parent) {
    indexLength -= infomath::plogp(node.data.flow / totalParentFlow);
  }
  indexLength -= infomath::plogp(parentExit / totalParentFlow);

  indexLength *= totalParentFlow;

  return indexLength;
}

template <typename FlowDataType, typename DeltaFlowDataType>
double MapEquation<FlowDataType, DeltaFlowDataType>::calcCodelengthOnModuleOfModules(const InfoNode& parent) const
{
  double parentExit = parent.data.exitFlow;

  // H(x) = -xlog(x), T = q + SUM(p), q = exitFlow, p = enterFlow
  // Normal format
  // L = q * -log(q/T) + SUM(p * -log(p/T))
  // Compact format
  // L = T * ( H(q/T) + SUM( H(p/T) ) )
  // Expanded format
  // L = q * -log(q) - q * -log(T) + SUM( p * -log(p) - p * -log(T) )
  // = T * log(T) - q*log(q) - SUM( p*log(p) )
  // = -H(T) + H(q) + SUM(H(p))
  // As T is not known, use expanded format to avoid two loops
  double sumEnter = 0.0;
  double sumEnterLogEnter = 0.0;
  for (const auto& node : parent) {
    sumEnter += node.data.enterFlow; // rate of enter to finer level
    sumEnterLogEnter += infomath::plogp(node.data.enterFlow);
  }
  // The possibilities from this module: Either exit to coarser level or enter one of its children
  double totalCodewordUse = parentExit + sumEnter;
  // Guard on the codebook's use, not the module's flow: under bipartite input the
  // feature nodes are not coded, so a module of them has no flow, yet the walker
  // still enters its children, and the search's running terms charge for that (#1290).
  if (totalCodewordUse < 1e-16)
    return 0.0;

  return infomath::plogp(totalCodewordUse) - sumEnterLogEnter - infomath::plogp(parentExit);
}

template <typename FlowDataType, typename DeltaFlowDataType>
void MapEquation<FlowDataType, DeltaFlowDataType>::calculateCodelengthTerms(std::vector<InfoNode*>& nodes, std::vector<FlowDataType>& moduleFlowData)
{
  enter_log_enter = 0.0;
  flow_log_flow = 0.0;
  exit_log_exit = 0.0;
  enterFlow = 0.0;

  // For each module
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    FlowDataType& module = moduleFlowData[i];
    module = FlowDataType(nodes[i]->data);
    // own node/module codebook
    flow_log_flow += module.terms.flowLogFlow;

    // use of index codebook
    enter_log_enter += module.terms.enterLogEnter;
    exit_log_exit += module.terms.exitLogExit;
    enterFlow += module.enterFlow;
  }
  enterFlow += exitNetworkFlow;
  enterFlow_log_enterFlow = infomath::plogp(enterFlow);
}

} // namespace infomap

#endif // MAPEQUATION_H_
