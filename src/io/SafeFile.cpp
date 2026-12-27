/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "SafeFile.h"
#include "FileSystem.h"
#include "InfomapError.h"
#include "../utils/format.h"

#include <atomic>
#include <cstdio>
#include <ctime>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace infomap {

namespace {

  // Not the same for two files that are written at the same time, by one process or by several
  std::string temporaryFilename(const std::string& filename)
  {
    static std::atomic<unsigned int> counter { 0 };
#ifdef _WIN32
    const auto processId = static_cast<unsigned int>(_getpid());
#else
    const auto processId = static_cast<unsigned int>(getpid());
#endif
    return fmt::format(FMT_STRING("{}.tmp.{}.{}.{}"), filename, processId, static_cast<unsigned long long>(std::time(nullptr)), counter.fetch_add(1));
  }

} // namespace

SafeOutFile::SafeOutFile(const std::string& filename, std::ios_base::openmode mode, bool overwrite)
    : m_filename(filename),
      m_temporaryFilename(temporaryFilename(filename)),
      m_overwrite(overwrite)
{
  refuseToReplace();
  open(m_temporaryFilename, mode);
  if (fail())
    throw InfomapError(ExitCode::OutputError, fmt::format(FMT_STRING("Cannot open file '{}'. Check that the directory you are writing to exists and that you have write permissions."), filename));
}

SafeOutFile::~SafeOutFile()
{
  if (is_open())
    close();
  if (!m_committed)
    std::remove(m_temporaryFilename.c_str());
}

void SafeOutFile::commit()
{
  if (m_committed)
    return;

  flush();
  if (fail())
    abandon("write");
  close();
  if (fail())
    abandon("close");

  // Checked again, as it can have been written in the meantime. If so, the destructor removes ours.
  refuseToReplace();
#ifdef _WIN32
  std::remove(m_filename.c_str()); // rename() does not replace a file there
#endif
  if (std::rename(m_temporaryFilename.c_str(), m_filename.c_str()) != 0)
    abandon("replace");
  m_committed = true;
}

void SafeOutFile::refuseToReplace() const
{
  if (!m_overwrite && pathExists(m_filename))
    throw InfomapError(ExitCode::OutputError, fmt::format(FMT_STRING("Output file already exists: '{}'"), m_filename));
}

void SafeOutFile::abandon(const char* reason)
{
  if (is_open())
    close();
  std::remove(m_temporaryFilename.c_str());
  throw InfomapError(ExitCode::OutputError, fmt::format(FMT_STRING("Cannot {} file '{}'."), reason, m_filename));
}

} // namespace infomap
