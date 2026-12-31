# Result changes

Do you need to rerun an analysis that was made with an older version of Infomap?
Look at the versions after the one you used. If a row describes your analysis,
the old result may be wrong, even if the run looked normal.

The page leaves out changes that cannot make a finished analysis wrong, such as
new error messages, warnings and output formats. The
[CHANGELOG](https://github.com/mapequation/infomap/blob/master/CHANGELOG.md)
lists every change.

Options are given by their command-line names. Python and R take the same options
with underscores.

<!-- result-changes -->

## For scripts

The rows are also in
[`RESULT_CHANGES.csv`](https://github.com/mapequation/infomap/blob/master/RESULT_CHANGES.csv),
with the flags that each row is about, what changed (`codelength`, `partition`,
`levels`, `flow` or `count`, a reported number of modules or levels) and the issue
numbers. Rows for the next release are in
[`result-changes/`](https://github.com/mapequation/infomap/tree/master/result-changes).
