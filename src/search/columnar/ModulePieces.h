/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef MODULEPIECES_H_
#define MODULEPIECES_H_

#include "../../core/IdVector.h"

#include <cassert>

namespace infomap {

class ColumnarProblem;
class ColumnarStack;

/**
 * The modules of a level in pieces, to find out if a piece belongs in another module.
 *
 * A unit that moves alone can make the codelength longer although a group of them would make it
 * shorter, so what the pieces are decides what can be found.
 */
struct ModulePieces {
  IdVector<int> pieceOfUnit; // Of the units in the modules
  IdVector<int> module; // Of each piece

  int size() const { return static_cast<int>(module.size()); }

  // Add a piece with no units yet, and return its number
  int add(int moduleOfPiece)
  {
    module.push_back(moduleOfPiece);
    return size() - 1;
  }
};

// The units that are in the same module and also have the same label are one piece
ModulePieces piecesWithSameLabel(const IdVector<int>& label, const IdVector<int>& moduleOfUnit, int numModules);

/**
 * The leaf nodes of a module that share an attribute, such as their physical node, and have most of
 * their links to the same other module are one piece. The rest of each module is one piece.
 *
 * With a codebook for the attribute, a leaf node pays for leaving the others with the same one
 * behind. That can keep it in the wrong module, and all the others with it. As a group they pay it
 * once, or not at all.
 * @return no pieces if there is no such group with more than one leaf node
 */
ModulePieces piecesWithSameAttribute(const ColumnarStack& stack, const ColumnarProblem& problem);

} // namespace infomap

#endif // MODULEPIECES_H_
