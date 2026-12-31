/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MEMORYUSAGE_H_
#define MEMORYUSAGE_H_

namespace infomap {

// The most memory that the process has had, in bytes, or 0 if the system does not tell
unsigned long long peakRssBytes();

} // namespace infomap

#endif // MEMORYUSAGE_H_
