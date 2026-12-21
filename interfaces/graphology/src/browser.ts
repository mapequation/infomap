// Browser entry point: runs Infomap in a web worker, so the page stays responsive.
import Infomap from "@mapequation/infomap";
import { createInfomap } from "./core.js";

export type {
  DetailedInfomapOutput,
  IInfomap,
  InfomapMapping,
  InfomapOptions,
} from "./core.js";

const infomap = createInfomap(async (network, args) => {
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
});

export default infomap;
