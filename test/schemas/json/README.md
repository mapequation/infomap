# JSON test schemas

These schemas validate JSON contracts produced by the C++ runtime and CLI, plus
the internal C++/JS output-format metadata.

Benchmark reports are intentionally excluded because they are Python CI
artifacts, not C++ output contracts.

## Input contracts

`infomap-network.schema.json` is the normative schema for the
`infomap-network` v1.0 **input** format (RFC #645). Unlike the output
schemas, it constrains data the parser reads. This makes it authoritative for
the SAX parser's accept/reject set. The fixtures in
`test/fixtures/networks/json/` (valid) and
`test/fixtures/networks/json/invalid/` (rejected) and the values tried in
`test/python/test_network_json_schema.py` prove parity. The TypeScript types in
`interfaces/js/src` are compared with this schema and with
`partition-output.schema.json` in
`interfaces/js/test/unit/network-json-schema-parity.test.ts`. All weights
must be non-negative. An edge of weight 0 is left out by the core, which is not an
error.
