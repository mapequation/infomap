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
#include "../core/columnar/ColumnarBoundaryFlow.h"
#include "../core/columnar/ColumnarLevel.h"
#include "../core/IdVector.h"

#include <memory>

namespace infomap {

struct Config;
struct MetaDataEncodingFlow;
class Network;
struct NetworkFlow;
class PartitionSearch;
class TimingRegistry;

/**
 * The coded flow of the metadata-dependent encoding as a network of its own: a leaf level, where a
 * unit is a node with the flow of the steps that are coded there, a link has the coded flow from
 * one node to another, and a layer is a group of nodes that flow is kept for as a whole.
 *
 * It is all that a search needs of the encoding. The map equation on this level is the one of the
 * coded flow, with no term of its own for the meta data.
 */
struct MetaDataEncodingLevel {
  explicit MetaDataEncodingLevel(std::shared_ptr<const MetaDataEncodingFlow> codedFlow);

  std::shared_ptr<const MetaDataEncodingFlow> flow;
  ColumnarLevel leaves;
  ColumnarBoundaryFlow boundary;
  IdVector<int> cells; // Of each node
  IdVector<int> plainModules; // Of each node, in the partition of the network without the meta data
};

// The coded flow of a network from its flow, which takes a search of the network without its meta data
std::shared_ptr<const MetaDataEncodingFlow> calculateMetaDataEncodingFlow(const Network& network, const NetworkFlow& flow, const Config& config);

/**
 * What a run has for the metadata-dependent encoding: the coded flow of the network, which its
 * trials share. A trial searches that flow for the best two-level partition, with the search of
 * the columnar engine as it is, and gives the tree of the run the modules it finds.
 */
class MetaDataEncodingRun final : public SearchEngine {
public:
  MetaDataEncodingRun(PartitionSearch& search, const Network& network, const NetworkFlow& flow, TimingRegistry& timing);

  std::unique_ptr<TrialSearch> makeTrialSearch(PartitionSearch& search) override;
  TrialSearch& mainSearch() override { return *m_mainSearch; }

private:
  std::shared_ptr<const MetaDataEncodingLevel> m_level;
  std::unique_ptr<TrialSearch> m_mainSearch;
};

} // namespace infomap

#endif // INFOMAP_FEATURE_METADATA_ENCODING

#endif // METADATA_ENCODING_RUN_H_
