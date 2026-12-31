"""A process forked from one that has run Infomap can run it too.

A fork copies the bookkeeping of OpenMP's thread pool but not its threads, and
GNU's OpenMP then waits for them forever. ``multiprocessing`` forks on Linux up
to Python 3.13.
"""

from __future__ import annotations

import multiprocessing
import sys

import pytest
from infomap import Infomap

pytestmark = [
    pytest.mark.skipif(sys.platform != "linux", reason="forks by default only there"),
    pytest.mark.filterwarnings("ignore:.*fork.*:DeprecationWarning"),
]


def _codelength(options):
    # A ring of triangles, with enough nodes for the search to start threads
    n = 300
    im = Infomap(silent=True, seed=1, **options)
    im.add_links((i, i + 1 if i % 3 < 2 else i - 2) for i in range(n))
    im.add_links((i, (i + 1) % n) for i in range(2, n, 3))
    return im.run().codelength


def _run_in_child(connection, options):
    connection.send(_codelength(options))


@pytest.mark.parametrize(
    "options", [{}, {"num_threads": 4}, {"num_trials": 4, "parallel_trials": True}]
)
def test_a_forked_process_gives_the_result_of_its_parent(options):
    expected = _codelength({"num_threads": 4} | options)

    context = multiprocessing.get_context("fork")
    receiver, sender = context.Pipe(duplex=False)
    child = context.Process(target=_run_in_child, args=(sender, options))
    child.start()
    try:
        assert receiver.poll(30), "the run in the forked process did not return"
        assert receiver.recv() == expected
    finally:
        child.kill()
        child.join()
