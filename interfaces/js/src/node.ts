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
import type { FileTypes } from "./filetypes";
import type { Result } from "./index";
import type { InitialPartition } from "./initial-partition";
import { prepareJob } from "./job";
import { splitArguments } from "./split-arguments";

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

const compiledEngine = {};

const encoder = new TextEncoder();

// The filesystem turns a string into an array of numbers, one per byte, before it
// stores it: many times the memory of the network. Encoded text it stores as it is.
function writeText(fs: InfomapEmscriptenFS, path: string, text: string) {
  fs.mkdirTree(path.slice(0, path.lastIndexOf("/") + 1));
  fs.writeFile(path, encoder.encode(text), { canOwn: true });
}

function exitStatusCode(error: unknown) {
  if (error && typeof error === "object" && "status" in error) {
    return Number((error as { status: unknown }).status) || 0;
  }
  return null;
}

/**
 * Run Infomap on an in-memory network string and return the output files.
 *
 * Infomap's progress is captured (not printed); on a non-zero exit its stderr is
 * included in the thrown error. Pass `--silent` in `args` to quiet the engine.
 */
export async function run(
  network: string,
  options: RunOptions = {},
): Promise<Result> {
  if (typeof network !== "string") {
    throw new TypeError("run(network, options): network must be a string");
  }

  const { args = [], ...input } = options;
  const job = prepareJob({
    ...input,
    network,
    argv: typeof args === "string" ? splitArguments(args) : args,
  });

  const { default: createInfomapModule } = await import("./infomap.node.mjs");

  const stderr: string[] = [];
  const Module = await createInfomapModule({
    noInitialRun: true,
    compiledEngine,
    print: () => {},
    printErr: (line) => {
      stderr.push(line);
    },
  });

  for (const [path, text] of Object.entries(job.files)) {
    writeText(Module.FS, path, text);
  }

  let status = 0;
  try {
    const returned = Module.callMain(job.argv);
    status = typeof returned === "number" ? returned : 0;
  } catch (error) {
    const code = exitStatusCode(error);
    if (code === null) {
      throw error;
    }
    status = code;
  }

  if (status !== 0) {
    throw new Error(
      `Infomap exited with status ${status}\n${stderr.join("\n")}`,
    );
  }

  const result: Record<string, unknown> = {};
  for (const { key, path, json } of job.outputs) {
    if (!Module.FS.analyzePath(path).exists) continue;
    const content = Module.FS.readFile(path, { encoding: "utf8" });
    result[key] = json ? JSON.parse(content) : content;
  }
  if (job.missingOutput && Object.keys(result).length === 0) {
    throw new Error(job.missingOutput);
  }

  return result;
}

export default run;
