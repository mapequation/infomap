/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef SEARCH_ORACLE_H_
#define SEARCH_ORACLE_H_

#if INFOMAP_CHECK_INVARIANTS

#include "MapEquationReference.h"
#include "Infomap.h"
#include "core/InfoNode.h"
#include "network/MemoryTeleportation.h"
#include "objective/BipartiteMapEquation.h"
#include "search/PartitionTree.h"
#include "search/SearchObserver.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace infomap {
namespace reference {

  /**
   * Follows the searches of a run, and prices everything that they decide by with the reference.
   *
   * It keeps which nodes of the network each node of each search stands for, also in a search within
   * a module or for modules of modules. So whatever a search has done, the oracle can price the same
   * modules from the network alone. The search has to agree on
   *
   *  - the change of the codelength for each move that it weighs, and not only those it makes,
   *  - the codelength that it tracks, after each move and each new start,
   *  - the codelength of the trees and the codebooks that it compares, and of one module.
   *
   * It notes the largest error for each of them instead of stopping at the first, since how a fault
   * spreads over the kinds of searches says where it is.
   */
  class SearchOracle final : public SearchObserver {
  public:
    struct Comparison {
      unsigned long long count = 0;
      double largestError = 0.0;
      double expected = 0.0; // There
      double found = 0.0;
    };

    // Follows the runs of this instance for as long as the oracle exists, and prices one of this
    // many moves
    explicit SearchOracle(InfomapBase& infomap, unsigned int moveInterval = 1) : m_infomap(infomap), m_moveInterval(moveInterval) { SearchObserver::current() = this; }
    ~SearchOracle() override { SearchObserver::current() = nullptr; }
    SearchOracle(const SearchOracle&) = delete;
    SearchOracle& operator=(const SearchOracle&) = delete;

    // By what was compared, and in which kind of search
    const std::map<std::string, Comparison>& comparisons() const { return m_comparisons; }

    double largestError() const
    {
      double largest = 0.0;
      for (const auto& comparison : m_comparisons)
        largest = std::max(largest, comparison.second.largestError);
      return largest;
    }

    // ----- What the search tells -----

    void startedFromNetwork(const PartitionTree& tree) override
    {
      const std::lock_guard<std::mutex> lock(m_mutex);
      // The network has its flow by now
      if (m_mapEquation == nullptr)
        readNetwork(m_infomap.network(), m_infomap.flow(), m_infomap.getConfig());
      Scope scope;
      scope.isNetwork = true;
      scope.name = "network";
      for (unsigned int leaf = 0; leaf < m_mapEquation->numLeaves(); ++leaf)
        scope.atoms.push_back({ leaf });
      addScope(tree, std::move(scope));
      compareOneModule(tree);
    }

    void startedWithin(const PartitionTree& tree, const InfoNode& parent, bool nodesAreModules, bool onlyLinked) override
    {
      const std::lock_guard<std::mutex> lock(m_mutex);
      const Scope& outer = scopeOf(parent);
      Scope scope;
      scope.atomsAreModules = nodesAreModules;
      scope.isTopLevel = nodesAreModules && !outer.atomsAreModules && parent.isRoot() && outer.isWholeNetwork;
      const std::string kind = nodesAreModules ? "modules" : "nodes";
      scope.name = parent.isRoot() ? "modules of " + outer.name : kind + " in a module of " + outer.name;
      // A tree without links to these leaves them out. They have no enter or exit flow.
      for (const InfoNode& child : parent) {
        if (!onlyLinked || child.degree() > 0)
          scope.atoms.push_back(leavesBelow(outer, child));
        if (outer.isHard && !nodesAreModules && scope.atoms.size() > scope.namesWithinAtoms.size())
          scope.namesWithinAtoms.push_back(namesWithin(outer, child));
      }
      scope.isHard = outer.isHard;
      if (scope.atoms.size() != tree.numLeafNodes())
        fail("the search has another number of nodes than its parent has children");
      addScope(tree, std::move(scope));
      compareOneModule(tree);
    }

