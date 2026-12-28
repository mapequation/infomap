from collections import defaultdict

import pytest

pytestmark = pytest.mark.fast


def children_of_modules_of_modules(im):
    """The number of children of each module below the root that has sub-modules."""
    children = defaultdict(set)
    for node in im.get_nodes():
        modules = node.path[:-1]
        for depth in range(1, len(modules)):
            children[modules[:depth]].add(modules[depth])
    return [len(sub_modules) for sub_modules in children.values()]


# --preferred-number-of-modules counts the top modules of the tree. The sub-searches used to
# carry it too and charge |K_sub - K| on their own module count, so every module of modules
# came out with exactly K children, and the split was kept on a cost the tree does not
# have (#1292).
@pytest.mark.parametrize(
    ("fixture", "network", "preference"),
    [
        ("network_fixture_path", "unbalanced_hierarchy.net", 2),
        ("network_fixture_path", "unbalanced_hierarchy.net", 3),
        ("example_network_path", "ninetriangles.net", 2),
    ],
)
@pytest.mark.parametrize("seed", [1, 2, 3])
def test_sub_searches_do_not_charge_the_preference(
    request, make_infomap, tmp_path, fixture, network, preference, seed
):
    path = str(request.getfixturevalue(fixture)(network))
    im = make_infomap(seed=seed, num_trials=3, preferred_number_of_modules=preference)
    im.read_file(path)
    im.run()

    sub_module_counts = children_of_modules_of_modules(im)
    assert sub_module_counts
    assert set(sub_module_counts) != {preference}

    tree = tmp_path / "result.tree"
    im.write_tree(str(tree))
    back = make_infomap(
        no_infomap=True, cluster_data=str(tree), preferred_number_of_modules=preference
    )
    back.read_file(path)
    back.run()
    assert back.codelength == pytest.approx(im.codelength, abs=1e-10)


# Only the ordinary map equation has a term for the number of modules. With meta data the option
# is ignored with a warning, so the search has to find the same tree as without it.
def test_a_preference_that_the_objective_ignores_leaves_the_search_alone(
    make_infomap, test_paths, tmp_path
):
    network = test_paths.example_networks / "ninetriangles.net"
    meta_data = test_paths.fixtures_root / "meta" / "ninetriangles_crossing.meta"
    clusters = tmp_path / "start.clu"
    clusters.write_text("".join(f"{i + 1} {i % 3 + 1}\n" for i in range(27)))

    def run(seed, **options):
        im = make_infomap(
            seed=seed,
            flow_model="rawdir",
            markov_time=2,
            meta_data=str(meta_data),
            cluster_data=str(clusters),
            **options,
        )
        im.read_file(str(network))
        im.run()
        return im.codelength, {node.node_id: node.path for node in im.get_nodes()}

    for seed in range(1, 61):
        assert run(seed, preferred_number_of_modules=2) == run(seed), f"seed {seed}"
