/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef ENTROPYBIASCORRECTION_H_
#define ENTROPYBIASCORRECTION_H_

#include "ColumnarCorrection.h"

namespace infomap {

/**
 * The correction for the entropy bias of a small sample: each codebook costs as much as it has
 * codewords less one. That is one for each child and one for exit, except for the root and for a
 * module that is the only child all the way up, which are never exited.
 */
class EntropyBiasCorrection final : public ColumnarCorrection {
public:
  EntropyBiasCorrection(double multiplier, double totalDegree);

  double termOf(const ColumnarStack& stack, StackBreakdown* breakdown) const override;
  using ColumnarCorrection::termOf;

  double dissolveGainPerInternalNode() const override { return m_costPerParameter; }
  double dissolveNodeCharge(int numChildren, bool hasExitCodeword) const override
  {
    return m_costPerParameter * (numChildren - (hasExitCodeword ? 0 : 1));
  }

private:
  double m_costPerParameter; // In bits
};

} // namespace infomap

#endif // ENTROPYBIASCORRECTION_H_
