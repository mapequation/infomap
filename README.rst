|ci|

Infomap
=======

Infomap is a network community-detection method that finds the groups where
flow stays, by optimising the `Map equation`_. Louvain and Leiden find densely
connected groups. Choose Infomap when your links have a direction or carry
flow, when you want the hierarchy without choosing a resolution, or when your
data has memory, layers, or time.

Start with the `Infomap Python documentation`_ for the guide, the workflows
with NetworkX, igraph, and Scanpy, and the API reference. Use
`mapequation.org/infomap/`_ to run Infomap in the browser and to find the other
interfaces, and `CHANGELOG.md`_ for release notes.

This repository contains the native CLI, the Python package, the R package,
the JavaScript browser worker and Node.js package, the Docker images, the
tutorial notebooks, and the source for the published Python documentation.
For contributing, security reporting, and maintainer workflows, see
`CONTRIBUTING.md`_, `SECURITY.md`_, `BUILD.md`_, `ARCHITECTURE.md`_, and
`AGENTS.md`_.

.. |ci| image:: https://github.com/mapequation/infomap/actions/workflows/ci.yml/badge.svg
   :target: https://github.com/mapequation/infomap/actions/workflows/ci.yml
   :alt: CI

.. _Map equation: https://mapequation.org/publications/?utm_source=infomap&utm_medium=readme&utm_campaign=infomap
.. _`mapequation.org/infomap/`: https://mapequation.org/infomap/?utm_source=infomap&utm_medium=readme&utm_campaign=infomap
.. _`CHANGELOG.md`: https://github.com/mapequation/infomap/blob/master/CHANGELOG.md
.. _`CONTRIBUTING.md`: https://github.com/mapequation/infomap/blob/master/CONTRIBUTING.md
.. _`SECURITY.md`: https://github.com/mapequation/infomap/blob/master/SECURITY.md
.. _`BUILD.md`: https://github.com/mapequation/infomap/blob/master/BUILD.md
.. _`ARCHITECTURE.md`: https://github.com/mapequation/infomap/blob/master/ARCHITECTURE.md
.. _`AGENTS.md`: https://github.com/mapequation/infomap/blob/master/AGENTS.md

Install
-------

Python package
^^^^^^^^^^^^^^

Install from `PyPI`_:

.. code-block:: bash

    pip install infomap

Extras such as ``infomap[networkx]``, ``infomap[igraph]`` and
``infomap[pandas]`` install the libraries that the integrations work with. The
package also installs the ``infomap`` command. See `Installation`_ for all
extras, conda, and the command line.

Quick start with Python:

.. code-block:: python

    import networkx as nx
    import infomap

    graph = nx.karate_club_graph()
    result = infomap.run(graph, seed=123, num_trials=20)

    print(result.num_top_modules, result.codelength)
    print(result.modules())  # {node_id: module_id}

``infomap.run`` accepts a NetworkX or igraph graph, a SciPy sparse matrix, a
``(2, E)`` edge index, a network file path, or an iterable of links, and returns
a ``Result``. If you only need the communities, ``infomap.find_communities``
returns a NetworkX-style ``list`` of ``set``\ s of node labels, and
``infomap.find_igraph_communities`` an ``igraph.VertexClustering``.

To add nodes and links one at a time, build a ``Network`` and run it:

.. code-block:: python

    from infomap import Network, run

    net = Network()
    net.add_link(0, 1)
    net.add_link(1, 2)
    result = run(net, two_level=True, num_trials=20, seed=123)

    print(result.num_top_modules, result.codelength)
    print(result.to_dataframe(columns=["node_id", "module_id", "flow"], index="node_id"))

For Jupyter, start with the
`quickstart notebook <https://github.com/mapequation/infomap/blob/master/examples/notebooks/quickstart.ipynb>`_.
The `Infomap Python documentation`_ has the guide and the API reference.

.. _PyPI: https://pypi.org/project/infomap/
.. _`Infomap Python documentation`: https://mapequation.org/infomap-python-docs/
.. _Installation: https://mapequation.org/infomap-python-docs/installation.html

R package
^^^^^^^^^

Install the pre-built package from `r-universe`_:

.. code-block:: r

    install.packages(
      "infomap",
      repos = c("https://mapequation.r-universe.dev", "https://cloud.r-project.org")
    )

Quick start with R:

.. code-block:: r

    library(infomap)

    im <- Infomap(silent = TRUE, two_level = TRUE, num_trials = 20)
    im$add_link(0, 1)
    im$add_link(1, 2)
    im$run()

    print(im$num_top_modules)
    print(im$codelength)

