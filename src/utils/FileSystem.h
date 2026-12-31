/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef FILE_SYSTEM_H_
#define FILE_SYSTEM_H_

#include <string>

namespace infomap {

// What Infomap needs of the file system, on POSIX and on Windows. The standard library has it from C++17.

bool pathExists(const std::string& path);
bool isDirectory(const std::string& path);

// Tries to write a file in the directory, which must end with a separator
bool isDirectoryWritable(const std::string& directory);

// Creates the directory and those above it that are missing. Throws an InfomapError(OutputError) if it can't.
void ensureDirectoryExists(const std::string& directory);

// An empty string if it can not be read
std::string currentWorkingDirectory();

/**
 * The path in a form where two paths to the same file mostly compare equal: absolute, with '/' as the
 * only separator, and without repeated separators and "./". Symbolic links, "..", and the case of
 * letters on Windows are left, so two paths can name the same file and differ, but two that are
 * equal always name the same file.
 */
std::string normalizePathForComparison(const std::string& path);

/**
 * Whether writing a file at output would replace the existing file input. Besides equal paths, on
 * POSIX it compares the file that input names with the one now at output, which also sees "..",
 * directories reached through a symbolic link, and an input that is a link to the output. An output
 * that is itself a symbolic link does not count, as writing it replaces the link and not its target.
 */
bool replacesFile(const std::string& output, const std::string& input);

// Whether a path given for a report stands for the standard output
inline bool isStandardOutput(const std::string& path) { return path == "-"; }

} // namespace infomap

#endif // FILE_SYSTEM_H_
