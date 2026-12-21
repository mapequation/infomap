// Node.js entry point: runs Infomap's WebAssembly build in this thread. The
// engine loads synchronously on the first call and is reused after that.
import * as infomapNode from "@mapequation/infomap/node";
import type { Result, RunOptions } from "@mapequation/infomap/node";
import { createInfomap } from "./core.js";

export type {
  DetailedInfomapOutput,
  IInfomap,
  IInfomapAsync,
  InfomapMapping,
  InfomapOptions,
} from "./core.js";

interface Engine {
  run(network: string, options?: RunOptions): Result;
}

// loadInfomap is read off the namespace rather than imported by name, so an
// older @mapequation/infomap without it still loads and runs asynchronously.
const loadInfomap = (infomapNode as { loadInfomap?: () => Engine }).loadInfomap;

let engine: Engine | null = null;

function getEngine() {
  if (!loadInfomap) {
    throw new Error(
      "graphology-communities-infomap: the synchronous functions need an @mapequation/infomap with loadInfomap; update it, or use infomap.async",
    );
  }
  engine ??= loadInfomap();
  return engine;
}

function json(result: Result) {
  if (!result.json) {
    throw new Error(
      "graphology-communities-infomap: Infomap wrote no json output",
    );
  }
  return result.json;
}

const infomap = createInfomap({
  runSync(network, args) {
    return json(getEngine().run(network, { args }));
  },
  async runAsync(network, args) {
    if (!loadInfomap) {
      return json(await infomapNode.run(network, { args }));
    }
    return json(getEngine().run(network, { args }));
  },
});

export default infomap;
