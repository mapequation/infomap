import { hasOption } from "./engine-options";
import { idText } from "./input-values";

/** One row of an initial partition: node `id` starts in module `moduleId`. */
export interface InitialPartitionRow {
  /** Node id, or state id on a state network. */
  id: number;
  moduleId: number;
  /**
   * Layer of a multilayer network's physical node (`layerId`, `id`). Give it on
   * every row or none; a multilayer network needs it.
   */
  layerId?: number;
}

/**
 * Where the optimizer starts, or, with `--no-infomap`, the partition to score:
 * module ids keyed by node id (state id on a state network), as an object or a
 * Map, or as rows. Nodes not listed each start in a module of their own (in a
 * neighbour's with `--assign-to-neighbouring-module`); ids the network does not
 * have are skipped; a node listed twice gets the module of its last row, with a
 * warning.
 */
export type InitialPartition =
  { [id: number]: number } | Map<number, number> | InitialPartitionRow[];

/** The name the partition's clu is written under, next to the other input files. */
export const INITIAL_PARTITION_FILENAME = "initial-partition.clu";

function requireId(value: unknown, what: string): string {
  return idText(value, `initialPartition: ${what}`);
}

/**
 * The partition as a clu, the file the engine reads with --cluster-data. Rows
 * with a layer id use the multilayer clu columns, `state_id module flow node_id
 * layer_id`, whose state id and flow the engine fills in from the network.
 */
export function initialPartitionToClu(partition: InitialPartition): string {
  const lines: string[] = [];
  if (Array.isArray(partition)) {
    const layered = partition.length > 0 && partition[0].layerId != null;
    for (const row of partition) {
      const id = requireId(row.id, "id");
      const moduleId = requireId(row.moduleId, "moduleId");
      if ((row.layerId != null) !== layered) {
        throw new TypeError(
          "initialPartition: give layerId on every row or on none",
        );
      }
      lines.push(
        layered
          ? `0 ${moduleId} 0 ${id} ${requireId(row.layerId, "layerId")}`
          : `${id} ${moduleId}`,
      );
    }
  } else {
    // A Set or a generator has no entries of its own and would give an empty
    // partition. A typed array has them, by index, like a plain object.
    if (
      typeof partition !== "object" ||
      (Symbol.iterator in partition &&
        !(partition instanceof Map) &&
        !ArrayBuffer.isView(partition))
    ) {
      throw new TypeError(
        "initialPartition must be an object, a Map or an array of rows",
      );
    }
    const entries =
      partition instanceof Map
        ? partition.entries()
        : Object.entries(partition);
    for (const [id, moduleId] of entries) {
      lines.push(`${requireId(id, "id")} ${requireId(moduleId, "moduleId")}`);
    }
  }
  lines.push("");
  return lines.join("\n");
}

/**
 * Add an initial partition to a run's arguments and input files: its clu under
 * INITIAL_PARTITION_FILENAME and `--cluster-data` naming it. Shared by the
 * worker and Node entry points, so both read the option the same way.
 */
export function withInitialPartition<File>(
  partition: InitialPartition | undefined,
  argv: string[],
  files: { [filename: string]: File | string },
): { argv: string[]; files: { [filename: string]: File | string } } {
  if (partition == null) {
    return { argv, files };
  }
  if (hasOption(argv, "--cluster-data")) {
    throw new Error(
      "initialPartition and --cluster-data both set an initial partition; give one",
    );
  }
  if (INITIAL_PARTITION_FILENAME in files) {
    throw new Error(
      `files["${INITIAL_PARTITION_FILENAME}"] is the name initialPartition is written under`,
    );
  }
  return {
    argv: [...argv, "--cluster-data", INITIAL_PARTITION_FILENAME],
    files: {
      ...files,
      [INITIAL_PARTITION_FILENAME]: initialPartitionToClu(partition),
    },
  };
}
