import argumentsToString from "./arguments";
import { disablesFileOutput } from "./file-output";
import { splitArguments } from "./split-arguments";
import fileToString from "./filetypes";
import networkToString from "./network";
import { withInitialPartition } from "./initial-partition";
export type {
  InitialPartition,
  InitialPartitionRow,
} from "./initial-partition";
export type {
  InfomapNetworkJson,
  InfomapNetworkJsonNode,
  InfomapNetworkJsonState,
  InfomapNetworkJsonEdge,
  InfomapNetworkJsonType,
} from "./network";
import type { RunOptions } from "./run-options";
import { createInfomapWorker } from "./worker";
import parameters from "../generated/parameters.json";
import packageJson from "../../../package.json";

export interface Parameter<Required = false> {
  long: string;
  short: string;
  description: string;
  group: string;
  required: Required;
  advanced: boolean;
  incremental: boolean;
  default: boolean | string | number;
}

export interface RequiredParameter extends Parameter<true> {
  longType: string;
  shortType: string;
  default: string;
}

export type Module = {
  path: number[];
  enterFlow: number;
  exitFlow: number;
  numEdges: number;
  numChildren: number;
  codelength: number;
  links?: {
    source: number;
    target: number;
    flow: number;
  }[];
};

/** A file the run read, as Infomap saw it. */
export interface InputIdentity {
  path: string;
  /** In bytes. */
  size: number;
  /** Modification time in seconds since 1970. */
  mtime: number;
  /** 16 hexadecimal digits. */
  hash: string;
}

// Header, OutputNode, OutputStateNode and Module mirror
// test/schemas/json/partition-output.schema.json.
export interface Header {
  version: string;
  args: string;
  startedAt: string;
  completedIn: number;
  codelength: number;
  seed: number;
  /** The first trial of a sharded run, counted from 1. */
  trialOffset?: number;
  /** Trials that were run. */
  trials: number;
  /** Trials that were asked for. */
  numTrials: number;
  /** 16 hexadecimal digits, the same for runs with the same settings. */
  configFingerprint?: string;
  input?: InputIdentity;
  clusterData?: InputIdentity;
  metaData?: InputIdentity;
  numLevels: number;
  numTopModules: number;
  /** Number of modules on each level, from the top. */
  numModules: number[];
  relativeCodelengthSavings: number;
  directed: boolean;
  flowModel: string;
  higherOrder: boolean;
  stateLevel?: boolean;
  bipartiteStartId?: number;
}

export interface OutputNode {
  path: number[];
  /** Left out for the physical nodes of a higher-order network. */
  modules?: number[];
  name: string;
  flow: number;
  mec: number;
  /** Metadata categories by column, counted from "0". Only for nodes that have any. */
  metadata?: Record<string, string>;
  id: number;
}

export interface OutputStateNode {
  path: number[];
  modules: number[];
  name: string;
  flow: number;
  mec: number;
  stateId: number;
  /** Only for multilayer networks. */
  layerId?: number;
  /** The physical node. */
  id: number;
}

export type Tree<NodeType = OutputNode> = Header & {
  nodes: NodeType[];
  modules: Module[];
};

export type StateTree = Tree<OutputStateNode>;

export interface Result {
  clu?: string;
  clu_states?: string;
  tree?: string;
  tree_states?: string;
  ftree?: string;
  ftree_states?: string;
  newick?: string;
  newick_states?: string;
  json?: Tree;
  json_states?: StateTree;
  csv?: string;
  csv_states?: string;
  net?: string;
  states_as_physical?: string;
  states?: string;
  flow?: string;
  flow_as_physical?: string;
}

export interface EventCallbacks {
  data?: (output: string, id: number) => void;
  progress?: (progress: number, id: number) => void;
  error?: (message: string, id: number) => void;
  finished?: (result: Result, id: number) => void;
}

interface Event<Type extends keyof EventCallbacks> {
  type: Type;
  content: Parameters<Required<EventCallbacks>[Type]>[0];
}

type EventData =
  | Event<"data">
  | Event<"progress">
  | Event<"error">
  | Event<"finished">;

function normalizeErrorMessage(message: string) {
  return message.replace(/^(?:Error:\s*)+/i, "");
}

class Infomap {
  static __version__: string = packageJson.version;

  protected events: EventCallbacks = {};
  protected workerId = 0;
  protected workers: { [id: number]: Worker } = {};
  // Runs that have not finished or errored yet, keyed by worker id. Called by
  // the public terminate()/terminateAll() to settle what waits on the run.
  protected pendingRuns: { [id: number]: () => void } = {};

  run(...args: Parameters<Infomap["createWorker"]>) {
    const id = this.createWorker(...args);
    this.setHandlers(id);
    return id;
  }

  runAsync(...args: Parameters<Infomap["createWorker"]>) {
    const id = this.createWorker(...args);
    return new Promise<Result>((finished, error) =>
      this.setHandlers(id, { finished, error }, () =>
        error(new Error("Infomap run terminated")),
      ),
    );
  }

  on<E extends keyof EventCallbacks>(event: E, callback: EventCallbacks[E]) {
    this.events[event] = callback;
    return this;
  }

