// Browser entry point: runs Infomap in a web worker, so the page stays
// responsive. A worker answers asynchronously, so only infomap.async works here.
import Infomap from "@mapequation/infomap";
import { createInfomap } from "./core.js";

export type {
  DetailedInfomapOutput,
  IInfomap,
  IInfomapAsync,
  InfomapMapping,
  InfomapOptions,
} from "./core.js";

const infomap = createInfomap({
  ready: async () => {},
  runSync() {
    throw new Error(
      "graphology-communities-infomap: browsers run Infomap in a web worker, which cannot answer synchronously; use infomap.async",
    );
  },
  async runAsync(network, args) {
    const result = await new Infomap().runAsync({
      network,
      args: args.join(" "),
    });
    if (!result.json) {
      throw new Error(
        "graphology-communities-infomap: Infomap wrote no json output",
      );
    }
    return result.json;
  },
});

export default infomap;
