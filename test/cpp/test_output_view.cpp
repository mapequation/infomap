#include "vendor/doctest.h"

#include "Infomap.h"
#include "output/Output.h"
#include "output/RunMetadata.h"
#include "output/OutputView.h"
#include "utils/convert.h"

#include "TestUtils.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using infomap::InfomapWrapper;

struct ProjectedLeaf {
  unsigned int stateId = 0;
  unsigned int physicalId = 0;
  unsigned int layerId = 0;
  unsigned int moduleId = 0;
  double flow = 0.0;
  std::string name;
};

std::vector<ProjectedLeaf> leafRows(InfomapWrapper& im, bool states)
{
  infomap::OutputView view(im.result(), states);
  std::vector<ProjectedLeaf> rows;
  view.forEachLeaf(1, infomap::OutputLeafPolicy::HideBipartite, [&](const infomap::OutputLeafRow& row) {
    rows.push_back({ row.stateId, row.physicalId, row.layerId, row.moduleId, row.flow, row.name });
  });
  std::sort(rows.begin(), rows.end(), [](const ProjectedLeaf& lhs, const ProjectedLeaf& rhs) {
    return std::make_pair(lhs.stateId, lhs.physicalId) < std::make_pair(rhs.stateId, rhs.physicalId);
  });
  return rows;
}

std::unique_ptr<InfomapWrapper> runTwoTriangles()
{
  return infomap::test::makeRunningInfomap(
      [&](InfomapWrapper& infomap) { infomap::test::addEdgeFixtureLinks(infomap, "graphs/twotriangles_unweighted.edges"); });
}

std::string outputPath(const std::string& name)
{
  return "output_view_" + name;
}

void removeOutput(const std::string& path)
{
  std::remove(path.c_str());
}

// Two 4-cliques joined by two links, one listed from each side, so the stored
// directions of the links between the modules disagree.
void addTwoCliquesLinkedBothWays(InfomapWrapper& infomap)
{
  for (unsigned int offset : { 0u, 4u }) {
    for (unsigned int i = 1; i <= 4; ++i) {
      for (unsigned int j = i + 1; j <= 4; ++j) {
        infomap.addLink(offset + i, offset + j);
      }
    }
  }
  infomap.addLink(4, 5);
  infomap.addLink(7, 2);
}

struct ModuleLinkRow {
  double enterFlow = 0.0;
  double exitFlow = 0.0;
  std::map<std::pair<unsigned int, unsigned int>, double> links; // By source and target
};

std::map<std::string, ModuleLinkRow> moduleLinkRows(InfomapWrapper& im)
{
  infomap::OutputView view(im.result(), false);
  std::map<std::string, ModuleLinkRow> rows;
  view.forEachModule([&](const infomap::OutputModuleRow& module) {
    const auto path = module.path.empty() ? "root" : infomap::text::stringify(module.path, ":");
    rows[path] = { module.enterFlow, module.exitFlow, {} };
    for (const auto& link : module.links)
      rows[path].links[{ link.source, link.target }] = link.flow;
    CHECK(rows[path].links.size() == module.links.size());
  });
  return rows;
}

} // namespace

TEST_CASE("OutputView projects first-order leaf rows [fast][core][output]")
{
  auto im = runTwoTriangles();

  const auto rows = leafRows(*im, false);

  REQUIRE(rows.size() == 6);
  for (const auto& row : rows) {
    CHECK(row.stateId == row.physicalId);
    CHECK(row.moduleId > 0);
    CHECK(row.flow > 0.0);
    CHECK(row.name == std::to_string(row.physicalId));
  }
}

TEST_CASE("OutputView projects state leaf rows separately from physical ids [fast][core][output]")
{
  auto im = infomap::test::makeRunningInfomap(
      [&](InfomapWrapper& infomap) { infomap::test::readNetworkFixture(infomap, "states.net"); });

  const auto physicalRows = leafRows(*im, false);
  const auto stateRows = leafRows(*im, true);

  std::set<unsigned int> physicalIdsFromStates;
  for (const auto& row : stateRows) {
    physicalIdsFromStates.insert(row.physicalId);
  }

  CHECK(physicalRows.size() <= stateRows.size());
  CHECK(stateRows.size() == 6);
  CHECK(physicalIdsFromStates.size() == 5);
}