  protected createWorker({
    network,
    filename,
    args,
    files,
    initialPartition,
  }: RunOptions) {
    network = network ?? "";
    filename = filename ?? "network.net";
    args = args ?? "";
    files = files ?? {};

    if (typeof network !== "string") {
      network = networkToString(network);
    }

    if (typeof args !== "string") {
      args = argumentsToString(args);
    }

    for (const key of Object.keys(files)) {
      const file = files[key];
      if (typeof file !== "string") {
        files[key] = fileToString(file);
      }
    }

    const index = filename.lastIndexOf(".");
    const networkName = index > 0 ? filename.slice(0, index) : filename;
    // Split the way the engine does, so a quoted value with a blank stays one
    // argument and a run of blanks gives no empty ones.
    const splitArgs = splitArguments(args);
    // The last occurrence wins, because that is what the engine does: "-N 1 -N 5"
    // runs five trials. Reading the first one would have the engine write under one
    // basename while the results are read back under another.
    const outNameFlagIndex = splitArgs.lastIndexOf("--out-name");
    const outNameFromArgs =
      outNameFlagIndex >= 0 ? splitArgs[outNameFlagIndex + 1] : undefined;
    const outName = outNameFromArgs ? outNameFromArgs : networkName;
    const input = withInitialPartition(initialPartition, splitArgs, files);
    const argv = input.argv;
    // Whether output files are expected at all, so the worker can tell "the engine
    // wrote nothing" from "we looked in the wrong place".
    const expectsOutputFiles = !disablesFileOutput(argv);

    const worker = createInfomapWorker();
    const id = this.workerId++;
    this.workers[id] = worker;

    worker.postMessage({
      arguments: argv,
      filename,
      network,
      outName,
      files: input.files,
      expectsOutputFiles,
    });

    return id;
  }

  protected setHandlers(
    id: number,
    events: EventCallbacks = {},
    onTerminated?: () => void,
  ) {
    const worker = this.workers[id];

    // A stopped worker never answers, so terminate() settles the run here:
    // drop the handlers, so nothing fires for this run afterwards, and reject
    // a pending runAsync promise. Global callbacks do not fire.
    this.pendingRuns[id] = () => {
      worker.onmessage = null;
      worker.onerror = null;
      onTerminated?.();
      this.terminated(id);
    };

    const emitData = (output: string) => {
      this.events.data?.(output, id);
      if (events.data && events.data !== this.events.data)
        events.data(output, id);
    };

    const emitProgress = (currentProgress: number) => {
      this.events.progress?.(currentProgress, id);
      if (events.progress && events.progress !== this.events.progress) {
        events.progress(currentProgress, id);
      }
    };

    const emitError = (message: string) => {
      const normalized = normalizeErrorMessage(message);
      // Settle the runAsync promise first so a throwing global callback
      // cannot leave the returned promise pending forever.
      if (events.error && events.error !== this.events.error) {
        events.error(normalized, id);
      }
      try {
        this.events.error?.(normalized, id);
      } catch {
        // user-registered global callback threw; promise has already settled
      }
    };

    const emitFinished = (result: Result) => {
      if (events.finished && events.finished !== this.events.finished) {
        events.finished(result, id);
      }
      try {
        this.events.finished?.(result, id);
      } catch {
        // user-registered global callback threw; promise has already settled
      }
    };

    worker.onmessage = (event: MessageEvent<EventData>) => {
      if (event.data.type === "data") {
        emitData(event.data.content);
        const match = event.data.content.match(/^Trial (\d+)\/(\d+)/);
        if (match) {
          const trial = Number(match[1]);
          const totTrials = Number(match[2]);
          emitProgress((100 * trial) / (totTrials + 1));
        } else {
          const summary = event.data.content.match(/^Summary(?: after)?/);
          if (summary) {
            emitProgress(100);
          }
        }
      } else if (event.data.type === "error") {
        delete this.pendingRuns[id];
        void this._terminate(id, 0);
        emitError(event.data.content);
      } else if (event.data.type === "finished") {
        delete this.pendingRuns[id];
        void this._terminate(id);
        emitFinished(event.data.content);
      }
    };

    worker.onerror = (err: ErrorEvent) => {
      err.preventDefault();
      delete this.pendingRuns[id];
      void this._terminate(id, 0);
      emitError(err.message);
    };
  }

  protected _terminate(id: number, timeout = 1000): Promise<boolean> {
    if (!this.workers[id]) return Promise.resolve(false);

    const worker = this.workers[id];

    return new Promise<boolean>((resolve) => {
      const terminate = () => {
        worker.terminate();
        resolve(true);
      };

      if (timeout <= 0) {
        terminate();
      } else {
        setTimeout(terminate, timeout);
      }

      delete this.workers[id];
    });
  }

  // Called once for each run that terminate() or terminateAll() stops before
  // it finished or errored. A hook for subclasses; does nothing here.
  protected terminated(_id: number) {}

  // Stop a run on the public path: the internal _terminate also runs after
  // every finished and error event, which must not settle anything twice.
  protected terminateRun(id: number, timeout: number) {
    const terminated = this._terminate(id, timeout);
    const settle = this.pendingRuns[id];
    delete this.pendingRuns[id];
    settle?.();
    return terminated;
  }

  // Returns true if the worker with `id` existed and was terminated. A pending
  // runAsync promise for the run rejects with "Infomap run terminated".
  async terminate(id: number, timeout = 1000) {
    return await this.terminateRun(id, timeout);
  }

  async terminateAll(timeout = 1000) {
    const ids = Object.keys(this.workers).map(Number);
    const terminated = await Promise.all(
      ids.map((id) => this.terminateRun(id, timeout)),
    );
    return terminated.filter(Boolean).length;
  }
}

export {
  getResultFiles,
  getResultMetadata,
  type ResultFile,
  type ResultFormat,
  type ResultMetadata,
  resultFormats,
} from "./result";
export {
  argumentsToString,
  Infomap as default,
  Infomap,
  networkToString,
  parameters,
};
