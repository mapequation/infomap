## Summary

<!-- What changed, and why? Keep it short. -->

## Result changes

<!-- Usually "None". A change gets a row only if a researcher may have to rerun an
analysis because of it, that is, if all three are true:
1. it concerns a number one publishes: codelength, modules, levels, flow, or a
   count of modules;
2. the old number could be wrong although the run looked normal;
3. the fault is in a released version, in the default build.
Not for new errors, warnings, output formats, rounding or ties. A search that
finds other partitions goes in the one row for the release,
result-changes/search.csv. If a row for the same symptom is there already, extend
it. Otherwise add result-changes/<topic>.csv with the header of
RESULT_CHANGES.csv and version `unreleased`.
Add an `Output-change: <reason>` line here if the perf gate flags the change. -->

## Verification

<!-- List the smallest useful checks you ran, or write "Not run" with why. -->

## Notes

<!-- Optional: generated output, source-of-truth docs, follow-ups, or known gaps. -->