TEST_CASE("OutputView preserves multilayer layer ids in state projection [fast][core][output]")
{
  auto im = infomap::test::makeRunningInfomap(
      [&](InfomapWrapper& infomap) { infomap::test::readNetworkFixture(infomap, "multilayer.net"); });

  infomap::OutputView view(im->result(), true);
  bool foundLayer = false;
  view.forEachLeaf(1, infomap::OutputLeafPolicy::HideBipartite, [&](const infomap::OutputLeafRow& row) {
    if (row.layerId != 0) {
      foundLayer = true;
    }
  });

  CHECK(view.isMultilayer());
  CHECK(foundLayer);
}

TEST_CASE("OutputView applies bipartite leaf filtering [fast][core][output]")
{
  auto im = infomap::test::makeRunningInfomap(
      [&](InfomapWrapper& infomap) { infomap.readInputData(infomap::test::repoPath("examples/networks/bipartite.net")); });
  im->getConfig().hideBipartiteNodes = true;

  infomap::OutputView view(im->result(), false);
  std::vector<unsigned int> physicalIds;
  view.forEachLeaf(1, infomap::OutputLeafPolicy::HideBipartite, [&](const infomap::OutputLeafRow& row) {
    physicalIds.push_back(row.physicalId);
  });

  std::sort(physicalIds.begin(), physicalIds.end());
  CHECK(physicalIds == std::vector<unsigned int> { 1, 2, 3 });
}

TEST_CASE("The tree header records how many trials produced it [fast][core][output]")
{
  // The header recorded the requested --num-trials and an elapsed time but never the
  // trials that actually ran, so the artifact an interrupted run leaves behind was
  // indistinguishable from a complete search (#906).
  auto im = infomap::test::makeRunningInfomap(
      [&](InfomapWrapper& infomap) { infomap.readInputData(infomap::test::repoPath("examples/networks/twotriangles.net")); },
      "--num-trials 3");

  const std::string treePath = "trial_count_header.tree";
  std::remove(treePath.c_str());
  infomap::writeTree(im->result(), treePath, false);

  const auto tree = infomap::test::readTextFile(treePath);
  CHECK(tree.find("# trials 3 of 3") != std::string::npos);

  std::remove(treePath.c_str());
}

TEST_CASE("The tree header records the input fingerprint and the config fingerprint [fast][core][output]")
{
  // The header had the seed (#1055) but nothing identifying the input, so a
  // published .tree could not say which of the day's network.net versions it came
  // from (#1026). The fingerprint is the whole-content hash the manifest records.
  const auto networkPath = infomap::test::repoPath("examples/networks/twotriangles.net");
  auto im = infomap::test::makeRunningInfomap(
      [&](InfomapWrapper& infomap) { infomap.readInputData(networkPath); });

  const std::string treePath = "input_fingerprint_header.tree";
  std::remove(treePath.c_str());
  infomap::writeTree(im->result(), treePath, false);
  const auto tree = infomap::test::readTextFile(treePath);
  std::remove(treePath.c_str());

  const auto identity = infomap::inputIdentity(networkPath);
  CHECK(identity.known());
  CHECK(identity.hash.size() == 16);
  CHECK(tree.find("# input fingerprint " + identity.hash + " (" + std::to_string(identity.size) + " bytes)") != std::string::npos);
  CHECK(tree.find("# config fingerprint " + infomap::configFingerprint(im->getConfig())) != std::string::npos);
  // Not used by this run, so not claimed by its header.
  CHECK(tree.find("# cluster data fingerprint") == std::string::npos);
  CHECK(tree.find("# meta data fingerprint") == std::string::npos);

  // The same record, programmatically.
  const auto provenance = im->provenanceJson();
  CHECK(provenance.find("\"hash\":\"" + identity.hash + "\"") != std::string::npos);
  CHECK(provenance.find("\"clusterData\":null") != std::string::npos);
}

