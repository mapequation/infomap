/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef NETWORK_BUILDER_H_
#define NETWORK_BUILDER_H_

#include "InputIdentity.h"

#include <string>

namespace infomap {

class Network;

// Both return the identity of the bytes they parsed.
InputIdentity buildNetworkFromInput(Network& network, const std::string& filename);
InputIdentity buildMetaDataFromInput(Network& network, const std::string& filename);

} // namespace infomap

#endif // NETWORK_BUILDER_H_
