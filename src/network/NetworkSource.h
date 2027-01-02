/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef NETWORK_SOURCE_H_
#define NETWORK_SOURCE_H_

#include "InputIdentity.h"

namespace infomap {

/**
 * The file that identifies a network, which is one that all of it was read from.
 *
 * A network that several files or build calls have added to has no such file. Naming one of
 * them would say that the result of a run is from a network that it is not from.
 *
 * The identity is of the bytes that were parsed, and not of the file when the run starts, as
 * the file can have been edited or deleted since.
 */
class NetworkSource {
public:
  // The network is emptied
  void clear() { *this = NetworkSource(); }

  void addFile(const InputIdentity& identity)
  {
    ++m_numFiles;
    m_identity = m_numFiles == 1 && !m_hasOther ? identity : InputIdentity();
  }

  // Something else than a whole file: a build call, or a part of a file that could not be parsed
  void addOther()
  {
    if (m_hasOther) return; // comes for every link that is added
    m_hasOther = true;
    m_identity = InputIdentity();
  }

  // Not known if there is no such file
  const InputIdentity& identity() const noexcept { return m_identity; }

private:
  InputIdentity m_identity;
  unsigned int m_numFiles = 0;
  bool m_hasOther = false;
};

} // namespace infomap

#endif // NETWORK_SOURCE_H_
