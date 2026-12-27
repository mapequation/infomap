import { describe, expect, test } from "vitest";
import {
  disablesFileOutput,
  hasOption,
  optionValue,
} from "../../src/engine-options";

describe("disablesFileOutput", () => {
  test.each([
    [["--no-file-output"]],
    [["-0"]],
    [["-20"]],
    [["-02"]],
    [["-N", "5", "-0"]],
    [["--silent", "-d0"]],
  ])("%j turns file output off", (argv) => {
    expect(disablesFileOutput(argv)).toBe(true);
  });

  test.each([
    [[]],
    [["-o", "tree"]],
    [["-N10"]],
    [["-s0"]],
    [["-2", "-s", "0"]],
    [["--out-name", "-0"]],
    [["-c", "-0"]],
    [["--tree", "--silent"]],
  ])("%j keeps file output on", (argv) => {
    expect(disablesFileOutput(argv)).toBe(false);
  });
});

describe("optionValue", () => {
  test.each([
    [["--out-name", "a"], "--out-name", "a"],
    [["--out-name", "a", "--out-name", "b"], "--out-name", "b"],
    [["-N", "1", "-N5"], "--num-trials", "5"],
    [["-2N", "7"], "--num-trials", "7"],
    [["--meta-data", "--out-name", "-2"], "--out-name", undefined],
    [["--out-name"], "--out-name", undefined],
    [["-2"], "--out-name", undefined],
  ])("%j gives %s the value %s", (argv, name, value) => {
    expect(optionValue(argv, name)).toBe(value);
  });
});

describe("hasOption", () => {
  test.each([
    [["--cluster-data", "x.clu"]],
    [["-c", "x.clu"]],
    [["-cx.clu"]],
    [["-2c", "x.clu"]],
  ])("%j has cluster data", (argv) => {
    expect(hasOption(argv, "--cluster-data")).toBe(true);
  });

  test.each([[["--out-name", "-c"]], [["--out-name", "--cluster-data"]], [[]]])(
    "%j has none",
    (argv) => {
      expect(hasOption(argv, "--cluster-data")).toBe(false);
    },
  );
});
