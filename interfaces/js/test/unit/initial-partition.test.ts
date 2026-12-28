import { describe, expect, test } from "vitest";
import {
  INITIAL_PARTITION_FILENAME,
  initialPartitionToClu,
  withInitialPartition,
} from "../../src/initial-partition";

describe("initialPartitionToClu", () => {
  test("an object, a Map and rows give the same clu", () => {
    const expected = "1 0\n2 0\n3 1\n";
    expect(initialPartitionToClu({ 1: 0, 2: 0, 3: 1 })).toBe(expected);
    expect(
      initialPartitionToClu(
        new Map([
          [1, 0],
          [2, 0],
          [3, 1],
        ]),
      ),
    ).toBe(expected);
    expect(
      initialPartitionToClu([
        { id: 1, moduleId: 0 },
        { id: 2, moduleId: 0 },
        { id: 3, moduleId: 1 },
      ]),
    ).toBe(expected);
  });

  test("rows keep their order, repeats included", () => {
    expect(
      initialPartitionToClu([
        { id: 3, moduleId: 1 },
        { id: 1, moduleId: 0 },
        { id: 3, moduleId: 2 },
      ]),
    ).toBe("3 1\n1 0\n3 2\n");
  });

  test("rows with a layer id use the multilayer clu columns", () => {
    expect(
      initialPartitionToClu([
        { layerId: 1, id: 5, moduleId: 0 },
        { layerId: 2, id: 5, moduleId: 1 },
      ]),
    ).toBe("0 0 0 5 1\n0 1 0 5 2\n");
  });

  test.each([
    [{ 1: -1 }, "moduleId must be a non-negative integer"],
    [{ 1: 0.5 }, "moduleId must be a non-negative integer"],
    [{ abc: 1 }, "id must be a non-negative integer"],
    [[{ id: 1.5, moduleId: 0 }], "id must be a non-negative integer"],
    [
      [
        { id: 1, moduleId: 0, layerId: 1 },
        { id: 2, moduleId: 0 },
      ],
      "layerId on every row or on none",
    ],
  ])("rejects %j", (partition, message) => {
    expect(() => initialPartitionToClu(partition)).toThrow(message);
  });
});

describe("withInitialPartition", () => {
  test("adds the clu as a file and --cluster-data naming it", () => {
    const run = withInitialPartition({ 1: 0 }, ["--two-level"], {
      "meta.clu": "1 1\n",
    });
    expect(run.argv).toEqual([
      "--two-level",
      "--cluster-data",
      INITIAL_PARTITION_FILENAME,
    ]);
    expect(run.files).toEqual({
      "meta.clu": "1 1\n",
      [INITIAL_PARTITION_FILENAME]: "1 0\n",
    });
  });

  test("leaves a run without one untouched", () => {
    const argv = ["-N", "5"];
    const files = {};
    expect(withInitialPartition(undefined, argv, files)).toEqual({
      argv,
      files,
    });
  });

  test.each([
    [["--cluster-data", "x.clu"], {}, "give one"],
    [["-cx.clu"], {}, "give one"],
    [["-2c", "x.clu"], {}, "give one"],
    [["-c", "x.clu"], {}, "give one"],
    [[], { [INITIAL_PARTITION_FILENAME]: "" }, "is the name initialPartition"],
  ])("refuses a clash in %j %j", (argv, files, message) => {
    expect(() => withInitialPartition({ 1: 0 }, argv, files)).toThrow(message);
  });
});