TEST_CASE("An in-memory network has no input identity, and its header says nothing about one [fast][core][output]")
{
  auto im = infomap::test::makeRunningInfomap([&](InfomapWrapper& infomap) {
    infomap.addLink(1, 2);
    infomap.addLink(2, 3);
    infomap.addLink(3, 1);
  });

  const std::string treePath = "in_memory_header.tree";
  std::remove(treePath.c_str());
  infomap::writeTree(im->result(), treePath, false);
  const auto tree = infomap::test::readTextFile(treePath);
  std::remove(treePath.c_str());

  CHECK(tree.find("# input fingerprint") == std::string::npos);
  CHECK(tree.find("# config fingerprint ") != std::string::npos);
  CHECK(im->provenanceJson().find("\"input\":null") != std::string::npos);
}

TEST_CASE("The input fingerprint covers the whole file [fast][core][output]")
{
  // It used to hash the size plus the first and last 64 KiB, which was blind to
  // a same-size edit anywhere in the interior of a file larger than 128 KiB --
  // the edit-and-rerun case the fingerprint exists to catch (#1026).
  const std::string a = "fingerprint_a.net";
  const std::string b = "fingerprint_b.net";
  {
    std::string body(200 * 1024, 'x');
    std::ofstream(a, std::ios::binary) << body;
    body[body.size() / 2] = 'y';
    std::ofstream(b, std::ios::binary) << body;
  }
  const auto identityA = infomap::inputIdentity(a);
  const auto identityB = infomap::inputIdentity(b);
  std::remove(a.c_str());
  std::remove(b.c_str());

  CHECK(identityA.size == identityB.size);
  CHECK(identityA.hash != identityB.hash);
  CHECK(infomap::inputIdentity("").known() == false);
}

TEST_CASE("The input fingerprint is XXH64 of the file content [fast][core][output]")
{
  // The value `xxhsum -H64` prints for the same file (#1167). The lengths cover
  // the short-input path, a remainder of 8 + 4 + 3 bytes after whole stripes,
  // and a file longer than one read chunk.
  const auto alphabet = [](std::size_t length) {
    std::string body(length, ' ');
    for (std::size_t i = 0; i < length; ++i)
      body[i] = static_cast<char>('a' + i % 26);
    return body;
  };
  const std::vector<std::pair<std::string, std::string>> cases = {
    { "", "ef46db3751d8e999" },
    { "abc", "44bc2cf5ad770999" },
    { alphabet(1007), "b9b71e9fae244e6d" },
    { alphabet(70000), "7fe3374511863fe6" },
  };
  const std::string path = "fingerprint_xxh64.net";
  for (const auto& c : cases) {
    std::ofstream(path, std::ios::binary) << c.first;
    CAPTURE(c.first.size());
    CHECK(infomap::inputIdentity(path).hash == c.second);
  }
  std::remove(path.c_str());
}

