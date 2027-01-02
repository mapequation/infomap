/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INPUT_IDENTITY_H_
#define INPUT_IDENTITY_H_

#include <string>

namespace infomap {

// Identity of one input file: path as given, size, mtime, and a hash of the
// whole content (XXH64, one streaming pass). Empty when no file is known
// (an in-memory network built through the bindings).
struct InputIdentity {
  std::string path;
  unsigned long long size = 0;
  long long mtime = 0;
  std::string hash;

  bool known() const { return !hash.empty(); }
};

} // namespace infomap

#endif // INPUT_IDENTITY_H_
