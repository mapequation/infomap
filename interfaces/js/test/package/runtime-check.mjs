import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import fs from "node:fs";
import { createRequire } from "node:module";
import os from "node:os";
import path from "node:path";
import { pathToFileURL } from "node:url";

const packageDir = path.resolve("dist/npm/unpacked/package");
const esmEntry = pathToFileURL(path.join(packageDir, "index.js")).href;
const reactEntry = pathToFileURL(path.join(packageDir, "react.js")).href;
const resultEntry = pathToFileURL(path.join(packageDir, "result.js")).href;
const nodeEntry = pathToFileURL(path.join(packageDir, "node.js")).href;
const require = createRequire(import.meta.url);

const esmModule = await import(esmEntry);
const reactModule = await import(reactEntry);
const resultModule = await import(resultEntry);
const nodeModule = await import(nodeEntry);
const cjsModule = require(path.join(packageDir, "index.cjs"));
const resultCjsModule = require(path.join(packageDir, "result.cjs"));
const nodeCjsModule = require(path.join(packageDir, "node.cjs"));

assert.equal(typeof esmModule.default, "function");
assert.equal(typeof cjsModule.default, "function");
assert.equal(typeof reactModule.useInfomap, "function");
assert.equal(typeof resultModule.getResultFiles, "function");
assert.equal(typeof resultCjsModule.getResultFiles, "function");
assert.equal(esmModule.default.__version__, cjsModule.default.__version__);
assert.equal(typeof nodeModule.run, "function");
assert.equal(typeof nodeCjsModule.run, "function");
assert.equal(typeof nodeModule.loadInfomap, "function");
assert.equal(typeof nodeCjsModule.loadInfomap, "function");

// Exercise the Node library (ESM and CJS) end to end against the real wasm.
const network = "*Vertices 4\n*Edges\n1 2\n2 3\n3 1\n3 4\n";
for (const { label, run } of [
  { label: "esm", run: nodeModule.run },
  { label: "cjs", run: nodeCjsModule.run },
]) {
  const result = await run(network, { args: ["-o", "tree,json", "-2"] });
  assert.equal(typeof result.tree, "string", `${label} run produced no tree`);
  assert.ok(result.tree.length > 0, `${label} run tree is empty`);
  assert.ok(
    result.json &&
      Array.isArray(result.json.nodes) &&
      result.json.nodes.length > 0,
    `${label} run produced no json nodes`,
  );
}

// initialPartition scores the same partition a clu passed through files and
// --cluster-data does: the option is that file, written for the caller.
for (const { label, run } of [
  { label: "esm", run: nodeModule.run },
  { label: "cjs", run: nodeCjsModule.run },
]) {
  const scoreArgs = ["--no-infomap", "-o", "json", "--silent"];
  const fromFile = await run(network, {
    args: [...scoreArgs, "--cluster-data", "split.clu"],
    files: { "split.clu": "1 1\n2 1\n3 1\n4 2\n" },
  });
  for (const initialPartition of [
    { 1: 1, 2: 1, 3: 1, 4: 2 },
    new Map([
      [1, 1],
      [2, 1],
      [3, 1],
      [4, 2],
    ]),
    [
      { id: 1, moduleId: 1 },
      { id: 2, moduleId: 1 },
      { id: 3, moduleId: 1 },
      { id: 4, moduleId: 2 },
    ],
  ]) {
    const inMemory = await run(network, { args: scoreArgs, initialPartition });
    assert.equal(
      inMemory.json.codelength,
      fromFile.json.codelength,
      `${label}: initialPartition scored differently from the same clu`,
    );
  }
  const oneLevel = await run(network, { args: scoreArgs });
  assert.notEqual(
    fromFile.json.codelength,
    oneLevel.json.codelength,
    `${label}: the initial partition was not applied`,
  );
}

// The "net" key must be Infomap's own Pajek output, never the caller's input. The input
// network used to be written exactly where the out name pointed, so every default run
// handed the caller its own data back under a key documented as engine output (#903).
for (const { label, run } of [
  { label: "esm", run: nodeModule.run },
  { label: "cjs", run: nodeCjsModule.run },
]) {
  const treeOnly = await run(network, { args: ["-o", "tree", "--silent"] });
  assert.equal(
    treeOnly.net,
    undefined,
    `${label}: net present without -o network`,
  );

  const withNetwork = await run(network, {
    args: ["-o", "network", "--silent"],
  });
  assert.equal(
    typeof withNetwork.net,
    "string",
    `${label}: -o network produced no net`,
  );
  assert.notEqual(
    withNetwork.net,
    network,
    `${label}: net is the caller's input`,
  );

  // --out-name in args is read the same way the worker entry point reads it, rather
  // than leaving the engine and the reader looking at different basenames.
  const named = await run(network, {
    args: ["--out-name", "renamed", "-o", "tree", "--silent"],
  });
  assert.equal(
    typeof named.tree,
    "string",
    `${label}: --out-name in args was not honoured`,
  );

  // And the last occurrence wins, because that is the option the engine acts on.
  const renamedTwice = await run(network, {
    args: [
      "--out-name",
      "first",
      "-o",
      "tree",
      "--out-name",
      "second",
      "--silent",
    ],
  });
  assert.equal(
    typeof renamedTwice.tree,
    "string",
    `${label}: a repeated --out-name was read from the wrong occurrence`,
  );
}

