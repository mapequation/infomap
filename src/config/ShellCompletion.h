/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef SHELL_COMPLETION_H_
#define SHELL_COMPLETION_H_

#include "CommandLineOption.h"

#include <string>
#include <vector>

namespace infomap {

// Scripts that let the shell complete the options and file names after `Infomap` on the command
// line. The user loads them, so they only know the options of this version.

// The shells there is a script for
std::vector<std::string> completionShells();

// Throws if there is none for the shell
std::string completionScript(const std::string& shell, const Options& options);

} // namespace infomap

#endif // SHELL_COMPLETION_H_
