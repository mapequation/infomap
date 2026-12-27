"""test/mutation/oracle_mutants.py: every mutant still changes the source it names.

The mutants themselves are run by hand, so a refactoring that rewrites a line one of
them replaces would go unseen, and that fault would no longer be tried.
"""

from __future__ import annotations

import sys
from pathlib import Path

import pytest

pytestmark = pytest.mark.fast

REPO = Path(__file__).resolve().parents[2]
if not (REPO / "src").is_dir() or not (REPO / "test" / "mutation").is_dir():
    pytest.skip("sources not present (installed-package run)", allow_module_level=True)
sys.path.insert(0, str(REPO / "test" / "mutation"))
import oracle_mutants  # noqa: E402


@pytest.mark.parametrize("mutant", oracle_mutants.MUTANTS, ids=lambda m: m.key)
def test_mutant_matches_the_source(mutant):
    assert mutant.old != mutant.new
    assert mutant.old in (REPO / mutant.path).read_text(), (
        f"{mutant.path} no longer has the text that {mutant.key} replaces "
        f"({mutant.what}). Point it at the code that does this now."
    )
