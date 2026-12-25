// The engine's rule for its argument string, kept the same here: arguments are
// split at blanks outside double quotes, and "" inside quotes is one quote
// character. A backslash has no special meaning.

const blank = /\s/;

export function splitArguments(args: string): string[] {
  const result: string[] = [];
  let current = "";
  let inArgument = false;
  let inQuotes = false;
  for (let i = 0; i < args.length; ++i) {
    const c = args[i];
    if (inQuotes) {
      if (c !== '"') {
        current += c;
      } else if (args[i + 1] === '"') {
        current += '"';
        ++i;
      } else {
        inQuotes = false;
      }
    } else if (c === '"') {
      inQuotes = true;
      inArgument = true;
    } else if (blank.test(c)) {
      if (inArgument) result.push(current);
      current = "";
      inArgument = false;
    } else {
      current += c;
      inArgument = true;
    }
  }
  if (inQuotes) {
    throw new Error("A double quote in the arguments is not closed.");
  }
  if (inArgument) result.push(current);
  return result;
}

export function quoteArgument(arg: string): string {
  if (arg.length > 0 && !/[\s"]/.test(arg)) return arg;
  return `"${arg.replace(/"/g, '""')}"`;
}