See ``?Infomap`` and ``?InfomapClass`` for the reference, and the
`README of the R package`_ for igraph, multilayer networks, and installing from
source.

.. _r-universe: https://mapequation.r-universe.dev
.. _`README of the R package`: https://github.com/mapequation/infomap/blob/master/interfaces/R/infomap/README.md

Homebrew CLI
^^^^^^^^^^^^

For the native CLI without the Python package:

.. code-block:: bash

    brew install mapequation/infomap/infomap

The formula also installs the completion files for Bash and Zsh.

JavaScript package
^^^^^^^^^^^^^^^^^^

The package is published on `NPM`_ and provides a browser web worker, a Node.js
module, and an ``infomap`` command line tool:

.. code-block:: bash

    npm install @mapequation/infomap

Quick start in Node.js with the ``@mapequation/infomap/node`` entry point:

.. code-block:: javascript

    import { run } from "@mapequation/infomap/node";

    const network = "0 1\n0 2\n0 3\n1 2\n3 4\n3 5\n4 5";
    const result = await run(network, { args: ["-o", "tree,json", "-2"] });

    console.log(result.json.codelength);
    console.log(result.tree);

The ``infomap`` command takes the same arguments as the native binary:

.. code-block:: bash

    npx @mapequation/infomap network.net . --tree

The `NPM`_ package page documents browser worker and React usage.

.. _NPM: https://www.npmjs.com/package/@mapequation/infomap

Docker
^^^^^^

Multi-arch images are published to `GHCR`_ for ``linux/amd64`` and
``linux/arm64``:

- ``ghcr.io/mapequation/infomap:latest``
- ``ghcr.io/mapequation/infomap:X.Y.Z``
- ``ghcr.io/mapequation/infomap:notebook``
- ``ghcr.io/mapequation/infomap:notebook-X.Y.Z``

Run the CLI image with:

.. code-block:: bash

    docker run -it --rm \
        -v "$(pwd)":/data \
        ghcr.io/mapequation/infomap:latest \
        [infomap arguments]

Start the notebook image with:

.. code-block:: bash

    docker run --rm \
        -p 8888:8888 \
        ghcr.io/mapequation/infomap:notebook \
        start.sh jupyter lab

It opens in a workspace with the notebooks from ``examples/notebooks``. To keep
your own files, mount a directory as well, for example with
``-v "$(pwd)":/home/jovyan/work/local``.

.. _GHCR: https://github.com/mapequation/infomap/pkgs/container/infomap

Build from source
-----------------

You need ``gcc`` or ``clang``, and Python 3 for the build scripts:

.. code-block:: bash

    git clone https://github.com/mapequation/infomap.git
    cd infomap
    make build-native
    ./Infomap --help

On macOS, OpenMP comes from Homebrew (``brew install libomp``). To build without
it, use ``make build-native OPENMP=0``.

``./Infomap --completion bash`` and ``./Infomap --completion zsh`` print
completion scripts. `Shell completion`_ says where to put them.

`BUILD.md`_ has the other build targets, and `examples/cpp`_ shows how to use
Infomap as a C++ library.

.. _`Shell completion`: https://mapequation.org/infomap-python-docs/installation.html#shell-completion
.. _`examples/cpp`: https://github.com/mapequation/infomap/blob/master/examples/cpp/README.md

Agent skill
-----------

``skills/infomap/`` is a skill for coding agents. It tells the agent which
interface to use, how to read a result, and what to check before trusting a run:
the weights, the direction, and the number of trials. It is plain Markdown and
works with any agent. It is not installed with the packages, so copy the folder
to the directory that your agent loads skills from:

.. code-block:: bash

    git clone --depth 1 https://github.com/mapequation/infomap.git
    cp -r infomap/skills/infomap <skills-directory>/infomap

An agent without such a directory can be pointed at ``SKILL.md``, which names
the other files.

Feedback
--------

Usage questions and setup help belong in `GitHub Discussions`_.
Bug reports and feature requests belong in `GitHub issues`_.

.. _`GitHub Discussions`: https://github.com/mapequation/infomap/discussions
.. _`GitHub issues`: https://github.com/mapequation/infomap/issues

Authors
-------

Daniel Edler, Anton Holmgren, Martin Rosvall

For contact information, see `mapequation.org/about.html`_.

.. _`mapequation.org/about.html`: https://www.mapequation.org/about.html

Terms of use
------------

Infomap is released under a dual license.

The code is available under the GNU General Public License version 3 or any
later version; see `LICENSE_GPLv3.txt`_.
For a non-copyleft license, contact us.

.. _`LICENSE_GPLv3.txt`: https://github.com/mapequation/infomap/blob/master/LICENSE_GPLv3.txt