    void pricedMove(const PartitionTree& tree, const std::vector<InfoNode*>& nodes, const InfoNode& node, unsigned int newModule, double deltaCodelength) override
    {
      const std::lock_guard<std::mutex> lock(m_mutex);
      // A search weighs far more moves than it makes. Any number in a row that is not a multiple
      // of the number of modules goes round all kinds of them.
      if (m_numMoves++ % m_moveInterval != 0)
        return;
      const Scope& scope = scopeOf(tree);
      const auto moduleOf = modulesOfAtoms(scope, nodes);
      auto moduleAfter = moduleOf;
      for (const unsigned int atom : atomsBelow(node))
        moduleAfter[atom] = newModule;
      const MapEquation& code = codeOf(tree);
      if (m_partitionBefore != moduleOf || m_scopeBefore != &scope || m_codeBefore != &code) {
        m_partitionBefore = moduleOf;
        m_scopeBefore = &scope;
        m_codeBefore = &code;
        m_codelengthBefore = price(code, scope, moduleOf);
      }
      compare("a move, " + describe(scope, nodes), price(code, scope, moduleAfter) - m_codelengthBefore, deltaCodelength);
    }

    void pricedPartition(const PartitionTree& tree, const std::vector<InfoNode*>& nodes) override
    {
      const std::lock_guard<std::mutex> lock(m_mutex);
      const Scope& scope = scopeOf(tree);
      const MapEquation& code = codeOf(tree);
      const double codelength = tree.objective().getCodelength();
      const double expected = price(code, scope, modulesOfAtoms(scope, nodes));
      if (tree.isWholeNetwork() && !tree.objectiveTermsAreForLeafNetwork())
        compare("tracked codelength of a given tree, " + describe(scope, nodes), expected, codelength + namesWithinTopModules(code, scope, tree));
      else
        compare("tracked codelength, " + describe(scope, nodes), expected, codelength + (scope.isNetwork ? 0.0 : namesWithin(scope, tree.root())));
    }

    void pricedTree(const PartitionTree& tree, double codelength, const char* phase) override
    {
      const std::lock_guard<std::mutex> lock(m_mutex);
      const Scope& scope = scopeOf(tree);
      // A search within a module that ends with one module has found nothing. That is all that is
      // read of it, so its codelength has no meaning.
      if (!scope.isWholeNetwork && tree.root().childDegree() == 1)
        return;
      const MapEquation& code = codeOf(tree);
      const double total = priceTree(code, scope, tree.root()) + topCost(code, scope, tree.root().childDegree());
      // Either the tracked codelength or the sum of the codebooks
      const double names = namesWithin(scope, tree.root());
      const bool isTracked = scope.isNetwork && std::abs(total - codelength) < names / 2;
      compare(std::string("tree after ") + phase + ", " + scope.name, total, codelength + (isTracked ? 0.0 : names));
    }

    void pricedCodebook(const PartitionTree& tree, const InfoNode& module, double codelength, const char* phase) override
    {
      const std::lock_guard<std::mutex> lock(m_mutex);
      const Scope& scope = scopeOf(tree);
      const MapEquation& code = codeOf(tree);
      compare(std::string("codebook of ") + phase + ", " + scope.name, priceCodebook(code, scope, module), codelength + (module.isLeafModule() ? namesWithin(scope, module) : 0.0));
    }

  private:
    // What a search works on
    struct Scope {
      std::string name;
      std::vector<Leaves> atoms; // The leaf nodes of the network that each of its nodes stands for
      bool atomsAreModules = false;
      bool isWholeNetwork = false;
      bool isTopLevel = false; // Whether its modules are the top modules of the tree
      bool isNetwork = false; // And not a part of another search
      bool isHard = false;
      // What it takes to name the network's nodes within each of its nodes, if that is a hard
      // module. Nothing that the search does changes it. The codelength that the search of the
      // network tracks has it, and the codebooks of its tree do not.
      std::vector<double> namesWithinAtoms;
      Leaves leaves; // All of them
      Crossings around; // Of all of them together
      std::vector<Crossings> aroundAtoms;
    };

    // The code that a search minimizes. Two of them leave out a term on purpose: the one within a
    // noise module, to split it as any other, and the first part of one for the bipartite map
    // equation, to start from the modules of the standard one.
    const MapEquation& codeOf(const PartitionTree& tree) const
    {
      const auto* bipartite = dynamic_cast<const BipartiteMapEquation*>(&tree.objective());
      const bool isSimplified = bipartite != nullptr && !bipartite->m_remembersNodeTypes;
      const bool isWithinNoise = m_mapEquation->coding().isLossy && !isLossy(tree.config());
      return isSimplified || isWithinNoise ? *m_plain : *m_mapEquation;
    }

