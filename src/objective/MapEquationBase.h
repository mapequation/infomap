/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MAPEQUATION_BASE_H_
#define MAPEQUATION_BASE_H_

#include "../utils/infomath.h"
#include "../utils/convert.h"
#include "../config/Config.h"
#include "../core/FlowData.h"
#include "../core/InfoNode.h"
#include <algorithm>
#include <memory>
#include <ostream>
#include <vector>

namespace infomap {

class ModuleTree;
class StateNetwork;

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

// What an objective is made from besides the settings and the network: something that the run
// calculates once and all its searches share. An objective that needs it derives its own.
struct ObjectiveInput {
  virtual ~ObjectiveInput() = default;
};

// What an objective minimizes besides the codelength. Only BiasedMapEquation has this.
struct ObjectiveParameters {
  unsigned int preferredNumModules = 0;
  bool useEntropyBiasCorrection = false;
  double entropyBiasCorrectionMultiplier = 1;
};

/**
 * The part of the map equation that does not depend on how a move is described: the terms of the
 * codelength, and the codelength of a tree. MapEquation adds the moves.
 *
 * An objective overrides what it does differently, and inherits the rest. The defaults for
 * what only some objectives have, such as metadata, do nothing.
 */
class MapEquationBase {
public:
  virtual ~MapEquationBase() = default;

  // ===================================================
  // Getters
  // ===================================================

  virtual double getIndexCodelength() const { return indexCodelength; }

  virtual double getModuleCodelength() const { return moduleCodelength; }

  virtual double getCodelength() const { return codelength; }

  // The entropy of the metadata, if the objective codes it
  virtual double getMetaCodelength(bool /*unweighted*/ = false) const { return 0.0; }

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  virtual double getLossyRate() const { return 0.0; } // L_lossy (bits/step)
  virtual double getLossyDistortion() const { return 0.0; } // D = sum over noise modules of H_i
  virtual double getOneLevelLossless() const { return 0.0; } // L_1 = H(p_alpha), independent of lambda
  // Whether a module of leaf nodes shares one codeword between them
  virtual bool isNoiseModule(const InfoNode& /*module*/) const { return false; }
#endif

  // The one-level codelength to compare a partition with, given that of this objective
  virtual double referenceOneLevelCodelength(double oneLevelCodelength) const { return oneLevelCodelength; }

  // ===================================================
  // IO
  // ===================================================

  virtual void print(std::ostream& out) const
  {
    out << getIndexCodelength() << " + " << getModuleCodelength() << " = " << text::toPrecision(getCodelength());
  }

  // ===================================================
  // Parameters
  // ===================================================

  // Whether setParameters() has an effect. Without it, --entropy-corrected and
  // --preferred-number-of-modules do nothing in the run.
  virtual bool hasParameters() const { return false; }

  // A search for super modules has an objective of its own, which has to minimize the same as the
  // one it is compared with
  virtual ObjectiveParameters parameters() const { return {}; }

  virtual void setParameters(const ObjectiveParameters& /*parameters*/) {}

  // What some objectives need to know of the whole network also in the search of a part of it: the
  // total degree for the entropy bias correction, the number of nodes for unweighted meta data
  virtual double sampleSize() const { return 1.0; }

  virtual void setSampleSize(double /*size*/) {}

  // The number of nodes in the network that is searched, which may be a part of the whole
  virtual void setNumNodes(unsigned int /*numNodes*/) {}

  // Take both from the whole network
  virtual void setNetworkProperties(const StateNetwork& /*network*/) {}

  // Whether nodes can be moved while other threads price theirs, which takes that the objective
  // keeps nothing per module but its flow
  virtual bool supportsParallelMoves() const { return false; }

  // ===================================================
  // Init
  // ===================================================

  // Refuse the settings and the input that the objective cannot price
  virtual void checkSupported(const Config& /*config*/) const {}

  virtual void init(const Config& config) { recordedTeleportation = config.recordedTeleportation; }

  // Take what the run has calculated for the objective, which is null if it has nothing
  virtual void setInput(const std::shared_ptr<const ObjectiveInput>& /*input*/) {}

  // Whether the objective reads the links of the leaf nodes, which they then have to store
  virtual bool readsLeafEdges() const { return false; }

  // Give the leaf nodes under the root what the objective needs of them. They have the flow of
  // the network, which an objective that prices another flow replaces.
  virtual void initLeafNodes(InfoNode& /*root*/, const StateNetwork& /*network*/) {}

  // Make the edges of the leaf nodes, if the flow that the objective prices is not on the links
  // of the network. Returns whether it did.
  virtual bool makeLeafEdges(ModuleTree& /*tree*/) const { return false; }

  // Whether an edge between two leaf nodes has its flow in both directions, half in each
  virtual bool hasSymmetricLinkFlow(const Config& config) const { return config.isUndirectedClustering(); }

  // Whether a node that is left alone in its module, with one link into it, is moved along with
  // the node at the other end of that link
  virtual bool lastNodeFollowsItsLink() const { return true; }

  // Coarse-tuning moves the sub-modules that the links give within each module. Split them
  // further if parts of a sub-module can gain from moving apart.
  virtual void splitSubModules(const std::vector<InfoNode*>& /*leafNodes*/, std::vector<unsigned int>& /*subModuleOfEachLeaf*/) const {}

  // The nodes under the root are modules, which a search for super modules prices by their enter flow
  virtual void useModulesAsNodes(InfoNode& root) const;

