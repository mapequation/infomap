/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "OutputFile.h"
#include "OutputPlan.h"
#include "RunMetadata.h"
#include "../config/Config.h"
#include "../network/StateNetwork.h"
#include "../utils/convert.h"
#include "../utils/format.h"
#include "../version.h"

#include <cstddef>
#include <vector>

namespace infomap {

namespace {

  // Tells which files, by their content, the partition was made from. A line that is missing
  // means that the file is not known: a network from memory, or an option that was not used.
  std::string fingerprintLines(const RunIdentities& identities)
  {
    std::string lines;
    if (identities.input.known())
      lines += fmt::format(FMT_STRING("\n# input fingerprint {} ({} bytes)"), identities.input.hash, identities.input.size);
    if (identities.clusterData.known())
      lines += fmt::format(FMT_STRING("\n# cluster data fingerprint {}"), identities.clusterData.hash);
    if (identities.metaData.known())
      lines += fmt::format(FMT_STRING("\n# meta data fingerprint {}"), identities.metaData.hash);
    if (!identities.configFingerprint.empty())
      lines += fmt::format(FMT_STRING("\n# config fingerprint {}"), identities.configFingerprint);
    return lines;
  }

  std::string networkLines(const PartitionResult& result, bool states)
  {
    std::string lines;
    if (result.config().haveMemory())
      lines += states ? "\n# higher order\n# state level" : "\n# higher order\n# physical level";
    if (result.network.isBipartite())
      lines += fmt::format(FMT_STRING("\n# bipartite start id {}"), result.network.bipartiteStartId());
    return lines;
  }

#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
  std::string lossyLines(const PartitionResult& result)
  {
    if (!result.config().lossy)
      return std::string();
    const auto noise = result.partition.noiseTopModules();
    const auto& objective = result.partition.objective();
    return fmt::format(FMT_STRING("\n# lossy lambda {:g} J {:g} rate {:g} distortion {:g} one-level lossless {:g}"
                                  "\n# noise modules {} of {}: {}"),
                       result.config().lossyLambda,
                       result.partition.getHierarchicalCodelength(),
                       objective.getLossyRate(),
                       objective.getLossyDistortion(),
                       result.partition.referenceOneLevelCodelength(),
                       noise.size(),
                       result.tree().numTopModules(),
                       noise.empty() ? "(none)" : text::stringify(noise, " "));
  }
#endif

} // namespace

std::string outputFilename(const Config& config, const std::string& filename, OutputKind kind, bool states)
{
  if (!filename.empty())
    return filename;
  return outputFilename(outputBasename(config), outputFormat(kind).partitionFile(config.haveMemory() && states));
}

std::string outputFileHeader(const PartitionResult& result, bool states)
{
  const auto& config = result.config();
  const auto& run = result.run;
  // An interrupted run has completed fewer trials than its settings ask for. The seed of each
  // trial comes from the seed of the run and the offset, so both are needed to run it again.
  return fmt::format(FMT_STRING("# v{}\n"
                                "# ./Infomap {}\n"
                                "# started at {}\n"
                                "# completed in {:g} s\n"
                                "# trials {} of {}\n"
                                "# seed {}{}\n"
                                "# partitioned into {} levels with {} top modules\n"
                                "# codelength {:g} bits\n"
                                "# relative codelength savings {:g}%\n"
                                "# flow model {}"),
                     INFOMAP_VERSION,
                     config.parsedString,
                     text::stringify(run.startDate),
                     run.elapsedTime.getElapsedTimeInSec(),
                     run.codelengths.size(),
                     config.numTrials,
                     run.seed(config),
                     config.trialOffset == 0 ? std::string() : fmt::format(FMT_STRING(" offset {}"), config.trialOffset),
                     result.numLevels(),
                     result.tree().numTopModules(),
                     result.partition.getHierarchicalCodelength(),
                     result.partition.relativeCodelengthSavings() * 100,
                     flowModelToString(config.flowModel))
      + fingerprintLines(run.identities)
      + networkLines(result, states)
#if INFOMAP_FEATURE_LOSSY_MAP_EQUATION
      + lossyLines(result)
#endif
      ;
}

} // namespace infomap
