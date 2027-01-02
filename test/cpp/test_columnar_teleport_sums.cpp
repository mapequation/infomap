#include "vendor/doctest.h"

#include "core/columnar/ColumnarBoundaryFlow.h"
#include "core/columnar/ColumnarLevel.h"
#include "core/columnar/ColumnarTeleportSums.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <map>
#include <numeric>
#include <random>
#include <set>
#include <vector>

TEST_CASE("Columnar: the teleportation between modules in many layers follows moves and merges [fast][core][flow][columnar]")
{
  // With this many modules and layers each module has a list of its layers, and with few it is a table
  for (const int numLayers : { 5, 1500 }) {
    CAPTURE(numLayers);
    constexpr int numUnits = 1000;
    infomap::ColumnarLevel units;
    units.n = numUnits;
    for (auto* column : { &units.flow, &units.enter, &units.exit, &units.teleFlow, &units.teleWeight })
      column->assign(numUnits, 0.0);
    units.outStart.assign(numUnits + 1, 0);
    units.inStart.assign(numUnits + 1, 0);
    std::mt19937 random(7);
    const auto below = [&](int n) { return static_cast<int>(random() % static_cast<unsigned int>(n)); };
    units.layerStart.push_back(0);
    for (int unit = 0; unit < numUnits; ++unit) {
      std::set<int> layers;
      while (layers.size() < 3)
        layers.insert(below(unit < 50 ? 5 : numLayers)); // The first units have layers in common
      for (const int layer : layers) {
        units.layerId.push_back(layer);
        units.layerTeleFlow.push_back(below(100) / 100.0);
        units.layerTeleWeight.push_back(below(100) / 50.0 - 1.0);
      }
      units.layerStart.push_back(static_cast<int>(units.layerId.size()));
    }
    std::vector<int> moduleOf(numUnits);
    std::iota(moduleOf.begin(), moduleOf.end(), 0);

    const auto expected = [&](int a, int b) {
      std::map<int, std::array<double, 4>> layers; // Flow and weight in a, and in b
      for (int unit = 0; unit < numUnits; ++unit) {
        for (int k = units.layerStart[unit]; k < units.layerStart[unit + 1]; ++k) {
          for (const int side : { 0, 1 }) {
            if (moduleOf[static_cast<std::size_t>(unit)] != (side == 0 ? a : b))
              continue;
            auto& sums = layers[units.layerId[k]];
            sums[static_cast<std::size_t>(2 * side)] += units.layerTeleFlow[k];
            sums[static_cast<std::size_t>(2 * side + 1)] += units.layerTeleWeight[k];
          }
        }
      }
      double sum = 0.0;
      for (const auto& layer : layers)
        sum += layer.second[0] * layer.second[3] + layer.second[2] * layer.second[1];
      return sum;
    };

    infomap::TeleportSums sums;
    sums.reset(infomap::ColumnarBoundaryFlow::forLeaves(units, false, true), units);
    for (int unit = 10; unit < 50; ++unit) {
      sums.move(units, unit, unit, unit % 10);
      moduleOf[static_cast<std::size_t>(unit)] = unit % 10;
    }
    sums.merge(8, 3);
    sums.merge(9, 3);
    std::replace(moduleOf.begin(), moduleOf.end(), 8, 3);
    std::replace(moduleOf.begin(), moduleOf.end(), 9, 3);
    for (int a = 0; a < 8; ++a) {
      for (int b = 0; b < a; ++b)
        CHECK(sums.betweenModules(a, b) == doctest::Approx(expected(a, b)).epsilon(1e-10));
      CHECK(sums.between(units, 60 + a, a) == doctest::Approx(expected(60 + a, a)).epsilon(1e-10));
    }
    CHECK(sums.betweenModules(8, 3) == doctest::Approx(0.0));
  }
}
