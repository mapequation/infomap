Installation
============

Infomap requires Python 3.11 or later and is available on `PyPI`_. Install it
with:

.. code-block:: bash

    pip install infomap

Upgrade an existing installation with:

.. code-block:: bash

    pip install --upgrade infomap

.. _PyPI: https://pypi.org/project/infomap/

Optional dependencies
---------------------

Infomap has no required dependencies. Extras install the libraries that the
adapters work with:

.. code-block:: bash

    pip install "infomap[networkx]"   # NetworkX graphs
    pip install "infomap[igraph]"     # python-igraph graphs
    pip install "infomap[all]"        # every adapter

The extras are ``networkx``, ``igraph``, ``pandas``, ``scipy``, ``anndata``
(for the AnnData adapter in :doc:`workflows/scanpy`; install Scanpy itself
separately), ``graphrag`` (for the table adapter in :doc:`workflows/graphrag`),
and ``all``. An extra only installs the libraries; if you already have them,
plain ``pip install infomap`` is enough.

conda
-----

Infomap is also on `conda-forge`_ for Linux and macOS:

.. code-block:: bash

    conda install -c conda-forge infomap

.. _conda-forge: https://anaconda.org/conda-forge/infomap

Command line interface
----------------------

The package also installs the ``infomap`` executable. Verify that the CLI is
available with:

.. code-block:: bash

    infomap -V

Command line usage:

.. code-block:: bash

    infomap network_file out_directory [options]

For a list of available options, run:

.. code-block:: bash

    infomap --help

Interactive shell
-----------------

Start a Python shell with Infomap preloaded:

.. code-block:: bash

    infomap-shell

The shell imports the ``infomap`` module along with ``Infomap``, ``Options``, and ``MultilayerNode``.
It also creates ``im = Infomap()`` and provides ``summary()`` and
``options()`` helpers. Pass one network file to preload it:

.. code-block:: bash

    infomap-shell mynetwork.net

Shell completion
----------------

Install shell completion scripts manually with:

.. code-block:: bash

    mkdir -p ~/.zfunc
    infomap --completion zsh > ~/.zfunc/_infomap

    mkdir -p ~/.local/share/bash-completion/completions
    infomap --completion bash > ~/.local/share/bash-completion/completions/infomap

For Zsh, make sure ``~/.zfunc`` is in ``fpath`` and that ``~/.zshrc`` loads
``compinit``. For Bash, make sure ``~/.bashrc`` sources ``bash-completion``.

Next, continue to :doc:`quickstart` for the smallest Python API examples.
