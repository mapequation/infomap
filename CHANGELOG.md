# Changelog

All notable changes to this project will be documented in this file. Releases are automated with [release-please](https://github.com/googleapis/release-please), using [Conventional Commits](https://www.conventionalcommits.org) to determine version bumps and changelog entries.

## [2.17.0](https://github.com/mapequation/infomap/compare/v2.16.1...v2.17.0) (2027-01-02)


### Features

* add the bipartite map equation ([#1734](https://github.com/mapequation/infomap/issues/1734)) ([52f718f](https://github.com/mapequation/infomap/commit/52f718fc5674bbebbf8ac44efc2fa2f53e6ffdad))
* add the metadata-dependent encoding as a flow ([#1558](https://github.com/mapequation/infomap/issues/1558)) ([0d33b0a](https://github.com/mapequation/infomap/commit/0d33b0ae478aeb335a0d1046797133ca48d5c270))
* columnar (structure-of-arrays) map-equation core ([#808](https://github.com/mapequation/infomap/issues/808)) ([22876c5](https://github.com/mapequation/infomap/commit/22876c50117357d6eadd6116e5ca8574252b8796))
* **js:** add an initialPartition run option ([7371009](https://github.com/mapequation/infomap/commit/73710092f98206fb6c5df5aa9907d1bf235c754d))
* **js:** add graphology-communities-infomap package ([#1536](https://github.com/mapequation/infomap/issues/1536)) ([14264e5](https://github.com/mapequation/infomap/commit/14264e5abca7625e314d29cf9a23f46a6ad0001d))
* **js:** make the graphology adapter synchronous like Louvain ([#1538](https://github.com/mapequation/infomap/issues/1538)) ([8a337a6](https://github.com/mapequation/infomap/commit/8a337a601f32a03538a009caa3ea7f158b8291e1))
* **python:** accept named links in run() and read modules back by name ([#1508](https://github.com/mapequation/infomap/issues/1508)) ([44dcb57](https://github.com/mapequation/infomap/commit/44dcb57986628e2727aa9707f39e3c59c87bbfc7))
* **python:** build networks from hyperedges ([#1736](https://github.com/mapequation/infomap/issues/1736)) ([5dca4aa](https://github.com/mapequation/infomap/commit/5dca4aa6a4b82ad885b36708773b479f7c8666d2))
* **python:** give every run an engine of its own ([#1860](https://github.com/mapequation/infomap/issues/1860)) ([f257221](https://github.com/mapequation/infomap/commit/f2572217af20c9b6de062dd1f519544d7fe4abd3))
* **python:** keep a result's partition across re-runs and pickling ([#1496](https://github.com/mapequation/infomap/issues/1496)) ([8bdf1b5](https://github.com/mapequation/infomap/commit/8bdf1b5d57fea3a8812ce0790bd29ec1c87b3c11))
* **python:** make tl.infomap ready for single-cell scale and scanpy habits ([#1537](https://github.com/mapequation/infomap/issues/1537)) ([816055a](https://github.com/mapequation/infomap/commit/816055ace803f03053d4025463d88c56f5aea1d4))
* **python:** read a result in the input graph's own node labels ([#1495](https://github.com/mapequation/infomap/issues/1495)) ([3f92a63](https://github.com/mapequation/infomap/commit/3f92a634628875fd29ee83673e4b2700b0f22a91))
* **python:** report what a run assumed on Result ([#1509](https://github.com/mapequation/infomap/issues/1509)) ([b5997ea](https://github.com/mapequation/infomap/commit/b5997ea27878feba2728341ebd5a8fdf285026d0))
* **python:** show the defaults of Options and say when two_level is needed ([#1510](https://github.com/mapequation/infomap/issues/1510)) ([c063c89](https://github.com/mapequation/infomap/commit/c063c89e6c373b3b5c3d004b026066124d1213de))
* **python:** warn when an edge index is read as directed by default ([#1545](https://github.com/mapequation/infomap/issues/1545)) ([a4d053f](https://github.com/mapequation/infomap/commit/a4d053fd6360097fe0d40a454fd4ef52f6951d47))
* **R:** add initial_partition to cluster_infomap() and Infomap$run() ([c9d9b08](https://github.com/mapequation/infomap/commit/c9d9b0859e91d25dde37603ec97510c0b9066ece)), refs [#1457](https://github.com/mapequation/infomap/issues/1457)
* search factored multilayer links on demand and within the layers ([#1557](https://github.com/mapequation/infomap/issues/1557)) ([55e561b](https://github.com/mapequation/infomap/commit/55e561b3933c6a5550b9262d6a9bca3ececa0c84))
* set the initial partition as flat id arrays, resolved once per run ([#1461](https://github.com/mapequation/infomap/issues/1461)) ([7371009](https://github.com/mapequation/infomap/commit/73710092f98206fb6c5df5aa9907d1bf235c754d))
* state nodes take a weight from the API as from the third field of a *States line: addStateNode(id, physId[, name], weight) in C++ and teleportation_weight in Python and R add_state_node() and add_state_nodes() ([533a0dc](https://github.com/mapequation/infomap/commit/533a0dc8dcc1d1f00f61f67a08fd259623b75eb1))
* warn when a given option has no effect on the run ([#1562](https://github.com/mapequation/infomap/issues/1562)) ([15827da](https://github.com/mapequation/infomap/commit/15827da05be252da68c3fdaf14ca8b31d6554c7e))


### Bug Fixes

* accept a ragged cluster-data tree under --two-level ([#1485](https://github.com/mapequation/infomap/issues/1485)) ([8ff3fb4](https://github.com/mapequation/infomap/commit/8ff3fb4b50b7ec2a35b1086a350a9d78365a6757))
* accept seed 0 ([#1554](https://github.com/mapequation/infomap/issues/1554)) ([2190559](https://github.com/mapequation/infomap/commit/2190559c50018e5ae071c451220e6a832d38677a))
* break ties in infomap.merge as a single run does ([#1749](https://github.com/mapequation/infomap/issues/1749)) ([228e9ff](https://github.com/mapequation/infomap/commit/228e9ff5d30fca94025f294645c7e4b25febfa0c))
* build again after two merges that did not fit together ([#1792](https://github.com/mapequation/infomap/issues/1792)) ([aeea74a](https://github.com/mapequation/infomap/commit/aeea74a984f67ff1330ffe585e59c26dc288182d))
* build the links anew when a node is added after them ([#1564](https://github.com/mapequation/infomap/issues/1564)) ([4d9af62](https://github.com/mapequation/infomap/commit/4d9af620520958a404c493ae254bf7577f847597))
* charge feature-only modules and no links right in the columnar codelength ([#1742](https://github.com/mapequation/infomap/issues/1742)) ([92fd9ee](https://github.com/mapequation/infomap/commit/92fd9eea26427504a990e9a40686a9882dcdc995))
* check node weights in *Vertices and *States like link weights ([#1490](https://github.com/mapequation/infomap/issues/1490)) ([515459f](https://github.com/mapequation/infomap/commit/515459f2c26c431fbb680bfbd04a807b00de3c61))
* count a self-link once in undirected regularized flow ([#1488](https://github.com/mapequation/infomap/issues/1488)) ([8325b10](https://github.com/mapequation/infomap/commit/8325b1058c537c2faa83288d5805d4854c0bf848))
* count recorded teleportation in the search for modules of modules ([#1789](https://github.com/mapequation/infomap/issues/1789)) ([203b88d](https://github.com/mapequation/infomap/commit/203b88dcd2f3cc67b8afe474d3a72c4156a9d2a1))
* count self-links in the transition entropy of --lossy ([#1806](https://github.com/mapequation/infomap/issues/1806)) ([d8327c8](https://github.com/mapequation/infomap/commit/d8327c80799156e80703b9a1da6ad199f63a635d))
* count the teleportation within layers in the search for modules of modules ([#1791](https://github.com/mapequation/infomap/issues/1791)) ([8156bce](https://github.com/mapequation/infomap/commit/8156bce38970dc7384df6fe79fe0855cde0290cb))
* do not count tree rows for unknown nodes in the depth of a start tree ([#1738](https://github.com/mapequation/infomap/issues/1738)) ([ea1d1e5](https://github.com/mapequation/infomap/commit/ea1d1e5bb337dc104eeb96aa4f9d58644d1a6ed8))
* do not crash when runs start from threads that exit ([#1754](https://github.com/mapequation/infomap/issues/1754)) ([5327ce4](https://github.com/mapequation/infomap/commit/5327ce4502736de57b0a787b95d814d7abd33edc))
* do not index an empty vector when every walker is coded on arrival ([#1797](https://github.com/mapequation/infomap/issues/1797)) ([40c1de9](https://github.com/mapequation/infomap/commit/40c1de96dd27feca3075615e83ebd682700953fb))
* do not swap enter and exit in the teleportation of a given move ([#1798](https://github.com/mapequation/infomap/issues/1798)) ([b770533](https://github.com/mapequation/infomap/commit/b770533d4adb55c8dfd09e633e38fd54ef357175))
* end interrupted runs by their signal, line-buffer the log and fail on unwritable stdout ([#1448](https://github.com/mapequation/infomap/issues/1448)) ([f83ed91](https://github.com/mapequation/infomap/commit/f83ed91678dee9b4b6a131ad3ea2badbad7e1bca))
* end the columnar search from a given tree of mixed depth ([#1747](https://github.com/mapequation/infomap/issues/1747)) ([74f2a0e](https://github.com/mapequation/infomap/commit/74f2a0e3ef9a7c7c393a5b05a1bd8baaaaf5c4aa))
* exit with the input error code for an empty network ([#1580](https://github.com/mapequation/infomap/issues/1580)) ([641d595](https://github.com/mapequation/infomap/commit/641d5952dc6a8ceee81d190d41095bc47345758b))
* expand a multilayer network again when its settings change ([#1737](https://github.com/mapequation/infomap/issues/1737)) ([c7b5969](https://github.com/mapequation/infomap/commit/c7b5969b749df559f8ea3322a68f0f7247611881))
* forget the kind of the last network when a network is cleared ([#1702](https://github.com/mapequation/infomap/issues/1702)) ([055ccef](https://github.com/mapequation/infomap/commit/055ccef5e8ecec99c765a0cd89869534e9266eaa))
* give every module its physical nodes under regularized multilayer flow ([#1656](https://github.com/mapequation/infomap/issues/1656)) ([1d710fa](https://github.com/mapequation/infomap/commit/1d710fa3d3787d015bf030275cc7cf92faad95ac))
* give the network its own settings back after a run ([#1744](https://github.com/mapequation/infomap/issues/1744)) ([37d46b5](https://github.com/mapequation/infomap/commit/37d46b593a5809340b23ecbe6676555c81bc5886))
* group fine-tuned leaves by their sub-module under -F, not by index ([#1521](https://github.com/mapequation/infomap/issues/1521)) ([4610998](https://github.com/mapequation/infomap/commit/461099802563d3e99051fad7f631944161548ad1))
* ignore JSON fields inside nested objects on nodes and edges ([#1492](https://github.com/mapequation/infomap/issues/1492)) ([87a96ca](https://github.com/mapequation/infomap/commit/87a96ca5a34d2e0b01f26899defe914e1b609a2b))
* **js:** accept a filename with a directory in the Node run() ([#1643](https://github.com/mapequation/infomap/issues/1643)) ([2ec079a](https://github.com/mapequation/infomap/commit/2ec079aedcfd893019969404b21c80eb43890b83))
* **js:** keep the node package unchanged by the graphology adapter ([#1548](https://github.com/mapequation/infomap/issues/1548)) ([ca9fc20](https://github.com/mapequation/infomap/commit/ca9fc20bbbb6a18a5653ddc14fdfc557f4ac0854))
* **js:** let the flow model given to run() replace that of the hook ([#1868](https://github.com/mapequation/infomap/issues/1868)) ([926030b](https://github.com/mapequation/infomap/commit/926030b0fda53a3204b8b9727fcb2236cccfad3b))
* **js:** model directed graphology graphs with directed flow ([#1599](https://github.com/mapequation/infomap/issues/1599)) ([e03a695](https://github.com/mapequation/infomap/commit/e03a695e43b6ada674b16e6f3b1aaac025732c5d))
* **js:** prepare a run with the same code in the worker and in Node ([#1870](https://github.com/mapequation/infomap/issues/1870)) ([cc826fc](https://github.com/mapequation/infomap/commit/cc826fc275dfc4ecd3f35762c4d728e196e481ce))
* **js:** read -0 as --no-file-output in the worker and Node run() ([#1443](https://github.com/mapequation/infomap/issues/1443)) ([305b169](https://github.com/mapequation/infomap/commit/305b169525e52b20556062c86033b1a6bfde4389))
* **js:** refuse a value the engine would read as another one ([#1581](https://github.com/mapequation/infomap/issues/1581)) ([fa41bf7](https://github.com/mapequation/infomap/commit/fa41bf78c87e318b3deb516096efca0e8f8ee79c))
* **js:** settle runAsync and useInfomap when a run is terminated ([#1493](https://github.com/mapequation/infomap/issues/1493)) ([98ed8bc](https://github.com/mapequation/infomap/commit/98ed8bc51b4b24fb987e342730d14152771ad7eb)), refs [#1459](https://github.com/mapequation/infomap/issues/1459)
* keep -F from a seeded tree no worse than its modules flat ([#1356](https://github.com/mapequation/infomap/issues/1356)) ([#1429](https://github.com/mapequation/infomap/issues/1429)) ([c2cf813](https://github.com/mapequation/infomap/commit/c2cf813b987042cbbdfb485d77bb9ea7c56c2a53))
* keep a run from changing what the next run reads ([#1572](https://github.com/mapequation/infomap/issues/1572)) ([acfc19e](https://github.com/mapequation/infomap/commit/acfc19e60db1e81246dd3b1b298a6b62ccd4da90))
* keep an argument with a blank whole ([#1579](https://github.com/mapequation/infomap/issues/1579)) ([dbe9e64](https://github.com/mapequation/infomap/commit/dbe9e642330c5a1b01c0e44c5168f9a4b2a37c1e))
* keep exceptions inside the inner-parallel move loop ([#1500](https://github.com/mapequation/infomap/issues/1500)) ([ccb544d](https://github.com/mapequation/infomap/commit/ccb544d205d92ae2d6db85548ff847800a16345d))
* keep exceptions inside the parallel-trials region ([#1499](https://github.com/mapequation/infomap/issues/1499)) ([de27fbe](https://github.com/mapequation/infomap/commit/de27fbe65ad3b44c3031a67092d02fb3759bab0c))
* keep exceptions inside the recursive partition tasks ([#1498](https://github.com/mapequation/infomap/issues/1498)) ([1e5e43a](https://github.com/mapequation/infomap/commit/1e5e43ae147dd627e16dc8ba51e8baea7fe01204))
* keep the flow that relaxes to a layer with only self-links ([#1751](https://github.com/mapequation/infomap/issues/1751)) ([2552d8e](https://github.com/mapequation/infomap/commit/2552d8eb2053fdb9797f1cead606aff933798078))
* keep the index codelength at 0 when no flow crosses the modules ([#1518](https://github.com/mapequation/infomap/issues/1518)) ([51c11ed](https://github.com/mapequation/infomap/commit/51c11ede2445eaadfa5c154ec1c426bb16350f8f))
* keep the kind of the last network out of the next run ([#1756](https://github.com/mapequation/infomap/issues/1756)) ([ee701ae](https://github.com/mapequation/infomap/commit/ee701ae5e62a4ee4f8ff78255e327f0e545404cb))
* keep the node names in the files of parallel trials ([#1677](https://github.com/mapequation/infomap/issues/1677)) ([49c4e54](https://github.com/mapequation/infomap/commit/49c4e549da415ae64330e6666af8c3748937ce88))
* keep the searches within a search out of the log ([#1899](https://github.com/mapequation/infomap/issues/1899)) ([03c00a7](https://github.com/mapequation/infomap/commit/03c00a7fc240ca6ab8c80c2da75dc5085efa65b8))
* keep tuning when a merge level would leave one module ([#1552](https://github.com/mapequation/infomap/issues/1552)) ([c71bc23](https://github.com/mapequation/infomap/commit/c71bc235db73447a7f9ecf62318d5e9d182dfa0b))
* let --no-overwrite runs replace their own files ([#1750](https://github.com/mapequation/infomap/issues/1750)) ([1aacda7](https://github.com/mapequation/infomap/commit/1aacda7c6a374676eab10f3e01977035ee33d36c))
* let a forked process run after its parent used several threads ([#1593](https://github.com/mapequation/infomap/issues/1593)) ([aa377dc](https://github.com/mapequation/infomap/commit/aa377dcb0cc91b5073210ecc6e77b2207567c653))
* let coarse-tune split lossy noise modules ([#1434](https://github.com/mapequation/infomap/issues/1434)) ([9d7765f](https://github.com/mapequation/infomap/commit/9d7765fed11b8b3a2afcff3f896b8dda95dff9c2))
* let the flow acceleration start again after a run that did not pay ([#1817](https://github.com/mapequation/infomap/issues/1817)) ([d24fe26](https://github.com/mapequation/infomap/commit/d24fe26929f5ad13f9916d0e39872d1e3477b158))
* link without optimization in C++14 ([#1685](https://github.com/mapequation/infomap/issues/1685)) ([6c6cfed](https://github.com/mapequation/infomap/commit/6c6cfedb10002db6f660394949b6b76803a3f168))
* list the empty modules anew after predefined moves ([#1559](https://github.com/mapequation/infomap/issues/1559)) ([c866bd4](https://github.com/mapequation/infomap/commit/c866bd4a65f620f2339f67b4997dcbd26d101d9f))
* make the flow acceleration cheaper and stop it where it does not pay ([#1478](https://github.com/mapequation/infomap/issues/1478)) ([#1479](https://github.com/mapequation/infomap/issues/1479)) ([86a7f5f](https://github.com/mapequation/infomap/commit/86a7f5f64495178ff3b078e6fd75f3f2e786443e))
* merge the modules of a super module when tuning stops ([#1555](https://github.com/mapequation/infomap/issues/1555)) ([7444443](https://github.com/mapequation/infomap/commit/7444443ab997682502d3fe09305365cb0f05576f))
* mute every thread of parallel trials ([#1758](https://github.com/mapequation/infomap/issues/1758)) ([b4b5cc4](https://github.com/mapequation/infomap/commit/b4b5cc4b10b992f0804c89df21b4286094fca825))
* optimize the Docker CLI image and clean up the build system ([#1721](https://github.com/mapequation/infomap/issues/1721)) ([3a40a20](https://github.com/mapequation/infomap/commit/3a40a20fc5c481a0420195ab1f4e5704373f0a72))
* price a lossy move to a module with no flow exactly ([#1730](https://github.com/mapequation/infomap/issues/1730)) ([0a5ed35](https://github.com/mapequation/infomap/commit/0a5ed35329dbdaac07d62d23b7633e5e7c815094))
* price modules as modules when a search for them coarse-tunes ([#1790](https://github.com/mapequation/infomap/issues/1790)) ([39d062a](https://github.com/mapequation/infomap/commit/39d062a177c19fb74d9c4ccde799c8f8ca72b0aa))
* put the modules back when coarse-tune lengthens the code ([#1569](https://github.com/mapequation/infomap/issues/1569)) ([4130aa7](https://github.com/mapequation/infomap/commit/4130aa7bd46988c44d4f937ee99c64fc26f25e34))
* put the node of a one-node network in a module of its own ([#1519](https://github.com/mapequation/infomap/issues/1519)) ([c207bf7](https://github.com/mapequation/infomap/commit/c207bf791e9a76457328c7f92d8c726cbe08dd60))
* **python:** accept NumPy integer ids in add_nodes ([#1473](https://github.com/mapequation/infomap/issues/1473)) ([591b894](https://github.com/mapequation/infomap/commit/591b89425c4e23fb3569996a57a9b55731094c38))
* **python:** count modules, not leaf nodes, in effective_num_modules ([#1489](https://github.com/mapequation/infomap/issues/1489)) ([eca2a82](https://github.com/mapequation/infomap/commit/eca2a82746fe17744d113d2deb2e006d7c73d915)), refs [#1453](https://github.com/mapequation/infomap/issues/1453)
* **python:** free a finished engine without the cyclic GC ([#1466](https://github.com/mapequation/infomap/issues/1466)) ([706e968](https://github.com/mapequation/infomap/commit/706e96868a27af6bcd629a4d2507f54097eaa511))
* **python:** keep NumPy integer node labels as node ids ([#1494](https://github.com/mapequation/infomap/issues/1494)) ([9fe9923](https://github.com/mapequation/infomap/commit/9fe9923d5c16bcf85b042b0047a018b73889f2fb))
* **python:** let args of a run win over what the input stands for ([#1850](https://github.com/mapequation/infomap/issues/1850)) ([9799739](https://github.com/mapequation/infomap/commit/9799739728e6349e7182f45f1b7ecb8fb49f776f))
* **python:** let the tree iterators stop at the end and go on where they were read to ([#1843](https://github.com/mapequation/infomap/issues/1843)) ([e87b70d](https://github.com/mapequation/infomap/commit/e87b70d6416cd34f4f14b7c31bd28db0705cfc91))
* **python:** let what is given to run() replace what the instance has ([#1861](https://github.com/mapequation/infomap/issues/1861)) ([451252e](https://github.com/mapequation/infomap/commit/451252ea59eabe3a498a72ed277a8e44d2d4150a))
* **python:** refuse values that were read as other values, and test every type through every way in ([#1574](https://github.com/mapequation/infomap/issues/1574)) ([e6e5deb](https://github.com/mapequation/infomap/commit/e6e5deb11afe322a43e4322242adbad2a0416401))
* **python:** report an extension that fails to load on import ([#1610](https://github.com/mapequation/infomap/issues/1610)) ([4aefb8f](https://github.com/mapequation/infomap/commit/4aefb8fa3f42355eb917713b4f6bd243a428a4b7))
* **python:** skip stored zeros in the unweighted SciPy adapter ([#1486](https://github.com/mapequation/infomap/issues/1486)) ([85a2a76](https://github.com/mapequation/infomap/commit/85a2a76ac54f4cc6c1a81f53713619227f241437)), refs [#1440](https://github.com/mapequation/infomap/issues/1440)
* **python:** stop a result from walking the engine after a failed re-run ([#1497](https://github.com/mapequation/infomap/issues/1497)) ([ce18006](https://github.com/mapequation/infomap/commit/ce18006f35678b9db568a7a0cc7fe9110e643718))
* **python:** stop GraphRAG module paths at each entity's leaf module ([#1491](https://github.com/mapequation/infomap/issues/1491)) ([e751a39](https://github.com/mapequation/infomap/commit/e751a398a2a5d63862d04ab9a136bd48639473db)), refs [#1472](https://github.com/mapequation/infomap/issues/1472)
* **python:** warn when a graph's numeric edge data is not read as weights ([#1507](https://github.com/mapequation/infomap/issues/1507)) ([60b7d1e](https://github.com/mapequation/infomap/commit/60b7d1e9b627316de83e84977d3ab3f8f1fb5483))
* raise an error when memory runs out, and keep what const and noexcept promise ([#1827](https://github.com/mapequation/infomap/issues/1827)) ([909f875](https://github.com/mapequation/infomap/commit/909f875f6ef24816a9bb747410188ff6642884bf))
* read each input file once ([#1565](https://github.com/mapequation/infomap/issues/1565)) ([a4c6305](https://github.com/mapequation/infomap/commit/a4c63057573908a4b86302afd314ca07f6e837bd))
* read thread-count environment variables on Windows ([#1568](https://github.com/mapequation/infomap/issues/1568)) ([5fc0e21](https://github.com/mapequation/infomap/commit/5fc0e21ca8d499a80f8b8e157424488283ebc6d7))
* read weights the same under every locale, and skip a byte order mark ([#1576](https://github.com/mapequation/infomap/issues/1576)) ([3a276a9](https://github.com/mapequation/infomap/commit/3a276a9e12a0d3fb7fe75fb648e4b320cddfcb06))
* refuse a link weight that cannot be read ([#1577](https://github.com/mapequation/infomap/issues/1577)) ([f9f1313](https://github.com/mapequation/infomap/commit/f9f13131a77a07fe4276c7abf6d2f104282dc890))
* refuse a negative or non-finite node weight from the bindings ([#1864](https://github.com/mapequation/infomap/issues/1864)) ([65b55f3](https://github.com/mapequation/infomap/commit/65b55f31617bd5374d89401786f7b5070c426679))
* refuse a negative weight on a *Multilayer link ([#1652](https://github.com/mapequation/infomap/issues/1652)) ([e2c9a75](https://github.com/mapequation/infomap/commit/e2c9a7585397d106b762ff357fd0c01b4fd689db))
* refuse a state with two paths in JSON input and order the modules of each trial ([#1748](https://github.com/mapequation/infomap/issues/1748)) ([8795322](https://github.com/mapequation/infomap/commit/8795322c812808567832d21bcec338048095ebeb))
* refuse numbers that cannot be read in cluster files ([#1583](https://github.com/mapequation/infomap/issues/1583)) ([ce8f5ab](https://github.com/mapequation/infomap/commit/ce8f5abc3004d26fdef8a364a5da42947f5068a6))
* refuse numbers that cannot be read in options and node rows ([#1582](https://github.com/mapequation/infomap/issues/1582)) ([9e150c6](https://github.com/mapequation/infomap/commit/9e150c66290d2f56394bc1371a560638c60b82c1))
* refuse unknown options in JavaScript and read CR line endings ([#1585](https://github.com/mapequation/infomap/issues/1585)) ([9dd098a](https://github.com/mapequation/infomap/commit/9dd098aed12a35f654e0d1a2e51759ec9fe031bb))
* refuse values of the wrong type in JSON networks ([#1584](https://github.com/mapequation/infomap/issues/1584)) ([4955103](https://github.com/mapequation/infomap/commit/4955103ca1507d4d534c4f3c0f665d9ed3ff9f1b))
* reject --lossy with --flow-model undirdir in the library check too ([#1520](https://github.com/mapequation/infomap/issues/1520)) ([40b80c8](https://github.com/mapequation/infomap/commit/40b80c81c1367f7cc7a55b9c73a93322e5f3582d))
* reject a --variable-markov-min-scale that is not positive ([#1470](https://github.com/mapequation/infomap/issues/1470)) ([1a9b604](https://github.com/mapequation/infomap/commit/1a9b60471edcfc1cd18ed9c9ed5d1a69a494bdaa))
* relay relaxed flow over self-links with --multilayer-relax-to-self ([#1800](https://github.com/mapequation/infomap/issues/1800)) ([ed3037a](https://github.com/mapequation/infomap/commit/ed3037a9d0dedc19881f46fbfef816230f15a28b))
* remove StateNetwork::sumNodeWeight(), which never returned a node weight sum ([#1433](https://github.com/mapequation/infomap/issues/1433)) ([6e5eb4f](https://github.com/mapequation/infomap/commit/6e5eb4f905cd3ee4b8673c64a4f8bbd255033b8e))
* restore JSON syntax errors and the stateNodes attribute ([#1614](https://github.com/mapequation/infomap/issues/1614)) ([921c7fa](https://github.com/mapequation/infomap/commit/921c7facc64acff381f8580260e3c9158b735c02))
* retry an input open that a signal interrupted ([#1501](https://github.com/mapequation/infomap/issues/1501)) ([c183918](https://github.com/mapequation/infomap/commit/c1839188cc7e191c593d388321950a008e9b4085)), refs [#1456](https://github.com/mapequation/infomap/issues/1456)
* **R:** find state names by id when the id is a double in scientific form ([#1502](https://github.com/mapequation/infomap/issues/1502)) ([9676dbd](https://github.com/mapequation/infomap/commit/9676dbd4ea49fe2e4387ff85d925ab3e31a66adf)), refs [#1482](https://github.com/mapequation/infomap/issues/1482)
* **R:** get_modules(), get_multilevel_modules() and get_names() give the same results as Python ([c1ebc2e](https://github.com/mapequation/infomap/commit/c1ebc2e8dd90abc56977885c3056b0f8e77bb0b8))
* **R:** give an error instead of a crash for an Infomap object from readRDS() ([#1897](https://github.com/mapequation/infomap/issues/1897)) ([9cea0cb](https://github.com/mapequation/infomap/commit/9cea0cbc44bc0024d24b92c545043768d30a26d8))
* **R:** keep a flow model that is given in args when the graph is directed ([#1846](https://github.com/mapequation/infomap/issues/1846)) ([bcc2268](https://github.com/mapequation/infomap/commit/bcc2268d0eca82630f48b957421c7426613acf49))
* **R:** keep fractional weights in add_link() ([#1512](https://github.com/mapequation/infomap/issues/1512)) ([a00840d](https://github.com/mapequation/infomap/commit/a00840d918db1b5080d3fa5759231cd0dfd9745a)), refs [#1441](https://github.com/mapequation/infomap/issues/1441)
* **R:** let what is given to run() replace what the instance has ([#1865](https://github.com/mapequation/infomap/issues/1865)) ([7cc23bf](https://github.com/mapequation/infomap/commit/7cc23bf74494b7590c5027a30a00a293b2195782))
* **R:** read a remove_links() table by rows as add_links() does ([#1503](https://github.com/mapequation/infomap/issues/1503)) ([e34ef52](https://github.com/mapequation/infomap/commit/e34ef528f714c8e37223216fc90c742c43680d80)), refs [#1475](https://github.com/mapequation/infomap/issues/1475)
* **R:** refuse a single value that would crash R or be read as another one ([#1651](https://github.com/mapequation/infomap/issues/1651)) ([d5676e6](https://github.com/mapequation/infomap/commit/d5676e65ab0d4d9e4aacc6b30559ad58ca80b43d))
* **R:** reject logical options that are not TRUE or FALSE ([#1505](https://github.com/mapequation/infomap/issues/1505)) ([b1986c0](https://github.com/mapequation/infomap/commit/b1986c0b5a799ab8a705775f66e011b1b07a2030)), refs [#1454](https://github.com/mapequation/infomap/issues/1454)
* **R:** run main() through a command-line config ([#1513](https://github.com/mapequation/infomap/issues/1513)) ([8fc9e7d](https://github.com/mapequation/infomap/commit/8fc9e7d03c93fc5187387bcab2045a08de4a5d52)), refs [#1442](https://github.com/mapequation/infomap/issues/1442)
* **R:** stop when a named igraph weight attribute is missing ([#1504](https://github.com/mapequation/infomap/issues/1504)) ([e4cea5f](https://github.com/mapequation/infomap/commit/e4cea5fc9add2d6724f1f765fe31fc74f80b46c3)), refs [#1474](https://github.com/mapequation/infomap/issues/1474)
* say what a link line must look like and document the input format in --help ([#1506](https://github.com/mapequation/infomap/issues/1506)) ([aaaa089](https://github.com/mapequation/infomap/commit/aaaa08946d51596d73f966a48b193b545d3c8494))
* search above the first pass when it codes longer than one module ([#1769](https://github.com/mapequation/infomap/issues/1769)) ([f2ac6fc](https://github.com/mapequation/infomap/commit/f2ac6fcf2b5ec534b49b134e83d450ae45463d18))
* search as without --preferred-number-of-modules where it has no effect ([#1724](https://github.com/mapequation/infomap/issues/1724)) ([bdc24a6](https://github.com/mapequation/infomap/commit/bdc24a6d41260d073e57f88316465a0a8ee6db9c)), refs [#1723](https://github.com/mapequation/infomap/issues/1723)
* search within a module for the codelength that the tree has ([#1795](https://github.com/mapequation/infomap/issues/1795)) ([83f7ae2](https://github.com/mapequation/infomap/commit/83f7ae2f4a55569f2f0e8a6a6c702bccfa836017))
* see the input through ".." and symbolic links before writing over it ([#1807](https://github.com/mapequation/infomap/issues/1807)) ([3c8a129](https://github.com/mapequation/infomap/commit/3c8a1298e627518255d92a66aa8dc7506179b7fe))
* skip whitespace-only lines in the network and cluster readers ([#1436](https://github.com/mapequation/infomap/issues/1436)) ([6f0dc95](https://github.com/mapequation/infomap/commit/6f0dc9547eddc810169c7b13423babbabc5ab31a))
* small input and output errors in the engine, R and JS ([#1743](https://github.com/mapequation/infomap/issues/1743)) ([46dc957](https://github.com/mapequation/infomap/commit/46dc9577a980ddfa8b94060d8eda7b802729209a))
* split bipartite sides by id when no node has the start id ([#1487](https://github.com/mapequation/infomap/issues/1487)) ([ff83054](https://github.com/mapequation/infomap/commit/ff83054290e64ae0714131c76ae00ab755480f9c))
* sum the flow's link-weight totals from the links it reads ([#1553](https://github.com/mapequation/infomap/issues/1553)) ([36a0b0b](https://github.com/mapequation/infomap/commit/36a0b0b99f73a641ae6f5f0ec908e56f851b8de6))
* take the prior of large state networks out of 32-bit arithmetic ([#1645](https://github.com/mapequation/infomap/issues/1645)) ([9683f7c](https://github.com/mapequation/infomap/commit/9683f7cb47e894d1df898810aadd49609941d47e))
* teleport from bipartite features without links back ([#1329](https://github.com/mapequation/infomap/issues/1329)) ([fb4ca24](https://github.com/mapequation/infomap/commit/fb4ca249160b8496aa5a5ff5be152464babf8ed2))
* treat modules from a start partition as a merge level ([#1549](https://github.com/mapequation/infomap/issues/1549)) ([3780f4f](https://github.com/mapequation/infomap/commit/3780f4f1dc0137f9ef2ebb79bcf42b3398bec2f4))
* two errors with --core-loop-codelength-threshold ([#1753](https://github.com/mapequation/infomap/issues/1753)) ([cfda6f0](https://github.com/mapequation/infomap/commit/cfda6f0324378c28f5317ffb7d56839b984113c8))
* use the meta data file of a run in that run only ([#1763](https://github.com/mapequation/infomap/issues/1763)) ([411cfdf](https://github.com/mapequation/infomap/commit/411cfdf638a1b7c64211b466d97ed4877bbb06df))
* warn when an option cannot leave links or nodes out ([#1746](https://github.com/mapequation/infomap/issues/1746)) ([47b0701](https://github.com/mapequation/infomap/commit/47b07017a221e79b079a9bc79558389763628c8c))
* weigh unweighted meta data by the whole network in the search of a module ([#1745](https://github.com/mapequation/infomap/issues/1745)) ([c753a1b](https://github.com/mapequation/infomap/commit/c753a1b285aab99449b1d8e3cf63fb1823e939fa))


### Performance Improvements

* a quarter less memory in the columnar search ([#1740](https://github.com/mapequation/infomap/issues/1740)) ([a0b19b6](https://github.com/mapequation/infomap/commit/a0b19b6342514c546dfd4fb1314b5498de387adb))
* add nodes, state nodes and names in batches ([#1477](https://github.com/mapequation/infomap/issues/1477)) ([533a0dc](https://github.com/mapequation/infomap/commit/533a0dc8dcc1d1f00f61f67a08fd259623b75eb1))
* aggregate module links without std::map in consolidateModules ([#1529](https://github.com/mapequation/infomap/issues/1529)) ([4e3c3d1](https://github.com/mapequation/infomap/commit/4e3c3d1f699d45982a643094433c5bf94a0e639d))
* ask for huge pages for the nodes and modules of the search ([#1621](https://github.com/mapequation/infomap/issues/1621)) ([faee4fc](https://github.com/mapequation/infomap/commit/faee4fc2c84a480f3c8985c41f489ebe75553dc5))
* ask for the nodes of the search before their visits ([#1617](https://github.com/mapequation/infomap/issues/1617)) ([7fce061](https://github.com/mapequation/infomap/commit/7fce0615309c74b65761a8903bd8b28e2436066b))
* bound the moves of a node two at a time ([#1631](https://github.com/mapequation/infomap/issues/1631)) ([4b15ac5](https://github.com/mapequation/infomap/commit/4b15ac5b5f6383e1fa7a456ef64d0dd078b57f34))
* build factored multilayer links from sorted rows ([#1638](https://github.com/mapequation/infomap/issues/1638)) ([00b831f](https://github.com/mapequation/infomap/commit/00b831f770e45738ca67bd36dd0f60b60ebc610b))
* build no log text and copy no config in muted sub-searches ([#1596](https://github.com/mapequation/infomap/issues/1596)) ([d94d017](https://github.com/mapequation/infomap/commit/d94d017b01ced9b91c1569d541ff4232445f66fe))
* build the tree of cluster data without a lookup for each row ([#1636](https://github.com/mapequation/infomap/issues/1636)) ([ffc5f2c](https://github.com/mapequation/infomap/commit/ffc5f2c5817cd1b83e8e0e40dae78f83915d1091))
* free the buffers of the two-level search before the recursion ([#1609](https://github.com/mapequation/infomap/issues/1609)) ([ff53fc0](https://github.com/mapequation/infomap/commit/ff53fc07e121ab7121af8f08ec5c3839de33e3bf))
* **js:** catch exceptions in WebAssembly instead of JavaScript ([#1590](https://github.com/mapequation/infomap/issues/1590)) ([adbd436](https://github.com/mapequation/infomap/commit/adbd436aede932045ffd42734a4b67d42b230d5a))
* **js:** compile once in Node and store input as encoded text ([#1591](https://github.com/mapequation/infomap/issues/1591)) ([d5ade56](https://github.com/mapequation/infomap/commit/d5ade56ae3775bec5b42d420c9584abfc0c9edc5))
* **js:** embed the worker without escaping every control character ([#1592](https://github.com/mapequation/infomap/issues/1592)) ([63c0b91](https://github.com/mapequation/infomap/commit/63c0b910d8cfbe3c120a1e461e4782475061e8e2))
* keep each node's links in one block ([#1597](https://github.com/mapequation/infomap/issues/1597)) ([ff2981c](https://github.com/mapequation/infomap/commit/ff2981c9c741a2bb25778916521f43738be9bcca))
* keep simulated multilayer relax links in factored form ([#1532](https://github.com/mapequation/infomap/issues/1532)) ([1d7145f](https://github.com/mapequation/infomap/commit/1d7145f7edee5e5d4720b98c9a5337c9f9b44b54))
* keep the codelength terms of each module in the search ([#1598](https://github.com/mapequation/infomap/issues/1598)) ([4840501](https://github.com/mapequation/infomap/commit/484050112aadb9a112db9f9f7f9fb44600ef098a))
* keep the flow of physical nodes in small tables alone with --columnar ([#1815](https://github.com/mapequation/infomap/issues/1815)) ([368129b](https://github.com/mapequation/infomap/commit/368129b41b60c996c733232740cd11cc9f35b89d))
* keep the largest old module when modules are merged ([#1607](https://github.com/mapequation/infomap/issues/1607)) ([5277a85](https://github.com/mapequation/infomap/commit/5277a8595d5fb1e75e67537bc3001af7dc3af8fe))
* keep the links of a relaxed multilayer network in less memory ([#1781](https://github.com/mapequation/infomap/issues/1781)) ([2586c41](https://github.com/mapequation/infomap/commit/2586c41e30b025d3f80888d6e1614d11cc53c319))
* keep the lossy correction per module between moves ([#1663](https://github.com/mapequation/infomap/issues/1663)) ([094b0c7](https://github.com/mapequation/infomap/commit/094b0c7ccb43364d2341ee0b9bfd5d9b6e1ecd36))
* keep the metadata codelength of each module in the search ([#1605](https://github.com/mapequation/infomap/issues/1605)) ([aa3f78e](https://github.com/mapequation/infomap/commit/aa3f78e3171f9c9fbe8dfb403444734aad7f9a68))
* keep the module links of a multilayer network in blocks ([#1635](https://github.com/mapequation/infomap/issues/1635)) ([203c84a](https://github.com/mapequation/infomap/commit/203c84aba532551855a09ffda5519fe7cdf03313))
* keep the modules and dirty flags of a large level in dense arrays ([#1628](https://github.com/mapequation/infomap/issues/1628)) ([d371a94](https://github.com/mapequation/infomap/commit/d371a94d8fcbdfeec1e8fe798b7154e41bac815f))
* keep the nodes of a network without an allocation per node ([#1602](https://github.com/mapequation/infomap/issues/1602)) ([f604810](https://github.com/mapequation/infomap/commit/f604810b6104b5ff165070cc74c646ee7308c780))
* keep the state ids of a multilayer network in one table ([#1779](https://github.com/mapequation/infomap/issues/1779)) ([0e1b283](https://github.com/mapequation/infomap/commit/0e1b2831694ed45aced6a2576727de92149461a5))
* keep what the search seldom reads of a leaf node beside the tree ([#1787](https://github.com/mapequation/infomap/issues/1787)) ([3e7a261](https://github.com/mapequation/infomap/commit/3e7a261de713430a2d1e8cde56a63c1fc3e37935))
* let idle threads help with parallel trials, and stop them on Ctrl-C ([#1722](https://github.com/mapequation/infomap/issues/1722)) ([cc8d898](https://github.com/mapequation/infomap/commit/cc8d898583459522969ef18c66035188ed4c03e1))
* let the search above the first pass read the edges of the modules ([#1810](https://github.com/mapequation/infomap/issues/1810)) ([ef169d3](https://github.com/mapequation/infomap/commit/ef169d374cf2f541db2eb0bff877da9870cf51b0))
* list the layers of each module when a search has many of them ([#1825](https://github.com/mapequation/infomap/issues/1825)) ([60ef965](https://github.com/mapequation/infomap/commit/60ef965c26534c9cb541d74b4ce5816025318e48))
* make the search faster with the same results ([#1718](https://github.com/mapequation/infomap/issues/1718)) ([ab18fa1](https://github.com/mapequation/infomap/commit/ab18fa1bcffbf34abe9bd2faa27d0434c0d56288))
* make the tree of --columnar from its stack instead of a path for each node ([#1816](https://github.com/mapequation/infomap/issues/1816)) ([ee51e20](https://github.com/mapequation/infomap/commit/ee51e20da1fd04e5ca46ed3a5b7f00dc154ac236))
* price only the modules that can pay to dissolve ([#1606](https://github.com/mapequation/infomap/issues/1606)) ([1ff41e8](https://github.com/mapequation/infomap/commit/1ff41e8eba571233bfe1d341a20c2e348cb49c85))
* **python:** add the links of many hyperedges at a time ([#1852](https://github.com/mapequation/infomap/issues/1852)) ([c315f7a](https://github.com/mapequation/infomap/commit/c315f7aa86dee34362722343e362de7052d46784))
* **python:** add the nodes of all hyperedges in one call ([#1854](https://github.com/mapequation/infomap/issues/1854)) ([4a139aa](https://github.com/mapequation/infomap/commit/4a139aa9ce6a379e6102a6958f805a9fe2657991))
* **python:** allocate each exported igraph column once ([#1588](https://github.com/mapequation/infomap/issues/1588)) ([c51d571](https://github.com/mapequation/infomap/commit/c51d571987a07c4d50787688ec6a43120b9a0cee))
* **python:** export to networkx and igraph with less work per node ([#1853](https://github.com/mapequation/infomap/issues/1853)) ([a862030](https://github.com/mapequation/infomap/commit/a86203025eec2b29e3773e8f5795171e187cfc4c))
* **python:** hand graph links to the engine in one call ([#1586](https://github.com/mapequation/infomap/issues/1586)) ([50593b2](https://github.com/mapequation/infomap/commit/50593b287b82981d96559e183660e0b969e755d7))
* **python:** let get_dataframe read whole columns ([#1851](https://github.com/mapequation/infomap/issues/1851)) ([9331f01](https://github.com/mapequation/infomap/commit/9331f01e2206efc1bc11eb70daa894b93f5f9b80))
* **python:** read results from the engine as whole columns ([#1587](https://github.com/mapequation/infomap/issues/1587)) ([18504be](https://github.com/mapequation/infomap/commit/18504be58b0974fe05c6852ee6177de6f620d9f4))
* queue the module links made on demand in large blocks ([#1733](https://github.com/mapequation/infomap/issues/1733)) ([c6e8ccb](https://github.com/mapequation/infomap/commit/c6e8ccbb736e1f438de3354b3e9c3134bb08c7fe))
* read first-order, state and multilayer networks four to five times faster ([#1522](https://github.com/mapequation/infomap/issues/1522)) ([274889b](https://github.com/mapequation/infomap/commit/274889b659762ac1f1d601d470e9b8e024aa7ddb))
* read module members from arrays instead of sibling lists ([#1632](https://github.com/mapequation/infomap/issues/1632)) ([52c2fee](https://github.com/mapequation/infomap/commit/52c2fee09fb4d0df989df0e0ea384b9273607310))
* read partitions, write output and start Python runs faster ([#1719](https://github.com/mapequation/infomap/issues/1719)) ([62067f2](https://github.com/mapequation/infomap/commit/62067f246bb1293b5f240cde1616827289b05ff5))
* read the paths of module links from their numbered positions ([#1633](https://github.com/mapequation/infomap/issues/1633)) ([febac4c](https://github.com/mapequation/infomap/commit/febac4cabdcdb4bfddab1e0bc4017c4225429ca4))
* reset parallel-trial workers between trials instead of rebuilding their network ([#1523](https://github.com/mapequation/infomap/issues/1523)) ([1ccc610](https://github.com/mapequation/infomap/commit/1ccc61021e255454eb94055638ba123e8c18a324))
* reuse the sub-modules of modules that did not change ([#1616](https://github.com/mapequation/infomap/issues/1616)) ([31aa2fa](https://github.com/mapequation/infomap/commit/31aa2fa4087e9f8cf0bb23fb88c877b69751b174))
* **R:** read names and link rows as whole vectors ([#1589](https://github.com/mapequation/infomap/issues/1589)) ([99a7ecf](https://github.com/mapequation/infomap/commit/99a7ecf72c3ffc6ae71b60e2e684f32d5526528b))
* **R:** read results in one C++ call each, as Python does ([#1476](https://github.com/mapequation/infomap/issues/1476)) ([c1ebc2e](https://github.com/mapequation/infomap/commit/c1ebc2e8dd90abc56977885c3056b0f8e77bb0b8))
* search state and multilayer networks faster ([#1641](https://github.com/mapequation/infomap/issues/1641)) ([ea8040e](https://github.com/mapequation/infomap/commit/ea8040ed2385ebb38c3a6b7d339b77348a6b2d8e))
* search the modules of coarse-tune on several threads ([#1601](https://github.com/mapequation/infomap/issues/1601)) ([5732578](https://github.com/mapequation/infomap/commit/573257804e264345296d46025e6abc76d9d01701))
* share the edges of the leaf nodes between parallel trials ([#1786](https://github.com/mapequation/infomap/issues/1786)) ([7370006](https://github.com/mapequation/infomap/commit/7370006e974a020129ed4b9124a393036a43a7c0))
* shuffle the candidate modules only on a tie in the parallel sweep ([#1620](https://github.com/mapequation/infomap/issues/1620)) ([ef011fb](https://github.com/mapequation/infomap/commit/ef011fb6c68a02fb197677abe07b61483d37b232))
* skip array contents when reading the fields of a JSON network ([#1595](https://github.com/mapequation/infomap/issues/1595)) ([1f3b699](https://github.com/mapequation/infomap/commit/1f3b6997e36d8cd46ff034df2d95cbd488c9df4f))
* skip modules that gain nothing when dissolving modules ([#1634](https://github.com/mapequation/infomap/issues/1634)) ([c57e07e](https://github.com/mapequation/infomap/commit/c57e07ef62d9a29e199945cd611eb0f5f7faafe1))
* skip work already done in the search and let its first merges be undone ([#1642](https://github.com/mapequation/infomap/issues/1642)) ([366c664](https://github.com/mapequation/infomap/commit/366c6648ab863f20e68e453072f981eae80a3360))
* start the searches of small modules with less work ([#1618](https://github.com/mapequation/infomap/issues/1618)) ([0d77a85](https://github.com/mapequation/infomap/commit/0d77a858ae1cf9c6d87038beadeb57eb2c07b4fa))
* step the directed flow by target node and on several threads ([#1600](https://github.com/mapequation/infomap/issues/1600)) ([a66df51](https://github.com/mapequation/infomap/commit/a66df513f868ada5b22cd134f6d315fdc60d48a4))
* store the neighbour of an edge as a number instead of a pointer ([#1785](https://github.com/mapequation/infomap/issues/1785)) ([521f125](https://github.com/mapequation/infomap/commit/521f1256cb81f386ea4dbfe36c0fe3f13eb7e71b))
* store the nodes of the tree and the network in less memory ([#1615](https://github.com/mapequation/infomap/issues/1615)) ([4ff5910](https://github.com/mapequation/infomap/commit/4ff5910f07bc94b0ae090d4cb4c9bc3e3816a23f))
* sum factored multilayer flow by target ([#1639](https://github.com/mapequation/infomap/issues/1639)) ([eebe0e2](https://github.com/mapequation/infomap/commit/eebe0e2aae4f67d76915a2a6c15480bb322dab1c))
* sum the directed flow for eight nodes at a time ([#1625](https://github.com/mapequation/infomap/issues/1625)) ([33c9f65](https://github.com/mapequation/infomap/commit/33c9f658cc985747dae65ae1845a7d195fd163f6))
* take less memory per node in the search ([#1604](https://github.com/mapequation/infomap/issues/1604)) ([e29dba7](https://github.com/mapequation/infomap/commit/e29dba733831e239f27fd9d2896d4d25dec7dc6b))
* turn down worse moves early with metadata and regularized flow ([#1658](https://github.com/mapequation/infomap/issues/1658)) ([dba2b28](https://github.com/mapequation/infomap/commit/dba2b28ceb6eb39b69c61ee941554b404206cabd))
* turn down worse moves without pricing them exactly ([#1619](https://github.com/mapequation/infomap/issues/1619)) ([ba99883](https://github.com/mapequation/infomap/commit/ba99883f5d70d75303f0ddef151368cb62df9816))
* use a third less memory for each leaf node of the tree ([#1782](https://github.com/mapequation/infomap/issues/1782)) ([ed28cc9](https://github.com/mapequation/infomap/commit/ed28cc9a404fa5c5da3b09ce18761afd2cfc795f))
* use less memory at the peak of the search ([#1640](https://github.com/mapequation/infomap/issues/1640)) ([af2676a](https://github.com/mapequation/infomap/commit/af2676ac659fd65d8980d0d2771146a4b96780b5))
* work out the depth of the tree once for each result ([#1705](https://github.com/mapequation/infomap/issues/1705)) ([47c424d](https://github.com/mapequation/infomap/commit/47c424d6951ba2cea14a5fe3f3f210c691ab835a))
* write ftree and json output faster ([#1594](https://github.com/mapequation/infomap/issues/1594)) ([0c6b2c6](https://github.com/mapequation/infomap/commit/0c6b2c634b74c68c80badeb8135e0e3edc931258))
* write text output through a row buffer ([#1637](https://github.com/mapequation/infomap/issues/1637)) ([08a833e](https://github.com/mapequation/infomap/commit/08a833e4b08b08bc15b874b993201654a590ad5b))

## [2.16.1](https://github.com/mapequation/infomap/compare/v2.16.0...v2.16.1) (2026-11-28)


### Bug Fixes

* fall back to one module when a meta-data run ends at singleton modules ([#1336](https://github.com/mapequation/infomap/issues/1336)) ([c28d7ed](https://github.com/mapequation/infomap/commit/c28d7ed1d76c12c56320024cfd72a87ea84c636d))
* keep FlowCalculator linkable as C++14 ([#1402](https://github.com/mapequation/infomap/issues/1402)) ([53a2c0f](https://github.com/mapequation/infomap/commit/53a2c0f83fcd31782d97b9b6d67bd15dd1a1b5ed))
* let the lossy search form noise modules from unlinked nodes ([#1428](https://github.com/mapequation/infomap/issues/1428)) ([e030e49](https://github.com/mapequation/infomap/commit/e030e4987028383beb4efeb0614d287c5cb379aa))

## [2.16.0](https://github.com/mapequation/infomap/compare/v2.15.1...v2.16.0) (2026-10-26)


### Features

* dissolve intermediate modules that no longer pay for their codebook ([#1075](https://github.com/mapequation/infomap/issues/1075)) ([cacf8ff](https://github.com/mapequation/infomap/commit/cacf8ff870093908e8baf1688381ab20b690bb96)), closes [#1074](https://github.com/mapequation/infomap/issues/1074)
* generalize the multilayer prior to unequal layer node sets ([#1101](https://github.com/mapequation/infomap/issues/1101)) ([1309319](https://github.com/mapequation/infomap/commit/1309319ec64e0a10eeead6c3ac4473d2e0a40865))
* **js:** add a files option to the Node run() ([#1337](https://github.com/mapequation/infomap/issues/1337)) ([79af296](https://github.com/mapequation/infomap/commit/79af296bbe23bb7bf23cc6117ffdf1bb0d03567b))
* **python:** add NetworkX backend for community detection ([#667](https://github.com/mapequation/infomap/issues/667)) ([84952f8](https://github.com/mapequation/infomap/commit/84952f86c15b7ab0a15e9a39fa01d9f4768495e8))
* **python:** make the 3.0 removal window visible at runtime ([#1060](https://github.com/mapequation/infomap/issues/1060)) ([290dd41](https://github.com/mapequation/infomap/commit/290dd41d1e5f20ea0ea62ff7d4db14c979bc5bdc))
* **python:** node_id_attribute / layer_id_attribute / node_labels on the graph constructors and finders ([#1095](https://github.com/mapequation/infomap/issues/1095)) ([7322aa0](https://github.com/mapequation/infomap/commit/7322aa04fd63e2fcbe689a9c49d0cec4d20912b9))
* record the effective seed in the default output artifacts ([#1055](https://github.com/mapequation/infomap/issues/1055)) ([2a59e06](https://github.com/mapequation/infomap/commit/2a59e06eefbad216ee97ef46a17fa0756ae7a1da))
* report the effective number of top modules in the summary ([#1360](https://github.com/mapequation/infomap/issues/1360)) ([4f50d88](https://github.com/mapequation/infomap/commit/4f50d884e0fa1b3ffce37e372d46aa6fbb1bb005))
* stamp input identity into the artifacts a run publishes ([#1096](https://github.com/mapequation/infomap/issues/1096)) ([69a9701](https://github.com/mapequation/infomap/commit/69a970142c88f3abc645b18200c788ce1dd090e3))


### Bug Fixes

* aggregate physical nodes for every module of a seeded state tree ([#1209](https://github.com/mapequation/infomap/issues/1209)) ([#1241](https://github.com/mapequation/infomap/issues/1241)) ([a967992](https://github.com/mapequation/infomap/commit/a967992ebef5b5c5c035a3021ca079697e29441e))
* apply --multilayer-relax-to-self only to multilayer input ([#1191](https://github.com/mapequation/infomap/issues/1191)) ([#1199](https://github.com/mapequation/infomap/issues/1199)) ([44bdb31](https://github.com/mapequation/infomap/commit/44bdb3119168edda0c37112beab2bfb580b8f77d))
* apply the relax limits under --multilayer-relax-by-jsd in each direction ([#1340](https://github.com/mapequation/infomap/issues/1340)) ([a4a1bff](https://github.com/mapequation/infomap/commit/a4a1bff0c3a79ec2ea73a6141e7d1b1fe44f96b1))
* charge entropy-corrected sub-searches for their own nodes ([#1283](https://github.com/mapequation/infomap/issues/1283)) ([#1291](https://github.com/mapequation/infomap/issues/1291)) ([3e2eec1](https://github.com/mapequation/infomap/commit/3e2eec139c2c5b1ca03d464654028625ea8a3931))
* charge the entropy correction and module-count term on deep trees ([#1176](https://github.com/mapequation/infomap/issues/1176)) ([#1178](https://github.com/mapequation/infomap/issues/1178)) ([4075fb1](https://github.com/mapequation/infomap/commit/4075fb146bf80423a0a6b16bf2b953f1db2f1571))
* charge the entropy correction in bits, not nats ([#1033](https://github.com/mapequation/infomap/issues/1033)) ([b5459c7](https://github.com/mapequation/infomap/commit/b5459c77e217de3577d53b2c9b61d0108b8df432))
* charge the module-count preference on a scored partition ([#1052](https://github.com/mapequation/infomap/issues/1052)) ([2f28f14](https://github.com/mapequation/infomap/commit/2f28f14978b9a94ba6813137643994cf544d4f64))
* close the remaining paths where a file identity could outlive its truth ([#1099](https://github.com/mapequation/infomap/issues/1099)) ([e75cfaa](https://github.com/mapequation/infomap/commit/e75cfaa04e26deea787e325d80e59791ae148edf))
* code the module exit in sub-searches of memory networks ([#1282](https://github.com/mapequation/infomap/issues/1282)) ([770588d](https://github.com/mapequation/infomap/commit/770588dc2ed8de8bbaf592a80b2103d6974f72a3))
* correct regularized multilayer flow under --no-self-links ([#1364](https://github.com/mapequation/infomap/issues/1364)) ([31979ea](https://github.com/mapequation/infomap/commit/31979ea515e6b19478ce911e6fd241a6a556aea6))
* count a pair listed in both directions once on undirected input ([#1203](https://github.com/mapequation/infomap/issues/1203)) ([#1214](https://github.com/mapequation/infomap/issues/1214)) ([df9b2e0](https://github.com/mapequation/infomap/commit/df9b2e01283411652dd32205243a57a289d0bc4d))
* count a self-link as one arc in the directed regularized prior's average weight ([#1204](https://github.com/mapequation/infomap/issues/1204)) ([#1212](https://github.com/mapequation/infomap/issues/1212)) ([1f3426a](https://github.com/mapequation/infomap/commit/1f3426a1a0661c2b703eb210deccf31c051b6f7d))
* count non-trivial top modules after the prune dissolves modules ([#1362](https://github.com/mapequation/infomap/issues/1362)) ([9e535d3](https://github.com/mapequation/infomap/commit/9e535d312648b9b15fb9462fc269d3e64e111efe)), closes [#1361](https://github.com/mapequation/infomap/issues/1361)
* count parallel self-links once in the regularized degree sum ([#1162](https://github.com/mapequation/infomap/issues/1162)) ([6045d47](https://github.com/mapequation/infomap/commit/6045d470b2fd0e56f112d59e9fb64be252568749))
* decide sub-network links without reading a neighbour's parent ([#1227](https://github.com/mapequation/infomap/issues/1227)) ([6cc26d7](https://github.com/mapequation/infomap/commit/6cc26d75b056df33ff8a71ca196ec82666a7922b))
* define regularization strength 0 for nodes without out-links ([#1149](https://github.com/mapequation/infomap/issues/1149)) ([2343aaa](https://github.com/mapequation/infomap/commit/2343aaa1a1bf2a63d0b7804c87d455b088c08424))
* describe --flow-model undirdir links as directed in the run report, summary and parser notes ([#1355](https://github.com/mapequation/infomap/issues/1355)) ([a20d730](https://github.com/mapequation/infomap/commit/a20d730130f0ee7438ba6686eb87a40256be4b6b))
* do not take a node with only a self-link for dangling ([#1182](https://github.com/mapequation/infomap/issues/1182)) ([#1186](https://github.com/mapequation/infomap/issues/1186)) ([717d8ff](https://github.com/mapequation/infomap/commit/717d8ff7d19bee984a275b636bad041ebd3f9c17))
* exit with the input error code on malformed cluster data ([#1263](https://github.com/mapequation/infomap/issues/1263)) ([#1269](https://github.com/mapequation/infomap/issues/1269)) ([6c5afff](https://github.com/mapequation/infomap/commit/6c5afffcd97c84a5cac6235132abb3930cec9fb3))
* fall back to the super-level tree under a hard partition too ([#1222](https://github.com/mapequation/infomap/issues/1222)) ([2986f3c](https://github.com/mapequation/infomap/commit/2986f3c394ecc2dba300d3390ac650649fa6d936))
* fall back to the super-level tree when the recursive search ends above it ([#1159](https://github.com/mapequation/infomap/issues/1159)) ([b6f0dac](https://github.com/mapequation/infomap/commit/b6f0daccf7fe2fc524d77006aa343fd990a3389b))
* floor the largest variable Markov time scale at the minimum local scale ([#1191](https://github.com/mapequation/infomap/issues/1191)) ([#1334](https://github.com/mapequation/infomap/issues/1334)) ([19c0468](https://github.com/mapequation/infomap/commit/19c04682c53d879a82cdcca3fcc2bcf417351174))
* give --multilayer-relax-to-self the default model's flow ([#1342](https://github.com/mapequation/infomap/issues/1342)) ([a484c0e](https://github.com/mapequation/infomap/commit/a484c0eb61aecfe181cedde19ee41eff75ddcb3c))
* give -F sub modules the physical nodes of a state network ([#1262](https://github.com/mapequation/infomap/issues/1262)) ([#1276](https://github.com/mapequation/infomap/issues/1276)) ([10a5bfc](https://github.com/mapequation/infomap/commit/10a5bfcef2de49eebda36a4d0b429106f762a5b7))
* give each consolidated module its own metadata collection ([#1143](https://github.com/mapequation/infomap/issues/1143)) ([4ff4396](https://github.com/mapequation/infomap/commit/4ff43964054cc3590fd648f0b5a80a33df746a03))
* guard the _states output artifacts against overwriting the input ([#1049](https://github.com/mapequation/infomap/issues/1049)) ([08aa5aa](https://github.com/mapequation/infomap/commit/08aa5aa3385267dc396355c9cf7c1122c16e8162))
* ignore --recorded-teleportation under flow models that do not teleport ([#1194](https://github.com/mapequation/infomap/issues/1194)) ([c1c130c](https://github.com/mapequation/infomap/commit/c1c130c6eb966c9d801a2a2b9fb224732912cde3))
* ignore --regularized under flow models that do not teleport ([#1189](https://github.com/mapequation/infomap/issues/1189)) ([#1196](https://github.com/mapequation/infomap/issues/1196)) ([df1a1d1](https://github.com/mapequation/infomap/commit/df1a1d103df528ea1e9a8d17e67f8f05ab7f7c7e))
* iterate the flow to convergence, with no default iteration cap ([#1353](https://github.com/mapequation/infomap/issues/1353)) ([#1395](https://github.com/mapequation/infomap/issues/1395)) ([317e5b2](https://github.com/mapequation/infomap/commit/317e5b21960d8d3aa887d153bc05abc822031ebf))
* keep --preferred-number-of-modules out of sub-searches ([#1292](https://github.com/mapequation/infomap/issues/1292)) ([#1298](https://github.com/mapequation/infomap/issues/1298)) ([335c25c](https://github.com/mapequation/infomap/commit/335c25cf27c1f46af3000f14219a8d779581f119))
* keep --variable-markov-time independent of how undirected links are listed ([#1264](https://github.com/mapequation/infomap/issues/1264)) ([#1270](https://github.com/mapequation/infomap/issues/1270)) ([e78997d](https://github.com/mapequation/infomap/commit/e78997dd79fcb8402c5a257040f873bd109751d2))
* keep a hard partition from a tree file hard ([#1244](https://github.com/mapequation/infomap/issues/1244)) ([#1251](https://github.com/mapequation/infomap/issues/1251)) ([1bf6e63](https://github.com/mapequation/infomap/commit/1bf6e6319e090cfde23d8584dd9443a4d9d85314))
* keep a hard partition hard when it leaves nodes out ([#1206](https://github.com/mapequation/infomap/issues/1206)) ([#1217](https://github.com/mapequation/infomap/issues/1217)) ([cfd9761](https://github.com/mapequation/infomap/commit/cfd97614a2ef6ed48bffef7aa9e0f6268c3acdcc))
* keep node weights set through the API ([#1185](https://github.com/mapequation/infomap/issues/1185)) ([c817413](https://github.com/mapequation/infomap/commit/c817413da933b14e049cce15f2c66d8d6d4ae895))
* keep per-layer teleportation in modules of a deep regularized multilayer tree ([#1365](https://github.com/mapequation/infomap/issues/1365)) ([7be8642](https://github.com/mapequation/infomap/commit/7be864276bb08e827586d9a8943d9a6cf34ca016))
* keep sub-run errors inside the recursive search's OpenMP tasks ([#1179](https://github.com/mapequation/infomap/issues/1179)) ([b68a832](https://github.com/mapequation/infomap/commit/b68a832ea1bf3abcf3eb22401bb014cf659a89e0))
* keep the clu reader buildable as C++14 ([#1155](https://github.com/mapequation/infomap/issues/1155)) ([e13ee37](https://github.com/mapequation/infomap/commit/e13ee372115b51eb5dcab6b3c91835130c9208a1))
* keep the linlog damping interpolation smooth at q = 1 ([#1044](https://github.com/mapequation/infomap/issues/1044)) ([396eec9](https://github.com/mapequation/infomap/commit/396eec9fc823cb0ab850d89a05f92f943a52cd65))
* keep the variable Markov time scale non-negative ([#1191](https://github.com/mapequation/infomap/issues/1191)) ([#1255](https://github.com/mapequation/infomap/issues/1255)) ([d479210](https://github.com/mapequation/infomap/commit/d479210aad3fb75ecf887fa9d32bd99dbab78015))
* make numLevels the tree's depth so every channel reports the same number ([#1040](https://github.com/mapequation/infomap/issues/1040)) ([d82d814](https://github.com/mapequation/infomap/commit/d82d8147959def22235daa69ded62899a1094d26))
* make the one-level reference the one-module partition's codelength ([#1054](https://github.com/mapequation/infomap/issues/1054)) ([cecfe87](https://github.com/mapequation/infomap/commit/cecfe873baf58ef5ea34884b65c2032cd90320ae))
* normalize directed bipartite teleportation flow and fill feature link flow ([#1321](https://github.com/mapequation/infomap/issues/1321)) ([7b7b56a](https://github.com/mapequation/infomap/commit/7b7b56a76d055b071ca549ff027ae08057f849ec))
* pick only modules of leaf modules for -F fine-tuning ([#1216](https://github.com/mapequation/infomap/issues/1216)) ([#1223](https://github.com/mapequation/infomap/issues/1223)) ([f8381c7](https://github.com/mapequation/infomap/commit/f8381c76497e3238bda05801d45d643b3b4c0a6d))
* plan a shard's per-trial output paths with the writer's trial numbers ([#1062](https://github.com/mapequation/infomap/issues/1062)) ([09e4e8a](https://github.com/mapequation/infomap/commit/09e4e8a305a6c92534f6df335c4ace51998b9ae6))
* price a zero-flow module by the use of its codebook ([#1290](https://github.com/mapequation/infomap/issues/1290)) ([#1299](https://github.com/mapequation/infomap/issues/1299)) ([fce2201](https://github.com/mapequation/infomap/commit/fce2201087b7109896ba522a530102b66cb37395))
* print 0% when the recursive partition starts from a zero codelength ([#1234](https://github.com/mapequation/infomap/issues/1234)) ([#1238](https://github.com/mapequation/infomap/issues/1238)) ([5fc64e5](https://github.com/mapequation/infomap/commit/5fc64e52903348de5fa3a8e8961ac5277f06a990))
* print each output file on its own aligned line ([fa376a2](https://github.com/mapequation/infomap/commit/fa376a2a28d280af4da1b6e342f53a35c74782d9))
* **python:** announce the four removed Options fields on Options itself ([#1090](https://github.com/mapequation/infomap/issues/1090)) ([64ee6fb](https://github.com/mapequation/infomap/commit/64ee6fb019ded5504a3b1794e2dc7371e7059fa0))
* **python:** keep state node names when importing multilayer networks ([#1091](https://github.com/mapequation/infomap/issues/1091)) ([d9d02fc](https://github.com/mapequation/infomap/commit/d9d02fc3442cd080f57d8a5ba01c0301cd3bf6aa))
* **python:** make `level` the tree-level selector on Result, with `depth` as a deprecated alias ([#1093](https://github.com/mapequation/infomap/issues/1093)) ([ec60604](https://github.com/mapequation/infomap/commit/ec606042dfbc6e8c5d78387fb3dd9e490c9fbba1))
* **python:** MergeError under InfomapError; annotate_networkx / annotate_igraph as the canonical names ([#1094](https://github.com/mapequation/infomap/issues/1094)) ([9a30a1b](https://github.com/mapequation/infomap/commit/9a30a1be268ee28266f3ee63176abba3afc7ab3e))
* read a bare top-level tree row as a module of one node ([#1082](https://github.com/mapequation/infomap/issues/1082)) ([6578fe7](https://github.com/mapequation/infomap/commit/6578fe7bbf13719c58eda846b734e203b00601f7)), closes [#1067](https://github.com/mapequation/infomap/issues/1067)
* read cluster data of identity multilayer input as first-order ([#1273](https://github.com/mapequation/infomap/issues/1273)) ([#1277](https://github.com/mapequation/infomap/issues/1277)) ([5b0cc0f](https://github.com/mapequation/infomap/commit/5b0cc0f8a2031306ca780b3bd55c29a380e5a95c))
* refuse a link-free walk without flow under node weights as flow ([#1253](https://github.com/mapequation/infomap/issues/1253)) ([#1254](https://github.com/mapequation/infomap/issues/1254)) ([99758c9](https://github.com/mapequation/infomap/commit/99758c9f09d905142ea30a03492bcc814373baed))
* refuse a tree with a repeated state id instead of crashing ([#1341](https://github.com/mapequation/infomap/issues/1341)) ([8db5489](https://github.com/mapequation/infomap/commit/8db5489be5c697711fa94fdb9e249a7b71fbfb92))
* refuse a walk without flow when node weights are used as flow ([#1232](https://github.com/mapequation/infomap/issues/1232)) ([#1239](https://github.com/mapequation/infomap/issues/1239)) ([782a3ff](https://github.com/mapequation/infomap/commit/782a3ff4113ec99f1b3a09522225befbd45bcf6b))
* refuse bipartite links that do not cross the start id ([#1190](https://github.com/mapequation/infomap/issues/1190)) ([#1198](https://github.com/mapequation/infomap/issues/1198)) ([b9ad28e](https://github.com/mapequation/infomap/commit/b9ad28efbb6f211c927e2f430a4c01e9824c118a))
* reject meta-data input with no records instead of crashing ([#1173](https://github.com/mapequation/infomap/issues/1173)) ([ed7727f](https://github.com/mapequation/infomap/commit/ed7727ff1b8e8e6edcca3525587a9e8e5d2ce5f7))
* reject tree rows whose path is not a number ([#1208](https://github.com/mapequation/infomap/issues/1208)) ([#1215](https://github.com/mapequation/infomap/issues/1215)) ([a15bbcf](https://github.com/mapequation/infomap/commit/a15bbcf1cb0ac05788ee1c022ce7118e8c68c679))
* relax across gapped layer ids when no limit is set ([#1339](https://github.com/mapequation/infomap/issues/1339)) ([d96feb3](https://github.com/mapequation/infomap/commit/d96feb371428b7dcf56ed1163d6f8bbf35fd776a))
* renormalise teleport weights after uncoding bipartite feature nodes ([#1175](https://github.com/mapequation/infomap/issues/1175)) ([#1246](https://github.com/mapequation/infomap/issues/1246)) ([47bc8de](https://github.com/mapequation/infomap/commit/47bc8deffb58133f961c72cb81adb0c500b04d7e))
* report a clu file whose node ids repeat ([#1051](https://github.com/mapequation/infomap/issues/1051)) ([cf5194d](https://github.com/mapequation/infomap/commit/cf5194d8475044fa7523b2a81d6763645a16a073))
* report a regularized multilayer flow imbalance instead of aborting ([#1053](https://github.com/mapequation/infomap/issues/1053)) ([007c827](https://github.com/mapequation/infomap/commit/007c8277a21a02b06f15b02ac79e955c5babe4c5))
* report an index codelength in the super consolidation log ([#1056](https://github.com/mapequation/infomap/issues/1056)) ([0a1adb1](https://github.com/mapequation/infomap/commit/0a1adb1f9bae02e8bee96e1b3e44358ab968fe4c))
* report the codelength of a one-node network under a module preference ([#1293](https://github.com/mapequation/infomap/issues/1293)) ([#1297](https://github.com/mapequation/infomap/issues/1297)) ([b59aa41](https://github.com/mapequation/infomap/commit/b59aa41f109d2e00b54fbeaab25822dcb5ede99a))
* report the codelength of the regularized multilayer one-module fallback ([#1285](https://github.com/mapequation/infomap/issues/1285)) ([#1289](https://github.com/mapequation/infomap/issues/1289)) ([d7a7b44](https://github.com/mapequation/infomap/commit/d7a7b44692c110ac9b7470512b7936f147f4a47a))
* report the codelength of the tree -F returns from a deeper seed ([#1243](https://github.com/mapequation/infomap/issues/1243)) ([10bd22b](https://github.com/mapequation/infomap/commit/10bd22b840b1978ee5d8c280eab647f1cf454bd8))
* report the threads a run actually starts ([#1148](https://github.com/mapequation/infomap/issues/1148)) ([133b98c](https://github.com/mapequation/infomap/commit/133b98c370244f579492c284750f77a5ae77f088))
* reset the dangling flow sum on every run ([#1201](https://github.com/mapequation/infomap/issues/1201)) ([#1211](https://github.com/mapequation/infomap/issues/1211)) ([10367ce](https://github.com/mapequation/infomap/commit/10367ce0e82961ddd0d3d601e7e3b5092dd5be53))
* restore the leaf network terms before a trial after a restored super-level tree ([#1284](https://github.com/mapequation/infomap/issues/1284)) ([fc348da](https://github.com/mapequation/infomap/commit/fc348daeea0f4240274a9ef42e1a7920b6e6b992))
* **R:** keep silent and verbosity_level on the 3.0 option surface ([#1098](https://github.com/mapequation/infomap/issues/1098)) ([ea0ef0b](https://github.com/mapequation/infomap/commit/ea0ef0be413e4a09b5c7b7fdb6df51c46bab47f2))
* **R:** make level the tree-level selector, with depth_level as a deprecated alias ([#1102](https://github.com/mapequation/infomap/issues/1102)) ([1622bdb](https://github.com/mapequation/infomap/commit/1622bdb3a1a753a6d3a140b61e9ccb7b8de7c1f1))
* **R:** route remove_link and set_meta_data through the wrapper ([#1100](https://github.com/mapequation/infomap/issues/1100)) ([25a17d2](https://github.com/mapequation/infomap/commit/25a17d28cd902ee170dc5ad4b7d94ffd53ceadde))
* scale recorded link flow by the configured teleportation rate ([#1184](https://github.com/mapequation/infomap/issues/1184)) ([#1242](https://github.com/mapequation/infomap/issues/1242)) ([896f6d7](https://github.com/mapequation/infomap/commit/896f6d795a46a04275fc17714c1c1c9204179779))
* scale the negative module flow guard with the Markov time ([#1193](https://github.com/mapequation/infomap/issues/1193)) ([f3c983d](https://github.com/mapequation/infomap/commit/f3c983d9b54b4269e0fc11c5a63ef129d20b4ec7))
* score a hard partition run on the tree it returns ([#1207](https://github.com/mapequation/infomap/issues/1207)) ([#1218](https://github.com/mapequation/infomap/issues/1218)) ([2d5e7c7](https://github.com/mapequation/infomap/commit/2d5e7c7bd44b7d7254b75b72bac594cd5b164aa7))
* score a re-initialised leaf partition with the leaf network's terms ([#998](https://github.com/mapequation/infomap/issues/998)) ([f3ac046](https://github.com/mapequation/infomap/commit/f3ac046626f3e6c21af0b3da7ac8ac57f96c4d98))
* score metadata moves without modifying the module's collection ([#1160](https://github.com/mapequation/infomap/issues/1160)) ([b62f7d2](https://github.com/mapequation/infomap/commit/b62f7d2465a0a72cc31f3bd280a8d78534f2c8fe))
* score the flat-shortcut tree, and drop the dead --lossy input guard ([#1014](https://github.com/mapequation/infomap/issues/1014)) ([c442701](https://github.com/mapequation/infomap/commit/c4427013f6586f7d8fe28e1a7b29a997c218332d))
* set the log precision once per run, not in every sub-Infomap ([#1226](https://github.com/mapequation/infomap/issues/1226)) ([0d88dc8](https://github.com/mapequation/infomap/commit/0d88dc82ab9e57899b52718afa89b2a471eb8379))
* skip the entropy correction on a network without links ([#1296](https://github.com/mapequation/infomap/issues/1296)) ([#1300](https://github.com/mapequation/infomap/issues/1300)) ([b1f8c38](https://github.com/mapequation/infomap/commit/b1f8c385cc50a1c1b52f95bea3da5b65d2a6f8ad))
* sort a restored tree on flow ([#1202](https://github.com/mapequation/infomap/issues/1202)) ([#1213](https://github.com/mapequation/infomap/issues/1213)) ([e817a60](https://github.com/mapequation/infomap/commit/e817a600057cea82c627eeb8caacbec742129424))
* stamp the R surface and warn on --pretty before the 3.0 removals ([#1092](https://github.com/mapequation/infomap/issues/1092)) ([8c62361](https://github.com/mapequation/infomap/commit/8c62361717ffdaa2fc6e5be3378205693b060a23))
* stop the aggregation loop at the first pass that merges nothing ([#1142](https://github.com/mapequation/infomap/issues/1142)) ([d01700a](https://github.com/mapequation/infomap/commit/d01700a3ced306c6e0c8b10b3fd12aedf6bbebd6))
* sum an undirected pair listed as a b and b a into one link of the run ([#1367](https://github.com/mapequation/infomap/issues/1367)) ([b3718cf](https://github.com/mapequation/infomap/commit/b3718cf82b1b8135be94d474b4f42c9488d297d7))
* take leaf enter and exit flow from the links under --regularized ([#1247](https://github.com/mapequation/infomap/issues/1247)) ([4049adc](https://github.com/mapequation/infomap/commit/4049adc5dbafcc9761cbbcfc6765fb4e85aa656f))
* take regularized multilayer leaf flow from the links ([#1317](https://github.com/mapequation/infomap/issues/1317)) ([eefaea4](https://github.com/mapequation/infomap/commit/eefaea4f4e217573e18b5f7799fdbebf0cd6e2b0))
* undirected module links once per pair, and undirdir output marked directed ([#1350](https://github.com/mapequation/infomap/issues/1350)) ([d622e5c](https://github.com/mapequation/infomap/commit/d622e5c502c533de14b60e3f7f58668f4420fce6))
* warn when multilayer input replaces the flow model ([#1233](https://github.com/mapequation/infomap/issues/1233)) ([#1240](https://github.com/mapequation/infomap/issues/1240)) ([7b8e7cb](https://github.com/mapequation/infomap/commit/7b8e7cbfdab0e6d71bb1bf27cf827df1397f3fd4))
* warn when undirected flow runs on a state network that is not multilayer ([#1384](https://github.com/mapequation/infomap/issues/1384)) ([#1385](https://github.com/mapequation/infomap/issues/1385)) ([ef94d09](https://github.com/mapequation/infomap/commit/ef94d098c511bc705c4d1e26685e12f597835b46))
* weigh unweighted meta data by the leaf count on a scored tree ([#1271](https://github.com/mapequation/infomap/issues/1271)) ([#1272](https://github.com/mapequation/infomap/issues/1272)) ([00a2a4e](https://github.com/mapequation/infomap/commit/00a2a4eb997e9dfd6c8d2606215c42254efbb2f4))
* write the pre-flow artifacts after the network is classified ([#1050](https://github.com/mapequation/infomap/issues/1050)) ([af74a54](https://github.com/mapequation/infomap/commit/af74a5431a1c5642cc87b57b994d6c5b415839be))


### Performance Improvements

* hash input files with XXH64 through unbuffered stdio ([#1172](https://github.com/mapequation/infomap/issues/1172)) ([77e08aa](https://github.com/mapequation/infomap/commit/77e08aa4e93b3b1c58d7e92dc622b04705c93eeb))
* parse --cluster-data once per run instead of once per trial plus once to warn ([#1076](https://github.com/mapequation/infomap/issues/1076)) ([ab6ddde](https://github.com/mapequation/infomap/commit/ab6dddef60a29ed7dd94571700432b2d4111d8aa)), closes [#1072](https://github.com/mapequation/infomap/issues/1072)
* skip the leaf walk for parallel trials that cannot win ([#1174](https://github.com/mapequation/infomap/issues/1174)) ([301134e](https://github.com/mapequation/infomap/commit/301134e3ba21e6586549a1a8f1ede9d6a4e10b5b))
* validate cluster-data tree shape where input enters, not on every materialization ([#991](https://github.com/mapequation/infomap/issues/991)) ([75ad621](https://github.com/mapequation/infomap/commit/75ad621e43717608a11a637d54dd6650e5ef3911))

## [2.15.1](https://github.com/mapequation/infomap/compare/v2.15.0...v2.15.1) (2026-08-04)


### Bug Fixes

* configure the super-level objective from the run, not from defaults ([#955](https://github.com/mapequation/infomap/issues/955)) ([497d86b](https://github.com/mapequation/infomap/commit/497d86b642b61285aaf786a1701817640199d3fc))
* honor an explicit single-trial cap for --converge ([#928](https://github.com/mapequation/infomap/issues/928)) ([7ff63d1](https://github.com/mapequation/infomap/commit/7ff63d168868cad63acc3cce9bbcf72539795541))
* **js:** stop dropping per-run args and returning the input as Infomap's output ([#951](https://github.com/mapequation/infomap/issues/951)) ([1811d5c](https://github.com/mapequation/infomap/commit/1811d5c675040d95aa7521cb6d6c0647006ce22f))
* keep a rejected argument off stdout when the caller asked for silence ([#940](https://github.com/mapequation/infomap/issues/940)) ([0d949eb](https://github.com/mapequation/infomap/commit/0d949eb0544cc0143c9550af5e0cca69ca9d9c9b))
* keep output artifacts readable and say when a tree cannot be read back ([#952](https://github.com/mapequation/infomap/issues/952)) ([8cbf0f8](https://github.com/mapequation/infomap/commit/8cbf0f8eee8e22a8993cc54a9374ee3a857828db))
* keep the memory codelength scalar in sync with the module map ([48a1ef5](https://github.com/mapequation/infomap/commit/48a1ef565d287b0181a251d4f1a1f1fca930d0d7)), closes [#836](https://github.com/mapequation/infomap/issues/836)
* let the entropy-bias correction reach the move loop ([#922](https://github.com/mapequation/infomap/issues/922)) ([eb0c444](https://github.com/mapequation/infomap/commit/eb0c4445aa696f2135c8fd1f5af6c8467b7dde7e))
* make distributed runs publishable, verifiable and interruptible ([#953](https://github.com/mapequation/infomap/issues/953)) ([24cf348](https://github.com/mapequation/infomap/commit/24cf348c6192aae69f99380b33f6b9ba94670360))
* **python:** accept os.PathLike consistently across file-reading entry points ([#809](https://github.com/mapequation/infomap/issues/809)) ([db5b960](https://github.com/mapequation/infomap/commit/db5b9605867f26c4cf6d4041c277cdedc2160c0e))
* **python:** consolidate the file-path contract across all surfaces ([#811](https://github.com/mapequation/infomap/issues/811)) ([1a325b6](https://github.com/mapequation/infomap/commit/1a325b6a3545af503af8636ca1148031d364e59d))
* **python:** keep an adapter's inferred flow model across option rendering ([#916](https://github.com/mapequation/infomap/issues/916)) ([ad315fd](https://github.com/mapequation/infomap/commit/ad315fde9ed9b50d9eb8818ae17e27e243ea01e6))
* **python:** let an explicit keyword override the options carrier at its default ([#921](https://github.com/mapequation/infomap/issues/921)) ([01b73d3](https://github.com/mapequation/infomap/commit/01b73d32c9698639b07134f038f368890becee03))
* **python:** name the engine that went stale, and drop a remedy that reproduces the error ([#931](https://github.com/mapequation/infomap/issues/931)) ([fbefec2](https://github.com/mapequation/infomap/commit/fbefec24d31b8a606a94c0f878e3be74e8e8532b))
* read the list form of OMP_NUM_THREADS and give the thread ICV back ([#929](https://github.com/mapequation/infomap/issues/929)) ([823b93f](https://github.com/mapequation/infomap/commit/823b93f2fce182eac63b6b098d03a40eeb5de48b))
* redistribute dangling flow on bipartite input in the directed model ([#945](https://github.com/mapequation/infomap/issues/945)) ([cf5d59c](https://github.com/mapequation/infomap/commit/cf5d59cfd8d7291fcd9b0f195f55d800081cd990))
* refuse a run whose module flow went negative ([#963](https://github.com/mapequation/infomap/issues/963)) ([ff32bd8](https://github.com/mapequation/infomap/commit/ff32bd8c25c0d46cc19a74e3d317da7c03249f35))
* refuse bipartite teleportation without return links and report flow convergence ([#950](https://github.com/mapequation/infomap/issues/950)) ([89a98e2](https://github.com/mapequation/infomap/commit/89a98e20c7a5c26e0db3a9309d8af04fb588fff9))
* refuse to write output over the run's own input ([#927](https://github.com/mapequation/infomap/issues/927)) ([230c263](https://github.com/mapequation/infomap/commit/230c263049f3f93fc226aefd9b1cce1d3d986c41))
* reject a degenerate flow distribution instead of reporting codelength 0 ([#917](https://github.com/mapequation/infomap/issues/917)) ([940a320](https://github.com/mapequation/infomap/commit/940a320d653d5ce29694695a20ba168f371af899))
* reject intake values that were silently reinterpreted as another network ([#942](https://github.com/mapequation/infomap/issues/942)) ([899ffcf](https://github.com/mapequation/infomap/commit/899ffcfad07a5594fc00989e1caf88f51aabe9c9))
* **R:** validate node, state and layer ids instead of coercing them ([#918](https://github.com/mapequation/infomap/issues/918)) ([399a069](https://github.com/mapequation/infomap/commit/399a0695904a06ced20b99aa98f65c9010f5526b))
* seed every trial the same way, in every mode ([#949](https://github.com/mapequation/infomap/issues/949)) ([86116d7](https://github.com/mapequation/infomap/commit/86116d74f825e87d65380660457dfb2fc9af596a))
* stop handing Python and R objects that outlive the memory they point at ([#954](https://github.com/mapequation/infomap/issues/954)) ([6748dd6](https://github.com/mapequation/infomap/commit/6748dd66297fd6b390afa09a98bd897d96fb0bb1))
* stop R and JS rendering option values the argument string cannot carry ([#936](https://github.com/mapequation/infomap/issues/936)) ([c1b126b](https://github.com/mapequation/infomap/commit/c1b126b382913024ed32ba76d790bf04d025bc51))
* stop the bipartite flow adjustment leaving negative enter/exit flow ([#961](https://github.com/mapequation/infomap/issues/961)) ([fd2ddcd](https://github.com/mapequation/infomap/commit/fd2ddcde6614c39629347a7cc8ee7d76d9d6c0ae))
* validate cluster-data tree shape and node membership before using it ([#948](https://github.com/mapequation/infomap/issues/948)) ([d55c236](https://github.com/mapequation/infomap/commit/d55c2365051a282f309043ee69425b5c19fb562b))
* warn when the objective cannot apply a configured option ([#956](https://github.com/mapequation/infomap/issues/956)) ([5aa854f](https://github.com/mapequation/infomap/commit/5aa854f3cadbe6509f9727fc48413a2836e8ba31))


### Performance Improvements

* hoist per-node-constant plogp out of the OO move-loop delta ([7da08cf](https://github.com/mapequation/infomap/commit/7da08cfbd37063993fcc2f6b8b2978b91ac3745c)), closes [#867](https://github.com/mapequation/infomap/issues/867)

## [2.15.0](https://github.com/mapequation/infomap/compare/v2.14.0...v2.15.0) (2026-07-13)


### Features

* add a pluggable RNG seam for native embedders ([#423](https://github.com/mapequation/infomap/issues/423)) ([54103bd](https://github.com/mapequation/infomap/commit/54103bde73a492f6510c8e73e26cf6093076ef10))
* add infomap-network v1.0 JSON input format ([#645](https://github.com/mapequation/infomap/issues/645)) ([#668](https://github.com/mapequation/infomap/issues/668)) ([a15e3c4](https://github.com/mapequation/infomap/commit/a15e3c47966dea0dd2be40c4b48f03cc21e6748b))
* allow naming state nodes via addStateNode, wire through Python/R ([#799](https://github.com/mapequation/infomap/issues/799)) ([0638d54](https://github.com/mapequation/infomap/commit/0638d54a6aab8604fcb4c565082187e673514980))
* expose max/min flow iterations and flow tolerance in the API ([#764](https://github.com/mapequation/infomap/issues/764)) ([3a4b868](https://github.com/mapequation/infomap/commit/3a4b86878fdcf7aff033766d89011cb11b1b1907))
* **python:** accept an options= carrier on the graph community finders ([e4d2f1f](https://github.com/mapequation/infomap/commit/e4d2f1f7217553f5e041a4368db76c87cb00ebfe))
* **python:** accept an options= carrier on the stateful Infomap ([d127c87](https://github.com/mapequation/infomap/commit/d127c87b33d29301d3459f2e01bd2772b2829db4))
* **python:** add infomap.datasets with the bundled example networks ([#712](https://github.com/mapequation/infomap/issues/712)) ([3e083f3](https://github.com/mapequation/infomap/commit/3e083f3578a03a88a039fca4bd43cf7c1a634d76))
* **python:** add Result.summary() and Result.to_series() ([#783](https://github.com/mapequation/infomap/issues/783)) ([8ddd19d](https://github.com/mapequation/infomap/commit/8ddd19dd1fd207cb558e36560d09f7a6be400755))
* **python:** add Result.to_networkx and Result.to_igraph methods ([8e56bf2](https://github.com/mapequation/infomap/commit/8e56bf235d4b54c061a21c5d6abf9ab781682609))
* **python:** add signature-tier metadata to the parameter catalog ([#751](https://github.com/mapequation/infomap/issues/751)) ([f7451bb](https://github.com/mapequation/infomap/commit/f7451bbb4afa25eaff90069912c79da1e6fefe56))
* **python:** close builder/data-model gaps and type the Infomap facade ([b09384f](https://github.com/mapequation/infomap/commit/b09384f2ecdc86e47fd2b112f33abe60ac08d83b))
* **python:** emit type annotations on the generated Infomap signatures ([#752](https://github.com/mapequation/infomap/issues/752)) ([46883c8](https://github.com/mapequation/infomap/commit/46883c8ab9ea69bace9e278360251e803389e273))
* **python:** file writers on Result and Network ([#766](https://github.com/mapequation/infomap/issues/766)) ([e4537cf](https://github.com/mapequation/infomap/commit/e4537cfa754e306c7aa3a351fd746ad632d875b6))
* **python:** guard run() inputs, validate initial_partition, advise on Network logging ([b84c3b2](https://github.com/mapequation/infomap/commit/b84c3b2872a9348b3a94d9571e09229f2938f6b3))
* **python:** make infomap.run the canonical run entry point ([0210c27](https://github.com/mapequation/infomap/commit/0210c2728e45d78c165a98be07a33c59aef05969))
* **python:** mark non-engine Options fields in the generated docstring ([3fa4176](https://github.com/mapequation/infomap/commit/3fa4176d0d00b46e476c95f0d00c965b58c15f3a))
* **python:** public io namespace, tl re-exports, and API consistency cleanups ([f73e5dc](https://github.com/mapequation/infomap/commit/f73e5dc56a0bd5b282abedf8dcc9bc39cb52bb6c))
* **python:** render the Infomap summary card as Result._repr_html_ ([1764c05](https://github.com/mapequation/infomap/commit/1764c05eec765143362a13a059e1fb7a8c129bb1))
* **python:** route the engine log through Python logging ([#763](https://github.com/mapequation/infomap/issues/763)) ([182fc6a](https://github.com/mapequation/infomap/commit/182fc6ad911a352729cdf0ff117d20c21a6d63c3))
* **python:** sand down Result/Network agent-usability edges ([9cfb82d](https://github.com/mapequation/infomap/commit/9cfb82d27ae490a401c7bb0295271d01a5d4f072))
* **python:** steer Options errors and publish a machine-readable option catalog ([08f1911](https://github.com/mapequation/infomap/commit/08f191177ed8ada9656a6d82500e1c397e0fa2f2))
* **python:** surface the common-tier options on the run() signature ([4354fe0](https://github.com/mapequation/infomap/commit/4354fe08233ed6aa7281612166b397c16765a1c2))
* **python:** type the Network builder; ship py.typed in the sdist ([be70823](https://github.com/mapequation/infomap/commit/be70823d78e275166ab4cc1519fff51dad663802))
* **python:** validate numeric options against the catalog's ranges ([d50903a](https://github.com/mapequation/infomap/commit/d50903a0cd58d097bc90d984c2d78740a67b2539))
* **python:** validate option values and steer agents off usability traps ([450efce](https://github.com/mapequation/infomap/commit/450efce0fc3bf6f8dce206b969ca0072af38e9c7))
* **python:** warn on legacy instance accessors; clearer empty-network error ([d731321](https://github.com/mapequation/infomap/commit/d7313213426a8d911f75be91962149b7a9b7f51f))
* **python:** warn when args-only output options can't take effect ([b4c30aa](https://github.com/mapequation/infomap/commit/b4c30aa26daa64453fa5b3e87c6e3f5b57152878))
* **python:** widen num_threads to str | int | None via a types override ([0ebf437](https://github.com/mapequation/infomap/commit/0ebf437fb786d8597c05df9f2c381e841b385466))


### Bug Fixes

* honor --max-flow-iterations in regularized multilayer flow ([94905a7](https://github.com/mapequation/infomap/commit/94905a7da3144e2801443d1583a68c9431d50d7d))
* **python:** align and tidy the graph-library adapter surface ([90cebe0](https://github.com/mapequation/infomap/commit/90cebe0b9b7e417696fce331395a3d28a68779b9))
* **python:** attribute the export mismatch warning to the caller; unify two error types ([72dacf2](https://github.com/mapequation/infomap/commit/72dacf293910de5bac4a5404f1944f4bc4d36746))
* **python:** correct error types, path handling, and duplicated helpers ([6149487](https://github.com/mapequation/infomap/commit/61494879d946934c54f120b839ac71d19a3ed055))
* **python:** correct factual slips surfaced by the API review ([9472b69](https://github.com/mapequation/infomap/commit/9472b69180941d5547bf793125935c28557253e2))
* **python:** correct hide_bipartite_nodes docs and surface random-move defaults ([4a3bb7e](https://github.com/mapequation/infomap/commit/4a3bb7ef78f87b6d43f1beb955c563dd1cc2b9a0))
* **python:** correct the binding_default return annotation ([1087300](https://github.com/mapequation/infomap/commit/1087300c3fa70acd0d3dc5fe43beb6ff478168b6))
* **python:** don't flag a 2x2 array as a dense adjacency matrix ([132d754](https://github.com/mapequation/infomap/commit/132d7546a95c30c02008e249066756f39855086a))
* **python:** don't flag verbosity_level inert under routed DEBUG logging ([25d588a](https://github.com/mapequation/infomap/commit/25d588a583dace77647e560c2e2e5612dac82ea5))
* **python:** don't warn that hide_bipartite_nodes is inert ([4406f21](https://github.com/mapequation/infomap/commit/4406f212727ae3d99596d362964ce3fdf37572f7))
* **python:** emit a runtime deprecation warning on the legacy Infomap methods ([31903e7](https://github.com/mapequation/infomap/commit/31903e73de670f6162c9d4adfd687f504bc31e99))
* **python:** emit the advanced-tier deprecation warning from infomap.run() ([4c9d394](https://github.com/mapequation/infomap/commit/4c9d394fa2cb04aa8e60f81135285152bc897707))
* **python:** extend Result legacy-accessor hints to camelCase spellings ([c32c17e](https://github.com/mapequation/infomap/commit/c32c17e5d6104a41f17a0929971322a8f0ced989))
* **python:** import pandas lazily to avoid OpenMP duplicate-runtime abort ([#709](https://github.com/mapequation/infomap/issues/709)) ([eaffa4a](https://github.com/mapequation/infomap/commit/eaffa4a481f8164b5067eaabe36d3a0cab80a5b1))
* **python:** keep native attribute types in to_networkx and to_igraph ([7c1b31b](https://github.com/mapequation/infomap/commit/7c1b31b0db284acb381a193b42ce26649590db99))
* **python:** keep the option generator in sync with the directed/flow_model fix ([9822347](https://github.com/mapequation/infomap/commit/98223472e002022314853e00894d73dc6bc11e44))
* **python:** make the Python API silent by default ([#735](https://github.com/mapequation/infomap/issues/735)) ([a53c0a6](https://github.com/mapequation/infomap/commit/a53c0a657763163971c970ec2103c4b6393d4e1c))
* **python:** only warn on a real directed/flow_model conflict ([34ff4c6](https://github.com/mapequation/infomap/commit/34ff4c6ba1dda683634aa392a9642985f52bb133))
* **python:** re-export engine log hooks under their private names ([c88f7ea](https://github.com/mapequation/infomap/commit/c88f7eac0300ee283cc4b7b2856de20a974664ad))
* **python:** redirect legacy accessors on Result; correct the directed docs ([689d97f](https://github.com/mapequation/infomap/commit/689d97f650b42cbe5a1e5905042a96c33ea8e936))
* **python:** regenerate JS parameter metadata and address review comments ([56b223c](https://github.com/mapequation/infomap/commit/56b223c17b38802c757163fe12e79b302cbd9345))
* **python:** resolve API review findings ([f793470](https://github.com/mapequation/infomap/commit/f793470c28188c294b6e6397506b9b9e826b4306))
* **python:** route result.py iterator types through _core, not _swig ([2bcc2be](https://github.com/mapequation/infomap/commit/2bcc2beb9b3319f6e185841ac6f08ac87c28de80))
* **python:** sharpen run() front-door warnings and error messages ([01f1f4c](https://github.com/mapequation/infomap/commit/01f1f4c1ea46e17631ee22ba015c671ec3bebb59))
* **python:** sharpen two error surfaces on the run/result API ([4830216](https://github.com/mapequation/infomap/commit/48302163ca137c5fabaa1193a751451989febb08))
* **python:** stop the default Result read path nagging and trim guard lectures ([9e01007](https://github.com/mapequation/infomap/commit/9e0100776dec4890c4966450eebad3a815224dbc))
* **python:** turn agent-facing run/Network/Result footguns into guided errors ([9a9723f](https://github.com/mapequation/infomap/commit/9a9723fbc3d73506852cf9c60812df625209e1a8))
* **python:** validate the choices and bindingOnly override sections ([412f1c8](https://github.com/mapequation/infomap/commit/412f1c8b0ea251c057f7ef70c88d2a6639382fcb))
* **python:** warn on deprecated pretty and attribute option warnings to user code ([894c628](https://github.com/mapequation/infomap/commit/894c628c2c2ff28c5de2755bf8fa26d01809cab0))
* **python:** warn once per Network that its engine is silent for life ([3a72905](https://github.com/mapequation/infomap/commit/3a72905ab0175326ad0ab4787929ff54cb142764))
* **python:** warning and logging behavior for the 3.0 deprecation surface ([d49061f](https://github.com/mapequation/infomap/commit/d49061fc95042bbfbfbc1234fd1bccf056b5c246))


### Performance Improvements

* **python:** compute effective-num-modules lazily in Result ([#701](https://github.com/mapequation/infomap/issues/701)) ([c147cb0](https://github.com/mapequation/infomap/commit/c147cb0ba4561d41790f0743e529d2d390416de4))


### Reverts

* C++17 follow-up refactors ([#725](https://github.com/mapequation/infomap/issues/725)–[#730](https://github.com/mapequation/infomap/issues/730)) ([#731](https://github.com/mapequation/infomap/issues/731)) ([094ba1f](https://github.com/mapequation/infomap/commit/094ba1f9f8e0a8ccd6a6d381c9775193f30c3322))

## [2.14.0](https://github.com/mapequation/infomap/compare/v2.13.0...v2.14.0) (2026-06-30)


### Features

* expose state node names in Python and R results ([#700](https://github.com/mapequation/infomap/issues/700)) ([37e0854](https://github.com/mapequation/infomap/commit/37e085457338979a0390e36ac6411c68908bbc20)), closes [#699](https://github.com/mapequation/infomap/issues/699)
* **python:** redesign the Python API — Network, Result, Options, functional run() ([#694](https://github.com/mapequation/infomap/issues/694)) ([459d786](https://github.com/mapequation/infomap/commit/459d786ad5ce9fd2f71afaad57e6f64c8ff1b1ef))


### Bug Fixes

* reject ill-defined link weights at ingestion ([#698](https://github.com/mapequation/infomap/issues/698)) ([c2696a1](https://github.com/mapequation/infomap/commit/c2696a180a0436a4dfc1f830765ea912fe92432c))

## [2.13.0](https://github.com/mapequation/infomap/compare/v2.12.0...v2.13.0) (2026-06-23)


### Features

* add --multilayer-relax-to-self compact multilayer coupling ([#684](https://github.com/mapequation/infomap/issues/684)) ([7603a3f](https://github.com/mapequation/infomap/commit/7603a3f4c1766127fb1353752e2ffac0b5cbc76d))
* add cooperative interrupt hooks for long-running runs ([#682](https://github.com/mapequation/infomap/issues/682)) ([646a986](https://github.com/mapequation/infomap/commit/646a986b5a5b5601fc3871150b262de63ebb2278))
* add soft --preferred-number-of-levels depth preference ([#678](https://github.com/mapequation/infomap/issues/678)) ([e536f22](https://github.com/mapequation/infomap/commit/e536f2221c494b461a215fdf568cf4e2ad428cef))
* **js:** add Node.js build for testing and JS pipeline ([#686](https://github.com/mapequation/infomap/issues/686)) ([5781d9f](https://github.com/mapequation/infomap/commit/5781d9ffcbeef433834162c1822aab6f6df03803)), closes [#685](https://github.com/mapequation/infomap/issues/685)
* lossy map equation with noise modules (feature-flagged) ([#656](https://github.com/mapequation/infomap/issues/656)) ([ab1301f](https://github.com/mapequation/infomap/commit/ab1301f99df5c32f0203c8edc78745463cfd329c))
* multilayer cluster-data in the Python/R API ([#661](https://github.com/mapequation/infomap/issues/661)) ([39478a4](https://github.com/mapequation/infomap/commit/39478a467b3ebd8c9f89231a5611dcc93e5e2dde))
* stop trials on a codelength plateau with --converge ([#666](https://github.com/mapequation/infomap/issues/666)) ([474c6ca](https://github.com/mapequation/infomap/commit/474c6caf7c18f42e495ee65e45bd4f3efd468cf2))
* use pretty console output and migrate to fmt ([#648](https://github.com/mapequation/infomap/issues/648)) ([6179e00](https://github.com/mapequation/infomap/commit/6179e00a5a20dc1063312da713e2653e80538d4d))


### Bug Fixes

* correct lossy map equation for reciprocal links and one-level reference ([#669](https://github.com/mapequation/infomap/issues/669)) ([4cddf5d](https://github.com/mapequation/infomap/commit/4cddf5dc263789671ef0dcf1b7cbbbf02f04b59d))
* repair InfoNode API mismatch in materialize-and-free ([4d57aff](https://github.com/mapequation/infomap/commit/4d57aff0797e85e14ce343563acf097c7aca23ca))


### Performance Improvements

* arena-pool allocation for InfoNode/InfoEdge in InfomapBase ([#650](https://github.com/mapequation/infomap/issues/650)) ([f5f93ea](https://github.com/mapequation/infomap/commit/f5f93eaf7ecf445e44ff34fe4337e26bdcdf526e))
* build multilayer networks directly into CSR link storage ([#680](https://github.com/mapequation/infomap/issues/680)) ([b26c71b](https://github.com/mapequation/infomap/commit/b26c71b14804596e92b7b7d29d8540708d5fd19d))
* CSR link storage for ordinary and state network construction ([#670](https://github.com/mapequation/infomap/issues/670)) ([94d5cba](https://github.com/mapequation/infomap/commit/94d5cba56a33c189c76ed34674b838c8f1e74bc3))
* flatten the physical-node module maps to sorted vectors ([#653](https://github.com/mapequation/infomap/issues/653)) ([a6cdb66](https://github.com/mapequation/infomap/commit/a6cdb66c82cfa62528b191937d07597d98bc55ed))
* key the parse link maps by state id instead of StateNode ([#654](https://github.com/mapequation/infomap/issues/654)) ([05cadfc](https://github.com/mapequation/infomap/commit/05cadfcd4b4596c71cf6b53c856f8ecb29096c3b))
* materialize-and-free sub-Infomap working sets ([#660](https://github.com/mapequation/infomap/issues/660)) ([c82cb51](https://github.com/mapequation/infomap/commit/c82cb51a46dab0c4092e6cebf1c087cf2dc048a5))
* move InfoNode feature-only fields out-of-line ([#659](https://github.com/mapequation/infomap/issues/659)) ([b25099f](https://github.com/mapequation/infomap/commit/b25099f73715c08fbfe06d5b0238d1dbb7f95f27))
* replace level-synchronous recursion with a task graph ([#651](https://github.com/mapequation/infomap/issues/651)) ([fc5156d](https://github.com/mapequation/infomap/commit/fc5156d24f46b8f11ba48208bac5fc939e54ed10))
* reuse move-sweep buffers and rebuild the inner-parallel commit ([#652](https://github.com/mapequation/infomap/issues/652)) ([ab3c2db](https://github.com/mapequation/infomap/commit/ab3c2db2abbbe308968ae18b4811a6ee39903384))

## [2.12.0](https://github.com/mapequation/infomap/compare/v2.11.0...v2.12.0) (2026-06-08)


### Features

* --num-threads auto resolving cpuset / SLURM / OMP ([#634](https://github.com/mapequation/infomap/issues/634)) ([1f7718b](https://github.com/mapequation/infomap/commit/1f7718b8684bd59ed55b511b066dadbe3061c934))
* add run JSON reports ([#629](https://github.com/mapequation/infomap/issues/629)) ([1eff104](https://github.com/mapequation/infomap/commit/1eff1048ea2ce591a5a3288d2582d1ae1909c249))
* batch-safe output and reproducible run metadata ([#625](https://github.com/mapequation/infomap/issues/625)) ([#630](https://github.com/mapequation/infomap/issues/630)) ([013f17a](https://github.com/mapequation/infomap/commit/013f17a15ad9063f0bd088ea02b681ff29878059))
* distributed trial sharding (--trial-offset / --trial-results) ([#635](https://github.com/mapequation/infomap/issues/635)) ([b432bb8](https://github.com/mapequation/infomap/commit/b432bb896e99569aa0559d249e00bb6811f44c4e))
* **python:** add GraphRAG adapter ([#637](https://github.com/mapequation/infomap/issues/637)) ([898dbe3](https://github.com/mapequation/infomap/commit/898dbe360db7e70f20a7b973fd8876a5e19de83c))
* run independent trials concurrently with --parallel-trials ([#628](https://github.com/mapequation/infomap/issues/628)) ([5df160e](https://github.com/mapequation/infomap/commit/5df160e4fbcc2551ec529625a165fde25e14c5b9))


### Bug Fixes

* stabilize inner parallelization ([#594](https://github.com/mapequation/infomap/issues/594)) ([0c927f9](https://github.com/mapequation/infomap/commit/0c927f9b52288a25cc0d30edc6ee9c92102f359a))


### Performance Improvements

* cut multi-trial peak memory ~40% and shrink hot-path value types ([#622](https://github.com/mapequation/infomap/issues/622)) ([48d2843](https://github.com/mapequation/infomap/commit/48d2843cfc9d76e1023b3037b1bcdd0c7a28d3c1))

## [2.11.0](https://github.com/mapequation/infomap/compare/v2.10.1...v2.11.0) (2026-05-28)


### Features

* add shell completion generation ([#529](https://github.com/mapequation/infomap/issues/529)) ([82de4e4](https://github.com/mapequation/infomap/commit/82de4e4e435be2dbcaba60c9acff7669f2226c6f))
* pretty CLI output ([#568](https://github.com/mapequation/infomap/issues/568)) ([cb23d9f](https://github.com/mapequation/infomap/commit/cb23d9feee9a75816d58c9861fda36b02939a7b8))
* **python:** add AnnData Scanpy integration ([#549](https://github.com/mapequation/infomap/issues/549)) ([cc0fae4](https://github.com/mapequation/infomap/commit/cc0fae43be51a595b9c11c2af225261d906d5b71))
* **python:** add edge index input support ([#548](https://github.com/mapequation/infomap/issues/548)) ([0a5c74b](https://github.com/mapequation/infomap/commit/0a5c74b20073c4d6c73ca619f3c2d485d5748fbf))
* **python:** add GraphML and GEXF export helpers ([#550](https://github.com/mapequation/infomap/issues/550)) ([11f9395](https://github.com/mapequation/infomap/commit/11f93959d3f83d44b8ce10cce872bf4f63987a30))
* **python:** add igraph helpers ([#528](https://github.com/mapequation/infomap/issues/528)) ([efe1aa9](https://github.com/mapequation/infomap/commit/efe1aa99ea4dab33bfa027b43fb6dd4eb76c376c))
* **python:** add integration extras and typed marker ([8657773](https://github.com/mapequation/infomap/commit/8657773d6300007e5324fa6e9f089e8ee67092c2))
* **python:** add NetworkX-friendly find_communities() ([#525](https://github.com/mapequation/infomap/issues/525)) ([1b56af4](https://github.com/mapequation/infomap/commit/1b56af421374f8fdced22c32c1f2f5fd11dee547))
* **python:** add Python quickstart notebook and infomap-shell ([#601](https://github.com/mapequation/infomap/issues/601)) ([a864231](https://github.com/mapequation/infomap/commit/a864231e4c854e7e88cfee52e6b606061fa13a2f))
* **python:** add scipy sparse matrix support ([#547](https://github.com/mapequation/infomap/issues/547)) ([fbad0bb](https://github.com/mapequation/infomap/commit/fbad0bbff367bf6b63919e6dbb251333ca849278))
* **python:** add tutorial notebooks ([#551](https://github.com/mapequation/infomap/issues/551)) ([5df5574](https://github.com/mapequation/infomap/commit/5df5574d8ac690db6aab79f2e123d7cfcd582f6b))
* **python:** improve dataframe and dependency ergonomics ([6c659f4](https://github.com/mapequation/infomap/commit/6c659f40dbddcb426fdfbbc34f2595a05740791a))
* **R:** add cluster_infomap_multilayer() helper ([#515](https://github.com/mapequation/infomap/issues/515)) ([c9c8f24](https://github.com/mapequation/infomap/commit/c9c8f2410fec27629dc3f0a6d69f90c50106eb78))
* regularized multilayer ([#462](https://github.com/mapequation/infomap/issues/462)) ([130bce1](https://github.com/mapequation/infomap/commit/130bce1c1a775867c9033d1c2f7247507838bfb2))
* **R:** expose R link results ([#567](https://github.com/mapequation/infomap/issues/567)) ([5e10f40](https://github.com/mapequation/infomap/commit/5e10f4075f13a7695784946d250220370b1d03fe))


### Bug Fixes

* **js:** improve js package ([#512](https://github.com/mapequation/infomap/issues/512)) ([010fb9b](https://github.com/mapequation/infomap/commit/010fb9b0d896317fc09193164c618de9ead37d49))
* prevent metadata inner parallel crash ([#593](https://github.com/mapequation/infomap/issues/593)) ([38c3a03](https://github.com/mapequation/infomap/commit/38c3a03ad2bfb23a31d70d123a4df7dedeebdc23))
* **python:** rename phys_id to node_id in graph adapter API ([#545](https://github.com/mapequation/infomap/issues/545)) ([22b901e](https://github.com/mapequation/infomap/commit/22b901e42545ef34661e493c500e97ec2f490242))
* **python:** support PyTorch with macOS OpenMP wheels ([#592](https://github.com/mapequation/infomap/issues/592)) ([e7764b3](https://github.com/mapequation/infomap/commit/e7764b30c1093214754ebf2c1fb8ea4c1aaadb63))
* redirect missing infomap pages ([#546](https://github.com/mapequation/infomap/issues/546)) ([f16d76b](https://github.com/mapequation/infomap/commit/f16d76bf76efe0eae7f427f48c1065eefcd72726))
* Reset num non-trivial modules when reset to one module ([4b33082](https://github.com/mapequation/infomap/commit/4b33082307c9868402e866ef2b480289e26aacd3))
* **R:** improve R igraph integration ([#526](https://github.com/mapequation/infomap/issues/526)) ([8b020ee](https://github.com/mapequation/infomap/commit/8b020ee442eb4aa73fc200115f1a68a8b3bf60d7))
* warm-start .tree input on higher-order networks ([6ad980a](https://github.com/mapequation/infomap/commit/6ad980a06740bcbdfe037db453f7c5fd66045ac1))


### Performance Improvements

* **js:** build worker as single-file wasm ([#571](https://github.com/mapequation/infomap/issues/571)) ([89afaf4](https://github.com/mapequation/infomap/commit/89afaf4d877903f4aa57d3c8750f4d38067d1dc2))
* opt-in -march=native + LTO + inlined SIMD log2 polynomial ([#591](https://github.com/mapequation/infomap/issues/591)) ([9a250b1](https://github.com/mapequation/infomap/commit/9a250b1395df55806a0f538371607ed99b22cd68))
* speed up large network input parsing ([#522](https://github.com/mapequation/infomap/issues/522)) ([34ff6bc](https://github.com/mapequation/infomap/commit/34ff6bc614128d7b1ed0e7cb1eebc59c55f7e8d3))
* speed up NumPy link ingestion ([#523](https://github.com/mapequation/infomap/issues/523)) ([6d4857e](https://github.com/mapequation/infomap/commit/6d4857e59780736140cc22cf4a3099f6ebbcf54d))

## [2.10.1](https://github.com/mapequation/infomap/compare/v2.10.0...v2.10.1) (2026-05-05)


### Bug Fixes

* **python:** handle missing CLI arguments ([#509](https://github.com/mapequation/infomap/issues/509)) ([705871d](https://github.com/mapequation/infomap/commit/705871d5d4abf94b0f314c55eb6ab663934dafb9))

## [2.10.0](https://github.com/mapequation/infomap/compare/v2.9.2...v2.10.0) (2026-05-04)


### Features

* add per-level module counts to json output ([#372](https://github.com/mapequation/infomap/issues/372)) ([dc9b30c](https://github.com/mapequation/infomap/commit/dc9b30cd7278d604e7327ddf6c33056d6a471dd2))
* high-level R cluster_infomap helper ([#489](https://github.com/mapequation/infomap/issues/489)) ([0caea75](https://github.com/mapequation/infomap/commit/0caea755138734ee72d65ae38d107cef9ff9aa90))
* library-safe no-output mode and reduced iostream references ([#428](https://github.com/mapequation/infomap/issues/428)) ([b43b8cc](https://github.com/mapequation/infomap/commit/b43b8cc3c6c39ad1b86d1751e138b1b68a1c1651))
* **r:** add idiomatic R package with SWIG bindings and CI ([#464](https://github.com/mapequation/infomap/issues/464)) ([c4b3103](https://github.com/mapequation/infomap/commit/c4b31034f90a5fba35e4be47cd45512cb166637f))


### Bug Fixes

* avoid expensive vector copies in regularized flow lambdas ([#371](https://github.com/mapequation/infomap/issues/371)) ([23445fc](https://github.com/mapequation/infomap/commit/23445fcdf708f0ad1d0621c753582d63a9d14bb6))
* Check random moves for weakly connected nodes ([#442](https://github.com/mapequation/infomap/issues/442)) ([3d05b8f](https://github.com/mapequation/infomap/commit/3d05b8fc5ea221455cfd0fd49091229dd96b35fb))
* **ci:** enforce low-noise clang-tidy checks ([#485](https://github.com/mapequation/infomap/issues/485)) ([f157c05](https://github.com/mapequation/infomap/commit/f157c05c4cea8bdf2d7b9a92374058f34b3b5189))
* correct regularized multilevel codelength ([#461](https://github.com/mapequation/infomap/issues/461)) ([1fae0f7](https://github.com/mapequation/infomap/commit/1fae0f7a3c25cab90197dc74c0e44256df46fdb6))
* delete collapsed children when resetting InfoNode trees ([#403](https://github.com/mapequation/infomap/issues/403)) ([050a686](https://github.com/mapequation/infomap/commit/050a6869a0b028a5957cc1db296b29241f0e4866))
* guard empty-module access in parallel move path ([#404](https://github.com/mapequation/infomap/issues/404)) ([c445a88](https://github.com/mapequation/infomap/commit/c445a88fe6f34f4e51ef834f1722ce822ad8270a))
* guard multilayer state id shift for zero ([#373](https://github.com/mapequation/infomap/issues/373)) ([499b88a](https://github.com/mapequation/infomap/commit/499b88a2184929740f45e5355b0b94fe67e3fb6e))
* handle regularized no-link networks ([#374](https://github.com/mapequation/infomap/issues/374)) ([f2700d0](https://github.com/mapequation/infomap/commit/f2700d03d806cf5f6593be142a5b2accae1178c7))
* plumbing and lifecycle fixes ([#405](https://github.com/mapequation/infomap/issues/405)) ([ce27af6](https://github.com/mapequation/infomap/commit/ce27af604ac8806284ee84ce9de4389ad89839cd))
* repair R release artifact flow ([#496](https://github.com/mapequation/infomap/issues/496)) ([5fa6ddf](https://github.com/mapequation/infomap/commit/5fa6ddf180073155283d0f0677960b00a0016d59))
* restore stream format after codelength output ([#486](https://github.com/mapequation/infomap/issues/486)) ([c35a629](https://github.com/mapequation/infomap/commit/c35a629dd9366a8ad935669bd4f2f74da72e9ea1))
* speed up bulk link loading ([#493](https://github.com/mapequation/infomap/issues/493)) ([59e13e8](https://github.com/mapequation/infomap/commit/59e13e88f94dbf0a4c79e7f3b7d8f114665da46f))
* speed up bulk multilayer link loading ([#497](https://github.com/mapequation/infomap/issues/497)) ([1ec735f](https://github.com/mapequation/infomap/commit/1ec735f183285b482f7bb1a2cf349695b0974b93))
* speed up multilayer intra/inter link loading ([#499](https://github.com/mapequation/infomap/issues/499)) ([6685aab](https://github.com/mapequation/infomap/commit/6685aab04a1cca6000a0395c1beacd8bb133aebf))
* sync matchable multilayer ids for python input ([#494](https://github.com/mapequation/infomap/issues/494)) ([9ff9af8](https://github.com/mapequation/infomap/commit/9ff9af82f8460409315cd20d0d7395fb15a5128d))
* tighten wrapper edge cases ([4a9d542](https://github.com/mapequation/infomap/commit/4a9d54298629fdc484d8c40d44a9f3d6d8434ffd))
* Use consistent convention on degree of self-links ([342321d](https://github.com/mapequation/infomap/commit/342321d0b25a008bd6ccf5ff5815add75c1e1fa9))


### Performance Improvements

* **ci:** add PR perf regression benchmark check ([#427](https://github.com/mapequation/infomap/issues/427)) ([270e527](https://github.com/mapequation/infomap/commit/270e5274ade5b23e0ed2b429bad3e53fe06c085e))

### [2.9.2](https://github.com/mapequation/infomap/compare/v2.9.1...v2.9.2) (2026-02-25)


### Bug Fixes

* **ci:** avoid llvm libc++ dependency for macOS python ([a79b285](https://github.com/mapequation/infomap/commit/a79b2859769d3158adbc9750de466e85587b6a8a))
* **ci:** remove llvm dependency and use cibuildwheel ([d51fac4](https://github.com/mapequation/infomap/commit/d51fac427b3d1000b1e59baee2afb5c92225c365))

### [2.9.1](https://github.com/mapequation/infomap/compare/v2.9.0...v2.9.1) (2026-02-25)


### Bug Fixes

* **ci:** avoid embedding Homebrew libunwind in macOS builds ([0377ca2](https://github.com/mapequation/infomap/commit/0377ca21cce0f203ee30205ebda3ac0c2deecd65))

## [2.9.0](https://github.com/mapequation/infomap/compare/v2.8.2...v2.9.0) (2026-02-25)


### Features

* Enhance Infomap CLI summary output with more info ([35a3bc9](https://github.com/mapequation/infomap/commit/35a3bc9282964342cbb4a67c3221684857650ad8))

### [2.8.2](https://github.com/mapequation/infomap/compare/v2.8.1...v2.8.2) (2026-02-24)


### Bug Fixes

* Restore correct codelength on worse 2-level higher-order solution ([36f9870](https://github.com/mapequation/infomap/commit/36f987094bd66822e2e2350d53690859e91da21e))
* Use provided state ids on networkx multilayer graph ([33c2978](https://github.com/mapequation/infomap/commit/33c2978d7698bc5f6f841ce2d3609c8dcd738b05))

### [2.8.1](https://github.com/mapequation/infomap/compare/v2.8.0...v2.8.1) (2026-02-11)


### Bug Fixes

* Adjust regularization for memory networks ([629f63c](https://github.com/mapequation/infomap/commit/629f63c671c2f3bce6f003aa70da9c9ef166c7cb))
* Always use network in run(Network& network) ([60a86c7](https://github.com/mapequation/infomap/commit/60a86c76ffd4157542a468410ca251d2811535b9)), closes [#364](https://github.com/mapequation/infomap/issues/364)
* Avoid non-converging flow due to large perturbation ([1a0747a](https://github.com/mapequation/infomap/commit/1a0747a0e8671d2fdb90b0906ad8c4433ad43513))
* **py:** Make storing iterator items work ([b3f5877](https://github.com/mapequation/infomap/commit/b3f5877e6ac83895d859cd85475ada2cef69711e))
* Restore to correct codelength for -2 regularized states ([3cd7d5e](https://github.com/mapequation/infomap/commit/3cd7d5e8bb86728d0a7bf7a037e404951f998da0))

## [2.8.0](https://github.com/mapequation/infomap/compare/v2.7.1...v2.8.0) (2024-06-20)


### Features

* Add state network from NetworkX graph ([#344](https://github.com/mapequation/infomap/issues/344)) ([1467768](https://github.com/mapequation/infomap/commit/1467768d8850860977c05142c0d3d4c3aaf5eea0))


### Bug Fixes

* **py:** Use inter/intra multilayer format by default ([0ed9af3](https://github.com/mapequation/infomap/commit/0ed9af30af19cbede0317f71ef44a5b5193661fc))
* Upgrade github actions dependencies ([ffe0fe2](https://github.com/mapequation/infomap/commit/ffe0fe21f98e70a918fdd45157f960eb770c153d))

### [2.7.1](https://github.com/mapequation/infomap/compare/v2.7.0...v2.7.1) (2023-04-25)


### Bug Fixes

* Allow precomputed flow for state networks ([ab7c5b5](https://github.com/mapequation/infomap/commit/ab7c5b55b294a3e256ed53f903e888efc08f1ae6))

## [2.7.0](https://github.com/mapequation/infomap/compare/v2.6.1...v2.7.0) (2023-04-04)


### Features

* Add flow model "precomputed" ([407dbe9](https://github.com/mapequation/infomap/commit/407dbe9592641bea7a4cac292a7d25df308644ca))


### Bug Fixes

* Do not add links with zero weight ([cc61b61](https://github.com/mapequation/infomap/commit/cc61b61db228e8a0b433d5bc55f0fedc540e1c0d)), closes [#324](https://github.com/mapequation/infomap/issues/324)
* **python:** Typo in assign_to_neighbouring_module ([c644e80](https://github.com/mapequation/infomap/commit/c644e80d1717cc28c6247b470e4f1c6eb2d4a420))

### [2.6.1](https://github.com/mapequation/infomap/compare/v2.6.0...v2.6.1) (2022-10-31)


### Bug Fixes

* Scale variable Markov time logarithmic as default ([#320](https://github.com/mapequation/infomap/issues/320)) ([3f40134](https://github.com/mapequation/infomap/commit/3f40134b0346586b9d051c3a2996a77500ba10d6))
* Set num trials to 1 if no infomap ([be60a09](https://github.com/mapequation/infomap/commit/be60a09c785d8bee9ac885ebc92473494db368c1))

## [2.6.0](https://github.com/mapequation/infomap/compare/v2.5.0...v2.6.0) (2022-08-09)


### Features

* **python:** Add entropy_rate property ([a243dfc](https://github.com/mapequation/infomap/commit/a243dfcdf4629aff85b425d11aa7317b1fc6b80c))
* Variable Markov time ([#315](https://github.com/mapequation/infomap/issues/315)) ([cd7b25b](https://github.com/mapequation/infomap/commit/cd7b25b8aded24f85034ddc0d2d3bbacb881b24c))


### Bug Fixes

* Adjust entropy correction to Miller-Madow ([324c9f7](https://github.com/mapequation/infomap/commit/324c9f757d94b2d045ec77d14b53491ef30aba17))
* Don't write multilevel json output for aggregated higher-order networks ([1f5e7ea](https://github.com/mapequation/infomap/commit/1f5e7eab31b865fd2208cecbd0ed50642b9ca199))
* Fix calc entropy rate for undirected networks ([ccd6b6c](https://github.com/mapequation/infomap/commit/ccd6b6cbdb8b322a5e457355a214801301351d4a))
* **py:** Fix ignored variable_markov_time argument ([eedc777](https://github.com/mapequation/infomap/commit/eedc77705e44255c580d973c9403d1062a6e1712))
* **py:** Fix test for entropy rate ([78772b5](https://github.com/mapequation/infomap/commit/78772b5b81323d65456220e23456210c48fc0871))
* **python:** Fix physical leaf node iterator on state networks ([#312](https://github.com/mapequation/infomap/issues/312)) ([4e2918c](https://github.com/mapequation/infomap/commit/4e2918c131beeda4187012e8c9672e3635f77df4)), closes [#313](https://github.com/mapequation/infomap/issues/313)
* **python:** Only aggregate states into physical nodes when we have a higher-order network ([7e3277c](https://github.com/mapequation/infomap/commit/7e3277c97881057b36756f6328089ed7252234eb))
* **python:** Segfault when accessing physical_nodes ([cc5c95e](https://github.com/mapequation/infomap/commit/cc5c95e302e5093ee168a9952bbb70dc1e5b74ce)), closes [#300](https://github.com/mapequation/infomap/issues/300)

## [2.5.0](https://github.com/mapequation/infomap/compare/v2.4.1...v2.5.0) (2022-06-07)


### Features

* Output per-module codelength in json ([eae6650](https://github.com/mapequation/infomap/commit/eae6650c48dbf90a938d011f1c736794a786d7ef))
* Print all trials using --print-all-trials ([e65bea8](https://github.com/mapequation/infomap/commit/e65bea86c21ebcabafb053e79306049e92429ca1)), closes [#298](https://github.com/mapequation/infomap/issues/298)
* Write node metadata to json ([472b791](https://github.com/mapequation/infomap/commit/472b791742f0f692a0a4b06262b33165245f6f36))


### Bug Fixes

* Constrain numerical arguments to sensible values ([174c99f](https://github.com/mapequation/infomap/commit/174c99fb56c4a50a2e11c37208bcec3e98ba4ab4))
* Don't allow less than 1 trial ([18e97e2](https://github.com/mapequation/infomap/commit/18e97e21d76e7d27520eb2625c281031d72376d3))
* Json multilevel modules for higher-order networks ([d020c7c](https://github.com/mapequation/infomap/commit/d020c7c444d1227cb26aa249f7cae5e7de5ecaa4)), closes [#266](https://github.com/mapequation/infomap/issues/266)
* Only print all trials when running with more than 1 trial ([5f9d8b5](https://github.com/mapequation/infomap/commit/5f9d8b5e56ae348b142404f3f775ad526d396c55))
* **python:** Fix elapsed running time ([1131e84](https://github.com/mapequation/infomap/commit/1131e845243d3053cceae5bdf069569b2856bc4a))
* **python:** Replace MersenneTwister implementation with stdlib ([be3effd](https://github.com/mapequation/infomap/commit/be3effd9813a00892437c806b62cb8ee15387d3d))

### [2.4.1](https://github.com/mapequation/infomap/compare/v2.4.0...v2.4.1) (2022-05-27)


### Bug Fixes

* Json output causes segfault ([78e80c5](https://github.com/mapequation/infomap/commit/78e80c581edd92001818abdf50066b798251c604))

## [2.4.0](https://github.com/mapequation/infomap/compare/v2.3.0...v2.4.0) (2022-05-24)


### Features

* **js:** React hook ([c19a819](https://github.com/mapequation/infomap/commit/c19a81917849e27298d00bc1b7c6bde2d66f46c5))


### Bug Fixes

* **js-parser:** Parse module level from clu files ([bb91066](https://github.com/mapequation/infomap/commit/bb9106625761716dfabbb240ba39702c110f011a))
* **js:** Correctly parse clu-files without header ([04c39ea](https://github.com/mapequation/infomap/commit/04c39ea46b716fb10af987a568d5ab226e6ad69d))
* **python:** Don't allow adding multilayer intra-inter links and ordinary nodes. ([8c3d09c](https://github.com/mapequation/infomap/commit/8c3d09c5c5188c1c94d691beff2c519100b939f9)), closes [#287](https://github.com/mapequation/infomap/issues/287)
* **python:** Improve constructor and run signatures ([6852e14](https://github.com/mapequation/infomap/commit/6852e142343c91e61a9affe9bcff2897375cf70c)), closes [#286](https://github.com/mapequation/infomap/issues/286)
* **python:** no_self_links was always set unless include_self_links=True ([9afe5fa](https://github.com/mapequation/infomap/commit/9afe5fa7afbf3f143dd2b8d293be59f572a14c79))
* **python:** Prevent infinite loop in getMultilevelModules ([1174b66](https://github.com/mapequation/infomap/commit/1174b6658ed5c0bbc2c976223524f5f58e4d6c35)), closes [#284](https://github.com/mapequation/infomap/issues/284)
* Using deprecated option --include-self-links references missing option --no-loops ([1497bf7](https://github.com/mapequation/infomap/commit/1497bf71fe7a6f5dad725742db8c36a49171eb4d))

## [2.3.0](https://github.com/mapequation/infomap/compare/v2.2.0...v2.3.0) (2022-04-13)


### Features

* Matchable multilayer ids ([c9d28b6](https://github.com/mapequation/infomap/commit/c9d28b6e739731043e0dd6b82d0ae9898f686618)), closes [#279](https://github.com/mapequation/infomap/issues/279)


### Bug Fixes

* **js:** Don't call error on worker terminate ([cc57c8c](https://github.com/mapequation/infomap/commit/cc57c8cbafa3ec313426e1356a8140fa6d09c9b5))
* **js:** More robust heuristic to parse output format type ([33bde00](https://github.com/mapequation/infomap/commit/33bde00775c2fd41fb03b7592ae80633f09e8263))
* Match multilayer nodes by node and layer ids when using --cluster-data ([b5f6eb3](https://github.com/mapequation/infomap/commit/b5f6eb38d1740559ae93591e659ff8f2f53b7927))
* **python:** Add no_self_links to api ([b3d903d](https://github.com/mapequation/infomap/commit/b3d903d16e7619edebabe58a9004f40c88ea3614)), closes [#285](https://github.com/mapequation/infomap/issues/285)
* **python:** Add recorded teleportation keyword argument ([839e1e0](https://github.com/mapequation/infomap/commit/839e1e057b2f7181a87d77758ae00c20aa368891)), closes [#270](https://github.com/mapequation/infomap/issues/270)
* **python:** Fix matchable multilayer id option ([8377e07](https://github.com/mapequation/infomap/commit/8377e077832eafba1cb989dcad6e24b7a8f87edf))

## [2.2.0](https://github.com/mapequation/infomap/compare/v2.1.0...v2.2.0) (2022-03-07)


### Features

* Add flow-model, higher-order, and state-level fields to json, tree and clu output ([24125e5](https://github.com/mapequation/infomap/commit/24125e5874cd0599e7274e08a2691855f212186b))


### Bug Fixes

* **js:** More forgiving clu and tree parsing ([4764946](https://github.com/mapequation/infomap/commit/47649466a0ef2a200dc766b1442c7f33a8fec20f))
* Write json output with --no-infomap ([c0cec87](https://github.com/mapequation/infomap/commit/c0cec8715981f53dd53c3134c8f16e5b4d644717)), closes [#268](https://github.com/mapequation/infomap/issues/268)

## [2.1.0](https://github.com/mapequation/infomap/compare/v2.0.2...v2.1.0) (2022-02-11)


### Features

* **js:** Add progress event callback ([0fab95b](https://github.com/mapequation/infomap/commit/0fab95bd59717aaf2f36792f2be5a54223e38fab))


### Bug Fixes

* **js:** Change Typescript types to use mec instead of modularCentrality ([298eed3](https://github.com/mapequation/infomap/commit/298eed32d977758b07af058327775c234340b7b5))
* **js:** Parse node path as string instead of array of number ([51feb73](https://github.com/mapequation/infomap/commit/51feb73254b17857e4feb27197d4bb8c8157db05))
* **js:** Validate parsed results and throw instead of returning null on failure ([5f56b94](https://github.com/mapequation/infomap/commit/5f56b94fe0f956483f61a03ef07e94d8def2205e))

### [2.0.2](https://github.com/mapequation/infomap/compare/v2.0.1...v2.0.2) (2022-01-31)


### Bug Fixes

* Change json key modularCentrality to mec ([78c7a57](https://github.com/mapequation/infomap/commit/78c7a573914e127bda03a2b8001df321e5bffd04))
* **js:** Parse directed field in ftree files ([916f54a](https://github.com/mapequation/infomap/commit/916f54a05fb2ffd86ddf0ba297952e85ccfaa5b8))
* **js:** Pass parseLinks to main parse function and correctly detect multilayer tree files ([0a40ca6](https://github.com/mapequation/infomap/commit/0a40ca6c1606c189f02e691a2fdb74a4494ffbe7))
* Minify json output ([123c2b1](https://github.com/mapequation/infomap/commit/123c2b10f1e6486135346f8cd546ca0e72fb4d2e)), closes [#260](https://github.com/mapequation/infomap/issues/260)

### [2.0.1](https://github.com/mapequation/infomap/compare/v2.0.0...v2.0.1) (2022-01-26)


### Bug Fixes

* Bug in write state network to json ([50f8de2](https://github.com/mapequation/infomap/commit/50f8de2008cf6422693a74279b347d043735200d)), closes [#262](https://github.com/mapequation/infomap/issues/262)
* **js:** Broken parser due to duplicate variable name ([f437e13](https://github.com/mapequation/infomap/commit/f437e138f7b24140732831e63fac8c28e44e44bf))
* Use min mass for dangling nodes when regularized ([f741d07](https://github.com/mapequation/infomap/commit/f741d079b04558102130cbbbd742a0ddc3c1c366))

## [2.0.0](https://github.com/mapequation/infomap/compare/v1.9.0...v2.0.0) (2022-01-13)


### ⚠ BREAKING CHANGES

* Removes --input-format.
* Removes --include-self-links.

### Features

* Entropy bias correction ([#258](https://github.com/mapequation/infomap/issues/258)) ([8ea235c](https://github.com/mapequation/infomap/commit/8ea235cf9159fc1a672a0470798ab7e443590fde))
* Regularized map equation ([#181](https://github.com/mapequation/infomap/issues/181)) ([0673000](https://github.com/mapequation/infomap/commit/06730005329acb4ba781d647e7009d4ff2510ae7)), closes [#256](https://github.com/mapequation/infomap/issues/256)


### Bug Fixes

* Add new feature flags to python and js api ([48245a7](https://github.com/mapequation/infomap/commit/48245a795f87675b62b94b2f8bd8251b71e5f62e))
* Include self links by default ([#255](https://github.com/mapequation/infomap/issues/255)) ([1f68940](https://github.com/mapequation/infomap/commit/1f68940a90633405f696efa93471ca8cbb25f14c))
* **example:** Fix building c++ examples ([0d5c063](https://github.com/mapequation/infomap/commit/0d5c0639cb76b9b275388c1a45873496f675aeea)), closes [#252](https://github.com/mapequation/infomap/issues/252)


* Remove superfluous --input-format flag ([2dd77c4](https://github.com/mapequation/infomap/commit/2dd77c4689c67485454478d739c22c8deb44eda0))

## [1.9.0](https://github.com/mapequation/infomap/compare/v1.8.0...v1.9.0) (2021-11-17)


### Features

* **python:** Add API for intra/inter-layer links ([#245](https://github.com/mapequation/infomap/issues/245)) ([aa31ab2](https://github.com/mapequation/infomap/commit/aa31ab22ff8a706f7b1e5bbf75740d35ef5716bf)), closes [#244](https://github.com/mapequation/infomap/issues/244)


### Bug Fixes

* Incorrect one-level codelength for higher-order input ([5a6d1a1](https://github.com/mapequation/infomap/commit/5a6d1a10657c568f0fddf3afd6729a63e3543081)), closes [#182](https://github.com/mapequation/infomap/issues/182)
* Write "directed", not "1", in cli output notice ([f0a9dc7](https://github.com/mapequation/infomap/commit/f0a9dc722f8e8d5b4ca7e9e30d201f129d210df4))

## [1.8.0](https://github.com/mapequation/infomap/compare/v1.7.3...v1.8.0) (2021-11-05)


### Features

* **js:** Add clu and tree javascript parser ([f0c738c](https://github.com/mapequation/infomap/commit/f0c738c2ebbd4d1f43d14b75f82767b30dbfb02f))
* Add modular centrality score ([31cdd7f](https://github.com/mapequation/infomap/commit/31cdd7fa7a12add63f5b8818e503fe81b3f48555))

### [1.7.3](https://github.com/mapequation/infomap/compare/v1.7.2...v1.7.3) (2021-10-26)


### Bug Fixes

* **js:** Don't run error callback on finish ([13a21f0](https://github.com/mapequation/infomap/commit/13a21f00f445e8a378ca287e080085b47df4653f))

### [1.7.2](https://github.com/mapequation/infomap/compare/v1.7.1...v1.7.2) (2021-10-26)


### Bug Fixes

* **js:** Run error callback on terminate ([e83e897](https://github.com/mapequation/infomap/commit/e83e8970656e654aee353705a85bd7f97aae3f71))

### [1.7.1](https://github.com/mapequation/infomap/compare/v1.7.0...v1.7.1) (2021-10-14)

## [1.7.0](https://github.com/mapequation/infomap/compare/v1.6.0...v1.7.0) (2021-10-04)


### Features

* **python:** Add multilevel_modules property ([0d4cc37](https://github.com/mapequation/infomap/commit/0d4cc375cebe8477ea2e0073f9e7056411c3091e))
* **python:** Add num_levels property ([abd4f7f](https://github.com/mapequation/infomap/commit/abd4f7f8cc272cc20e4996b03a10dd2411a46260))
* **python:** Pass dict to add_nodes ([e30870f](https://github.com/mapequation/infomap/commit/e30870f28366676e105b189980a2c5eb921b9481))
* **python:** Pass dict to add_state_nodes ([5cd9ba2](https://github.com/mapequation/infomap/commit/5cd9ba25db758d2cb1a928c32adfdea21dda87d0))
* **python:** Pass dict to set_names ([0ed79e8](https://github.com/mapequation/infomap/commit/0ed79e8b08ab1ae410a3fdbb4dd59ddb2ecf149a))
* Add directed field to json output ([7db19f2](https://github.com/mapequation/infomap/commit/7db19f216b3d7f825a7eb90c89e0a0696c3a3e95))
* Write json multilevel modules and module information ([e6796c8](https://github.com/mapequation/infomap/commit/e6796c8d91499c1287278ab818c7e62d7426c303))


### Bug Fixes

* **python:** Adding a networkx DiGraph should set the directed flag ([a60a404](https://github.com/mapequation/infomap/commit/a60a404eac88d04a3bb6beb1b130452b28a99d83))
* **python:** Using directed=False should use undirected flow ([be0f6e2](https://github.com/mapequation/infomap/commit/be0f6e2f9ffc80ee58305709ebc6b801187e21bb))
* Metadata codelength works after multiple runs ([ec00ccd](https://github.com/mapequation/infomap/commit/ec00ccd7d14bdff54e6757b4cd1fd84e93dd4e58)), closes [#167](https://github.com/mapequation/infomap/issues/167)
* Module ids wrong for uneven depth and chosen level > 1 ([c3a0c90](https://github.com/mapequation/infomap/commit/c3a0c9025ae82a84f05e929f105b88d1d28f8be1)), closes [#221](https://github.com/mapequation/infomap/issues/221)

## [1.6.0](https://github.com/mapequation/infomap/compare/v1.5.1...v1.6.0) (2021-07-08)


### Features

* **python:** Add get_dataframe ([13066b3](https://github.com/mapequation/infomap/commit/13066b3300c921dcb18b46be2a633153ecf0ffa8))
* **python:** Add write method ([fdb3ce1](https://github.com/mapequation/infomap/commit/fdb3ce13a96c77b46b064fcda5fdcaf0f0a3c753))
* **python:** Add write_state_network and write_pajek ([da715a9](https://github.com/mapequation/infomap/commit/da715a9ccfc27b6dd2a079bd9f4e3ef6501a95a1))


### Bug Fixes

* Intra-module links missing from ftree output ([b347e24](https://github.com/mapequation/infomap/commit/b347e2491f343f2a541e6a3e4b7ac8837d0ae507))
* **js:** Add type to files parameter ([269b426](https://github.com/mapequation/infomap/commit/269b426326e7eca02b53dcbddf3ae0925a4b5a23))
* **js:** Output arguments should not be required to be an array ([a292318](https://github.com/mapequation/infomap/commit/a29231853e4d900e5f99dee962b1f44a20fc4e93))
* **js:** Worker should accept extra files as objects ([524a0e7](https://github.com/mapequation/infomap/commit/524a0e7e80c2bef897dab85cd60473a3e06408c9))
* **python:** get_multilevel_modules should return a dict ([f050fb5](https://github.com/mapequation/infomap/commit/f050fb568df4fb678e6c4689bef85cf18a6d93f2))

### [1.5.1](https://github.com/mapequation/infomap/compare/v1.5.0...v1.5.1) (2021-06-23)


### Bug Fixes

* **js:** Add missing flow network file output ([6b8ddb8](https://github.com/mapequation/infomap/commit/6b8ddb820bc48eaed27a4e66d2810151b65b8bb9))
* **js:** Handle json parse exceptions in worker ([a8a127b](https://github.com/mapequation/infomap/commit/a8a127b02e81b1bbd2a919edbc7952724b2e8682))
* **js:** Pass arguments as object ([13e71a0](https://github.com/mapequation/infomap/commit/13e71a0b1a7465e5f59bb3d05ef1bbdef7b5f65f))
* **js:** Worker should accept network as object ([d7184b8](https://github.com/mapequation/infomap/commit/d7184b840e7aae3b7d59b9b8bb2fa432d8d4c616))
* Avoid nan values for relative codelength savings ([e6a429e](https://github.com/mapequation/infomap/commit/e6a429e6bd463fc405161f6b4e981439979fc5c3))

## [1.5.0](https://github.com/mapequation/infomap/compare/v1.4.4...v1.5.0) (2021-06-22)


### Features

* **js:** Add Typescript types to JS worker ([f2fecf4](https://github.com/mapequation/infomap/commit/f2fecf4898dd0200709def0da11bea1883e70eaa))
* **python:** Add get_links, links and flow_links ([a4c2611](https://github.com/mapequation/infomap/commit/a4c26112821abc05185442b1eb27fd1bf83fdbc9))
* Write tree to CSV file ([5d0d36a](https://github.com/mapequation/infomap/commit/5d0d36a58413c0755f97d93dd00d8f6db7b2b785))

### [1.4.4](https://github.com/mapequation/infomap/compare/v1.4.3...v1.4.4) (2021-06-14)


### Bug Fixes

* **python:** Fix OpenMP detection ([27f9070](https://github.com/mapequation/infomap/commit/27f9070d4676aee859f14bbf0ba2e1de6a417636))

### [1.4.3](https://github.com/mapequation/infomap/compare/v1.4.2...v1.4.3) (2021-06-14)

### [1.4.2](https://github.com/mapequation/infomap/compare/v1.4.1...v1.4.2) (2021-06-14)


### Bug Fixes

* **build:** Fix building Python package with OpenMP if available ([cfaade5](https://github.com/mapequation/infomap/commit/cfaade5bb699980954fc6d618ef1eb211bb2a63e))

### [1.4.1](https://github.com/mapequation/infomap/compare/v1.4.0...v1.4.1) (2021-06-10)


### Bug Fixes

* **js:** Add newick and json to output from JS worker ([549ee84](https://github.com/mapequation/infomap/commit/549ee84858860680d2b9ed93e2d79a419c24e7d1))
* **python:** Add missing write_newick and write_json methods ([62c2736](https://github.com/mapequation/infomap/commit/62c2736dfb048de432093313e19b3d67869d3138))
* Change Newick output extention to .nwk ([f0e2e8e](https://github.com/mapequation/infomap/commit/f0e2e8ef8b6f5da6985c548b2f2b00521177cad8))

## [1.4.0](https://github.com/mapequation/infomap/compare/v1.3.0...v1.4.0) (2021-06-10)


### Features

* Support printing JSON tree ([22116d6](https://github.com/mapequation/infomap/commit/22116d6a9077909c2e5eb2160feea913022752e8))
* **python:** Accept named arguments ([5dabf4a](https://github.com/mapequation/infomap/commit/5dabf4abbaa90512d5a1ffd11c8986f8623ccb13))
* **python:** Add 'add_networkx_graph' method to API ([4067d40](https://github.com/mapequation/infomap/commit/4067d40268c4b2726652b5ef47358ca049c58edd))
* **python:** Add effective number of modules ([0f9a516](https://github.com/mapequation/infomap/commit/0f9a5169cacde5c9106bb6cf7dfa3b726a1c28d5))
* **python:** Add shorthand for accessing number of nodes and links ([8808045](https://github.com/mapequation/infomap/commit/88080454e054c51516ee7047975baf480ce1bd42))
* Add 'flow' to output options for node/edge flow ([d74a773](https://github.com/mapequation/infomap/commit/d74a773dd33102b85ff444158c958a8048c8cb02))


### Bug Fixes

* **python:** Also add nodes in networkx example ([3a88878](https://github.com/mapequation/infomap/commit/3a888789cc229521cffdf6da62fd0c239a5607eb))
* **python:** Fix effective_num_modules ([f41827f](https://github.com/mapequation/infomap/commit/f41827fde6f30e914e73d8a141992c4363f14adc))
* **R:** Expose base class methods to avoid c stack usage error ([47bdec0](https://github.com/mapequation/infomap/commit/47bdec0ab9a3d0e80cd7a77a7629ad9d9b400183))
* **R:** Fix swig build by hiding python specifics ([6b8a67e](https://github.com/mapequation/infomap/commit/6b8a67e6f09a02daad8e85c8b9fcec0f632526e3))
* **R:** Replace enum class with struct for R ([73c702f](https://github.com/mapequation/infomap/commit/73c702fd23e7a02ae8ccc3630f5713181cb842a9))
* **R:** Update R example and build to Infomap v1 ([17e1cc0](https://github.com/mapequation/infomap/commit/17e1cc00bd789c8798bd0633a39285a4160854a4))
* **R:** Update swig version in docker build ([74c4e86](https://github.com/mapequation/infomap/commit/74c4e86cfdd395ec1b335fc34dd5e0b34d7f6c1e))

## [1.3.0](https://github.com/mapequation/infomap/compare/v1.2.1...v1.3.0) (2020-12-03)


### Features

* Add --hide-bipartite-nodes ([#156](https://github.com/mapequation/infomap/issues/156)) ([f5e673c](https://github.com/mapequation/infomap/commit/f5e673c64efaf5ae825ee6b303e78389b8d594f9))
* New optional flow model for bipartite input ([91f35fe](https://github.com/mapequation/infomap/commit/91f35fef9b1246b87cde46d8e36ad7a992291a28))
* Support Newick tree format in output ([9749a05](https://github.com/mapequation/infomap/commit/9749a0535b9db47826c198b6f98b8fe2510eadc4))


### Bug Fixes

* Continue searching from input tree ([2199921](https://github.com/mapequation/infomap/commit/21999211ed822a8e46a8f1cd158185ce79b3075e))
* Fine-tune bottom modules in input tree with -F ([c187718](https://github.com/mapequation/infomap/commit/c187718e49618e2dac6c060233c844ff9a40893f))
* Implement missing multilayer relax by JSD ([95141bf](https://github.com/mapequation/infomap/commit/95141bf89452053a5f8f7bb2afbfc4048f066ee3)), closes [#154](https://github.com/mapequation/infomap/issues/154)
* Use correct objective in coarse tune for memory and multilevel networks ([97db558](https://github.com/mapequation/infomap/commit/97db558f27a81994a09aa6834bff5d8810a93130)), closes [#174](https://github.com/mapequation/infomap/issues/174)

### [1.2.1](https://github.com/mapequation/infomap/compare/v1.2.0...v1.2.1) (2020-11-10)


### Bug Fixes

* --clu-level was not respected in command line usage ([b82a0b1](https://github.com/mapequation/infomap/commit/b82a0b1a0582583b4552887650b0a6b92aba14fc)), closes [#153](https://github.com/mapequation/infomap/issues/153)
* Allow ftree cluster data ([bfe3601](https://github.com/mapequation/infomap/commit/bfe3601a50675cf353379efdb940b184773fb2b2))
* Apply weight-threshold also to multilayer nodes ([db2d781](https://github.com/mapequation/infomap/commit/db2d781c5257932ad5a4e5fe1976498b01985a39))
* Remove ClusterReader/BipartiteClusterReader ([8e08309](https://github.com/mapequation/infomap/commit/8e0830915f47bd4460a1b1b4f3794d60919a429a)), closes [#162](https://github.com/mapequation/infomap/issues/162)
* **windows:** Include algorithm header ([4f9ef88](https://github.com/mapequation/infomap/commit/4f9ef88409012ff00457291fc0ad8d0f33063c59)), closes [#150](https://github.com/mapequation/infomap/issues/150)

## [1.2.0](https://github.com/mapequation/infomap/compare/v1.1.4...v1.2.0) (2020-09-30)


### Features

* Add option to --use-node-weights-as-flow ([0d75174](https://github.com/mapequation/infomap/commit/0d751745ba565e06f93dfad6feb79ac9c6794e1e))
* Show bipartite start id in bipartite output ([f6e9233](https://github.com/mapequation/infomap/commit/f6e9233932f39f2dbe72b842fe2ddb259b725e08))


### Bug Fixes

* Fix flow calculator for bipartite networks ([b725b27](https://github.com/mapequation/infomap/commit/b725b27563e84092438839606aba294d7b993de5))
* **python:** Fix bipartite_start_id getter ([d326298](https://github.com/mapequation/infomap/commit/d326298c22570ded7002a8ee9cc361a448d8e4c5))

### [1.1.4](https://github.com/mapequation/infomap/compare/v1.1.3...v1.1.4) (2020-09-13)


### Bug Fixes

* Clarify that the algorithm searches for multi-level solutions by default ([47be4de](https://github.com/mapequation/infomap/commit/47be4defa349e3be99851105aff290cd488b9282))
* **python:** Fix color indices in networkx example ([dcf5888](https://github.com/mapequation/infomap/commit/dcf588800faf7f5d1f9be13d0bcc5528a2c2cf18))

### [1.1.3](https://github.com/mapequation/infomap/compare/v1.1.2...v1.1.3) (2020-05-09)


### Bug Fixes

* **python:** Correct codelength terms after N > 1 ([146cee6](https://github.com/mapequation/infomap/commit/146cee6246e55fb9c4a711c1278bdc251b54fced))
* **python:** Define module_codelength as L - L_index ([fa6eb94](https://github.com/mapequation/infomap/commit/fa6eb946acb22d808cd286bcfad6d76d3f2d4293))
* **python:** Don't create empty node names if they didn't already exist ([#126](https://github.com/mapequation/infomap/issues/126)) ([4d1cd56](https://github.com/mapequation/infomap/commit/4d1cd565e356f5c4ac4e8ce1620ae128a0f9ad4c))
* **python:** Expose num_non_trivial_top_modules ([6b91184](https://github.com/mapequation/infomap/commit/6b911842693f46546fdc89beb145394ed74dacdf))

### [1.1.2](https://github.com/mapequation/infomap/compare/v1.1.1...v1.1.2) (2020-04-08)


### Bug Fixes

* **python:** Expose node names with get_name and get_names ([#125](https://github.com/mapequation/infomap/issues/125)) ([b8cb409](https://github.com/mapequation/infomap/commit/b8cb409eec171d63f60634ce3a19cc01bc3a6eef)), closes [#52](https://github.com/mapequation/infomap/issues/52)

### [1.1.1](https://github.com/mapequation/infomap/compare/v1.1.0...v1.1.1) (2020-04-08)


### Bug Fixes

* Remove implied link direction from --skip-adjust-bipartite-flow ([05c3eba](https://github.com/mapequation/infomap/commit/05c3eba891521e6833292802c9c9671dee1303f7))

## [1.1.0](https://github.com/mapequation/infomap/compare/v1.0.11...v1.1.0) (2020-03-31)


### Features

* Show num levels and modules in file output ([0b70cd8](https://github.com/mapequation/infomap/commit/0b70cd82030693faaf24a318d45b7e929dc61c77))
* **python:** Expose codelengths for all trials ([eab7ae8](https://github.com/mapequation/infomap/commit/eab7ae861b2d93a9aea640994b53a80f4a52030c))


### Bug Fixes

* Don't use physical names in _states_as_physical.net ([5889fb1](https://github.com/mapequation/infomap/commit/5889fb17b13a38b1ce7a3b5ae714810bba1406c2))

### [1.0.11](https://github.com/mapequation/infomap/compare/v1.0.10...v1.0.11) (2020-03-31)


### Bug Fixes

* Handle zero weights in intra-layer links ([ddc5a3d](https://github.com/mapequation/infomap/commit/ddc5a3d827013cc006bdfa4b3518c32aef2ec722))

### [1.0.10](https://github.com/mapequation/infomap/compare/v1.0.9...v1.0.10) (2020-03-17)


### Bug Fixes

* Handle unassigned nodes after input tree ([d337535](https://github.com/mapequation/infomap/commit/d33753500939912035e30db4b4dfaf38beeb3eb1)), closes [#119](https://github.com/mapequation/infomap/issues/119)

### [1.0.9](https://github.com/mapequation/infomap/compare/v1.0.8...v1.0.9) (2020-03-14)


### Bug Fixes

* **windows:** compilation error on std::min ([b6c1a41](https://github.com/mapequation/infomap/commit/b6c1a419ad7f732520723a5df621eaed4bb5d2da))

### [1.0.8](https://github.com/mapequation/infomap/compare/v1.0.7...v1.0.8) (2020-03-12)


### Bug Fixes

* Fix reconstruct physically merged state nodes ([dc91e1a](https://github.com/mapequation/infomap/commit/dc91e1ad93fe150c58994c9dd2ab3aebefd84ef8)), closes [#118](https://github.com/mapequation/infomap/issues/118)
* Remove debug output ([#117](https://github.com/mapequation/infomap/issues/117)) ([60e7ab3](https://github.com/mapequation/infomap/commit/60e7ab346f50d3cedff06a6b7a12ef106b296f5a))

### [1.0.7](https://github.com/mapequation/infomap/compare/v1.0.6...v1.0.7) (2020-03-09)


### Bug Fixes

* Add header in network and states output ([c415a4b](https://github.com/mapequation/infomap/commit/c415a4bf05625eaa2330e6e9e3c9b1e2797895c5))
* Use *Edges/*Arcs instead of *Links in pajek output ([ff3a98e](https://github.com/mapequation/infomap/commit/ff3a98e18c119a64b8324018920452b6611b77d2))
* Use node_id instead of id in clu output ([39cd4e4](https://github.com/mapequation/infomap/commit/39cd4e4d866ee03c1d701946225a2bd76a0a9790))
* **js:** Fix support for all file io in Infomap.js ([ea9d899](https://github.com/mapequation/infomap/commit/ea9d899bdebdd361f0ff90e673471f92bc46cfaa))

### [1.0.6](https://github.com/mapequation/infomap/compare/v1.0.5...v1.0.6) (2020-03-03)


### Bug Fixes

* **python:** Enable numpy.int64 in link weights ([8d91206](https://github.com/mapequation/infomap/commit/8d9120681f932bd0cfad37cc4740f719f2acb358)), closes [#107](https://github.com/mapequation/infomap/issues/107)
* **python:** Print tree by default with python cli ([1565cab](https://github.com/mapequation/infomap/commit/1565cab1f3afec8c555180dd620379557709d3d0)), closes [#106](https://github.com/mapequation/infomap/issues/106)

### [1.0.5](https://github.com/mapequation/infomap/compare/v1.0.4...v1.0.5) (2020-03-02)


### Bug Fixes

* Common parameters should not be advanced ([#101](https://github.com/mapequation/infomap/issues/101)) ([2907c86](https://github.com/mapequation/infomap/commit/2907c8605313d60fc7c74e36d7a841b2f96c7b1d)), closes [#100](https://github.com/mapequation/infomap/issues/100)
* consistently use 1-based indexing for paths and 0 for indexes ([f283818](https://github.com/mapequation/infomap/commit/f2838189771cfc118ee20152d96694b438168ca8)), closes [#103](https://github.com/mapequation/infomap/issues/103)
* Fix ftree links since remapping path from 1 ([f447b48](https://github.com/mapequation/infomap/commit/f447b4872cb29b651747c08cd919e837353b4354)), closes [#102](https://github.com/mapequation/infomap/issues/102)

### [1.0.4](https://github.com/mapequation/infomap/compare/v1.0.3...v1.0.4) (2020-02-28)


### Bug Fixes

* **js:** Revert attempted worker blob optimization ([c521373](https://github.com/mapequation/infomap/commit/c521373fadaf741a34792ea27cd2efba6813cff9))

### [1.0.3](https://github.com/mapequation/infomap/compare/v1.0.2...v1.0.3) (2020-02-28)


### Bug Fixes

* **js:** Handle Infomap exceptions in js ([7a641f9](https://github.com/mapequation/infomap/commit/7a641f94ddae3df99c2065e77e3a1bc78922e174)), closes [#99](https://github.com/mapequation/infomap/issues/99)
* **python:** Start module id from 1 in get_[multilevel_]modules ([9419798](https://github.com/mapequation/infomap/commit/94197982597df86ae315dd9520ae24c27f67c552))

### [1.0.2](https://github.com/mapequation/infomap/compare/v1.0.1...v1.0.2) (2020-02-28)


### Bug Fixes

* **windows:** Fix compilation error on std::min ([3b000dc](https://github.com/mapequation/infomap/commit/3b000dcea45875e222d69b63ae0c289bcc6efcdc)), closes [#97](https://github.com/mapequation/infomap/issues/97)

### [1.0.1](https://github.com/mapequation/infomap/compare/v1.0.0...v1.0.1) (2020-02-27)


### Bug Fixes

* **python:** Fix missing package_meta on pip install ([dd24b1d](https://github.com/mapequation/infomap/commit/dd24b1d8fa7aa0c0b276dd611c57ef8a110002b8)), closes [#95](https://github.com/mapequation/infomap/issues/95)

## 1.0.0 (2020-02-26)


### ⚠ BREAKING CHANGES

* **python:** Drop support for python 2
* **python:** Rename physicalId to node_id.
Remove initial partition as first argument to run, use initial_partition argument.
Start InfomapIterator.path indexing from one.
* Output header format has changed
* Ftree output format has changed to include enter flow
* Clu output now contains top modules instead of leaf modules
* Tree output is sorted on flow
* Clu module ids starts from 1 instead of 0
* Output contains name of the physical node instead of state id
* Full multilayer format require the *multilayer heading
* Remove undirdir and outdirdir, use --flow-model. Rename min-improment to --core-loop-codelength-thresh. Remove random-loop-limit. Rename tune-iteration-threshold to --tune-iteration-relative-threshold. Rename skip-replace-to-one-module to --prefer-modular-solution.
* Removed --print-state-network, use -o states
* Renamed --set-unidentified-nodes-to-closest-module to
--assing-to-neighbouring-module
* No support for *path input

### Features

* **python:** Add meta info to infomap package ([a2caaf4](https://github.com/mapequation/infomap/commit/a2caaf4ff7f368c237c2752207b097028bacb900)), closes [#63](https://github.com/mapequation/infomap/issues/63)
* Add enter flow to ftree output ([bd3255e](https://github.com/mapequation/infomap/commit/bd3255e61977ce8f1d9e0babb95ec8158710e3a8)), closes [#82](https://github.com/mapequation/infomap/issues/82)
* Show entropy rate in the beginning ([f61692c](https://github.com/mapequation/infomap/commit/f61692c60c681d532f7a45b980f5041199b088b5))
* **python:** Improve Python API ([#87](https://github.com/mapequation/infomap/issues/87)) ([c39cd9f](https://github.com/mapequation/infomap/commit/c39cd9f2a310a10a30e0de83dab95902e8c6aa91))
* Add -o/--output option for comma-separated formats ([a255a18](https://github.com/mapequation/infomap/commit/a255a181f109b51eed3e1cbb82bb5f73f1894dd0))
* Add meta data in output file header ([66ccc64](https://github.com/mapequation/infomap/commit/66ccc64fec74a47a92b053642d7ad5fb63b74df2))
* Add option to print parameters in json ([3a2509d](https://github.com/mapequation/infomap/commit/3a2509d28dec022d5bdd2c8b8a4a5fd87448edab))
* Allow multilayer formats without specifying -i. ([08e09f1](https://github.com/mapequation/infomap/commit/08e09f136321dcf917d0d131d57041d32c923e64))
* Allow one-sided multilayer relax limit ([a116b83](https://github.com/mapequation/infomap/commit/a116b83bcf1240a17aca12a576fe634fd3db91dd)), closes [#68](https://github.com/mapequation/infomap/issues/68)
* Begin module id from 1 instead of 0 in clu output ([2bbea5d](https://github.com/mapequation/infomap/commit/2bbea5d537ef0e68ac167d1f84acbf0888d22fb8))
* Create npm package with Infomap worker, changelog and parameters ([44dae36](https://github.com/mapequation/infomap/commit/44dae36d65e9dccd2462db330298887318bc2463))
* Output name of physical node instead of state id ([dda3277](https://github.com/mapequation/infomap/commit/dda3277a2f97152a5b5011c94e440f9bb5ee9b9b))
* Remove --skip-complete-dangling-memory-nodes ([6909f21](https://github.com/mapequation/infomap/commit/6909f21a3ebc6eb84c5bc10f6f43c1839020ba41))
* Remove support for *path input ([e7be175](https://github.com/mapequation/infomap/commit/e7be175378838b294d64390bd6f59cdc6b8a42f1))
* Rename --set-unidentified-nodes-to-closest-module ([16fdc15](https://github.com/mapequation/infomap/commit/16fdc155d2d1fefbb22af1305f7ae7efcd1f06f4))
* Simplify command line interface ([f537132](https://github.com/mapequation/infomap/commit/f5371328e63d761ccaf6ee1cdce543ced80fe25c))
* Sort tree on flow ([6e27858](https://github.com/mapequation/infomap/commit/6e278584c45367145f57ce6323f6a8a9c2d64ffe)), closes [#71](https://github.com/mapequation/infomap/issues/71)
* Write top modules to .clu, not bottom level ([1e16a3c](https://github.com/mapequation/infomap/commit/1e16a3ccdf15ee6155a22d8d0cd4bc6ebfdeb94f))


### Bug Fixes

* **js:** Add missing this in error handler ([7345cdf](https://github.com/mapequation/infomap/commit/7345cdff8aa2b362df9d6522960fb992f5634f6e))