TEST_CASE("A node name with a quote survives the tree and csv writers [fast][core][output][parser]")
{
  // The writers emit the name between quotes with no escaping. The csv row then had one
  // more column than its header, and Infomap could not read back its own .tree at all --
  // "Couldn't parse node id" -- because the parser read up to the *first* quote (#908).
  auto im = infomap::test::makeRunningInfomap([&](InfomapWrapper& infomap) {
    infomap.readInputData(infomap::test::networkFixturePath("quoted_name.net"));
  });

  const std::string treePath = "quoted_name_roundtrip.tree";
  const std::string csvPath = "quoted_name_roundtrip.csv";
  std::remove(treePath.c_str());
  std::remove(csvPath.c_str());

  infomap::writeTree(im->result(), treePath, false);
  infomap::writeCsvTree(im->result(), csvPath, false);

  const auto tree = infomap::test::readTextFile(treePath);
  const auto csv = infomap::test::readTextFile(csvPath);

  // The tree keeps the name verbatim; the csv doubles the quote, per RFC 4180.
  CHECK(tree.find("\"gene \"X\", alias\"") != std::string::npos);
  CHECK(csv.find("\"gene \"\"X\"\", alias\"") != std::string::npos);

  // Every csv row has the same number of fields as the header.
  std::istringstream csvStream(csv);
  std::string headerLine;
  REQUIRE(std::getline(csvStream, headerLine));
  const auto countFields = [](const std::string& line) {
    std::size_t fields = 1;
    bool inQuotes = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
      if (line[i] == '"') {
        const bool doubled = i + 1 < line.size() && line[i + 1] == '"';
        if (doubled)
          ++i;
        else
          inQuotes = !inQuotes;
      } else if (line[i] == ',' && !inQuotes) {
        ++fields;
      }
    }
    return fields;
  };
  const auto headerFields = countFields(headerLine);
  std::string row;
  unsigned int rows = 0;
  while (std::getline(csvStream, row)) {
    if (row.empty())
      continue;
    ++rows;
    CHECK(countFields(row) == headerFields);
  }
  CHECK(rows == 3);

  // And the tree reads back through the documented path: the parser takes the name from
  // the first quote to the last, the same rule the network parser uses.
  InfomapWrapper reader(infomap::test::defaultFlags("--no-infomap --cluster-data " + treePath));
  reader.readInputData(infomap::test::networkFixturePath("quoted_name.net"));
  CHECK_NOTHROW(reader.run());
  // Not checkRunSanity: this partition's codelength is exactly zero, which comes out as
  // a negative epsilon that the helper rejects. What matters here is that the file was
  // read at all and every node came back.
  CHECK(reader.numLeafNodes() == 3);

  std::remove(treePath.c_str());
  std::remove(csvPath.c_str());
}

TEST_CASE("Bipartite hiding is decided per output, not by the flow-tree flag [fast][core][output]")
{
  auto im = infomap::test::makeRunningInfomap(
      [&](InfomapWrapper& infomap) { infomap.readInputData(infomap::test::repoPath("examples/networks/bipartite.net")); });
  im->getConfig().hideBipartiteNodes = true;
  // Asking for the flow tree used to un-hide the feature nodes in the plain .tree as
  // well: one writer serves both files, so it consulted this global flag instead of
  // being told which file it was writing (#908).
  im->getConfig().printFlowTree = true;

  infomap::OutputView view(im->result(), false);
  auto physicalIdsWith = [&](infomap::OutputLeafPolicy policy) {
    std::vector<unsigned int> ids;
    view.forEachLeaf(1, policy, [&](const infomap::OutputLeafRow& row) { ids.push_back(row.physicalId); });
    std::sort(ids.begin(), ids.end());
    return ids;
  };

  CHECK(physicalIdsWith(infomap::OutputLeafPolicy::HideBipartite) == std::vector<unsigned int> { 1, 2, 3 });
  // The flow tree keeps them, because its link section refers to them.
  CHECK(physicalIdsWith(infomap::OutputLeafPolicy::KeepBipartite) == std::vector<unsigned int> { 1, 2, 3, 4, 5 });
}

TEST_CASE("OutputView owns module-link projection [fast][core][output]")
{
  auto im = runTwoTriangles();
  infomap::OutputView view(im->result(), false);

  const auto moduleLinks = view.moduleLinks();

  REQUIRE(!moduleLinks.empty());
  bool foundPositiveFlow = false;
  for (const auto& moduleEntry : moduleLinks) {
    for (const auto& linkEntry : moduleEntry.second) {
      CHECK(linkEntry.source != linkEntry.target);
      CHECK(linkEntry.flow >= 0.0);
      foundPositiveFlow = foundPositiveFlow || linkEntry.flow > 0.0;
    }
  }
  CHECK(foundPositiveFlow);
}

