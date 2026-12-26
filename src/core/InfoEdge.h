/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INFOEDGE_H_
#define INFOEDGE_H_

namespace infomap {

class InfoNode;

/**
 * One entry in a node's list of out-edges or in-edges: the node at the other end
 * and the flow on the link. Each link is listed once at both of its ends, so the
 * search walks a node's links through one block of memory.
 */
struct InfoEdge {
  InfoNode* neighbour;
  double flow;
};

} // namespace infomap

#endif // INFOEDGE_H_
