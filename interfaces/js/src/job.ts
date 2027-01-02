import { hasOption, optionValue } from "./engine-options";
import fileToString, { type FileTypes } from "./filetypes";
import {
  type InitialPartition,
  withInitialPartition,
} from "./initial-partition";
import { resultFormats } from "./result";

/**
 * One run of the engine on its in-memory filesystem. The worker and the Node
 * run() write the files, run argv and read the outputs.
 */
export interface Job {
  argv: string[];
  /** The text of each input file, by path. */
  files: { [path: string]: string };
  /** The file the engine writes for each key of the result, if it is asked for. */
  outputs: { key: string; path: string; json: boolean }[];
  /** The error when there is no output, unless the run was told to write none. */
  missingOutput?: string;
}

export interface JobInput {
  network: string;
  filename?: string;
  argv: readonly string[];
  /** Wins over --out-name in argv. */
  outName?: string;
  files?: { [filename: string]: string | FileTypes };
  initialPartition?: InitialPartition;
}

// The outputs have a directory of their own, and so does the network. Next to each
// other, or to the caller's files, an input could be read back as output (#903).
const outputDir = "/work";
const inputDir = `${outputDir}/input`;

// Resolve a virtual path against the working directory "/", folding "." and "..".
function resolveVirtualPath(name: string) {
  const parts: string[] = [];
  for (const part of name.split("/")) {
    if (part === "..") {
      parts.pop();
    } else if (part && part !== ".") {
      parts.push(part);
    }
  }
  return `/${parts.join("/")}`;
}

export function prepareJob({
  network,
  filename,
  argv,
  outName,
  files,
  initialPartition,
}: JobInput): Job {
  // A path such as "data/network.net" names the input by its last part, as the
  // engine names the outputs, since its directory is not in the virtual filesystem.
  filename = filename || "network.net";
  const inputName = filename.slice(filename.lastIndexOf("/") + 1);
  const dot = inputName.lastIndexOf(".");
  const inputPath = `${inputDir}/${inputName}`;
  const input = withInitialPartition(initialPartition, [...argv], files ?? {});
  if (outName) input.argv.push("--out-name", outName);

  const texts: Job["files"] = { [inputPath]: network };
  for (const [name, file] of Object.entries(input.files)) {
    if (`${resolveVirtualPath(name)}/`.startsWith(`${outputDir}/`)) {
      throw new Error(
        `files["${name}"] is inside the reserved ${outputDir} directory`,
      );
    }
    texts[name] = typeof file === "string" ? file : fileToString(file);
  }

  // The results are read back under the basename the engine writes.
  const base =
    optionValue(input.argv, "--out-name") ||
    (dot > 0 ? inputName.slice(0, dot) : inputName);

  return {
    argv: [inputPath, outputDir, ...input.argv],
    files: texts,
    outputs: resultFormats.map(({ key, suffix, extension }) => ({
      key,
      path: `${outputDir}/${base}${suffix}.${extension}`,
      json: extension === "json",
    })),
    missingOutput: hasOption(input.argv, "--no-file-output")
      ? undefined
      : `Infomap finished but none of its output files were found under "${base}". ` +
        "This usually means --out-name and the name the results are read back under " +
        "disagree. Pass --no-file-output if no output files are wanted.",
  };
}
