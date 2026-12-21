// Node.js entry point: runs Infomap's WebAssembly build in this thread.
import { run } from "@mapequation/infomap/node";
import { createInfomap } from "./core.js";

export type {
  DetailedInfomapOutput,
  IInfomap,
  InfomapMapping,
  InfomapOptions,
} from "./core.js";

const infomap = createInfomap(async (network, args) => {
  const result = await run(network, { args });
  if (!result.json) {
    throw new Error(
      "graphology-communities-infomap: Infomap wrote no json output",
    );
  }
  return result.json;
});

export default infomap;
