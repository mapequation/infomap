import parameters from "../generated/parameters.json";

const byLongName = new Map(parameters.map((p) => [p.long, p]));
const byShortName = new Map(
  parameters.filter((p) => p.short).map((p) => [p.short.slice(1), p]),
);

const takesValue = (parameter?: (typeof parameters)[number]) =>
  parameter?.required === true && !parameter.incremental;

/**
 * The options in argv as the engine's parser reads them, by long name. Every
 * question about the arguments goes through here: the text of an option can also
 * be the value of another one, and a short option can stand in a group (`-20`)
 * or have its value attached (`-cseed.clu`).
 */
function* readOptions(
  argv: readonly string[],
): Generator<{ name: string; value?: string }> {
  for (let i = 0; i < argv.length; ++i) {
    const arg = argv[i];
    if (arg.startsWith("--")) {
      const value = takesValue(byLongName.get(arg)) ? argv[++i] : undefined;
      yield { name: arg, value };
    } else if (arg.length > 1 && arg[0] === "-") {
      for (let j = 1; j < arg.length; ++j) {
        const parameter = byShortName.get(arg[j]);
        const name = parameter?.long ?? `-${arg[j]}`;
        if (takesValue(parameter)) {
          yield { name, value: arg.slice(j + 1) || argv[++i] };
          break;
        }
        yield { name };
      }
    }
  }
}

/** Whether argv has the option, given by its long name. */
export function hasOption(argv: readonly string[], name: string): boolean {
  for (const option of readOptions(argv)) {
    if (option.name === name) return true;
  }
  return false;
}

/**
 * The value argv gives the option, by its long name. The last one wins, as in the
 * engine: "-N 1 -N 5" runs five trials.
 */
export function optionValue(
  argv: readonly string[],
  name: string,
): string | undefined {
  let value: string | undefined;
  for (const option of readOptions(argv)) {
    if (option.name === name) value = option.value;
  }
  return value;
}

/** Whether argv turns off file output. */
export function disablesFileOutput(argv: readonly string[]): boolean {
  return hasOption(argv, "--no-file-output");
}
