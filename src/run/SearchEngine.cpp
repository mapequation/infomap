/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "SearchEngine.h"
#include "ColumnarRun.h"
#include "GroupSearchRun.h"
#include "MetaDataEncodingRun.h"
#include "../config/Config.h"
#include "../search/PartitionSearch.h"

namespace infomap {

namespace {

  // The search of a PartitionSearch itself, which moves the nodes of its tree
  class TreeTrialSearch final : public TrialSearch {
  public:
    explicit TreeTrialSearch(PartitionSearch& search) : m_search(search) {}

    void run(unsigned int /*trialIndex*/) override { m_search.run(); }
    void scoreTree() override { m_search.tree().scoreTree(); }

  private:
    PartitionSearch& m_search;
  };

  class TreeEngine final : public SearchEngine {
  public:
    explicit TreeEngine(PartitionSearch& search) : m_mainSearch(search) {}

    std::unique_ptr<TrialSearch> makeTrialSearch(PartitionSearch& search) override { return std::make_unique<TreeTrialSearch>(search); }
    TrialSearch& mainSearch() override { return m_mainSearch; }

  private:
    TreeTrialSearch m_mainSearch;
  };

} // namespace

std::unique_ptr<SearchEngine> makeSearchEngine(PartitionSearch& search, const Network& network, bool haveInitialPartition, TimingRegistry& timing)
{
  if (search.getConfig().columnarSearch && GroupSearchRun::supports(search, network, haveInitialPartition))
    return std::make_unique<GroupSearchRun>(search, network);
  if (search.getConfig().columnarSearch)
    return std::make_unique<ColumnarRun>(search, network, haveInitialPartition, timing);
#if INFOMAP_FEATURE_METADATA_ENCODING
  if (search.getConfig().metaDataEncoding)
    return std::make_unique<MetaDataEncodingRun>(search, network, timing);
#endif
  return std::make_unique<TreeEngine>(search);
}

} // namespace infomap
