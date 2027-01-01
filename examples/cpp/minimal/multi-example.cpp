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
#include <Infomap.h>

void printClusters(infomap::InfomapWrapper& infomap)
{
  std::cout << "\nClusters:\n#layer node clusterIndex:\n";

  for (auto it = infomap.iterTree(); !it.isEnd(); ++it) {
    if (it->isLeaf())
      std::cout << it->layerId << " " << it->physicalId << " " << it.moduleIndex() << '\n';
  }
}

int main(int argc, char** argv)
{
  infomap::InfomapWrapper infomapWrapper("--two-level -N2");

  // from (layer physical) to (layer physical) weight
  auto& network = infomapWrapper.network();
  network.addMultilayerLink({ 2, 1 }, { 1, 2 }, 1.0);
  network.addMultilayerLink({ 1, 2 }, { 2, 1 }, 1.0);
  network.addMultilayerLink({ 3, 2 }, { 2, 3 }, 1.0);

  infomapWrapper.run();

  printClusters(infomapWrapper);
}
