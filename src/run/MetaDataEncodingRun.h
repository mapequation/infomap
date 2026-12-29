/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef METADATA_ENCODING_RUN_H_
#define METADATA_ENCODING_RUN_H_

#if INFOMAP_FEATURE_METADATA_ENCODING

#include "SearchEngine.h"

#include <memory>

namespace infomap {

struct MetaDataEncodingFlow;
class Network;
class PartitionSearch;
class TimingRegistry;

/**
 * What a run has for the metadata-dependent encoding: the coded flow of the network, which its
 * trials share. A trial is a search of the tree engine on that flow, with the moves of whole
 * classes and the starts that MetaDataEncodingSearch adds.
 */
class MetaDataEncodingRun final : public SearchEngine {
public:
  // Calculates the coded flow, which takes a search of the network without its meta data
  MetaDataEncodingRun(PartitionSearch& search, const Network& network, TimingRegistry& timing);

  // The search makes its leaf nodes from the coded flow, so it gets that here
  std::unique_ptr<TrialSearch> makeTrialSearch(PartitionSearch& search) override;
  TrialSearch& mainSearch() override { return *m_mainSearch; }

private:
  std::shared_ptr<const MetaDataEncodingFlow> m_flow;
  std::unique_ptr<TrialSearch> m_mainSearch;
};

} // namespace infomap

#endif // INFOMAP_FEATURE_METADATA_ENCODING

#endif // METADATA_ENCODING_RUN_H_
