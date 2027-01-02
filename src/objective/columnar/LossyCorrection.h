/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef LOSSYCORRECTION_H_
#define LOSSYCORRECTION_H_

#include "ColumnarCorrection.h"
#include "../../core/IdVector.h"

#include <memory>

namespace infomap {

/**
 * The gain of a lossy code: one of the lowest modules can be coded without telling its nodes apart.
 * That saves what the names of the nodes cost beyond the name of the module, and loses their Markov
 * entropy, which is worth `lambda` for each bit. A module that gains from it is a noise module.
 */
class LossyCorrection final : public ColumnarCorrection {
public:
  // The entropy of a leaf node is its flow times the entropy of the next step
  LossyCorrection(IdVector<double> leafFlow, IdVector<double> leafEntropy, double lambda);

  double termOf(const ColumnarStack& stack, StackBreakdown* breakdown) const override;
  using ColumnarCorrection::termOf;
  bool readsLeafPartitionOnly() const override { return true; }
  std::unique_ptr<ColumnarCorrection> sliceForLeaves(const IdVector<int>& leaves) const override;

  bool participatesInMoveLoop() const override { return true; }
  double initMoveLoop(const IdVector<int>& leafModule, int numModules) override;
  double moveDelta(int leaf, int oldModule, int newModule, VisitCache& visit) const override;
  void applyMove(int leaf, int oldModule, int newModule) override;

  double mergeDelta(int from, int into) const override;
  void applyMerge(int from, int into) override;

private:
  // What the gain of a leaf node or a module follows from
  struct Naming {
    double flow = 0.0, flowLogFlow = 0.0, entropy = 0.0; // The second is a sum over the leaf nodes

    Naming operator+(const Naming& other) const { return { flow + other.flow, flowLogFlow + other.flowLogFlow, entropy + other.entropy }; }
    Naming operator-(const Naming& other) const { return { flow - other.flow, flowLogFlow - other.flowLogFlow, entropy - other.entropy }; }
  };

  double gain(const Naming& module) const;
  IdVector<Naming> modulesOf(const IdVector<int>& leafModule, int numModules) const;

  IdVector<Naming> m_leaves;
  double m_lambda;
  IdVector<Naming> m_modules;
};

} // namespace infomap

#endif // LOSSYCORRECTION_H_
