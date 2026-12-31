/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "FileSystem.h"
#include "InfomapError.h"
#include "SafeFile.h"
#include "format.h"

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <stdexcept>
#include <vector>

#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <unistd.h>
#endif

namespace infomap {

namespace {

  std::string stripTrailingPathSeparators(std::string path)
  {
    while (path.size() > 1 && (path.back() == '/' || path.back() == '\\'))
      path.pop_back();
    return path;
  }

#ifdef _WIN32
  bool isWindowsPathRoot(const std::string& path)
  {
    // Drive root, e.g. "C:".
    if (path.size() == 2 && path[1] == ':')
      return true;
    // UNC root, e.g. "\\server" or "\\server\share": leading "\\" with at most one
    // path separator after it. Recursing/creating above this point is invalid.
    if (path.size() >= 2 && (path[0] == '\\' || path[0] == '/') && (path[1] == '\\' || path[1] == '/')) {
      const auto rest = path.substr(2);
      const auto firstSep = rest.find_first_of("/\\");
      if (firstSep == std::string::npos)
        return true;
      return rest.find_first_of("/\\", firstSep + 1) == std::string::npos;
    }
    return false;
  }
#endif

  std::string foldSeparators(const std::string& path)
  {
    std::string folded;
    folded.reserve(path.size());
    for (char c : path) {
      const char separator = c == '\\' ? '/' : c;
#ifdef _WIN32
      // Keep a leading "//". On Windows that prefix is the whole difference
      // between a UNC path ("\\server\share\x") and a root-relative one
      // ("\server\share\x"), which name different files; folding them together
      // would refuse a run that overwrites nothing. POSIX has no such
      // distinction -- Linux and macOS resolve "//x" to "/x" -- so there the
      // collapse stays unconditional.
      const bool atUncPrefix = folded.size() == 1 && folded[0] == '/';
#else
      const bool atUncPrefix = false;
#endif
      if (separator == '/' && !folded.empty() && folded.back() == '/' && !atUncPrefix)
        continue;
      folded.push_back(separator);
    }
    return folded;
  }

  bool isAbsolutePath(const std::string& folded)
  {
    if (folded.empty())
      return false;
    if (folded[0] == '/') // POSIX, and a Windows root-relative path
      return true;
#ifdef _WIN32
    // "C:/...". Only on Windows: on POSIX "a:/b" is a relative path into a
    // directory named "a:", and calling it absolute would skip the anchoring.
    const char drive = folded[0];
    const bool isDriveLetter = (drive >= 'A' && drive <= 'Z') || (drive >= 'a' && drive <= 'z');
    return folded.size() >= 3 && isDriveLetter && folded[1] == ':' && folded[2] == '/';
#else
    return false;
#endif
  }

  // Relative paths on both sides of the comparison resolve against the working
  // directory, and the preflight runs before anything can chdir, so reading it
  // once is enough.
  const std::string& workingDirectory()
  {
    static const std::string cwd = currentWorkingDirectory();
    return cwd;
  }

} // namespace

bool pathExists(const std::string& path)
{
  struct stat info;
  return stat(path.c_str(), &info) == 0;
}

// The buffer grows for a long path. It stops at 64 KiB, past the limit of every platform, where the
// call must be failing for another reason.
std::string currentWorkingDirectory()
{
  for (std::size_t size = 512; size <= 65536; size *= 2) {
    std::vector<char> buffer(size);
#ifdef _WIN32
    const char* result = _getcwd(buffer.data(), static_cast<int>(buffer.size()));
#else
    const char* result = getcwd(buffer.data(), buffer.size());
#endif
    if (result != nullptr)
      return std::string(buffer.data());
    if (errno != ERANGE)
      break;
  }
  return std::string();
}

bool isDirectory(const std::string& path)
{
  struct stat info;
  if (stat(path.c_str(), &info) != 0)
    return false;
  return (info.st_mode & S_IFDIR) != 0;
}

void ensureDirectoryExists(const std::string& directory)
{
  if (directory.empty() || isDirectory(directory))
    return;

  const auto normalized = stripTrailingPathSeparators(directory);
#ifdef _WIN32
  // Never try to create a drive or UNC share root; assume it exists. If it truly
  // does not, creating a child below will fail with a clear error instead.
  if (isWindowsPathRoot(normalized))
    return;
#endif
  const auto separator = normalized.find_last_of("/\\");
  if (separator != std::string::npos) {
    const auto parent = normalized.substr(0, separator);
    if (!parent.empty())
      ensureDirectoryExists(parent);
  }

#ifdef _WIN32
  const auto created = _mkdir(normalized.c_str());
#else
  const auto created = mkdir(normalized.c_str(), 0777);
#endif
  if (created != 0 && !isDirectory(normalized)) {
    throw InfomapError(ExitCode::OutputError, fmt::format(FMT_STRING("Can't create output directory '{}'."), directory));
  }
}

bool isDirectoryWritable(const std::string& directory)
{
  const auto path = fmt::format(FMT_STRING("{}_1nf0m4p_.tmp"), directory);
  try {
    SafeOutFile out(path);
  } catch (const std::runtime_error&) {
    return false;
  }
  std::remove(path.c_str());
  return true;
}

std::string normalizePathForComparison(const std::string& path)
{
  std::string folded = foldSeparators(path);
  if (!folded.empty() && !isAbsolutePath(folded)) {
    const std::string& cwd = workingDirectory();
    if (!cwd.empty())
      folded = foldSeparators(cwd + "/" + folded);
  }

  std::string result;
  result.reserve(folded.size());
  for (std::size_t i = 0; i < folded.size();) {
    const bool atSegmentStart = i == 0 || folded[i - 1] == '/';
    if (atSegmentStart && folded.compare(i, 2, "./") == 0) {
      i += 2;
      continue;
    }
    result.push_back(folded[i]);
    ++i;
  }
  return result;
}

bool replacesFile(const std::string& output, const std::string& input)
{
  if (normalizePathForComparison(output) == normalizePathForComparison(input))
    return true;
#ifdef _WIN32
  return false; // stat gives no file identity there
#else
  // SafeOutFile renames its file to output, which replaces the entry there and not what it links to
  struct stat outputInfo;
  struct stat inputInfo;
  return lstat(output.c_str(), &outputInfo) == 0 && stat(input.c_str(), &inputInfo) == 0
      && outputInfo.st_dev == inputInfo.st_dev && outputInfo.st_ino == inputInfo.st_ino;
#endif
}

} // namespace infomap
