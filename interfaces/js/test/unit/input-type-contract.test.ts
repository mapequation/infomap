// One value, many types: every way in writes the same number, or refuses.
//
// A link is three numbers, but plain JavaScript can put anything in each of
// them, and the types in the package are checked at compile time only. Each way
// in writes the value into the text the engine reads, so each pairing of a value
// and a way in is a place where it can change on the way.
//
// The contract has two parts, and no pairing is exempt:
//
// - a value that the text can hold is written unchanged, or the call throws;
// - a value that it cannot hold (a fractional id, true as a weight) throws.
//
// Writing it as some other value and carrying on is the failure. The text is
// read back here by its columns, strictly, so a value that moves a column or
// adds a line shows as well.
import { describe, expect, test } from "vitest";
import argumentsToString from "../../src/arguments";
import fileToString from "../../src/filetypes";
import { initialPartitionToClu } from "../../src/initial-partition";
import networkToString from "../../src/network";

type Kind = "id" | "weight" | "integer" | "number";

const none = Symbol("no value of this kind");
type Meaning = number | typeof none;

// What each value stands for as an id and as a weight. An integer option takes
// what an id takes, and a number option what a weight takes, except that both
// may be negative: the engine checks the range of each option by itself.
const values: [label: string, value: unknown, id: Meaning, weight: Meaning][] =
  [
    ["2", 2, 2, 2],
    ["0", 0, 0, 0],
    ["-0", -0, 0, 0],
    ["2.0 as text", "2.0", 2, 2],
    ['"2"', "2", 2, 2],
    ['" 2 "', " 2 ", 2, 2],
    ['"007"', "007", 7, 7],
    ['"2e0"', "2e0", 2, 2],
    ["2n", 2n, 2, 2],
    ["the largest id", 4294967295, 4294967295, 4294967295],
    ["one above the largest id", 4294967296, none, 4294967296],
    ["2 ** 53 + 1 as bigint", 9007199254740993n, none, none],
    ["2.5", 2.5, none, 2.5],
    ['"2.5"', "2.5", none, 2.5],
    ["0.1", 0.1, none, 0.1],
    ["1e-7", 1e-7, none, 1e-7],
    ["5e-324", 5e-324, none, 5e-324],
    ["1e21", 1e21, none, 1e21],
    ["1.7976931348623157e308", Number.MAX_VALUE, none, Number.MAX_VALUE],
    ["-1", -1, none, none],
    ['"-1"', "-1", none, none],
    ["-0.5", -0.5, none, none],
    ["NaN", Number.NaN, none, none],
    ["Infinity", Number.POSITIVE_INFINITY, none, none],
    ["true", true, none, none],
    ["false", false, none, none],
    ['""', "", none, none],
    ['" "', " ", none, none],
    ['"2 3"', "2 3", none, none],
    ['"2\\n3 4"', "2\n3 4", none, none],
    ['"2,5"', "2,5", none, none],
    ['"0x10"', "0x10", none, none],
    ['"2 --directed"', "2 --directed", none, none],
    ['"abc"', "abc", none, none],
    ["[2]", [2], none, none],
    ["[2, 3]", [2, 3], none, none],
    ["{}", {}, none, none],
    ["Date", new Date(2), none, none],
    ["Number object", Object(2), none, none],
    ["valueOf object", { valueOf: () => 2, toString: () => "2" }, none, none],
    ["Symbol", Symbol("2"), none, none],
    ["function", () => 2, none, none],
  ];

// Left out: no value at all. A weight may be missing, an id may not.
const absent: [label: string, value: unknown][] = [
  ["undefined", undefined],
  ["null", null],
];

// These arrive wherever their kind is taken: a contract that is kept by
// refusing everything would not be one.
const plain = new Set(["2", "0", '"2"', "2n"]);

type Way = {
  name: string;
  kind: Kind;
  /** A field that may be left out. */
  optional?: boolean;
  write: (value: never) => string;
  /** The whole text, with the value's place given by a group. */
  text: RegExp;
};

const digits = String.raw`(\d+)`;
const numeral = String.raw`([+-]?[\d.]+(?:e[+-]?\d+)?)`;

function exactly(lines: string[]): RegExp {
  return new RegExp(`^${lines.map((line) => `${line}\n`).join("")}$`);
}

const links = [{ source: 5, target: 6 }];

