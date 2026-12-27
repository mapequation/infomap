/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef CONFIG_RULES_H_
#define CONFIG_RULES_H_

namespace infomap {

struct Config;

/**
 * Settle what follows from the settings together: options that imply others, defaults that depend
 * on them, and combinations that are refused with an exception. Applies in the same way to settings
 * from flags and to those that a program has set in the struct, and can be applied again.
 */
void applyConfigRules(Config& config);

} // namespace infomap

#endif // CONFIG_RULES_H_
