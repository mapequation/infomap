import parameters from "../generated/parameters.json";

// Options that take a value, so the next argv entry (or, for a short option, the
// rest of its group) is that value and not more flags: "-s0" is seed 0.
const valueOptions = parameters.filter((p) => p.required && !p.incremental);
const longWithValue = new Set(valueOptions.map((p) => p.long));
const shortWithValue = new Set(
  valueOptions.filter((p) => p.short).map((p) => p.short.slice(1)),
);

/**
 * Whether argv turns off file output, the way the engine's parser reads it:
 * `--no-file-output`, or its short flag `-0`, alone or in a group like `-20`.
 */
export function disablesFileOutput(argv: readonly string[]): boolean {
  for (let i = 0; i < argv.length; ++i) {
    const arg = argv[i];
    if (arg.startsWith("--")) {
      if (arg === "--no-file-output") return true;
      if (longWithValue.has(arg)) ++i;
    } else if (arg.length > 1 && arg[0] === "-") {
      for (let j = 1; j < arg.length; ++j) {
        if (arg[j] === "0") return true;
        if (shortWithValue.has(arg[j])) {
          if (j === arg.length - 1) ++i;
          break;
        }
      }
    }
  }
  return false;
}