const networkWays: Way[] = [
  {
    name: "links[].source",
    kind: "id",
    write: (source) => networkToString({ links: [{ source, target: 8 }] }),
    text: exactly([String.raw`\*Links`, `${digits} 8`]),
  },
  {
    name: "links[].source before a weight",
    kind: "id",
    write: (source) =>
      networkToString({ links: [{ source, target: 8, weight: 9 }] }),
    text: exactly([String.raw`\*Links`, `${digits} 8 9`]),
  },
  {
    name: "links[].target",
    kind: "id",
    write: (target) => networkToString({ links: [{ source: 8, target }] }),
    text: exactly([String.raw`\*Links`, `8 ${digits}`]),
  },
  {
    name: "links[].weight",
    kind: "weight",
    optional: true,
    write: (weight) =>
      networkToString({ links: [{ source: 8, target: 9, weight }] }),
    text: exactly([String.raw`\*Links`, `8 9 ${numeral}`]),
  },
  {
    name: "nodes[].id",
    kind: "id",
    write: (id) => networkToString({ nodes: [{ id, name: "a" }], links }),
    text: exactly([
      String.raw`\*Vertices`,
      `${digits} "a"`,
      String.raw`\*Links`,
      "5 6",
    ]),
  },
  {
    name: "nodes[].id without a name",
    kind: "id",
    write: (id) => networkToString({ nodes: [{ id }], links }),
    text: exactly([
      String.raw`\*Vertices`,
      String.raw`(\d+) "\1"`,
      String.raw`\*Links`,
      "5 6",
    ]),
  },
  {
    name: "nodes[].weight",
    kind: "weight",
    optional: true,
    write: (weight) =>
      networkToString({ nodes: [{ id: 5, name: "a", weight }], links }),
    text: exactly([
      String.raw`\*Vertices`,
      `5 "a" ${numeral}`,
      String.raw`\*Links`,
      "5 6",
    ]),
  },
  {
    name: "states[].stateId",
    kind: "id",
    write: (stateId) =>
      networkToString({
        nodes: [],
        states: [{ stateId, id: 8, name: "a" }],
        links,
      }),
    text: exactly([
      String.raw`\*States`,
      `${digits} 8 "a"`,
      String.raw`\*Links`,
      "5 6",
    ]),
  },
  {
    name: "states[].id",
    kind: "id",
    write: (id) =>
      networkToString({ nodes: [], states: [{ stateId: 8, id }], links }),
    text: exactly([
      String.raw`\*States`,
      `8 ${digits}`,
      String.raw`\*Links`,
      "5 6",
    ]),
  },
  {
    name: "bipartiteStartId",
    kind: "id",
    write: (bipartiteStartId) => networkToString({ bipartiteStartId, links }),
    text: exactly([String.raw`\*Bipartite ${digits}`, "5 6"]),
  },
  {
    name: "bipartiteStartId with states",
    kind: "id",
    write: (bipartiteStartId) =>
      networkToString({
        bipartiteStartId,
        nodes: [],
        states: [{ stateId: 1, id: 2 }],
        links,
      }),
    text: exactly([
      String.raw`\*States`,
      "1 2",
      String.raw`\*Bipartite ${digits}`,
      "5 6",
    ]),
  },
  ...(["sourceLayer", "source", "targetLayer", "target"] as const).map(
    (field, column): Way => ({
      name: `multilayer links[].${field}`,
      kind: "id",
      write: (value) =>
        networkToString({
          links: [
            {
              sourceLayer: 11,
              source: 12,
              targetLayer: 13,
              target: 14,
              [field]: value,
            },
          ],
        }),
      text: exactly([
        String.raw`\*Multilayer`,
        [11, 12, 13, 14]
          .map((id, i) => (i === column ? digits : String(id)))
          .join(" "),
      ]),
    }),
  ),
  {
    name: "multilayer links[].weight",
    kind: "weight",
    optional: true,
    write: (weight) =>
      networkToString({
        links: [
          { sourceLayer: 1, source: 2, targetLayer: 3, target: 4, weight },
        ],
      }),
    text: exactly([String.raw`\*Multilayer`, `1 2 3 4 ${numeral}`]),
  },
  ...(["layerId", "source", "target"] as const).map(
    (field, column): Way => ({
      name: `intra[].${field}`,
      kind: "id",
      write: (value) =>
        networkToString({
          intra: [{ layerId: 11, source: 12, target: 13, [field]: value }],
        }),
      text: exactly([
        String.raw`\*Intra`,
        [11, 12, 13]
          .map((id, i) => (i === column ? digits : String(id)))
          .join(" "),
      ]),
    }),
  ),
  {
    name: "intra[].weight",
    kind: "weight",
    optional: true,
    write: (weight) =>
      networkToString({
        intra: [{ layerId: 1, source: 2, target: 3, weight }],
      }),
    text: exactly([String.raw`\*Intra`, `1 2 3 ${numeral}`]),
  },
  ...(["sourceLayer", "id", "targetLayer"] as const).map(
    (field, column): Way => ({
      name: `inter[].${field}`,
      kind: "id",
      write: (value) =>
        networkToString({
          intra: [],
          inter: [{ sourceLayer: 11, id: 12, targetLayer: 13, [field]: value }],
        }),
      text: exactly([
        String.raw`\*Inter`,
        [11, 12, 13]
          .map((id, i) => (i === column ? digits : String(id)))
          .join(" "),
      ]),
    }),
  ),
  {
    name: "inter[].weight",
    kind: "weight",
    optional: true,
    write: (weight) =>
      networkToString({
        intra: [],
        inter: [{ sourceLayer: 1, id: 2, targetLayer: 3, weight }],
      }),
    text: exactly([String.raw`\*Inter`, `1 2 3 ${numeral}`]),
  },
];

