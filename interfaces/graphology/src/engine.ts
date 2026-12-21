// The adapter's own Infomap engine for Node.js: the library build from
// `make build-graphology`, which compiles the wasm synchronously, so the
// engine loads and runs without awaiting anything.
import { createRequire } from "node:module";
import type { Tree } from "@mapequation/infomap/node";

interface EmscriptenFS {
  mkdir(path: string): void;
  writeFile(path: string, data: string): void;
  readFile(path: string, options: { encoding: "utf8" }): string;
  readdir(path: string): string[];
  unlink(path: string): void;
  analyzePath(path: string): { exists: boolean };
}

interface EmscriptenModule {
  noInitialRun: boolean;
  print(line: string): void;
  printErr(line: string): void;
  callMain?(args: string[]): number | undefined;
  FS?: EmscriptenFS;
}

type ModuleFactory = (module: EmscriptenModule) => Promise<unknown>;

export interface Engine {
  /** Runs Infomap on an infomap-network document and returns its json output. */
  run(network: string, args: string[]): Tree;
}

const workDir = "/work";
const inputPath = "/input/network.json";

function exitStatus(error: unknown) {
  if (error && typeof error === "object" && "status" in error) {
    return Number((error as { status: unknown }).status) || 0;
  }
  return null;
}

export function loadEngine(): Engine {
  // ../infomap.cjs resolves to the package root from both src/ and dist/.
  const requireArtifact = createRequire(import.meta.url);
  let createModule: ModuleFactory;
  try {
    createModule = requireArtifact("../infomap.cjs");
  } catch (error) {
    throw new Error(
      `graphology-communities-infomap: could not load infomap.cjs (${error}); in a checkout, run \`make build-graphology\` in the repository root`,
    );
  }

  const stderr: string[] = [];
  const module: EmscriptenModule = {
    noInitialRun: true,
    print: () => {},
    printErr: (line) => {
      stderr.push(line);
    },
  };
  let failure: unknown;
  // The factory has nothing to await, so it fills in `module` before it
  // returns; the promise only reports a failure.
  createModule(module).catch((error: unknown) => {
    failure = error;
  });
  const { callMain, FS } = module;
  if (typeof callMain !== "function" || !FS) {
    throw new Error(
      `graphology-communities-infomap: the Infomap engine did not load${failure ? `: ${failure}` : ""}`,
    );
  }
  FS.mkdir("/input");
  FS.mkdir(workDir);

  return {
    run(network, args) {
      stderr.length = 0;
      for (const name of FS.readdir(workDir)) {
        if (name !== "." && name !== "..") {
          FS.unlink(`${workDir}/${name}`);
        }
      }
      FS.writeFile(inputPath, network);

      let status = 0;
      try {
        const returned = callMain([inputPath, workDir, ...args]);
        status = typeof returned === "number" ? returned : 0;
      } catch (error) {
        const code = exitStatus(error);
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

      const output = `${workDir}/network.json`;
      if (!FS.analyzePath(output).exists) {
        throw new Error(
          "graphology-communities-infomap: Infomap wrote no json output",
        );
      }
      return JSON.parse(FS.readFile(output, { encoding: "utf8" })) as Tree;
    },
  };
}
