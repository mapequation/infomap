Infomap Python documentation
============================

Infomap is a network community-detection method that finds the modules that best
compress the flow of a random walk on your network. Infomap optimizes the
objective function called the `map equation`_:

- **It models system-wide dynamics based on the system's wiring.** Link direction
  and weight steer the walk, so citation, transport, and information networks
  cluster by their real dynamics.
- **It finds hierarchical solutions with no tuning parameters.** Infomap infers
  the number of nested levels directly from the data.
- **It spans a broad range of flow models:** multilayer, memory, temporal,
  metadata, and bipartite networks, all through the same objective function.

.. _map equation: https://mapequation.org/publications/

.. image:: /_static/hero-modular.svg
   :alt: A weighted example network partitioned by Infomap into four modules,
         nodes coloured by module and sized by flow
   :align: center
   :width: 360px

When to choose Infomap
----------------------

Louvain and Leiden find densely connected groups. Infomap finds the groups
where flow stays. Choose Infomap when:

- your links have a direction or carry flow, such as citations, traffic,
  transactions, or information,
- you want the hierarchy without choosing a resolution, or
- your data has memory, layers, or time.

Already using Louvain or Leiden?
:doc:`working-with-infomap/coming-from-louvain-and-leiden` translates your call
line by line, and :doc:`concepts/choosing-a-method` shows where the two
objectives agree and where they differ.

Quick start
-----------

.. code-block:: bash

    pip install "infomap[networkx]"

The ``networkx`` extra installs NetworkX for the example below. Infomap itself
has no required dependencies; :doc:`installation` lists the other extras.

.. code-block:: python

    import networkx as nx
    import infomap

    graph = nx.karate_club_graph()
    result = infomap.run(graph, seed=123, num_trials=20)

    print(result.num_top_modules, "modules")
    print(result.modules())

Continue to :doc:`installation` for the command-line tool and shell completion,
or jump to :doc:`quickstart` for the smallest Python API examples.

Where to go
-----------

.. grid:: 1 2 2 2
   :gutter: 3

   .. grid-item-card:: Concepts
      :link: concepts/index
      :link-type: doc

      What the map equation is and why it works: flow, codelength, and
      hierarchy, taught from the ground up, and how Infomap reads next to
      Louvain and Leiden.

   .. grid-item-card:: Working with Infomap
      :link: working-with-infomap/index
      :link-type: doc

      Build networks from your data, run Infomap, tune the options, and read
      and visualise the results.

   .. grid-item-card:: Flow models & representations
      :link: flow-models/index
      :link-type: doc

      Multilayer, memory, temporal, metadata, bipartite, and higher-order
      networks: the representations beyond a plain graph.

   .. grid-item-card:: Workflows & integrations
      :link: workflows/index
      :link-type: doc

      Use Infomap with NetworkX, Scanpy, and GraphRAG, and run it at scale on
      HPC schedulers.

   .. grid-item-card:: Robustness & reliability
      :link: robustness/index
      :link-type: doc

      Keep sparse or incompletely sampled networks from fragmenting into
      spurious modules with the regularized map equation.

   .. grid-item-card:: FAQ & common pitfalls
      :link: faq
      :link-type: doc

      Hit an error, or porting older code? Answers on reading results
      (properties vs methods), ``directed=`` on a matrix, and writing
      ``.tree``/``.clu`` files -- plus the stateful-class migration guide in
      :doc:`the-infomap-class`.

External resources
------------------

- `mapequation.org/infomap <https://mapequation.org/infomap/>`_ is the project
  portal: run Infomap in the browser, read the
  `input and output formats <https://mapequation.org/infomap/formats/>`_, and
  find `install instructions <https://mapequation.org/infomap/install/>`_ for
  the command-line tool and the other interfaces.
- Other interfaces: the `R package <https://mapequation.r-universe.dev/infomap>`_
  and the `JavaScript package <https://www.npmjs.com/package/@mapequation/infomap>`_.
- `PyPI project <https://pypi.org/project/infomap/>`_
- `GitHub repository <https://github.com/mapequation/infomap>`_ for
  source, issues, and discussions.
- `CHANGELOG <https://github.com/mapequation/infomap/blob/master/CHANGELOG.md>`_,
  and :doc:`result-changes` for the fixes that change results on purpose.

.. toctree::
   :hidden:
   :maxdepth: 2

   installation
   quickstart
   concepts/index
   working-with-infomap/index
   flow-models/index
   workflows/index
   robustness/index

.. toctree::
   :hidden:
   :caption: Reference
   :maxdepth: 1

   faq
   api/index
   the-infomap-class
   examples/index
   references
   citing
   result-changes
   article-companion/index

.. toctree::
   :hidden:
   :caption: Project

   mapequation.org <https://mapequation.org/>
   Infomap workbench <https://mapequation.org/infomap/workbench/>
   Network Navigator <https://mapequation.org/navigator>
   Alluvial Generator <https://mapequation.org/alluvial>
   GitHub <https://github.com/mapequation/infomap>
   PyPI <https://pypi.org/project/infomap/>
   Changelog <https://github.com/mapequation/infomap/blob/master/CHANGELOG.md>