const fileWays: Way[] = [
  {
    name: "clu id",
    kind: "id",
    write: (id) => fileToString([{ id, moduleId: 8 }]),
    text: exactly([`${digits} 8`]),
  },
  {
    name: "clu moduleId",
    kind: "id",
    write: (moduleId) => fileToString([{ id: 8, moduleId }]),
    text: exactly([`8 ${digits}`]),
  },
  {
    name: "clu flow",
    kind: "weight",
    optional: true,
    write: (flow) => fileToString([{ id: 8, moduleId: 9, flow }]),
    text: exactly([`8 9 ${numeral}`]),
  },
  {
    name: "clu stateId",
    kind: "id",
    optional: true,
    write: (stateId) =>
      fileToString([{ stateId, id: 8, moduleId: 9, flow: 0.5 } as never]),
    text: exactly([`${digits} 9 0.5 8`]),
  },
  {
    name: "clu layerId",
    kind: "id",
    optional: true,
    write: (layerId) =>
      fileToString([{ stateId: 1, id: 8, moduleId: 9, layerId } as never]),
    text: exactly([`1 9 0 8 ${digits}`]),
  },
  {
    name: "meta id",
    kind: "id",
    write: (id) => fileToString([{ id, meta: 8 }]),
    text: exactly([`${digits} 8`]),
  },
  {
    name: "meta meta",
    kind: "id",
    write: (meta) => fileToString([{ id: 8, meta }]),
    text: exactly([`8 ${digits}`]),
  },
  {
    name: "tree path",
    kind: "id",
    write: (step) => fileToString([{ path: [3, step], id: 8, name: "a" }]),
    text: exactly([`3:${digits} 0 "a" 8`]),
  },
  {
    name: "tree flow",
    kind: "weight",
    optional: true,
    write: (flow) => fileToString([{ path: [1], id: 8, name: "a", flow }]),
    text: exactly([`1 ${numeral} "a" 8`]),
  },
  {
    name: "tree id",
    kind: "id",
    write: (id) => fileToString([{ path: [1], id, name: "a" }]),
    text: exactly([`1 0 "a" ${digits}`]),
  },
  {
    name: "tree stateId",
    kind: "id",
    optional: true,
    write: (stateId) =>
      fileToString([{ path: [1], id: 8, name: "a", stateId }]),
    text: exactly([`1 0 "a" ${digits} 8`]),
  },
  {
    name: "tree layerId",
    kind: "id",
    optional: true,
    write: (layerId) =>
      fileToString([{ path: [1], id: 8, name: "a", stateId: 7, layerId }]),
    text: exactly([`1 0 "a" 7 8 ${digits}`]),
  },
];

const partitionWays: Way[] = [
  {
    name: "initialPartition Map key",
    kind: "id",
    write: (id) => initialPartitionToClu(new Map([[id, 8]])),
    text: exactly([`${digits} 8`]),
  },
  {
    name: "initialPartition Map value",
    kind: "id",
    write: (moduleId) => initialPartitionToClu(new Map([[8, moduleId]])),
    text: exactly([`8 ${digits}`]),
  },
  {
    name: "initialPartition object value",
    kind: "id",
    write: (moduleId) => initialPartitionToClu({ 8: moduleId }),
    text: exactly([`8 ${digits}`]),
  },
  {
    name: "initialPartition row id",
    kind: "id",
    write: (id) => initialPartitionToClu([{ id, moduleId: 8 }]),
    text: exactly([`${digits} 8`]),
  },
  {
    name: "initialPartition row moduleId",
    kind: "id",
    write: (moduleId) => initialPartitionToClu([{ id: 8, moduleId }]),
    text: exactly([`8 ${digits}`]),
  },
  {
    name: "initialPartition row layerId",
    kind: "id",
    optional: true,
    write: (layerId) =>
      initialPartitionToClu([{ id: 8, moduleId: 9, layerId }]),
    text: exactly([`0 9 0 8 ${digits}`]),
  },
];