// Extra input files reach the engine through `files`, and give the same result as the
// native binary given the same files on disk. `make test-js` builds ./Infomap first.
{
  const nativeBin = path.resolve("Infomap");
  const network = fs.readFileSync("examples/networks/twotriangles.net", "utf8");
  const files = {
    "meta.clu": "1 1\n2 1\n3 2\n4 2\n5 1\n6 2\n",
    "init.clu": "1 1\n2 1\n3 1\n4 2\n5 2\n6 2\n",
  };
  const body = (clu) =>
    clu
      .split("\n")
      .filter((line) => line && !line.startsWith("#"))
      .join("\n");
  const nativeDir = fs.mkdtempSync(path.join(os.tmpdir(), "infomap-files-"));
  try {
    fs.writeFileSync(path.join(nativeDir, "network.net"), network);
    for (const [name, content] of Object.entries(files)) {
      fs.writeFileSync(path.join(nativeDir, name), content);
    }
    for (const { label, args, input } of [
      {
        label: "--meta-data",
        args: ["--meta-data", "meta.clu", "--meta-data-rate", "3", "-2"],
        input: "metaData",
      },
      {
        label: "--cluster-data",
        args: ["--cluster-data", "init.clu", "--no-infomap"],
        input: "clusterData",
      },
    ]) {
      const common = [...args, "-o", "clu,json", "--silent"];
      execFileSync(nativeBin, ["network.net", ".", ...common], {
        cwd: nativeDir,
      });
      const nativeClu = fs.readFileSync(
        path.join(nativeDir, "network.clu"),
        "utf8",
      );
      const nativeJson = JSON.parse(
        fs.readFileSync(path.join(nativeDir, "network.json"), "utf8"),
      );

      for (const { label: api, run } of [
        { label: "esm", run: nodeModule.run },
        { label: "cjs", run: nodeCjsModule.run },
      ]) {
        const result = await run(network, { args: common, files });
        assert.equal(
          result.json[input]?.hash,
          nativeJson[input].hash,
          `${api} ${label}: the file did not reach the engine`,
        );
        assert.equal(
          body(result.clu),
          body(nativeClu),
          `${api} ${label}: partition differs from the native binary`,
        );
        assert.ok(
          Math.abs(result.json.codelength - nativeJson.codelength) < 1e-10,
          `${api} ${label}: codelength ${result.json.codelength} != native ${nativeJson.codelength}`,
        );
      }
    }
  } finally {
    fs.rmSync(nativeDir, { recursive: true, force: true });
  }

  // A file inside the directory that holds the network and the outputs could
  // overwrite the network or be read back as output (#903), so it is refused.
  for (const name of [
    "/work/network.clu",
    "/work/input/network.net",
    "work/network.clu",
    "./x/../work/network.clu",
  ]) {
    await assert.rejects(
      nodeModule.run(network, {
        args: ["--cluster-data", name, "--no-infomap", "-o", "tree"],
        files: { [name]: files["init.clu"] },
      }),
      /reserved \/work directory/,
      `files["${name}"] was not refused`,
    );
  }
}

// loadInfomap runs synchronously on one engine. Runs must not see each other's
// outputs or extra files, and a failed run must leave the engine usable.
for (const { label, loadInfomap } of [
  { label: "esm", loadInfomap: nodeModule.loadInfomap },
  { label: "cjs", loadInfomap: nodeCjsModule.loadInfomap },
]) {
  const engine = loadInfomap();
  assert.equal(
    typeof engine.run,
    "function",
    `${label} loadInfomap did not return a ready engine`,
  );
  const twoModules = "*Vertices 6\n*Edges\n1 2\n2 3\n3 1\n4 5\n5 6\n6 4\n3 4\n";
  const first = engine.run(network, { args: ["-o", "tree,json", "-2"] });
  const second = engine.run(twoModules, { args: ["-o", "json", "-2"] });
  assert.equal(second.tree, undefined, `${label} engine read an old tree back`);
  assert.equal(second.json.nodes.length, 6, `${label} engine second run`);
  // The tree header holds timings, so compare the node lines only.
  const nodeLines = (tree) =>
    tree.split("\n").filter((line) => !line.startsWith("#"));
  assert.deepEqual(
    nodeLines(engine.run(network, { args: ["-o", "tree,json", "-2"] }).tree),
    nodeLines(first.tree),
    `${label} engine gave another result on a rerun`,
  );

  const scored = engine.run(network, {
    args: ["--no-infomap", "-o", "json", "--cluster-data", "split.clu"],
    files: { "split.clu": "1 1\n2 1\n3 1\n4 2\n" },
  });
  assert.equal(scored.json.numTopModules, 2, `${label} engine extra file`);
  assert.throws(
    () =>
      engine.run(network, {
        args: ["--no-infomap", "-o", "json", "--cluster-data", "split.clu"],
      }),
    /Infomap exited/,
    `${label} engine kept an extra file from an earlier run`,
  );
  assert.equal(
    engine.run(network, { args: ["-o", "json"] }).json.nodes.length,
    4,
    `${label} engine after a failed run`,
  );
}

// Exercise the `infomap` bin on real files, like the native binary.
const binPath = path.join(packageDir, "cli.js");
const binDir = fs.mkdtempSync(path.join(os.tmpdir(), "infomap-bin-check-"));
try {
  const inputPath = path.join(binDir, "network.net");
  fs.writeFileSync(inputPath, network);
  execFileSync(process.execPath, [binPath, inputPath, binDir, "--tree"], {
    stdio: "inherit",
  });
  const treePath = path.join(binDir, "network.tree");
  assert.ok(fs.existsSync(treePath), "bin did not produce network.tree");
  assert.ok(fs.statSync(treePath).size > 0, "bin network.tree is empty");
} finally {
  fs.rmSync(binDir, { recursive: true, force: true });
}