    static bool isLossy(const Config& config)
    {
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
      return config.lossy;
#else
      (void)config;
      return false;
#endif
    }

    // As groups of what each physical node teleports: that of its states, which lands on the states that
    // remember it, or on any state of a physical node where none does
    static std::vector<Teleportation> memoryTeleportation(const infomap::MemoryTeleportation& from, unsigned int state)
    {
      const auto& own = from.states()[state];
      std::vector<Teleportation> groups(from.numPhysicalNodes());
      for (unsigned int node = 0; node < groups.size(); ++node)
        groups[node] = { node, node == own.physicalNode ? own.flow : 0.0, own.weight };
      for (unsigned int i = 0; i < from.states().size(); ++i) {
        for (const auto& memory : from.memoriesOf(i)) {
          if (from.states()[i].physicalNode == own.physicalNode)
            groups[memory.physicalNode].weight = 0.0;
        }
      }
      for (const auto& memory : from.memoriesOf(state))
        groups[memory.physicalNode].weight = memory.weight;
      return groups;
    }

    void readNetwork(const Network& network, const NetworkFlow& flow, const Config& config)
    {
      Coding coding;
      coding.teleportationIsCoded = config.recordsTeleportation();
      coding.sharesPhysicalCodewords = config.haveMemory();
      if (config.haveMetaData()) {
        coding.metaDataRate = config.metaDataRate;
        coding.metaDataIsWeightedByFlow = !config.unweightedMetaData;
      }
      coding.isLossy = isLossy(config);
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
      coding.lambda = config.lossyLambda;
#endif
      coding.remembersSides = config.usesBipartiteMapEquation();
      coding.flippingRate = config.nodeTypeFlippingRate;
      // Only the objective for plain networks has these, and a run with another one warns of it
      const bool haveParameters = !config.haveMemory() && !config.haveMetaData() && !coding.isLossy && !coding.remembersSides;
      if (config.entropyBiasCorrection && haveParameters)
        coding.bitsPerParameter = config.entropyBiasCorrectionMultiplier / (2 * std::log(2.0) * std::max<double>(network.sumWeightedDegree(), network.sumDegree()));
      if (haveParameters)
        coding.preferredNumModules = config.preferredNumberOfModules;


      std::vector<Leaf> leaves;
      for (const auto& entry : network.nodes()) {
        const auto& node = entry.second;
        const auto nodeFlow = flow.node(leaves.size());
        Leaf leaf;
        leaf.flow = nodeFlow.flow;
        leaf.physicalId = node.physicalId;
        leaf.layer = node.layerId;
        const auto metaData = network.metaData().find(node.id);
        if (metaData != network.metaData().end())
          leaf.category = metaData->second.at(0);
        leaf.isOnRightSide = network.isBipartite() && node.physicalId >= network.bipartiteStartId();
        if (flow.memoryTeleportation == nullptr)
          leaf.teleportation.push_back({ flow.teleportsWithinLayers ? node.layerId : 0, nodeFlow.teleportFlow, nodeFlow.teleportWeight });
        else
          leaf.teleportation = memoryTeleportation(*flow.memoryTeleportation, static_cast<unsigned int>(leaves.size()));
        leaves.push_back(leaf);
      }

      std::vector<Step> steps;
      const bool isUndirected = config.isUndirectedClustering();
      flow.forEachCodedLink(network, [&](unsigned int source, unsigned int target, double linkFlow) {
        // Half of the flow on an undirected link goes each way
        steps.push_back({ source, target, isUndirected ? linkFlow / 2 : linkFlow });
        if (isUndirected)
          steps.push_back({ target, source, linkFlow / 2 });
      });
      m_mapEquation.reset(new MapEquation(leaves, steps, coding));
      coding.isLossy = false;
      coding.remembersSides = false;
      m_plain.reset(new MapEquation(leaves, steps, coding));
    }

    [[noreturn]] static void fail(const std::string& what) { throw std::logic_error("SearchOracle: " + what); }

