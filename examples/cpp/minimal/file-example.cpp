/**********************************************************************************

 Infomap software package for multi-level network clustering

 Copyright (c) 2013, 2014 Daniel Edler, Martin Rosvall

 For more information, see <http://www.mapequation.org>


 This file is part of Infomap software package.

 Infomap software package is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 Infomap software package is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with Infomap software package.  If not, see <http://www.gnu.org/licenses/>.

**********************************************************************************/

#include <iostream>
#include <string>
#include <Infomap.h>

// The path has the module of the node on each level, and last its place in the finest module
void printPaths(infomap::Infomap& infomap)
{
  std::cout << "\nTree:\n#path nodeId\n";

  for (auto it = infomap.iterLeafNodes(); !it.isEnd(); ++it) {
    const char* separator = "";
    for (unsigned int index : it.path()) {
      std::cout << separator << index;
      separator = ":";
    }
    std::cout << " " << it->physicalId << '\n';
  }
}

int main()
{
  std::string inputFilename = "../../networks/ninetriangles.net";
  std::cout << "Cluster '" << inputFilename << "'...\n";

  infomap::Infomap im("-v");

  im.network().readInputData(inputFilename);

  im.run();

  std::cout << "Done. Codelength: " << im.codelength() << " in "
            << im.numTopModules() << " top modules and "
            << im.numLevels() << " levels\n";
  printPaths(im);

  std::cout << "\nWrote " << im.writeTree("ninetriangles.tree") << "\n";
}
