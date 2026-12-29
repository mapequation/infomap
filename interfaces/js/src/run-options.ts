import type { Arguments } from "./arguments";
import type { FileTypes } from "./filetypes";
import type { InitialPartition } from "./initial-partition";
import type { NetworkTypes } from "./network";

export interface RunOptions {
  network?: string | NetworkTypes;
  /** Virtual input filename; its basename also names the outputs. */
  filename?: string;
  args?: string | Arguments;
  files?: { [filename: string]: string | FileTypes };
  /** Initial partition; see {@link InitialPartition}. Not with `--cluster-data`. */
  initialPartition?: InitialPartition;
}
