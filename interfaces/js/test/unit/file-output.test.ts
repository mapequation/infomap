import { describe, expect, test } from "vitest";
import { disablesFileOutput } from "../../src/file-output";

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