TEST_CASE("Undirected module links aggregate to one row per module pair [fast][core][output]")
{
  auto im = infomap::test::makeRunningInfomap(addTwoCliquesLinkedBothWays, "--two-level");
  REQUIRE(im->numTopModules() == 2);

  const auto rows = moduleLinkRows(*im);
  const auto& rootLinks = rows.at("root").links;
  REQUIRE(rootLinks.size() == 1);
  CHECK(rootLinks.begin()->first == std::make_pair(1U, 2U));
  // Both links between the cliques, both directions combined: 2 * w / W with W = 14.
  CHECK(rootLinks.begin()->second == doctest::Approx(2.0 / 14));
  // Without recorded teleportation, each direction carries half of that.
  for (const auto* module : { "1", "2" }) {
    CHECK(rows.at(module).enterFlow == doctest::Approx(1.0 / 14));
    CHECK(rows.at(module).exitFlow == doctest::Approx(1.0 / 14));
  }

  const auto ftreePath = outputPath("undirected.ftree");
  removeOutput(ftreePath);
  im->writeFlowTree(ftreePath);
  const auto ftreeText = infomap::test::readTextFile(ftreePath);
  CHECK(ftreeText.find("*Links undirected\n# link flow is both directions combined, one row per module pair\n") != std::string::npos);
  CHECK(ftreeText.find("*Links root 0 0 1 2\n1 2 0.142857\n") != std::string::npos);
  removeOutput(ftreePath);
}

TEST_CASE("A link is listed in the lowest module that holds both of its ends [fast][core][output]")
{
  // Leaves 5 and 6 are one level closer to the root than the others.
  const auto treePath = outputPath("uneven.tree");
  std::ofstream(treePath) << "1:1:1 0 \"1\" 1\n1:1:2 0 \"2\" 2\n1:2:1 0 \"3\" 3\n1:2:2 0 \"4\" 4\n2:1 0 \"5\" 5\n2:2 0 \"6\" 6\n";
  const auto addRing = [](InfomapWrapper& infomap) {
    for (unsigned int i = 1; i <= 6; ++i)
      infomap.addLink(i, i % 6 + 1);
  };
  auto im = infomap::test::makeRunningInfomap(addRing, "--no-infomap --cluster-data " + treePath);
  removeOutput(treePath);

  const auto rows = moduleLinkRows(*im);
  REQUIRE(rows.size() == 5);
  const auto firstToSecond = std::make_pair(1U, 2U);
  for (const auto& row : rows) {
    CAPTURE(row.first);
    REQUIRE(row.second.links.size() == 1);
    CHECK(row.second.links.begin()->first == firstToSecond);
    // Two of the six links, 4-5 and 6-1, join the top modules.
    CHECK(row.second.links.begin()->second == doctest::Approx(row.first == "root" ? 2.0 / 6 : 1.0 / 6));
  }
}

TEST_CASE("Module links are listed under the path of their module [fast][core][output]")
{
  // One chain through all the leaves, so each module holds one link fewer than it has
  // children. The leaf modules differ in size, so links under a wrong path show.
  const auto treePath = outputPath("chain.tree");
  unsigned int numNodes = 0;
  {
    std::ofstream tree(treePath);
    unsigned int size = 2;
    for (const auto* module : { "1:1", "1:2", "1:3", "2:1", "2:2", "3:1", "3:2", "3:3", "3:4" }) {
      for (unsigned int i = 1; i <= size; ++i) {
        ++numNodes;
        tree << module << ":" << i << " 0 \"\" " << numNodes << "\n";
      }
      ++size;
    }
  }
  const auto addChain = [&](InfomapWrapper& infomap) {
    for (unsigned int i = 1; i < numNodes; ++i)
      infomap.addLink(i, i + 1);
  };
  auto im = infomap::test::makeRunningInfomap(addChain, "--no-infomap --cluster-data " + treePath);
  removeOutput(treePath);

  infomap::OutputView view(im->result(), false);
  unsigned int numModules = 0;
  view.forEachModule([&](const infomap::OutputModuleRow& module) {
    CAPTURE(infomap::text::stringify(module.path, ":"));
    ++numModules;
    CHECK(module.links.size() == module.numChildren - 1);
  });
  CHECK(numModules == 13);
}