  // Whether a search from single nodes should start with modules found for a simpler objective.
  // It is that objective from startSimplified() until endSimplified().
  virtual bool startsSimplified() const { return false; }
  virtual void startSimplified(InfoNode& /*root*/) {}
  virtual void endSimplified() {}

  // Whether moves count teleportation, which a search for super modules leaves out
  bool countsTeleportation() const { return recordedTeleportation; }

  // What is constant for the whole tree
  virtual void initTree(InfoNode& /*root*/) {}

  virtual void initNetwork(InfoNode& root);

  // The module's exit codeword in the index codebook of the sub-network
  virtual void initSubNetwork(InfoNode& root)
  {
    exitNetworkFlow = root.data.exitFlow;
    exitNetworkFlow_log_exitNetworkFlow = infomath::plogp(exitNetworkFlow);
  }

  // Start with each node in a module of its own
  virtual void initPartition(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData)
  {
    calculateCodelengthTerms(nodes, moduleFlowData);
    calculateCodelengthFromCodelengthTerms();
  }

  // Whether the objective can also start from modules that hold more than one node each. An
  // objective that keeps more per module has to set that up too, or leave it to moving the
  // nodes there one at a time.
  virtual bool startsFromModules() const { return false; }

  virtual void initPartitionFromModules(std::vector<InfoNode*>& /*nodes*/, const std::vector<ModuleFlowData>& moduleFlowData, unsigned int /*numModules*/)
  {
    calculateCodelengthTerms(moduleFlowData);
    calculateCodelengthFromCodelengthTerms();
  }

  // ===================================================
  // Codelength
  // ===================================================

  // A codelength term owned by the partition as a whole rather than by any one
  // node's codebook, added once by calcCodelengthOnTree instead of being carried
  // by the per-node sum. Zero here: only the biased objective has one, and a
  // single global scalar has no per-node share to hand back from calcCodelength.
  virtual double calcTreeCodelengthCost(unsigned int /*numTopModules*/) const { return 0.0; }

  // The codelength of the codebook that a node of the tree owns
  double calcCodelength(const InfoNode& parent) const
  {
    return parent.isLeafModule() ? calcCodelengthOnModuleOfLeafNodes(parent) : calcCodelengthOnModuleOfModules(parent);
  }

  // The terms of an index codebook: that of the use of all its codewords, and that of the
  // codeword for a module
  virtual double plogpOfCodewordUse(double use) const { return infomath::plogp(use); }
  virtual double plogpOfEnterFlow(const FlowData& module) const { return infomath::plogp(module.enterFlow); }

  // Hand over what the objective keeps per module to the new module nodes
  virtual void consolidateModules(std::vector<InfoNode*>& /*modules*/) {}

protected:
  MapEquationBase() = default;

  // Only for an objective to copy another of its kind
  MapEquationBase(const MapEquationBase& other) = default;
  MapEquationBase& operator=(const MapEquationBase& other) = default;
  MapEquationBase(MapEquationBase&& other) noexcept = default;
  MapEquationBase& operator=(MapEquationBase&& other) noexcept = default;

  virtual double calcCodelengthOnModuleOfLeafNodes(const InfoNode& parent) const;

  virtual double calcCodelengthOnModuleOfModules(const InfoNode& parent) const;

  void calculateCodelengthTerms(std::vector<InfoNode*>& nodes, std::vector<ModuleFlowData>& moduleFlowData);

  // The terms for modules that hold more than one node each
  void calculateCodelengthTerms(const std::vector<ModuleFlowData>& moduleFlowData);

  void calculateCodelengthFromCodelengthTerms()
  {
    indexCodelength = clampedIndexCodelength(enterFlow_log_enterFlow - enter_log_enter - exitNetworkFlow_log_exitNetworkFlow);
    moduleCodelength = -exit_log_exit + flow_log_flow - nodeFlow_log_nodeFlow;
    codelength = indexCodelength + moduleCodelength;
  }

  // Take two modules out of the terms before their flow changes, and put them back after it
  void subtractTerms(const ModuleFlowData& module1, const ModuleFlowData& module2)
  {
    enterFlow -= module1.enterFlow + module2.enterFlow;
    enter_log_enter -= module1.terms.enterLogEnter + module2.terms.enterLogEnter;
    exit_log_exit -= module1.terms.exitLogExit + module2.terms.exitLogExit;
    flow_log_flow -= module1.terms.flowLogFlow + module2.terms.flowLogFlow;
  }

  void addTerms(const ModuleFlowData& module1, const ModuleFlowData& module2)
  {
    enterFlow += module1.enterFlow + module2.enterFlow;
    enter_log_enter += module1.terms.enterLogEnter + module2.terms.enterLogEnter;
    exit_log_exit += module1.terms.exitLogExit + module2.terms.exitLogExit;
    flow_log_flow += module1.terms.flowLogFlow + module2.terms.flowLogFlow;
  }

  // The index codelength is an entropy, sum_i q_i log(q / q_i), so it is never
  // negative. When no flow crosses the modules, the running enter-flow sum keeps
  // a rounding residue (~1e-17) that every module's own enter flow has shed, and
  // plogp of it reads as about -1.5e-15 bits.
  static double clampedIndexCodelength(double value) { return std::max(0.0, value); }

  double codelength = 0.0;
  double indexCodelength = 0.0;
  double moduleCodelength = 0.0;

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

inline std::ostream& operator<<(std::ostream& out, const MapEquationBase& objective)
{
  objective.print(out);
  return out;
}

} // namespace infomap

#endif // MAPEQUATION_BASE_H_
