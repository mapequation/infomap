[![CI](https://github.com/mapequation/infomap/actions/workflows/ci.yml/badge.svg)](https://github.com/mapequation/infomap/actions/workflows/ci.yml)
[![Release](https://github.com/mapequation/infomap/actions/workflows/release.yml/badge.svg)](https://github.com/mapequation/infomap/actions/workflows/release.yml)

# @mapequation/infomap

[Infomap](https://www.mapequation.org/infomap/) finds communities in networks with
the [map equation](https://www.mapequation.org/publications.html#Rosvall-Axelsson-Bergstrom-2009-Map-equation).
This package has the C++ program compiled to WebAssembly.

| Import                        | For                                       |
| ----------------------------- | ----------------------------------------- |
| `@mapequation/infomap`        | browsers, in a web worker                 |
| `@mapequation/infomap/react`  | the same as a React hook                  |
| `@mapequation/infomap/node`   | Node.js                                   |
| `@mapequation/infomap/result` | metadata and file downloads from a result |

It also has the command line program, as `npx @mapequation/infomap`. For
[graphology](https://graphology.github.io) graphs, see
[`graphology-communities-infomap`](https://www.npmjs.com/package/graphology-communities-infomap).

## Install

```bash
npm install @mapequation/infomap
```

The package needs WebAssembly exception handling: Chrome or Edge 95, Firefox 100,
Safari 15.2, Node.js 17, or later.

## Use in the browser

```js
import Infomap from "@mapequation/infomap";

const network = `#source target [weight]
0 1
0 2
0 3
1 0
1 2
2 1
2 0
3 0
3 4
3 5
4 3
4 5
5 4
5 3`;

const infomap = new Infomap()
  .on("data", (data) => console.log(data))
  .on("error", (error) => console.warn(error))
  .on("finished", (data) => console.log(data));

infomap.run({
  network,
  args: {
    twoLevel: true,
  },
});
```

`args` is an object or a string of
[Infomap options](https://www.mapequation.org/infomap/#Parameters). The names in the
object are those of the options in camel case: `twoLevel` is `--two-level`.

A network, file or options object is checked before the run. An id must be a
non-negative integer, a weight a finite non-negative number, and a flag `true` or
`false`. Text that holds a number, such as `"2"`, is read as that number. Anything
else throws a `TypeError` that names the field, such as
`links[3].weight must be a finite non-negative number, got "2,5"`.

A value with a space is quoted for you in an object. In a string, quote it
yourself, as in `--out-name "my run"`, and write a double quote inside it as `""`.

### React

```js
import { useInfomap } from "@mapequation/infomap/react";

const { outputText, run, running } = useInfomap(
  { silent: true },
  {
    collectOutput: true,
    events: {
      finished: (result) => console.log(result),
      error: (message) => console.warn(message),
    },
  },
);

run({ network, args: { clu: true, tree: true } });
```

An option given to `run` replaces the one given to the hook, for that run.

The hook returns `infomap`, `run`, `runAsync`, `running`, `progress`, `output`,
`outputText`, `clearOutput` and `on`. The console output is collected only with
`collectOutput`.

`running` is set until the worker finishes, fails or is stopped with
`infomap.terminate(id)` or `infomap.terminateAll()`. Stopping a run rejects its
`runAsync` promise with `Error("Infomap run terminated")`. Workers that are running
are stopped when the component unmounts.

### Results

```js
import { getResultFiles, getResultMetadata } from "@mapequation/infomap/result";

const metadata = getResultMetadata(result);
const files = getResultFiles(result, "network");
```

### From a CDN

With jsDelivr, the class is `window.infomap.default`.

```html
<!doctype html>
<html>
  <head>
    <script src="https://cdn.jsdelivr.net/npm/@mapequation/infomap@latest/index.umd.js"></script>
  </head>
  <body>
    <script>
      const Infomap = window.infomap.default;
      const network = "#--- same network as above ---";

      const infomap = new Infomap()
        .on("data", (data) => console.log(data))
        .on("error", (error) => console.warn(error))
        .on("finished", (data) => console.log(data));

      infomap.run({
        network,
        args: {
          twoLevel: true,
        },
      });
    </script>
  </body>
</html>
```

## Use in Node.js

```js
import { run } from "@mapequation/infomap/node";

const network = `#source target
0 1
0 2
0 3
1 2
3 4
3 5
4 5`;

const result = await run(network, { args: ["-o", "tree,json", "-2"] });

console.log(result.json.codelength);
console.log(result.tree); // .tree file contents as a string
```

`run(network, options)` resolves to the output files, keyed by format. It has only
the formats Infomap wrote, which is `tree` when you do not ask for others. Nothing is
written to disk or to the console. `args` is a
string or an array of options.

With CommonJS:

```js
const { run } = require("@mapequation/infomap/node");
```

### Input files

Options that read another input file, such as `--meta-data` and
`--cluster-data`, find it in `options.files`, keyed by the name used in `args`.
A value is the file content as a string, or a clu or tree array as accepted by
the browser worker's `files` option:

```js
const result = await run(network, {
  args: ["--meta-data", "meta.clu", "-o", "clu"],
  files: { "meta.clu": "0 1\n1 1\n2 1\n3 2\n4 2\n5 2\n" },
});
```

### Initial partition

`initialPartition` is where the search starts or, with `--no-infomap`, the partition
to calculate the codelength of. Give module ids keyed by node id, as an object or a
`Map`, or rows of `{ id, moduleId }`. On a multilayer network, give a `layerId` on
every row to key it by physical node. Not together with `--cluster-data`.

The browser worker takes it too, as `infomap.run({ network, initialPartition })`.

```js
const result = await run(network, {
  args: ["--no-infomap", "-o", "json"],
  initialPartition: { 0: 1, 1: 1, 2: 1, 3: 2, 4: 2, 5: 2 },
});
```

## Command line

The command `infomap` reads and writes files as the native program does. The
arguments are `network_file out_directory [options]`.

```bash
npx @mapequation/infomap network.net . --tree --clu
npx @mapequation/infomap --help
```

## More information

- Main docs: [mapequation.org/infomap](https://www.mapequation.org/infomap/)
- Issues: [github.com/mapequation/infomap/issues](https://github.com/mapequation/infomap/issues)

## Authors

Daniel Edler, Anton Holmgren, Martin Rosvall

Contact details are available at
[mapequation.org/about.html](https://www.mapequation.org/about.html).

## Terms of use

We release Infomap under a dual licence.

The code is available under the GNU General Public License version 3 or any
later version; see `LICENSE_GPLv3.txt`.
For a non-copyleft license, please contact us.
