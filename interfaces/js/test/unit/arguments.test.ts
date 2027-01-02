import { describe, expect, test } from "vitest";
import parameters from "../../generated/parameters.json";
import argumentsToString from "../../src/arguments";
import { splitArguments } from "../../src/split-arguments";

describe("argumentsToString", () => {
  test("serializes booleans and scalar values", () => {
    expect(
      argumentsToString({
        twoLevel: true,
        numTrials: 5,
        output: ["tree", "clu"],
        help: "advanced",
      }),
    ).toBe(" --output tree,clu --two-level --num-trials 5 -hh");
  });

  test("serializes variable Markov minimum scale", () => {
    expect(
      argumentsToString({
        variableMarkovMinScale: 0.5,
      }),
    ).toBe(" --variable-markov-min-scale 0.5");
  });

  test("serializes incremental and binding-only options", () => {
    expect(
      argumentsToString({
        verbose: 3,
        fastHierarchicalSolution: 2,
        version: true,
      }),
    ).toBe(" -vvv -FF --version");
  });

  test("writes each option with the name the engine has for it", () => {
    for (const { long, required, incremental } of parameters) {
      if (incremental) continue;
      const name = long.slice(2).replace(/-(.)/g, (_, c) => c.toUpperCase());
      const args = { [name]: required ? "1" : true };
      expect(argumentsToString(args)).toBe(
        required ? ` ${long} 1` : ` ${long}`,
      );
    }
  });

  describe("refuses options that do not exist", () => {
    test.each([
      [{ numTrails: 5 }, "args got unknown option(s): numTrails"],
      [
        { twolevel: true, "num-trials": 5, num_threads: 1 },
        "args got unknown option(s): twolevel (did you mean twoLevel?), " +
          "num-trials (did you mean numTrials?), num_threads",
      ],
      [{ toString: true }, "args got unknown option(s): toString"],
    ])("%j", (args, message) => {
      expect(() => argumentsToString(args as never)).toThrow(
        new TypeError(message),
      );
    });

    test("an option without a value is not given, whatever its name", () => {
      const args = { numTrails: undefined, twolevel: null, twoLevel: true };
      expect(argumentsToString(args as never)).toBe(" --two-level");
    });
  });

  // The engine splits its argument string at blanks outside double quotes, so a
  // value with a blank in it is quoted and stays one value. Without the quotes
  // it would be read as options and change the run.
  describe("quotes values that hold blanks", () => {
    test.each([
      [{ outName: "my run" }, ' --out-name "my run"'],
      [{ clusterData: "a b.clu" }, ' --cluster-data "a b.clu"'],
      [{ metaData: "meta data.txt" }, ' --meta-data "meta data.txt"'],
      [
        { summaryJson: "out dir/summary.json" },
        ' --summary-json "out dir/summary.json"',
      ],
      [
        { timingJson: "out dir/timing.json" },
        ' --timing-json "out dir/timing.json"',
      ],
      [
        { manifestJson: "out dir/manifest.json" },
        ' --manifest-json "out dir/manifest.json"',
      ],
    ])("%j", (args, rendered) => {
      expect(argumentsToString(args)).toBe(rendered);
    });

    test("a value that looks like options is one quoted value", () => {
      const rendered = argumentsToString({ outName: "net --directed -o tree" });
      expect(rendered).toBe(' --out-name "net --directed -o tree"');
      expect(splitArguments(rendered)).toEqual([
        "--out-name",
        "net --directed -o tree",
      ]);
    });

    test("a double quote in a value is doubled", () => {
      expect(argumentsToString({ outName: 'say "hi"' })).toBe(
        ' --out-name "say ""hi"""',
      );
    });

    // A choice-valued option's string-literal union is a compile-time constraint
    // only; this renderer is reachable from plain JavaScript, so the quoting has
    // to hold at runtime too. Cast through the type to reach that path.
    test("a choice-valued option is quoted at runtime, not just typed", () => {
      expect(
        argumentsToString({
          flowModel: "undirected --two-level" as never,
        }),
      ).toBe(' --flow-model "undirected --two-level"');
    });

    test("the comma-list output option is quoted in both its forms", () => {
      expect(argumentsToString({ output: "tree -N 99" as never })).toBe(
        ' --output "tree -N 99"',
      );
      expect(
        argumentsToString({ output: ["tree", "clu -N 99"] as never }),
      ).toBe(' --output "tree,clu -N 99"');
    });

    test("values without blanks are rendered as they are", () => {
      expect(
        argumentsToString({ outName: "my-run", clusterData: "seed.clu" }),
      ).toBe(" --cluster-data seed.clu --out-name my-run");
    });
  });
});
