// Programmatic Node.js entry point, published as `@mapequation/infomap/node`.
//
// This mirrors how the Python package ships a programmatic module alongside a
// bundled binary: `run()` here is the module, the `infomap` bin (cli.ts) is the
// binary. Both are backed by Emscripten builds of the same C++ engine.
//
//   import { run } from "@mapequation/infomap/node";
//   const result = await run(network, { args: ["-o", "tree,json", "-2"] });
//   console.log(result.json?.codelength, result.tree);
//
// The library artifact uses an in-memory filesystem, so networks never touch
// disk and Infomap's output is captured rather than printed. The result is keyed
// exactly like the browser worker package (clu, tree, ftree, json, ...) and
// contains only the formats Infomap produced.
import { createRequire } from "node:module";
import outputFormatsManifest from "../generated/output-formats.json";
import { disablesFileOutput } from "./file-output";
import fileToString, { type FileTypes } from "./filetypes";
import type { Result } from "./index";
import {
  type InitialPartition,
  withInitialPartition,
} from "./initial-partition";

export type { Result };
export type {
  InitialPartition,
  InitialPartitionRow,
} from "./initial-partition";
export type { Tree, StateTree, Module, Header } from "./index";

export interface RunOptions {
  /** Virtual input filename; its basename also names the outputs. */
  filename?: string;
  /** Extra Infomap CLI options, as a string or pre-split array. */
  args?: string | string[];
  /** Override the output basename (passed as --out-name). */
  outName?: string;
  /**
   * Extra input files, keyed by the name to refer to them by in `args`, such as
   * `{ "meta.clu": "1 1\n2 1\n" }` with `--meta-data meta.clu`. Same as the
   * worker's `files` option: a value is file content or a parsed clu or tree.
   */
  files?: { [filename: string]: string | FileTypes };
  /** Initial partition; see {@link InitialPartition}. Not with `--cluster-data`. */
  initialPartition?: InitialPartition;
}

const formatByKey = new Map(
  outputFormatsManifest.formats
    .flatMap((format) => format.files)
    .map((file) => [file.key, file] as const),
);

const resultFiles = outputFormatsManifest.resultOrder.map((key) => {
  const format = formatByKey.get(key);
  if (!format) {
    throw new Error(`Missing output format metadata for ${key}`);
  }
  return { key, suffix: format.suffix, extension: format.extension };
});

function basenameWithoutExtension(filename: string) {
  return filename.replace(/\.[^./\\]+$/, "");
}

// Resolve a virtual path against the working directory "/", folding "." and "..".
function resolveVirtualPath(name: string) {
  const parts: string[] = [];
  for (const part of name.split("/")) {
    if (part === "..") {
      parts.pop();
    } else if (part && part !== ".") {
      parts.push(part);
    }
  }
  return `/${parts.join("/")}`;
}

function exitStatusCode(error: unknown) {
  if (error && typeof error === "object" && "status" in error) {
    return Number((error as { status: unknown }).status) || 0;
  }
  return null;
}

interface PreparedRun {
  network: string;
  filename: string;
  base: string;
  extraArgs: string[];
  files: { [filename: string]: string | FileTypes };
}

const workDir = "/work";

function prepareRun(network: string, options: RunOptions): PreparedRun {
  if (typeof network !== "string") {
    throw new TypeError("run(network, options): network must be a string");
  }

  const { filename = "network.net", args = [], outName } = options;
  const input = withInitialPartition(
    options.initialPartition,
    typeof args === "string" ? args.split(/\s+/).filter(Boolean) : [...args],
    options.files ?? {},
  );
  const extraArgs = input.argv;
  const files = input.files;
  // --out-name inside args is honoured too, the way the worker entry point reads it, so
  // the two surfaces agree. lastIndexOf, mirroring the engine: it takes the last
  // occurrence of an option.
  const outNameFlagIndex = extraArgs.lastIndexOf("--out-name");
  const outNameFromArgs =
    outNameFlagIndex >= 0 ? extraArgs[outNameFlagIndex + 1] : undefined;
  const base = outName ?? outNameFromArgs ?? basenameWithoutExtension(filename);
  if (outName) {
    extraArgs.push("--out-name", outName);
  }

  // The network and the outputs live under ${workDir}. An extra file there could
  // overwrite the network or be read back as output, so refuse it.
  for (const name of Object.keys(files)) {
    const resolved = resolveVirtualPath(name);
    if (resolved === workDir || resolved.startsWith(`${workDir}/`)) {
      throw new Error(
        `run(network, options): files["${name}"] is inside the reserved ${workDir} directory`,
      );
    }
  }

  return { network, filename, base, extraArgs, files };
}

interface Engine {
  module: InfomapEmscriptenModule;
  stdout: string[];
  stderr: string[];
}

