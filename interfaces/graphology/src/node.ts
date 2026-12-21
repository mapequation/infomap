// Node.js entry point: runs the adapter's own synchronous engine in this
// thread. It loads on the first call and is reused after that.
import { createInfomap } from "./core.js";
import { type Engine, loadEngine } from "./engine.js";

export type {
  DetailedInfomapOutput,
  IInfomap,
  IInfomapAsync,
  InfomapMapping,
  InfomapOptions,
} from "./core.js";

let engine: Engine | null = null;

function run(network: string, args: string[]) {
  engine ??= loadEngine();
  return engine.run(network, args);
}

const infomap = createInfomap({
  runSync: run,
  runAsync: async (network, args) => run(network, args),
});

export default infomap;
