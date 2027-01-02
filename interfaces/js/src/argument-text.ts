import {
  flagValue,
  integerText,
  listArgument,
  numberText,
  refuseUnknownOptions,
  repeatedFlag,
  textArgument,
} from "./input-values";

/** How the value of an option is written. "-v" is a flag given up to three times. */
export type OptionKind =
  "flag" | "number" | "integer" | "text" | "list" | "-v" | "-F" | "help";

function optionText(name: string, kind: OptionKind, value: unknown): string {
  const flag = ` --${name.replace(/[A-Z]/g, (c) => `-${c.toLowerCase()}`)}`;
  switch (kind) {
    case "flag":
      return flagValue(value, name) ? flag : "";
    case "number":
      return `${flag} ${numberText(value, name)}`;
    case "integer":
      return `${flag} ${integerText(value, name)}`;
    case "text":
      return `${flag} ${textArgument(value, name)}`;
    case "list":
      return `${flag} ${listArgument(value, name)}`;
    case "help":
      if (value === "advanced") return " -hh";
      return flagValue(value, name) ? " -h" : "";
    default:
      return repeatedFlag(kind[1], value, name);
  }
}

/**
 * The options in `args` as the engine's command line. Their types hold at compile
 * time only, so each value is checked here too: one of another type is refused and
 * not read as something else, such as "false" as true, or an outName of
 * "net --directed" as options.
 */
export function argumentText(
  args: object,
  options: Record<string, OptionKind>,
): string {
  if (Array.isArray(args)) {
    throw new TypeError("args must be a string or an object, got an array");
  }
  refuseUnknownOptions(args, Object.keys(options));
  let result = "";
  for (const [name, kind] of Object.entries(options)) {
    const value = (args as Record<string, unknown>)[name];
    if (value != null) result += optionText(name, kind, value);
  }
  return result;
}
