import { describe, expect, test } from "vitest";
import { quoteArgument, splitArguments } from "../../src/split-arguments";

// The same cases as the engine's own tests of its argument splitting, so that
// the two cannot drift apart unnoticed.
describe("splitArguments", () => {
  test.each([
    ["", []],
    ["  a\tb\n", ["a", "b"]],
    ['"my net.net" out', ["my net.net", "out"]],
    ['--out-name "a  b"', ["--out-name", "a  b"]],
    ['pre"mid dle"post', ["premid dlepost"]],
    ['"say ""hi"""', ['say "hi"']],
    ['"" x', ["", "x"]],
    ['C:\\dir\\ "C:\\my dir\\"', ["C:\\dir\\", "C:\\my dir\\"]],
    ["it's", ["it's"]],
  ])("%j", (args, parts) => {
    expect(splitArguments(args)).toEqual(parts);
  });

  test("an unclosed quote is an error", () => {
    expect(() => splitArguments('"open')).toThrow(
      "A double quote in the arguments is not closed.",
    );
  });
});

describe("quoteArgument", () => {
  test("leaves an argument without blanks or quotes as it is", () => {
    expect(quoteArgument("plain")).toBe("plain");
    expect(quoteArgument("C:\\dir\\file.net")).toBe("C:\\dir\\file.net");
  });

  test("quotes what needs it", () => {
    expect(quoteArgument("my net.net")).toBe('"my net.net"');
    expect(quoteArgument("")).toBe('""');
  });

  test("a quoted argument splits back into itself", () => {
    const args = [
      "my net.net",
      "",
      "a\tb",
      'say "hi"',
      '"',
      "C:\\my dir\\",
      "--flag",
      "x  y",
    ];
    expect(splitArguments(args.map(quoteArgument).join(" "))).toEqual(args);
  });
});
