import { readFileSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { describe, expect, test } from "vitest";

// Drift guard for the hand-written types of the two JSON formats: the network
// format that Infomap reads (src/network.ts) and the result it writes
// (src/index.ts). The types are maintained by hand, because the if/then rules of
// the schemas don't survive automatic codegen as clean types. These tests fail if
// a field is added, dropped, made optional or given another type on one side only.

const here = path.dirname(fileURLToPath(import.meta.url));
const read = (file: string) => readFileSync(path.join(here, file), "utf8");
const readSchema = (name: string): Schema =>
  JSON.parse(read(`../../../../test/schemas/json/${name}.schema.json`));

type Schema = {
  $ref?: string;
  $defs?: Record<string, Schema>;
  type?: string;
  const?: unknown;
  enum?: unknown[];
  items?: Schema;
  required?: string[];
  properties?: Record<string, Schema | boolean>;
  additionalProperties?: Schema | boolean;
};

/** Field name to its type, with "?" after the name of an optional field. */
type Fields = Record<string, string>;

const squeeze = (text: string) => text.replace(/\s+/g, " ").trim();

/** The text between the braces that open at or after `start`. */
function block(source: string, start: number) {
  const open = source.indexOf("{", start);
  let depth = 0;
  for (let i = open; i < source.length; i++) {
    if (source[i] === "{") depth++;
    if (source[i] === "}" && --depth === 0) return source.slice(open + 1, i);
  }
  throw new Error("unbalanced braces");
}

function tsFields(source: string, name: string): Fields {
  const code = source
    .replace(/\/\*[\s\S]*?\*\//g, "")
    .replace(/^\s*\/\/.*$/gm, "");
  const start = code.search(
    new RegExp(`export (interface ${name}|type ${name} =) \\{`),
  );
  if (start < 0) throw new Error(`${name} not found`);

  const fields: Fields = {};
  let depth = 0;
  let field = "";
  for (const char of block(code, start)) {
    if (char === "{") depth++;
    if (char === "}") depth--;
    if (char !== ";" || depth > 0) {
      field += char;
      continue;
    }
    const match = squeeze(field).match(/^(\w+\??): (.*)$/);
    if (!match) throw new Error(`cannot read the field "${field}" of ${name}`);
    fields[match[1]] = match[2];
    field = "";
  }
  return fields;
}

/** The TypeScript type a schema describes, with `names` for the types of $defs. */
function tsType(
  root: Schema,
  schema: Schema,
  names: Record<string, string>,
): string {
  if (schema.$ref) {
    const name = schema.$ref.replace("#/$defs/", "");
    return names[name] ?? tsType(root, root.$defs?.[name] as Schema, names);
  }
  if (schema.const !== undefined) return JSON.stringify(schema.const);
  if (schema.enum) return schema.enum.map((v) => JSON.stringify(v)).join(" | ");
  switch (schema.type) {
    case "integer":
    case "number":
      return "number";
    case "string":
    case "boolean":
      return schema.type;
    case "array":
      return `${tsType(root, schema.items as Schema, names)}[]`;
    case "object": {
      if (typeof schema.additionalProperties === "object") {
        const value = tsType(root, schema.additionalProperties, names);
        return `Record<string, ${value}>`;
      }
      const fields = Object.entries(schemaFields(root, schema, names));
      return `{ ${fields.map(([key, type]) => `${key}: ${type}; `).join("")}}`;
    }
  }
  throw new Error(`no TypeScript type for ${JSON.stringify(schema)}`);
}

/** The fields of an object schema. A property set to false is not allowed. */
function schemaFields(
  root: Schema,
  schema: Schema,
  names: Record<string, string> = {},
): Fields {
  const fields: Fields = {};
  for (const [key, property] of Object.entries(schema.properties ?? {})) {
    if (typeof property === "boolean") continue;
    const optional = schema.required?.includes(key) ? "" : "?";
    fields[`${key}${optional}`] = tsType(root, property, names);
  }
  return fields;
}

describe("infomap-network authoring types stay in sync with the schema", () => {
  const schema = readSchema("infomap-network");
  const source = read("../../src/network.ts");
  const defs = schema.$defs as Record<string, Schema>;
  const names = {
    node: "InfomapNetworkJsonNode",
    state: "InfomapNetworkJsonState",
    standardEdge: "InfomapNetworkJsonEdge",
  };

  test("root object", () => {
    // What an edge holds depends on the type of the network, so the schema gives
    // the items of `edges` in its conditions.
    const properties = {
      ...schema.properties,
      edges: { type: "array", items: { $ref: "#/$defs/standardEdge" } },
    };
    const expected = schemaFields(schema, { ...schema, properties }, names);
    const type = source.match(/InfomapNetworkJsonType =\s*\|?([^;]*);/)?.[1];

    const actual = tsFields(source, "InfomapNetworkJson");
    expect(actual["type?"]).toBe("InfomapNetworkJsonType");
    expect({ ...actual, "type?": squeeze(type ?? "") }).toEqual(expected);
  });

  test("node", () => {
    expect(tsFields(source, "InfomapNetworkJsonNode")).toEqual(
      schemaFields(schema, defs.node),
    );
  });

  test("state", () => {
    expect(tsFields(source, "InfomapNetworkJsonState")).toEqual(
      schemaFields(schema, defs.state),
    );
  });

  test("edge (a standard edge, with the layers of a multilayer edge)", () => {
    const { layers } = schemaFields(schema, defs.multilayerEdge);
    expect(tsFields(source, "InfomapNetworkJsonEdge")).toEqual({
      ...schemaFields(schema, defs.standardEdge),
      "layers?": layers,
    });
  });
});

describe("result types stay in sync with the schema", () => {
  const schema = readSchema("partition-output");
  const source = read("../../src/index.ts");
  const defs = schema.$defs as Record<string, Schema>;

  /** One of the kinds of node in the schema: the base, limited to its own fields. */
  const nodeFields = (kind: string): Fields => {
    const [, own] = (defs[kind] as { allOf: Schema[] }).allOf;
    const base = defs.baseNode;
    return schemaFields(schema, {
      required: [...(base.required ?? []), ...(own.required ?? [])],
      properties: Object.fromEntries(
        Object.keys(own.properties ?? {}).map((key) => [
          key,
          base.properties?.[key] as Schema,
        ]),
      ),
    });
  };

  test("header", () => {
    const { nodes, modules, ...properties } = schema.properties ?? {};
    const identity = properties.input as Schema;
    expect(properties.clusterData).toEqual(identity);
    expect(properties.metaData).toEqual(identity);
    expect(tsFields(source, "InputIdentity")).toEqual(
      schemaFields(schema, identity),
    );

    const reference = { $ref: "#/$defs/identity" };
    Object.assign(properties, {
      input: reference,
      clusterData: reference,
      metaData: reference,
    });
    expect(tsFields(source, "Header")).toEqual(
      schemaFields(
        schema,
        { ...schema, properties },
        { identity: "InputIdentity" },
      ),
    );
  });

  test("node", () => {
    const { modules, ...fields } = nodeFields("physicalNode");
    // The physical nodes of a higher-order network are the same without modules.
    expect(fields).toEqual({
      ...nodeFields("higherOrderPhysicalNode"),
      "metadata?": fields["metadata?"],
    });
    expect(tsFields(source, "OutputNode")).toEqual({
      ...fields,
      "modules?": modules,
    });
  });

  test("state node", () => {
    expect(tsFields(source, "OutputStateNode")).toEqual(
      nodeFields("stateNode"),
    );
  });

  test("module", () => {
    expect(tsFields(source, "Module")).toEqual(
      schemaFields(schema, defs.module),
    );
  });
});
