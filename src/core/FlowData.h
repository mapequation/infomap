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

struct FlowData {
  double flow = 0.0;
  double enterFlow = 0.0;
  double exitFlow = 0.0;
  // For recorded teleportation. BipartiteMapEquation, which has none, keeps how the flow divides
  // between the sides of the network here.
  double teleportFlow = 0.0;
  double teleportWeight = 0.0;

  FlowData() = default;
  FlowData(double flow) : flow(flow) {}

  FlowData& operator+=(const FlowData& other)
  {
    flow += other.flow;
    enterFlow += other.enterFlow;
    exitFlow += other.exitFlow;
    teleportFlow += other.teleportFlow;
    teleportWeight += other.teleportWeight;
    return *this;
  }

  FlowData& operator-=(const FlowData& other)
  {
    flow -= other.flow;
    enterFlow -= other.enterFlow;
    exitFlow -= other.exitFlow;
    teleportFlow -= other.teleportFlow;
    teleportWeight -= other.teleportWeight;
    return *this;
  }
};

struct DeltaFlow {
  // module and count grouped so the two 4-byte fields pack into one 8-byte slot
  unsigned int module = 0;
  unsigned int count = 0;
  double deltaExit = 0.0;
  double deltaEnter = 0.0;

  explicit DeltaFlow(unsigned int module, double deltaExit, double deltaEnter)
      : module(module),
        deltaExit(deltaExit),
        deltaEnter(deltaEnter) {}

  DeltaFlow() = default;
  DeltaFlow(const DeltaFlow&) = default;
  DeltaFlow(DeltaFlow&&) = default;
  DeltaFlow& operator=(const DeltaFlow&) = default;
  DeltaFlow& operator=(DeltaFlow&&) = default;
  ~DeltaFlow() = default;

  DeltaFlow& operator+=(const DeltaFlow& other)
  {
    module = other.module;
    deltaExit += other.deltaExit;
    deltaEnter += other.deltaEnter;
    ++count;
    return *this;
  }

  void reset()
  {
    module = 0;
    deltaExit = 0.0;
    deltaEnter = 0.0;
    count = 0;
  }
};

struct MemDeltaFlow : DeltaFlow {
  double sumDeltaPlogpPhysFlow = 0.0;
  double sumPlogpPhysFlow = 0.0;

  MemDeltaFlow() = default;

  explicit MemDeltaFlow(unsigned int module, double deltaExit, double deltaEnter, double sumDeltaPlogpPhysFlow = 0.0, double sumPlogpPhysFlow = 0.0)
      : DeltaFlow(module, deltaExit, deltaEnter),
        sumDeltaPlogpPhysFlow(sumDeltaPlogpPhysFlow),
        sumPlogpPhysFlow(sumPlogpPhysFlow) {}

  MemDeltaFlow& operator+=(const MemDeltaFlow& other)
  {
    DeltaFlow::operator+=(other);
    sumDeltaPlogpPhysFlow += other.sumDeltaPlogpPhysFlow;
    sumPlogpPhysFlow += other.sumPlogpPhysFlow;
    return *this;
  }

  void reset()
  {
    DeltaFlow::reset();
    sumDeltaPlogpPhysFlow = 0.0;
    sumPlogpPhysFlow = 0.0;
  }
};

struct PhysData {
  unsigned int physNodeIndex;
  double sumFlowFromM2Node; // The amount of flow from the memory node in this physical node

  explicit PhysData(unsigned int physNodeIndex, double sumFlowFromM2Node = 0.0)
      : physNodeIndex(physNodeIndex), sumFlowFromM2Node(sumFlowFromM2Node) {}
};

struct LayerTeleFlowData {
  unsigned int layerId = 0;
  unsigned int numNodes = 0;
  double teleportFlow = 0.0;
  double teleportWeight = 0.0;

  LayerTeleFlowData() = default;
  LayerTeleFlowData(unsigned int layerId, double flow, double weight, unsigned int numNodes = 1)
      : layerId(layerId), numNodes(numNodes), teleportFlow(flow), teleportWeight(weight) {}

  LayerTeleFlowData& operator+=(const LayerTeleFlowData& other)
  {
    numNodes += other.numNodes;
    teleportFlow += other.teleportFlow;
    teleportWeight += other.teleportWeight;
    return *this;
  }

  LayerTeleFlowData& operator-=(const LayerTeleFlowData& other)
  {
    numNodes -= other.numNodes;
    teleportFlow -= other.teleportFlow;
    teleportWeight -= other.teleportWeight;
    return *this;
  }

  bool isEmpty() const
  {
    return numNodes == 0;
  }
};

} // namespace infomap

#endif // FLOWDATA_H_
