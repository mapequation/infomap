// The engine reads its input as text. A value that is written into that text by
// plain string conversion can change on the way: true becomes a weight that is
// skipped, 1.5 an id that is cut to 1, and an empty string moves the next column
// into its place. These functions write a value the text can hold, and throw a
// TypeError that names the field for one it cannot.

import { quoteArgument } from "./split-arguments";

const maxId = 4294967295;
const numeral = /^[+-]?(\d+\.?\d*|\.\d+)(e[+-]?\d+)?$/i;

function shown(value: unknown): string {
  if (typeof value === "string") return JSON.stringify(value);
  if (typeof value === "bigint") return `${value}n`;
  if (typeof value === "object" && value !== null) {
    return Object.prototype.toString.call(value);
  }
  return String(value);
}

/** The number a value stands for, or NaN when it stands for none. */
function toNumber(value: unknown): number {
  if (typeof value === "number") return value;
  if (typeof value === "string") {
    const text = value.trim();
    return numeral.test(text) ? Number(text) : Number.NaN;
  }
  if (typeof value === "bigint") {
    // A bigint that no number holds would arrive rounded.
    const number = Number(value);
    return Number.isFinite(number) && BigInt(number) === value
      ? number
      : Number.NaN;
  }
  return Number.NaN;
}

export function idText(value: unknown, where: string): string {
  const number = toNumber(value);
  if (!Number.isInteger(number) || number < 0 || number > maxId) {
    throw new TypeError(
      `${where} must be a non-negative integer no greater than ${maxId}, got ${shown(value)}`,
    );
  }
  return String(number);
}

export function weightText(value: unknown, where: string): string {
  const number = toNumber(value);
  if (!Number.isFinite(number) || number < 0) {
    throw new TypeError(
      `${where} must be a finite non-negative number, got ${shown(value)}`,
    );
  }
  return String(number);
}

export function numberText(value: unknown, where: string): string {
  const number = toNumber(value);
  if (!Number.isFinite(number)) {
    throw new TypeError(
      `${where} must be a finite number, got ${shown(value)}`,
    );
  }
  return String(number);
}

export function integerText(value: unknown, where: string): string {
  // Both hold integers that a number would round, such as a 64-bit seed.
  if (typeof value === "bigint") return String(value);
  if (typeof value === "string" && /^[+-]?\d+$/.test(value.trim())) {
    return value.trim();
  }
  const number = toNumber(value);
  if (!Number.isSafeInteger(number)) {
    throw new TypeError(`${where} must be an integer, got ${shown(value)}`);
  }
  return String(number);
}

/** A short flag given up to three times, such as -vv. */
export function repeatedFlag(
  letter: string,
  value: unknown,
  where: string,
): string {
  const count = typeof value === "boolean" ? Number(value) : toNumber(value);
  if (!Number.isInteger(count) || count < 0 || count > 3) {
    throw new TypeError(
      `${where} must be an integer from 0 to 3, got ${shown(value)}`,
    );
  }
  return count > 0 ? ` -${letter.repeat(count)}` : "";
}

export function flagValue(value: unknown, where: string): boolean {
  if (value == null) return false;
  if (typeof value !== "boolean") {
    throw new TypeError(`${where} must be true or false, got ${shown(value)}`);
  }
  return value;
}

/** A name in the double quotes that the network and tree files put around it. */
export function nameText(value: unknown, where: string): string {
  if (
    typeof value !== "string" &&
    typeof value !== "number" &&
    typeof value !== "bigint"
  ) {
    throw new TypeError(`${where} must be a string, got ${shown(value)}`);
  }
  const text = String(value);
  if (/[\r\n]/.test(text)) {
    throw new TypeError(
      `${where} cannot hold a line break, got ${shown(value)}`,
    );
  }
  return `"${text}"`;
}

/** A text option, quoted so that the engine reads it back as one value. */
export function textArgument(value: unknown, where: string): string {
  if (typeof value !== "string" && typeof value !== "number") {
    throw new TypeError(`${where} must be a string, got ${shown(value)}`);
  }
  return quoteArgument(String(value));
}

/** A list option, given as one text or as an array of its items. */
export function listArgument(value: unknown, where: string): string {
  if (!Array.isArray(value)) return textArgument(value, where);
  for (const item of value) {
    if (typeof item !== "string") {
      throw new TypeError(
        `${where} must hold strings only, got ${shown(item)}`,
      );
    }
  }
  return quoteArgument(value.join(","));
}

/**
 * Refuses an option that does not exist, which would otherwise be left out of the
 * run without a word. One that is null or undefined is not given.
 */
export function refuseUnknownOptions(
  options: object,
  names: readonly string[],
): void {
  const plain = (name: string) => name.replace(/[-_]/g, "").toLowerCase();
  const unknown = Object.entries(options)
    .filter(([name, value]) => value != null && !names.includes(name))
    .map(([name]) => {
      const meant = names.find((known) => plain(known) === plain(name));
      return meant ? `${name} (did you mean ${meant}?)` : name;
    });
  if (unknown.length > 0) {
    throw new TypeError(`args got unknown option(s): ${unknown.join(", ")}`);
  }
}
