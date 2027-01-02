import argumentsToString, { type Arguments } from "./arguments";
import { hasOption } from "./engine-options";
import type { RunOptions } from "./run-options";
import { splitArguments } from "./split-arguments";

type RunParams = [RunOptions];

/**
 * The hook's arguments that a run leaves in force. `directed` and `flowModel` set
 * the same thing, and the engine lets `--directed` win whatever the order, so a run
 * that gives one of them replaces both.
 */
function keptArguments(args: Arguments, perRun: string | Arguments): Arguments {
  const argv = typeof perRun === "string" ? splitArguments(perRun) : undefined;
  const givesFlowModel = argv
    ? ["--flow-model", "--directed", "--no-directed"].some((name) =>
        hasOption(argv, name),
      )
    : (perRun as Arguments).flowModel != null ||
      (perRun as Arguments).directed != null;
  return givesFlowModel
    ? { ...args, directed: undefined, flowModel: undefined }
    : args;
}

/**
 * Combine the hook's default arguments with a single run's arguments.
 *
 * `RunOptions.args` is `string | Arguments`, so a call site can legally pass a string
 * to a hook created with an object. That combination used to drop the call site's
 * string and run with the hook's object alone -- no error, a result for a
 * configuration nobody asked for (#903). Mixed forms are now rendered to one command
 * line with the per-run arguments last, which gives them precedence the same way the
 * object merge does: Infomap's parser takes the last occurrence of an option.
 */
export function mergeInfomapArgs(
  params: RunParams,
  args?: Arguments,
): RunParams {
  const param = params[0] ? { ...params[0] } : {};

  if (args === undefined) {
    return [param];
  }

  if (param.args === undefined) {
    param.args = args;
    return [param];
  }

  const kept = keptArguments(args, param.args);
  if (typeof param.args === "object") {
    param.args = { ...kept, ...param.args };
    return [param];
  }

  const perRun = param.args.trim();
  const defaults = argumentsToString(kept).trim();
  param.args = [defaults, perRun].filter((part) => part.length > 0).join(" ");

  return [param];
}
