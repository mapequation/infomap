"""The place of a node in the tree can be read from Python, but only the engine changes it."""

import pytest
from infomap import Infomap

LINKS = ("owner", "parent", "previous", "next", "firstChild", "lastChild")


@pytest.fixture
def two_triangles():
    im = Infomap(silent=True)
    im.add_links([(1, 2), (1, 3), (2, 3), (3, 4), (4, 5), (4, 6), (5, 6)])
    return im.run()


def test_links_lead_through_the_tree(two_triangles):
    leaf = next(node.current() for node in two_triangles.tree() if node.is_leaf)
    module = leaf.parent

    assert module.firstChild.state_id == leaf.state_id
    assert module.lastChild.parent.firstChild.state_id == leaf.state_id
    assert leaf.previous is None
    assert leaf.next.previous.state_id == leaf.state_id
    assert module.parent.is_root
    assert module.parent.parent is None
    assert module.owner is None


@pytest.mark.parametrize("link", LINKS)
def test_links_cannot_be_set(two_triangles, link):
    leaf = next(node.current() for node in two_triangles.tree() if node.is_leaf)

    with pytest.raises(AttributeError):
        setattr(leaf, link, None)


def test_copy_is_not_in_the_tree(two_triangles):
    from infomap._swig import InfoNode

    module = next(
        node.current() for node in two_triangles.tree() if node.is_leaf
    ).parent
    copy = InfoNode(module)

    assert copy.is_leaf
    assert copy.next is None
    del copy
    assert module.child_degree == 3
    assert module.firstChild.parent.child_degree == 3
