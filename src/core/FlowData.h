/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef FLOWDATA_H_
#define FLOWDATA_H_

#include <utility>

namespace infomap {

// The flow of a node, into it and out of it
struct NodeFlow {
  double flow = 0.0;
  double enterFlow = 0.0;
  double exitFlow = 0.0;

  NodeFlow() = default;
  explicit NodeFlow(double flow) : flow(flow) {}

  NodeFlow& operator+=(const NodeFlow& other)
  {
    flow += other.flow;
    enterFlow += other.enterFlow;
    exitFlow += other.exitFlow;
    return *this;
  }

  NodeFlow& operator-=(const NodeFlow& other)
  {
    flow -= other.flow;
    enterFlow -= other.enterFlow;
    exitFlow -= other.exitFlow;
    return *this;
  }
};

// For recorded teleportation. BipartiteMapEquation, which has none, keeps how the flow divides
// between the sides of the network here.
struct TeleportFlow {
  double teleportFlow = 0.0;
  double teleportWeight = 0.0;

  TeleportFlow& operator+=(const TeleportFlow& other)
  {
    teleportFlow += other.teleportFlow;
    teleportWeight += other.teleportWeight;
    return *this;
  }

  TeleportFlow& operator-=(const TeleportFlow& other)
  {
    teleportFlow -= other.teleportFlow;
    teleportWeight -= other.teleportWeight;
    return *this;
  }
};

// Both. The nodes of a tree have them apart, as few searches need the second (see ModuleTree).
struct FlowData : NodeFlow, TeleportFlow {
  FlowData() = default;
  explicit FlowData(double flow) : NodeFlow(flow) {}
  explicit FlowData(const NodeFlow& node, const TeleportFlow& teleport = {}) : NodeFlow(node), TeleportFlow(teleport) {}

  using NodeFlow::operator+=;
  using NodeFlow::operator-=;
  using TeleportFlow::operator+=;
  using TeleportFlow::operator-=;

  FlowData& operator+=(const FlowData& other)
  {
    NodeFlow::operator+=(other);
    TeleportFlow::operator+=(other);
    return *this;
  }

  FlowData& operator-=(const FlowData& other)
  {
    NodeFlow::operator-=(other);
    TeleportFlow::operator-=(other);
    return *this;
  }
};

// Flow out of a node or into it, so that a call says which
struct ExitFlow {
  double value;
};
struct EnterFlow {
  double value;
};

// How the flow between a node and a module changes the module if the node moves to or from it
struct DeltaFlow {
  unsigned int module = 0;
  double deltaExit = 0.0;
  double deltaEnter = 0.0;

  DeltaFlow() = default;
  explicit DeltaFlow(unsigned int module) : module(module) {}
  DeltaFlow(unsigned int module, ExitFlow exit, EnterFlow enter = {}) : module(module), deltaExit(exit.value), deltaEnter(enter.value) {}
  DeltaFlow(unsigned int module, EnterFlow enter) : module(module), deltaEnter(enter.value) {}

  DeltaFlow& operator+=(const DeltaFlow& other)
  {
    deltaExit += other.deltaExit;
    deltaEnter += other.deltaEnter;
    return *this;
  }
};

struct MemDeltaFlow : DeltaFlow {
  double sumDeltaPlogpPhysFlow = 0.0;
  double sumPlogpPhysFlow = 0.0;

  using DeltaFlow::DeltaFlow;

  MemDeltaFlow& operator+=(const MemDeltaFlow& other)
  {
    DeltaFlow::operator+=(other);
    sumDeltaPlogpPhysFlow += other.sumDeltaPlogpPhysFlow;
    sumPlogpPhysFlow += other.sumPlogpPhysFlow;
    return *this;
  }
};

struct PhysData {
  unsigned int physNodeIndex;
  double sumFlowFromM2Node; // The amount of flow from the memory node in this physical node

  explicit PhysData(unsigned int physNodeIndex, double sumFlowFromM2Node = 0.0)
      : physNodeIndex(physNodeIndex), sumFlowFromM2Node(sumFlowFromM2Node) {}
};

struct LayerTeleFlowData : TeleportFlow {
  unsigned int layerId = 0;
  unsigned int numNodes = 0;

  LayerTeleFlowData() = default;
  LayerTeleFlowData(unsigned int layerId, double flow, double weight, unsigned int numNodes = 1)
      : layerId(layerId), numNodes(numNodes)
  {
    teleportFlow = flow;
    teleportWeight = weight;
  }

  LayerTeleFlowData& operator+=(const LayerTeleFlowData& other)
  {
    TeleportFlow::operator+=(other);
    numNodes += other.numNodes;
    return *this;
  }

  LayerTeleFlowData& operator-=(const LayerTeleFlowData& other)
  {
    TeleportFlow::operator-=(other);
    numNodes -= other.numNodes;
    return *this;
  }

  bool isEmpty() const
  {
    return numNodes == 0;
  }
};

} // namespace infomap

#endif // FLOWDATA_H_
