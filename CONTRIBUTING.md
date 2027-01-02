# Contributing

Thanks for helping improve Infomap. The project is maintainer-led and accepts a
small number of external pull requests. This is intentional: Infomap's runtime
behavior is regression-sensitive, and changes can be difficult to validate
without deep project context.

Issues, discussions, bug reports, reproducible examples, documentation fixes,
and small maintenance suggestions are welcome. For code changes, open an
issue or discussion first so maintainers can confirm the scope and validation
path before review work starts.

Maintainers are most likely to review a pull request when it is:

- discussed with maintainers before implementation
- small, focused, and easy to verify
- limited to documentation, tests, packaging, or clearly bounded fixes
- explicit about what you verified and what you did not

Maintainers usually handle runtime, algorithmic, numerical, determinism,
memory, release, and broad cross-surface changes directly. If you are unsure
whether a change fits, start with an issue or discussion instead of a pull
request.

Before you open an agreed pull request, read:

- [BUILD.md](BUILD.md) to build and test
- [ARCHITECTURE.md](ARCHITECTURE.md) for which files own what, and which are generated
- [AGENTS.md](AGENTS.md) for what to run to verify a change, and for the format of
  commit messages
- [RELEASING.md](RELEASING.md) before you change a release workflow, deprecate or
  remove a public name in Python, or change which Python versions we support

Branch from `master`, and run `make check` and the smallest sufficient
verification before you request review.
