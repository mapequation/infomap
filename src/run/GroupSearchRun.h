/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef GROUP_SEARCH_RUN_H_
#define GROUP_SEARCH_RUN_H_

#include "SearchEngine.h"

#include <memory>

namespace infomap {

struct ColumnarLevel;
class Network;
class PartitionSearch;

/**
 * The trials of a run with --columnar, each with searchGroups(). It has the standard map equation, for
 * networks with and without state nodes. What it does not have is left to ColumnarRun.
 */
class GroupSearchRun final : public SearchEngine {
public:
  // Whether it has all that the run asks for
  static bool supports(const PartitionSearch& search, const Network& network, bool haveInitialPartition);

  GroupSearchRun(PartitionSearch& search, const Network& network);
  ~GroupSearchRun() override;

  std::shared_ptr<const ColumnarLevel> leafLevel() const override { return m_leaves; }

  std::unique_ptr<TrialSearch> makeTrialSearch(PartitionSearch& search) override;
  TrialSearch& mainSearch() override { return *m_mainSearch; }

private:
  std::shared_ptr<const ColumnarLevel> m_leaves; // All trials borrow it, and their trees read their edges from it
  std::unique_ptr<TrialSearch> m_mainSearch;
};

} // namespace infomap

#endif // GROUP_SEARCH_RUN_H_
