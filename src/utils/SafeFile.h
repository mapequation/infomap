/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef SAFEFILE_H_
#define SAFEFILE_H_

#include <fstream>
#include <ios>
#include <string>

namespace infomap {

/**
 * A file that appears under its name only when it is complete. It is written under a temporary name
 * beside the target, commit() puts it in place, and without that it is removed.
 *
 * Throws an InfomapError(OutputError) if the file can not be written, or if it exists and may not be
 * replaced.
 */
class SafeOutFile : public std::ofstream {
public:
  explicit SafeOutFile(const std::string& filename, std::ios_base::openmode mode = std::ios_base::out, bool overwrite = true);
  ~SafeOutFile() override;

  void commit();

private:
  void refuseToReplace() const;
  [[noreturn]] void abandon(const char* reason);

  std::string m_filename;
  std::string m_temporaryFilename;
  bool m_overwrite = true;
  bool m_committed = false;
};

} // namespace infomap

#endif // SAFEFILE_H_