    void addScope(const PartitionTree& tree, Scope scope)
    {
      for (const Leaves& atom : scope.atoms)
        scope.leaves.insert(scope.leaves.end(), atom.begin(), atom.end());
      scope.isWholeNetwork = !m_mapEquation->canBeLeft(scope.leaves);
      scope.around = m_mapEquation->crossings(scope.leaves);
      if (scope.atomsAreModules)
        scope.aroundAtoms = m_mapEquation->crossingsOf(scope.atoms);
      m_scopeBefore = nullptr;
      m_scopes[&tree.root()] = std::move(scope);
    }

    // With a hard partition, each node of the search stands for the nodes of one of its modules.
    // The names of those cost what they do in any module, so the search only names their modules.
    const Scope& scopeOf(const PartitionTree& tree)
    {
      const Scope& scope = m_scopes.at(&tree.root());
      if (!scope.isNetwork || scope.isHard == tree.haveHardPartition())
        return scope;
      Scope other;
      other.isNetwork = true;
      other.name = tree.haveHardPartition() ? "hard modules" : "network";
      other.isHard = tree.haveHardPartition();
      for (const InfoNode* leaf : tree.leafNodes()) {
        other.atoms.emplace_back();
        if (!other.isHard)
          other.atoms.back().push_back(leaf->number);
        for (const InfoNode* node = leaf->collapsedFirstChild(); node != nullptr; node = node->next())
          other.atoms.back().push_back(node->number);
        if (other.isHard && !m_mapEquation->coding().sharesPhysicalCodewords)
          other.namesWithinAtoms.push_back(m_mapEquation->codelengthOfNames(other.atoms.back()));
      }
      addScope(tree, std::move(other));
      return m_scopes.at(&tree.root());
    }

    const Scope& scopeOf(const InfoNode& node) const
    {
      const InfoNode* root = &node;
      while (!root->isRoot())
        root = root->parent();
      const auto scope = m_scopes.find(root);
      if (scope == m_scopes.end())
        fail("a tree that no search has started with");
      return scope->second;
    }

    // The nodes of the search below a node, which can be one of them
    static std::vector<unsigned int> atomsBelow(const InfoNode& node)
    {
      std::vector<unsigned int> atoms;
      addAtomsBelow(node, atoms);
      return atoms;
    }

    static void addAtomsBelow(const InfoNode& node, std::vector<unsigned int>& atoms)
    {
      if (node.isLeaf())
        atoms.push_back(node.number);
      for (const InfoNode& child : node)
        addAtomsBelow(child, atoms);
    }

    static Leaves leavesBelow(const Scope& scope, const InfoNode& node)
    {
      Leaves leaves;
      for (const unsigned int atom : atomsBelow(node))
        leaves.insert(leaves.end(), scope.atoms.at(atom).begin(), scope.atoms.at(atom).end());
      return leaves;
    }

    static double namesWithin(const Scope& scope, const InfoNode& node)
    {
      double codelength = 0.0;
      if (!scope.namesWithinAtoms.empty()) {
        for (const unsigned int atom : atomsBelow(node))
          codelength += scope.namesWithinAtoms.at(atom);
      }
      return codelength;
    }

    // A tree of more levels that the search is given has its top modules as the nodes of a network
    // until the search takes them apart. One codeword then names all of a top module, with the rate
    // of the nodes in it, so the codelength lacks what it takes to name them. It has all of it when
    // the codewords are those of physical nodes, which the search keeps by module.
    double namesWithinTopModules(const MapEquation& code, const Scope& scope, const PartitionTree& tree) const
    {
      double codelength = 0.0;
      if (!code.coding().sharesPhysicalCodewords) {
        for (const InfoNode& module : tree.root())
          codelength += code.codelengthOfNames(leavesBelow(scope, module));
      }
      return codelength;
    }

    // Each node that moves can stand for many nodes of the search, as after a merge
    static std::vector<unsigned int> modulesOfAtoms(const Scope& scope, const std::vector<InfoNode*>& nodes)
    {
      std::vector<unsigned int> moduleOf(scope.atoms.size(), static_cast<unsigned int>(-1));
      for (const InfoNode* node : nodes) {
        for (const unsigned int atom : atomsBelow(*node))
          moduleOf.at(atom) = node->index;
      }
      return moduleOf;
    }

