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

namespace infomap {

// Scripts that let the shell complete the options and file names after `Infomap` on the command
// line. The user loads them, so they only know the options of this version.

std::string bashCompletion(const Options& options);

std::string zshCompletion(const Options& options);

} // namespace infomap

#endif // SHELL_COMPLETION_H_