TEST_CASE("Many links between two modules are summed to one row [fast][core][output]")
{
  // Two groups of 60 nodes, with a link from every node to every node of the other group.
  const auto treePath = outputPath("two_groups.tree");
  {
    std::ofstream tree(treePath);
    for (unsigned int i = 1; i <= 60; ++i)
      tree << "1:" << i << " 0 \"\" " << i << "\n2:" << i << " 0 \"\" " << 60 + i << "\n";
  }
  const auto addLinks = [](InfomapWrapper& infomap) {
    for (unsigned int i = 1; i <= 60; ++i) {
      for (unsigned int j = 1; j <= 60; ++j)
        infomap.addLink(i, 60 + j);
    }
  };
  auto im = infomap::test::makeRunningInfomap(addLinks, "--no-infomap --cluster-data " + treePath);
  removeOutput(treePath);

  const auto rows = moduleLinkRows(*im);
  const auto& rootLinks = rows.at("root").links;
  REQUIRE(rootLinks.size() == 1);
  CHECK(rootLinks.begin()->second == doctest::Approx(1.0));
}

TEST_CASE("JSON output escapes node names [fast][core][output]")
{
  const auto jsonPath = outputPath("names.json");
  auto im = infomap::test::makeRunningInfomap([](InfomapWrapper& infomap) {
    infomap.addNode(1, "plain ~");
    infomap.addNode(2, "a\"b\\c\td");
    infomap.addNode(3, "\xc3\xa5");
    infomap.addLink(1, 2);
    infomap.addLink(2, 3);
  });
  im->writeJsonTree(jsonPath);
  const auto text = infomap::test::readTextFile(jsonPath);
  removeOutput(jsonPath);

  CHECK(text.find(R"("name":"plain ~",)") != std::string::npos);
  CHECK(text.find(R"("name":"a\"b\\c\td",)") != std::string::npos);
  CHECK(text.find("\"name\":\"\xc3\xa5\",") != std::string::npos);
}

TEST_CASE("JSON output replaces bytes of a node name that are not UTF-8 [fast][core][output]")
{
  // Latin-1, as in many older Pajek files. The JSON library threw, and the run ended without output.
  const auto jsonPath = outputPath("latin1_names.json");
  auto im = infomap::test::makeRunningInfomap([](InfomapWrapper& infomap) {
    infomap.addNode(1, "\xe5sa");
    infomap.addLink(1, 2);
  });
  im->writeJsonTree(jsonPath);
  const auto text = infomap::test::readTextFile(jsonPath);
  removeOutput(jsonPath);

  CHECK(text.find("\"name\":\"\xef\xbf\xbd"
                  "sa\",")
        != std::string::npos);
}

TEST_CASE("Module links under --flow-model undirdir are directed rows [fast][core][output]")
{
  auto im = infomap::test::makeRunningInfomap(addTwoCliquesLinkedBothWays, "--two-level --flow-model undirdir");
  REQUIRE(im->numTopModules() == 2);

  // The flow is undirected but the clustering is directed, so the two links between
  // the cliques stay separate rows, each one a module's exit flow.
  const auto rows = moduleLinkRows(*im);
  const auto& rootLinks = rows.at("root").links;
  REQUIRE(rootLinks.size() == 2);
  CHECK(rootLinks.at({ 1, 2 }) == doctest::Approx(rows.at("1").exitFlow));
  CHECK(rootLinks.at({ 2, 1 }) == doctest::Approx(rows.at("2").exitFlow));

  const auto ftreePath = outputPath("undirdir.ftree");
  removeOutput(ftreePath);
  im->writeFlowTree(ftreePath);
  const auto ftreeText = infomap::test::readTextFile(ftreePath);
  CHECK(ftreeText.find("*Links directed\n#*Links path enterFlow exitFlow numEdges numChildren\n") != std::string::npos);
  CHECK(ftreeText.find("both directions combined") == std::string::npos);
  removeOutput(ftreePath);

  const auto jsonPath = outputPath("undirdir.json");
  removeOutput(jsonPath);
  im->writeJsonTree(jsonPath);
  const auto jsonText = infomap::test::readTextFile(jsonPath);
  CHECK(jsonText.find("\"directed\":true") != std::string::npos);
  CHECK(jsonText.find("\"flowModel\":\"undirdir\"") != std::string::npos);
  removeOutput(jsonPath);
}

TEST_CASE("OutputView exposes serializable module rows for output adapters [fast][core][output]")
{
  auto im = runTwoTriangles();
  infomap::OutputView view(im->result(), false);

  unsigned int numModules = 0;
  bool foundRoot = false;
  bool foundLinks = false;
  view.forEachModule([&](const infomap::OutputModuleRow& module) {
    ++numModules;
    if (module.path.empty()) {
      foundRoot = true;
      CHECK(module.numChildren > 0);
      CHECK(module.codelength >= 0.0);
    }
    foundLinks = foundLinks || !module.links.empty();
  });

  CHECK(numModules > 0);
  CHECK(foundRoot);
  CHECK(foundLinks);
}

TEST_CASE("OutputView refactor preserves stable tree output fields [fast][core][output]")
{
  auto im = runTwoTriangles();
  const auto treePath = outputPath("tree.tree");
  removeOutput(treePath);

  im->writeTree(treePath);
  const auto treeText = infomap::test::readTextFile(treePath);

  CHECK(treeText.find("# path flow name node_id") != std::string::npos);
  CHECK(treeText.find("\"1\" 1") != std::string::npos);
  CHECK(treeText.find("\"6\" 6") != std::string::npos);

  removeOutput(treePath);
}

TEST_CASE("OutputView refactor preserves stable JSON output fields [fast][core][output]")
{
  auto im = runTwoTriangles();
  const auto jsonPath = outputPath("tree.json");
  removeOutput(jsonPath);

  im->writeJsonTree(jsonPath);
  const auto jsonText = infomap::test::readTextFile(jsonPath);

  CHECK(jsonText.find("\"nodes\":[") != std::string::npos);
  CHECK(jsonText.find("\"modules\":[") != std::string::npos);
  CHECK(jsonText.find("\"directed\":false") != std::string::npos);
  CHECK(jsonText.find("\"flowModel\":\"undirected\"") != std::string::npos);
  CHECK(jsonText.find("\"flow\":0.142857") != std::string::npos);
  CHECK(jsonText.find("0.142857142857") == std::string::npos);

  removeOutput(jsonPath);
}

TEST_CASE("The summary of a result has the numbers of the run [fast][core]")
{
  auto im = runTwoTriangles();
  const auto summary = im->getSummary();

  CHECK_FALSE(summary.have_memory);
  CHECK_FALSE(summary.directed);
  CHECK(summary.codelength == im->codelength());
  CHECK(summary.index_codelength + summary.module_codelength == doctest::Approx(summary.codelength));
  CHECK(summary.codelengths == im->codelengths());
  CHECK(summary.num_levels == 2);
  CHECK(summary.num_top_modules == 2);
  CHECK(summary.num_leaf_modules == 2);
  CHECK(summary.num_nodes == 6);
  CHECK(summary.num_physical_nodes == 6);
  CHECK(summary.num_links == 7);
  CHECK(summary.flow_converged);
}

TEST_CASE("Two modules with half of the flow each count as two [fast][core]")
{
  auto im = runTwoTriangles();

  CHECK(im->getEffectiveNumModules(1) == doctest::Approx(2.0));
  CHECK(im->getEffectiveNumModules(-1) == doctest::Approx(2.0));
  // The modules end above level 5, so they count as themselves there
  CHECK(im->getEffectiveNumModules(5) == doctest::Approx(2.0));
  // Only the root is above the top modules
  CHECK(im->getEffectiveNumModules(0) == doctest::Approx(1.0));
}