const argumentWays: Way[] = [
  {
    name: "args.seed",
    kind: "integer",
    optional: true,
    write: (seed) => argumentsToString({ seed }),
    text: /^ --seed (-?\d+)$/,
  },
  {
    name: "args.cluLevel",
    kind: "integer",
    optional: true,
    write: (cluLevel) => argumentsToString({ cluLevel }),
    text: /^ --clu-level (-?\d+)$/,
  },
  {
    name: "args.markovTime",
    kind: "number",
    optional: true,
    write: (markovTime) => argumentsToString({ markovTime }),
    text: new RegExp(`^ --markov-time ${numeral}$`),
  },
  {
    name: "args.teleportationProbability",
    kind: "number",
    optional: true,
    write: (teleportationProbability) =>
      argumentsToString({ teleportationProbability }),
    text: new RegExp(`^ --teleportation-probability ${numeral}$`),
  },
];

/** What a value stands for in a place of the given kind. */
function meaningIn(kind: Kind, value: unknown, id: Meaning, weight: Meaning) {
  if (kind === "id") return id;
  if (kind === "weight") return weight;
  const signed =
    typeof value === "number" && Number.isFinite(value)
      ? value
      : value === "-1"
        ? -1
        : weight;
  if (kind === "number") return signed;
  // An integer option takes integers that a number holds exactly, and a bigint
  // or a text of digits as it is.
  return typeof signed === "number" && Number.isSafeInteger(signed)
    ? signed
    : none;
}

/** The written text, or undefined when the call throws. */
function written(way: Way, value: unknown): string | undefined {
  try {
    return way.write(value as never);
  } catch (error) {
    // The refusal says which field and which value. An error from a failed
    // conversion somewhere inside says neither.
    expect(error).toBeInstanceOf(TypeError);
    expect((error as Error).message).toMatch(/ must | give /);
    return undefined;
  }
}

const ways = [...networkWays, ...fileWays, ...partitionWays, ...argumentWays];

describe.each(ways)("$name", (way) => {
  test.each(values)(
    "takes %s unchanged or throws",
    (label, value, id, weight) => {
      const meaning = meaningIn(way.kind, value, id, weight);
      const text = written(way, value);

      if (text === undefined) {
        expect(plain.has(label), `${label} is refused`).toBe(false);
        return;
      }

      const match = way.text.exec(text);
      expect(match, `wrote ${JSON.stringify(text)}`).not.toBeNull();
      if (way.kind === "integer" && typeof value === "bigint") {
        expect(match?.[1]).toBe(String(value));
        return;
      }
      // + 0 because -0 is written as 0.
      expect(Number(match?.[1])).toBe(
        meaning === none ? "a refusal" : meaning + 0,
      );
    },
  );

  test.each(absent)("%s is left out or throws", (_label, value) => {
    const text = written(way, value);
    if (way.optional) {
      expect(text).toBeDefined();
      expect(text).not.toMatch(/undefined|null|NaN/);
    } else {
      expect(text).toBeUndefined();
    }
  });
});

// The type of a whole row or object, instead of one value in it. Each of these
// was once written as another network, file or command line.

describe("networkToString refuses parts it would leave out", () => {
  const layered = { sourceLayer: 1, source: 1, targetLayer: 2, target: 2 };
  const link = { source: 1, target: 2 };

  test.each<[string, unknown]>([
    ["layers on a later link only", { links: [link, layered] }],
    ["layers on the first link only", { links: [layered, link] }],
    ["one of the two layers", { links: [{ ...link, sourceLayer: 1 }] }],
    ["layers on links in a Set", { links: new Set([layered]) }],
    ["states on a multilayer network", { states: [{}], links: [layered] }],
    ["bipartite multilayer links", { bipartiteStartId: 2, links: [layered] }],
    ["links beside intra", { intra: [], links: [link] }],
    ["inter without intra", { links: [link], inter: [layered] }],
    ["the infomap-network format as an object", { edges: [link] }],
    ["nodes only", { nodes: [{ id: 1 }] }],
    ["an array of links", [link]],
    ["links as pairs", { links: [[1, 2]] }],
  ])("%s", (_name, network) => {
    expect(() => networkToString(network as never)).toThrow(TypeError);
  });

  test("links in a Set without layers are written", () => {
    expect(networkToString({ links: new Set([link]) } as never)).toBe(
      "*Links\n1 2\n",
    );
  });

  test("a network without links is written as an empty one", () => {
    expect(networkToString({ links: [] })).toBe("");
  });
});

