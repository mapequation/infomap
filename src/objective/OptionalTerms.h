/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef OPTIONAL_TERMS_H_
#define OPTIONAL_TERMS_H_

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace infomap {

class StateNetwork;

// The terms that an option adds to the map equation, in bits. Both engines have them: the objectives
// that the optimizer moves nodes with, and the corrections of the columnar search. A partition has to
// get the same codelength from the two, so what a term is stands here, and they differ only in how
// they keep track of it.

// --preferred-number-of-modules: one bit for each top module more or fewer
inline double preferredModulesCost(int numTopModules, int preferredNumModules)
{
  return std::abs(numTopModules - preferredNumModules);
}

// --entropy-corrected: the sample size of the network, in walk steps. With an average weight below 1
// each link counts as one of weight 1, as the correction is derived from discrete counts.
double entropyBiasSampleSize(const StateNetwork& network, bool undirectedLinks);

/**
 * --entropy-corrected: the cost of a free parameter, of which a codebook has one less than it has
 * codewords. This is the Miller-Madow correction, (K - 1) / (2n) nats for a codebook with K codewords
 * estimated from n observations.
 *
 * The network is the sample: an undirected link of weight w is w walk steps in
 * each direction, and a directed link or a self-link is w steps in one. So the
 * sample size D is the total degree of an undirected network and the total link
 * weight of a directed one, and every codebook is a multinomial count vector over
 * those steps. Codebook c is used u_c * D times
 * and the map equation weights it by that same u_c, so the usage cancels and each
 * codebook costs the same per free parameter:
 *
 *   sum_c u_c * (K_c - 1) / (2 u_c D ln2) = sum_c (K_c - 1) / (2 D ln2)
 *
 * Equivalently: L is the entropy rate of the Markov chain over codebooks, whose
 * ML estimate is biased by -(free parameters)/(2D) nats.
 *
 * A network without links has D = 0: no walk step was observed, so there is no
 * estimate to correct and the correction is 0, which leaves such a network at the
 * one module and 0 bits it reports without the correction.
 */
inline double entropyBiasPerParameter(double multiplier, double sampleSize)
{
  return sampleSize > 0.0 ? multiplier / (2.0 * sampleSize * std::log(2.0)) : 0.0;
}

/**
 * --lossy: what it gains to not tell the nodes of a module apart, or 0 if it does not pay. That saves
 * their names, and costs lambda times the entropy of the steps from them.
 * @param plogpFlow of the flow of the module
 * @param flowLogFlow the sum of plogp of the flow of each leaf node in it
 */
inline double noiseModuleGain(double plogpFlow, double flowLogFlow, double entropy, double lambda)
{
  return std::max(0.0, plogpFlow - flowLogFlow - lambda * entropy);
}

} // namespace infomap

#endif // OPTIONAL_TERMS_H_