// The library artifact is built with WASM_ASYNC_COMPILATION=0 as CommonJS, so
// the factory has nothing to await: it compiles the wasm and fills in the
// options object it is given before it returns. That is what lets the engine
// load synchronously.
function createEngine(): Engine {
  const requireArtifact = createRequire(import.meta.url);
  const createInfomapModule: InfomapModuleFactory =
    requireArtifact("./infomap.node.cjs");
  const stdout: string[] = [];
  const stderr: string[] = [];
  const module = {
    noInitialRun: true,
    print: (line: string) => {
      stdout.push(line);
    },
    printErr: (line: string) => {
      stderr.push(line);
    },
  } as InfomapModuleOptions & Partial<InfomapEmscriptenModule>;
  let failure: unknown;
  createInfomapModule(module).catch((error: unknown) => {
    failure = error;
  });
  if (typeof module.callMain !== "function" || !module.FS) {
    throw new Error(
      `The Infomap engine did not load synchronously${failure ? `: ${failure}` : ""}`,
    );
  }
  return { module: module as InfomapEmscriptenModule, stdout, stderr };
}

// Empties a directory of the in-memory filesystem, so one engine can run again
// without reading the outputs of an earlier run back.
function removeTree(FS: InfomapEmscriptenFS, dir: string) {
  for (const name of FS.readdir(dir)) {
    if (name === "." || name === "..") {
      continue;
    }
    const path = `${dir}/${name}`;
    if (FS.isDir(FS.stat(path).mode)) {
      removeTree(FS, path);
      FS.rmdir(path);
    } else {
      FS.unlink(path);
    }
  }
}

function runInEngine(engine: Engine, prepared: PreparedRun): Result {
  const { module: Module, stdout, stderr } = engine;
  const { network, filename, base, extraArgs, files } = prepared;
  stdout.length = 0;
  stderr.length = 0;

  if (Module.FS.analyzePath(workDir).exists) {
    removeTree(Module.FS, workDir);
  } else {
    Module.FS.mkdir(workDir);
  }
  // The input goes in its own directory so it cannot be read back as output: the out
  // name is the input filename minus its extension, so ${workDir}/${base}.net would be
  // the input file and the "net" result key would hand the caller its own network back.
  const inputDir = `${workDir}/input`;
  Module.FS.mkdir(inputDir);
  const inputPath = `${inputDir}/${filename}`;
  Module.FS.writeFile(inputPath, network);
  // Extra files go in the working directory, so `--meta-data meta.clu` finds them
  // under the name they were given, as in the worker. That is not ${workDir}, so a
  // file cannot be read back as output either.
  for (const [name, file] of Object.entries(files)) {
    Module.FS.writeFile(
      name,
      typeof file === "string" ? file : fileToString(file),
    );
  }

  let status = 0;
  try {
    const returned = Module.callMain([inputPath, workDir, ...extraArgs]);
    status = typeof returned === "number" ? returned : 0;
  } catch (error) {
    const code = exitStatusCode(error);
    if (code === null) {
      throw error;
    }
    status = code;
  } finally {
    for (const name of Object.keys(files)) {
      Module.FS.unlink(name);
    }
  }

  if (status !== 0) {
    throw new Error(
      `Infomap exited with status ${status}\n${stderr.join("\n")}`,
    );
  }

  const result: Result = {};
  let found = 0;
  for (const file of resultFiles) {
    const outputPath = `${workDir}/${base}${file.suffix}.${file.extension}`;
    let content: string;
    try {
      content = Module.FS.readFile(outputPath, { encoding: "utf8" });
    } catch {
      continue;
    }
    found++;
    (result as Record<string, unknown>)[file.key] =
      file.extension === "json" ? JSON.parse(content) : content;
  }

  const expectsOutputFiles = !disablesFileOutput(extraArgs);
  if (found === 0 && expectsOutputFiles) {
    throw new Error(
      `Infomap exited 0 but none of its output files were found under "${base}". ` +
        "This usually means --out-name and the name the results are read back under " +
        "disagree. Pass --no-file-output if no output files are wanted.",
    );
  }

  return result;
}

/**
 * Run Infomap on an in-memory network string and return the output files.
 *
 * Infomap's progress is captured (not printed); on a non-zero exit its stderr is
 * included in the thrown error. Pass `--silent` in `args` to quiet the engine.
 * Each call loads a fresh engine; use {@link loadInfomap} to run many networks.
 */
export async function run(
  network: string,
  options: RunOptions = {},
): Promise<Result> {
  const prepared = prepareRun(network, options);
  return runInEngine(createEngine(), prepared);
}

/** A loaded engine whose `run` is synchronous. */
export interface InfomapEngine {
  /** Same as the module-level {@link run}, but synchronous. */
  run(network: string, options?: RunOptions): Result;
}

/**
 * Load the engine, synchronously, and get a synchronous `run`: for callers
 * that cannot await, or that run many networks and want to skip loading the
 * WebAssembly each time.
 *
 *   const infomap = loadInfomap();
 *   const result = infomap.run(network, { args: ["-o", "json"] });
 */
export function loadInfomap(): InfomapEngine {
  const engine = createEngine();
  return {
    run(network: string, options: RunOptions = {}) {
      return runInEngine(engine, prepareRun(network, options));
    },
  };
}

export default run;