describe("fileToString refuses rows it would misread", () => {
  test.each<[string, unknown]>([
    ["rows of no known kind", [{ id: 1, module: 1 }]],
    ["rows of numbers", [1, 2]],
    [
      "meta in a clu",
      [
        { id: 1, moduleId: 1 },
        { id: 2, meta: 1 },
      ],
    ],
    [
      "moduleId in a meta file",
      [
        { id: 1, meta: 1 },
        { id: 2, moduleId: 1 },
      ],
    ],
    ["a clu layer without a state", [{ id: 1, moduleId: 1, layerId: 1 }]],
    ["a tree layer without a state", [{ id: 1, path: [1], layerId: 1 }]],
    ["an empty path", [{ id: 1, path: [] }]],
    ["a path as text", [{ id: 1, path: "1:1" }]],
  ])("%s", (_name, file) => {
    expect(() => fileToString(file as never)).toThrow(TypeError);
  });

  test("flow is left out of a meta file, which has no column for it", () => {
    expect(fileToString([{ id: 1, meta: 2, flow: 3 }])).toBe("1 2\n");
  });
});

describe("names", () => {
  const write = (name: unknown) =>
    networkToString({ nodes: [{ id: 1, name: name as string }], links: [] });

  test.each<[string, unknown, string]>([
    ["a quote", 'a"b', 'a"b'],
    ["a blank", " a b ", " a b "],
    ["nothing", "", ""],
    ["a hash", "#1", "#1"],
    ["a number", 5, "5"],
  ])("%s is kept", (_label, name, text) => {
    expect(write(name)).toBe(`*Vertices\n1 "${text}"\n`);
  });

  test.each<[string, unknown]>([
    ["a line break", 'a"\n2 "b'],
    ["a carriage return", "a\rb"],
    ["an object", {}],
    ["true", true],
  ])("%s is refused", (_label, name) => {
    expect(() => write(name)).toThrow(TypeError);
    expect(() =>
      fileToString([{ id: 1, path: [1], name: name as string }]),
    ).toThrow(TypeError);
  });
});

describe("initialPartition refuses what holds no ids", () => {
  test.each<[string, unknown]>([
    ["an empty key", { "": 1 }],
    ["a hexadecimal key", { "0x10": 1 }],
    ["a Set", new Set([[1, 1]])],
    ["a generator", new Map([[1, 1]]).entries()],
    ["a string", "1 1"],
    ["an array of modules", [1, 1, 2]],
  ])("%s", (_name, partition) => {
    expect(() => initialPartitionToClu(partition as never)).toThrow(TypeError);
  });

  test("a typed array gives modules by index, like an object", () => {
    expect(initialPartitionToClu(Uint32Array.of(1, 1, 2) as never)).toBe(
      "0 1\n1 1\n2 2\n",
    );
  });
});

describe("argumentsToString refuses options of another type", () => {
  test.each<[string, unknown]>([
    ["a flag as text", { directed: "false" }],
    ["a flag as a number", { twoLevel: 0 }],
    ["help as text", { help: "false" }],
    ["a text option as true", { outName: true }],
    ["a text option as an array", { outName: ["a"] }],
    ["a list with an empty place", { output: ["tree", undefined] }],
    ["a fractional count", { verbose: 2.5 }],
    ["a count as other text", { fastHierarchicalSolution: "many" }],
    ["an array of arguments", ["--two-level"]],
    ["a seed that a number rounds", { seed: 2 ** 60 }],
  ])("%s", (_name, args) => {
    expect(() => argumentsToString(args as never)).toThrow(TypeError);
  });

  test("a seed of 64 bits is written in full as a bigint", () => {
    expect(argumentsToString({ seed: (2n ** 60n) as never })).toBe(
      " --seed 1152921504606846976",
    );
  });

  test("counts and flags are written as before", () => {
    expect(
      argumentsToString({ verbose: 2, directed: false, twoLevel: true }),
    ).toBe(" -vv --two-level");
    expect(argumentsToString({ help: "advanced" })).toBe(" -hh");
    expect(argumentsToString({ help: true })).toBe(" -h");
  });
});
