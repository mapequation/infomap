/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef PARTITION_RESULT_H_
#define PARTITION_RESULT_H_

#include "RunRecord.h"
#include "../config/Config.h"
#include "../core/InfoNode.h"
#include "../core/ModuleTree.h"
#include "../search/PartitionTree.h"

namespace infomap {

class StateNetwork;

/**
 * What a run ended with, which is all that the output reads: the tree of the partition, the
 * network with the names of the nodes, and the record of the run with their metadata.
 *
 * It owns nothing. Make a new one when the tree has changed, since it keeps the number of levels.
 */
struct PartitionResult {
  PartitionTree& partition;
  const StateNetwork& network;
  const RunRecord& run;

  const Config& config() const noexcept { return partition.config(); }
  ModuleTree& tree() const noexcept { return partition.moduleTree(); }
  InfoNode& root() const noexcept { return tree().root(); }

  // Several files give it, and it takes a walk through the whole tree
  unsigned int numLevels() const
  {
    if (knownNumLevels == 0)
      knownNumLevels = tree().maxDepth();
    return knownNumLevels;
  }

  mutable unsigned int knownNumLevels = 0; // 0 until numLevels() is called

  // The run has written the files before, of an earlier trial, and writes them again. That is not
  // what --no-overwrite is about.
  bool replacesOwnFiles = false;

  bool overwritesFiles() const { return replacesOwnFiles || config().overwriteOutput(); }
};

} // namespace infomap

#endif // PARTITION_RESULT_H_
