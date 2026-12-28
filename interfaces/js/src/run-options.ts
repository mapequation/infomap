import type { Arguments } from "./arguments";
import type { FileTypes } from "./filetypes";
import type { InitialPartition } from "./initial-partition";
import type { NetworkTypes } from "./network";

export interface RunOptions {
  network?: string | NetworkTypes;
  filename?: string;
  args?: string | Arguments;
  files?: { [filename: string]: string | FileTypes };
  /** Initial partition; see {@link InitialPartition}. Not with `--cluster-data`. */
  initialPartition?: InitialPartition;
}
