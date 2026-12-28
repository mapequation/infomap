import { afterEach, beforeEach, describe, expect, test, vi } from "vitest";

const postMessage = vi.fn();
const terminate = vi.fn();

class WorkerMock {
  onmessage: ((event: MessageEvent) => void) | null = null;
  onerror: ((event: ErrorEvent) => void) | null = null;
  postMessage = postMessage;
  terminate = terminate;
}

vi.mock("../../src/worker", () => ({
  createInfomapWorker: () => new WorkerMock(),
}));

const { default: Infomap } = await import("../../src/index");

describe("Infomap", () => {
  beforeEach(() => {
    vi.useFakeTimers();
  });

  afterEach(() => {
    vi.runOnlyPendingTimers();
    vi.useRealTimers();
    vi.clearAllMocks();
  });

  function getWorker(infomap: InstanceType<typeof Infomap>, id: number) {
    return (infomap as unknown as { workers: Record<number, WorkerMock> })
      .workers[id];
  }

  test("converts progress events from worker data output", () => {
    const progress = vi.fn();
    const infomap = new Infomap().on("progress", progress);
    const id = infomap.run({ network: "#source target\n1 2\n" });
    const worker = getWorker(infomap, id);

    worker.onmessage?.({
      data: {
        type: "data",
        content: "Trial 2/4",
      },
    } as MessageEvent);

    expect(postMessage).toHaveBeenCalled();
    expect(progress).toHaveBeenCalledWith(40, id);
  });

  test("reads the out name through a run of whitespace", () => {
    // The C++ tokenizer accepts "--out-name  mynet"; a regex matching a single space
    // missed it, fell back to the network basename, and then every read of the engine's
    // output landed on a file that was never written (#903).
    const infomap = new Infomap();
    const id = infomap.run({
      network: "1 2\n",
      args: "--out-name  mynet -o tree",
    });

    expect(getWorker(infomap, id).postMessage).toHaveBeenCalledWith(
      expect.objectContaining({ outName: "mynet" }),
    );
  });

  test("names the input by the last part of a path, as the Node.js run() does", () => {
    // The worker has no such directory to write the network in. A dot in the
    // directory is not the start of the extension either.
    const infomap = new Infomap();
    for (const [filename, inputName] of [
      ["data/network.net", "network.net"],
      ["/data.v1/network", "network"],
    ]) {
      infomap.run({ network: "1 2\n", filename });

      expect(postMessage.mock.lastCall?.[0]).toMatchObject({
        filename: inputName,
        outName: "network",
      });
    }
  });

  test("takes the last out name, the way the engine does", () => {
    // Infomap uses the last occurrence of an option, so reading the first would have
    // the engine write under one basename while the results are read under another --
    // now a loud "no output files found" instead of a silent empty result, on a
    // perfectly valid command line (#903).
    const infomap = new Infomap();
    const id = infomap.run({
      network: "1 2\n",
      args: "--out-name first -o tree --out-name second",
    });

    expect(getWorker(infomap, id).postMessage).toHaveBeenCalledWith(
      expect.objectContaining({ outName: "second" }),
    );
  });

  test("reads a quoted out name with a blank as one argument", () => {
    const infomap = new Infomap();
    const fromString = infomap.run({
      network: "1 2\n",
      args: '--out-name "my run" -o tree',
    });
    const fromObject = infomap.run({
      network: "1 2\n",
      args: { outName: "my run", output: "tree" },
    });

    for (const id of [fromString, fromObject]) {
      expect(getWorker(infomap, id).postMessage).toHaveBeenCalledWith(
        expect.objectContaining({
          outName: "my run",
          arguments: ["--out-name", "my run", "--output", "tree"].map((arg) =>
            arg === "--output" && id === fromString ? "-o" : arg,
          ),
        }),
      );
    }
  });

  test("passes argv without empty entries", () => {
    // A shell never hands a program an empty argument. The rendered form of an
    // Arguments object starts with a space and the out name may be followed by a run
    // of whitespace, so splitting on a single space produced them (#903).
    const infomap = new Infomap();
    const fromObject = infomap.run({
      network: "1 2\n",
      args: { twoLevel: true, silent: true },
    });
    const fromString = infomap.run({
      network: "1 2\n",
      args: "--out-name  mynet  -o tree",
    });

    for (const id of [fromObject, fromString]) {
      const [[message]] = (
        getWorker(infomap, id).postMessage as unknown as {
          mock: { calls: [{ arguments: string[] }][] };
        }
      ).mock.calls.slice(-1);
      expect(message.arguments).not.toContain("");
      expect(message.arguments.every((arg) => arg.length > 0)).toBe(true);
    }
  });

  test("leaves the caller's files as they were", () => {
    const infomap = new Infomap();
    const meta = [{ id: 1, meta: 1 }];
    const files = Object.freeze({ "meta.clu": meta });
    infomap.run({ network: "1 2\n", args: "--meta-data meta.clu", files });
    expect(files["meta.clu"]).toBe(meta);
    expect(postMessage.mock.lastCall?.[0].files["meta.clu"]).toContain("1 1");
  });

  test("tells the worker whether to expect output files", () => {
    const infomap = new Infomap();
    const withFiles = infomap.run({ network: "1 2\n", args: "-o tree" });
    expect(getWorker(infomap, withFiles).postMessage).toHaveBeenCalledWith(
      expect.objectContaining({ expectsOutputFiles: true }),
    );

    const withoutFiles = infomap.run({
      network: "1 2\n",
      args: "--no-file-output",
    });
    expect(getWorker(infomap, withoutFiles).postMessage).toHaveBeenCalledWith(
      expect.objectContaining({ expectsOutputFiles: false }),
    );

    // -0 is the short form. postMessage is shared by every mock worker, so read
    // the last call rather than any call.
    infomap.run({ network: "1 2\n", args: "-2 -0" });
    expect(postMessage.mock.lastCall?.[0]).toMatchObject({
      expectsOutputFiles: false,
    });
  });

  test("converts pretty summary output to complete progress", () => {
    const progress = vi.fn();
    const infomap = new Infomap().on("progress", progress);
    const id = infomap.run({
      network: "#source target\n1 2\n",
      args: {},
    });
    const worker = getWorker(infomap, id);

    worker.onmessage?.({
      data: {
        type: "data",
        content: "Summary",
      },
    } as MessageEvent);

    expect(progress).toHaveBeenCalledWith(100, id);
  });

  test("runAsync still emits registered callbacks", async () => {
    const data = vi.fn();
    const progress = vi.fn();
    const finished = vi.fn();
    const infomap = new Infomap()
      .on("data", data)
      .on("progress", progress)
      .on("finished", finished);

    const resultPromise = infomap.runAsync({
      network: "#source target\n1 2\n",
    });
    const worker = getWorker(infomap, 0);

    worker.onmessage?.({
      data: {
        type: "data",
        content: "Trial 1/1",
      },
    } as MessageEvent);

    worker.onmessage?.({
      data: {
        type: "finished",
        content: { clu: "1 1\n2 1\n" },
      },
    } as MessageEvent);

    await expect(resultPromise).resolves.toEqual({ clu: "1 1\n2 1\n" });
    expect(data).toHaveBeenCalledWith("Trial 1/1", 0);
    expect(progress).toHaveBeenCalledWith(50, 0);
    expect(finished).toHaveBeenCalledWith({ clu: "1 1\n2 1\n" }, 0);
  });

  test("normalizes worker errors and terminates the failed worker", () => {
    const error = vi.fn();
    const preventDefault = vi.fn();
    const infomap = new Infomap().on("error", error);
    const id = infomap.run({ network: "#source target\n1 2\n" });
    const worker = getWorker(infomap, id);

    worker.onerror?.({
      message: "Error: failed to parse network",
      preventDefault,
    } as unknown as ErrorEvent);

    expect(preventDefault).toHaveBeenCalled();
    expect(error).toHaveBeenCalledWith("failed to parse network", id);
    expect(terminate).toHaveBeenCalledOnce();
  });

  test("terminates all active workers", async () => {
    const infomap = new Infomap();

    infomap.run({ network: "1 2\n" });
    infomap.run({ network: "2 3\n" });

    await expect(infomap.terminateAll(0)).resolves.toBe(2);
    expect(terminate).toHaveBeenCalledTimes(2);
  });

  test("terminate rejects a pending runAsync promise", async () => {
    const error = vi.fn();
    const infomap = new Infomap().on("error", error);
    const rejected = expect(
      infomap.runAsync({ network: "1 2\n" }),
    ).rejects.toThrow("Infomap run terminated");

    await expect(infomap.terminate(0, 0)).resolves.toBe(true);
    await rejected;
    // Global callbacks do not fire for a run stopped on purpose.
    expect(error).not.toHaveBeenCalled();
  });

  test("terminateAll rejects every pending runAsync promise", async () => {
    const infomap = new Infomap();
    const rejected = [
      infomap.runAsync({ network: "1 2\n" }),
      infomap.runAsync({ network: "2 3\n" }),
    ].map((pending) =>
      expect(pending).rejects.toThrow("Infomap run terminated"),
    );

    await expect(infomap.terminateAll(0)).resolves.toBe(2);
    await Promise.all(rejected);
  });

  test("terminate drops the handlers of a run that is still shutting down", async () => {
    const finished = vi.fn();
    const infomap = new Infomap().on("finished", finished);
    const id = infomap.run({ network: "1 2\n" });
    const worker = getWorker(infomap, id);

    const terminated = infomap.terminate(id);
    // The worker may still post within the termination timeout.
    worker.onmessage?.({
      data: { type: "finished", content: {} },
    } as MessageEvent);
    vi.runOnlyPendingTimers();

    await expect(terminated).resolves.toBe(true);
    expect(finished).not.toHaveBeenCalled();
  });

  test("terminate after a run finished settles nothing again", async () => {
    const infomap = new Infomap();
    const pending = infomap.runAsync({ network: "1 2\n" });
    const worker = getWorker(infomap, 0);

    worker.onmessage?.({
      data: { type: "finished", content: { clu: "1 1\n" } },
    } as MessageEvent);

    await expect(pending).resolves.toEqual({ clu: "1 1\n" });
    await expect(infomap.terminate(0, 0)).resolves.toBe(false);
  });
});
