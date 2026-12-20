// Node.js entry point: runs Infomap's WebAssembly build in this thread.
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
const loadInfomap = (infomapNode as { loadInfomap?: () => Promise<Engine> })
  .loadInfomap;

let engine: Engine | null = null;
let loading: Promise<Engine> | null = null;

function load() {
  if (!loadInfomap) {
    return Promise.reject(
      new Error(
        "graphology-communities-infomap: the synchronous functions need @mapequation/infomap with loadInfomap; update it, or use infomap.async",
      ),
    );
  }
  if (!loading) {
    loading = loadInfomap().then((loaded) => {
      engine = loaded;
      return loaded;
    });
    loading.catch(() => {
      loading = null;
    });
  }
  return loading;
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
  ready: async () => {
    await load();
  },
  runSync(network, args) {
    if (!engine) {
      throw new Error(
        "graphology-communities-infomap: the engine is not loaded. Run `await infomap.ready()` once before the synchronous functions, or use infomap.async",
      );
    }
    return json(engine.run(network, { args }));
  },
  async runAsync(network, args) {
    if (!loadInfomap) {
      return json(await infomapNode.run(network, { args }));
    }
    return json((await load()).run(network, { args }));
  },
});

export default infomap;