    double topCost(const MapEquation& code, const Scope& scope, unsigned int numModules) const
    {
      const bool haveTopModules = scope.isTopLevel || (scope.isWholeNetwork && !scope.atomsAreModules);
      return haveTopModules ? code.preferenceCost(numModules) : 0.0;
    }

    // The codelength of the modules of a search: the codebook of all that it works on, and that of
    // each module
    double price(const MapEquation& code, const Scope& scope, const std::vector<unsigned int>& moduleOfAtom) const
    {
      std::map<unsigned int, std::vector<unsigned int>> atomsOfModule;
      for (unsigned int atom = 0; atom < moduleOfAtom.size(); ++atom)
        atomsOfModule[moduleOfAtom[atom]].push_back(atom);

      std::vector<Leaves> modules;
      for (const auto& module : atomsOfModule) {
        modules.emplace_back();
        for (const unsigned int atom : module.second)
          modules.back().insert(modules.back().end(), scope.atoms[atom].begin(), scope.atoms[atom].end());
      }
      const auto around = m_mapEquation->crossingsOf(modules);
      double codelength = code.indexCodebook(scope.leaves, scope.around.exit, around);
      std::size_t i = 0;
      for (const auto& module : atomsOfModule) {
        if (scope.atomsAreModules) {
          std::vector<Crossings> children;
          for (const unsigned int atom : module.second)
            children.push_back(scope.aroundAtoms[atom]);
          codelength += code.indexCodebook(modules[i], around[i].exit, children);
        } else {
          codelength += code.leafCodebook(modules[i], around[i].exit);
        }
        ++i;
      }
      return codelength + topCost(code, scope, static_cast<unsigned int>(modules.size()));
    }

    double priceCodebook(const MapEquation& code, const Scope& scope, const InfoNode& module) const
    {
      const Leaves leaves = leavesBelow(scope, module);
      if (module.isLeafModule() && !scope.atomsAreModules)
        return code.leafCodebook(leaves);
      std::vector<Leaves> children;
      for (const InfoNode& child : module)
        children.push_back(leavesBelow(scope, child));
      return code.indexCodebook(leaves, children);
    }

    double priceTree(const MapEquation& code, const Scope& scope, const InfoNode& node) const
    {
      if (node.isLeaf())
        return 0.0;
      double codelength = priceCodebook(code, scope, node);
      for (const InfoNode& child : node)
        codelength += priceTree(code, scope, child);
      return codelength;
    }

    // The codelength with everything in one module, that a search has to beat
    void compareOneModule(const PartitionTree& tree)
    {
      const Scope& scope = scopeOf(tree);
      const MapEquation& code = codeOf(tree);
      compare("one module, " + scope.name, priceCodebook(code, scope, tree.root()) + topCost(code, scope, 1), tree.getOneLevelCodelength() + namesWithin(scope, tree.root()));
    }

    // Leaf nodes and merged ones go through different code
    static std::string describe(const Scope& scope, const std::vector<InfoNode*>& nodes)
    {
      return scope.name + (nodes[0]->isLeaf() ? "" : ", merged");
    }

    void compare(const std::string& what, double expected, double found)
    {
      Comparison& comparison = m_comparisons[what];
      ++comparison.count;
      const double error = std::isfinite(found) ? std::abs(expected - found) : HUGE_VAL;
      if (error > comparison.largestError) {
        comparison.largestError = error;
        comparison.expected = expected;
        comparison.found = found;
      }
    }

    InfomapBase& m_infomap;
    std::unique_ptr<MapEquation> m_mapEquation;
    std::unique_ptr<MapEquation> m_plain; // Without the terms that codeOf() tells of
    std::map<const InfoNode*, Scope> m_scopes; // By the root of the tree
    std::map<std::string, Comparison> m_comparisons;
    // The partition that moves are weighed from is the same for many of them
    std::vector<unsigned int> m_partitionBefore;
    const Scope* m_scopeBefore = nullptr;
    const MapEquation* m_codeBefore = nullptr;
    double m_codelengthBefore = 0.0;
    unsigned int m_moveInterval;
    unsigned long long m_numMoves = 0;
    std::mutex m_mutex; // Searches within modules run side by side
  };

} // namespace reference
} // namespace infomap

#endif

#endif // SEARCH_ORACLE_H_
